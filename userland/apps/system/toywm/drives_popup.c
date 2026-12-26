// See drives_popup.h. The USB drives: what arrived, was ejected or pulled,
// told in a notice, and the card opened on an arrival; the item and the card
// are the desktop shell's.
#include <stdlib.h>
#include "wm_internal.h"
#include "drives_popup.h"
#include "crash_notice.h"
#include "wm_cards.h"
#include "wm_tray.h"
#include "wm_overlay.h"
#include "base/ulog.h"
#include "kapi.h"
#include "rt/sys.h"
#include "query_abi.h"
#include "base/udrive.h"
#include "base/uworker.h"   // the list, read off the frame

// What the last poll read: the volumes, allocated to fit and replaced whole.
static struct udrive *g_v;
static int g_n;

// Names that live from one poll to the next: the volumes seen mounted, and
// the disks PLUGGED IN while the desktop runs -- a volume newly mounted
// opens the card only on one of those. A stick in the port at boot is added
// before the desktop starts but mounted after it, and is not news: Windows'
// AutoPlay answers a device arrival, not a mount.
struct nameset { char (*v)[64]; int n, cap; };
static struct nameset g_mounted, g_plugged;

static uint32_t g_event_seq;     // the newest device event already read
static int g_list_owed;          // an event no list has been asked for since
static unsigned g_self_opens;    // `gui drives`: a card that closed again still counted

// --- name sets -------------------------------------------------------------

static int set_has(const struct nameset *s, const char *name) {
    for (int i = 0; i < s->n; i++) if (!k_strcmp(s->v[i], name)) return 1;
    return 0;
}

static void set_add(struct nameset *s, const char *name) {
    if (set_has(s, name)) return;
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 8;
        char (*g)[64] = realloc(s->v, (size_t)cap * sizeof *s->v);
        if (!g) return;
        s->v = g;
        s->cap = cap;
    }
    k_strlcpy(s->v[s->n++], name, sizeof s->v[0]);
}

static void set_drop(struct nameset *s, const char *name) {
    for (int i = 0; i < s->n; i++)
        if (!k_strcmp(s->v[i], name)) { k_memcpy(s->v[i], s->v[--s->n], sizeof s->v[0]); return; }
}

// --- reading ---------------------------------------------------------------

// The first volume of `disk` in `v`, or NULL. A disc image is on no disk.
static const struct udrive *vol_of(const struct udrive *v, int n, const char *disk) {
    for (int i = 0; i < n; i++) if (!v[i].image && !k_strcmp(v[i].disk, disk)) return &v[i];
    return 0;
}

static int any_mounted(const struct udrive *v, int n, const char *disk) {
    for (int i = 0; i < n; i++) if (!v[i].image && !k_strcmp(v[i].disk, disk) && v[i].point[0]) return 1;
    return 0;
}

// Disks, not volumes: a stick with two partitions is one thing plugged in.
int drives_disk_count(void) {
    int n = 0;
    for (int i = 0; i < g_n; i++) if (vol_of(g_v, g_n, g_v[i].disk) == &g_v[i]) n++;
    return n;
}

// What the kernel said happened to a disk since the last poll, told in a
// card -- read BEFORE the list is replaced, so the old list still names it.
static void read_events(void) {
    struct query_devevent e;
    uint32_t newest = g_event_seq;
    for (int i = 0; sys_query_record(QUERY_DEVEVENT, i, &e, sizeof e) >= (int)sizeof e; i++) {
        if (e.seq <= g_event_seq) continue;
        if (e.seq > newest) newest = e.seq;
        if (k_strncmp(e.device_id, "blk:", 4) != 0) continue;
        const char *disk = e.device_id + 4;
        if (e.kind == QUERY_DEVEV_ADDED) set_add(&g_plugged, disk);
        if (e.kind != QUERY_DEVEV_EJECTED && e.kind != QUERY_DEVEV_REMOVED) continue;
        set_drop(&g_plugged, disk);
        const struct udrive *d = vol_of(g_v, g_n, disk);
        if (!d) continue;   // not a stick this item listed
        char title[96];
        if (e.kind == QUERY_DEVEV_EJECTED) {
            k_snprintf(title, sizeof title, "%s can be pulled out", d->name);
            crash_notice_info(title, "Everything saved to it is on it.", "drive-usb", 0, 0);
        } else if (any_mounted(g_v, g_n, disk)) {
            // Honest about what quick removal promises (usb-storage-design.md):
            // a finished write is on the stick; a copy mid-way is not.
            static const char *const SUBS[] = {
                "It was not ejected first. Everything saved before that is on it; "
                "a copy still running when it went did not finish.",
                "It was not ejected first. A copy still running then did not finish.",
            };
            k_snprintf(title, sizeof title, "%s was pulled out", d->name);
            crash_notice_info(title, crash_notice_sub_fits(SUBS[0]) ? SUBS[0] : SUBS[1],
                              "drive-usb", "OK", 1);
        }
        ulogf("wm: drives: %s %s\n", disk, e.kind == QUERY_DEVEV_EJECTED ? "ejected" : "removed");
    }
    if (newest != g_event_seq) g_list_owed = 1;
    g_event_seq = newest;
}

// THE LIST IS READ ON THE WORKER: udrive_list() asks every volume its
// usage, each under that volume's lock (QUERY_FSINFO), so a frame could
// wait out a commit on any of them. Asked again only when the filesystem
// generation moved (a mount, an eject, a write) or a device event came;
// the poll takes the answer a second later.
static struct list_job {
    struct uworker_job job;   // first: the worker hands this pointer back
    struct udrive *v;
    int n;
} g_list_job;
static unsigned long long g_list_gen;

static void list_run(struct uworker_job *j) {
    struct list_job *l = (struct list_job *)j;
    l->n = udrive_list(&l->v);
}

static void ask_list(void) {
    unsigned long long gen = sys_fs_generation();
    if (uworker_busy(&g_list_job.job) || (gen == g_list_gen && !g_list_owed)) return;
    g_list_gen = gen;
    g_list_owed = 0;
    g_list_job.job.run = list_run;
    uworker_submit(&g_list_job.job);
}

// Replaces the list; returns 1 when a volume was newly seen mounted.
static int apply_list(struct udrive *v, int n) {
    if (n < 0) return 0;
    free(g_v);
    g_v = v;
    g_n = n;
    int arrived = 0;
    for (int i = 0; i < g_n; i++) {
        // A DISC IMAGE IS NEVER NEWS: it was mounted because someone asked.
        if (g_v[i].image) continue;
        if (!g_v[i].point[0] || set_has(&g_mounted, g_v[i].dev)) continue;
        set_add(&g_mounted, g_v[i].dev);
        if (!set_has(&g_plugged, g_v[i].disk) || g_v[i].no_automount) continue;   // a test's disk is not news
        set_drop(&g_plugged, g_v[i].disk);   // once per plug-in: a remount is not news either
        arrived = 1;
    }
    // A volume that went is forgotten, so plugging it back opens the card.
    for (int i = 0; i < g_mounted.n;) {
        int still = 0;
        for (int k = 0; k < g_n && !still; k++) still = !k_strcmp(g_v[k].dev, g_mounted.v[i]);
        if (still) i++;
        else set_drop(&g_mounted, g_mounted.v[i]);
    }
    return arrived;
}

// The worker's answer, when there is one. TAKEN EVERY FRAME (drives_frame()),
// not at the once-a-second poll: a job left DONE counts as pending, and
// `gui sync` waits for pending jobs -- every settle() waited up to a second.
//
// THE EVENTS FIRST, AGAIN: a list asked before a stick came may be read after
// it and hold it, mounted -- applied with its event unread, the stick was
// filed as old news and its card never opened.
static int g_arrived;
static int read_list(void) {
    if (!uworker_take(&g_list_job.job)) return 0;
    read_events();
    struct udrive *v = g_list_job.v;
    g_list_job.v = 0;
    return apply_list(v, g_list_job.n);
}

void drives_frame(void) { g_arrived |= read_list(); }

void drives_poll(void) {
    read_events();
    int arrived = read_list() | g_arrived;
    g_arrived = 0;
    ask_list();

    // OPENS ITSELF on an arrival, unless a menu or dialog is up -- the person
    // is in the middle of something, and the item is there. Asked of the
    // setting here, not of the shell's rects: the item it draws for this
    // stick may be a second behind. The shell closes the card again when it
    // is left alone, and when the last stick goes with its item.
    if (arrived && tray_want_shown("usb", g_n > 0) && !wm_overlay_any_open() && !wm_overlay_modal_open()) {
        wm_cards_open(WIN_CARD_DRIVES, WIN_CARD_F_ITSELF);
        g_self_opens++;
        ulogf("wm: drives: opened itself\n");
    }
}

void drives_init(void) {
    // The events, the volumes and the disks already here at startup are not
    // news -- nor a volume of one mounted after it (g_plugged).
    struct query_devevent e;
    for (int i = 0; sys_query_record(QUERY_DEVEVENT, i, &e, sizeof e) >= (int)sizeof e; i++)
        if (e.seq > g_event_seq) g_event_seq = e.seq;
    struct udrive *v;   // at start, before the first frame: read here
    int n = udrive_list(&v);
    apply_list(v, n);
}

int drives_tray_hidden(void) {
    int x, y, w, h;
    return !tray_key_rect(WIN_CARD_DRIVES, &x, &y, &w, &h);
}
unsigned drives_self_opens(void) { return g_self_opens; }
int drives_mounted_count(void) { return g_mounted.n; }
