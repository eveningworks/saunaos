// Notifications: history, Do Not Disturb, per-app settings, the server half
// of WIN_REQ_NOTIFY, and what the clock's card asks -- see wm_notify.h.
#include "wm_notify.h"
#include "wm_internal.h"
#include "wm_spawn.h"   // starts programs off the frame
#include "wm_tray.h"
#include "wm_log.h"
#include "base/ulog.h"
#include "wm_conf.h"
#include "crash_notice.h"
#include "base/ugrow.h"
#include "base/udate.h"
#include "base/uopen.h"
#include "base/usetting.h"
#include "wm_cards.h"
#include "wm_shell.h"     // wm_shell_host_pid()      // the clock's card, which the desktop shell draws
#include "base/unotifyview.h"
#include "kapi.h"
#include "rt/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define NOTIFY_CONF "notify.conf"
#define SET_DND     "desktop.notifications.dnd"
#define SET_FOR     "desktop.notifications.dnd_for"
// A POLICY CAP, logged when it bites: the oldest row goes. Windows keeps
// a notification center's worth, KDE a few hundred.
#define HISTORY_MAX 200

struct nf_row {
    uint32_t id;
    char app[WIN_NOTIFY_APP_MAX];
    char icon[WIN_NOTIFY_ICON_MAX];
    char title[WIN_NOTIFY_TITLE_MAX];
    char body[WIN_NOTIFY_BODY_MAX];
    time_t when;
    enum nf_target kind;
    char *target;          // owned; NULL for none
    int pid;
    uint32_t cid;
    int unread;
};

static struct nf_row *g_rows;   // oldest first; grown on demand (base/ugrow.h)
static int g_nrows, g_cap;
static uint32_t g_next_id = 1;

static int g_dnd;
static long g_until;               // seconds since 1970, 0: until turned off
static char g_for[8] = "1h";
static uint32_t g_seen_gen;
static void set_dnd(int on);
static void changed(void);

static const char *const FOR_KEYS[3] = { "1h", "4h", "off" };

// The clock's card is up or opening: what arrives meanwhile is seen.
static int card_up(void) { return wm_cards_asked() == WIN_CARD_CALENDAR; }

// --- settings ------------------------------------------------------------

static void read_settings(void) {
    char v[16];
    g_dnd = usetting_get(SET_DND, v, sizeof v) && k_strcmp(v, "on") == 0;
    char u[24];
    g_until = wm_conf_get(NOTIFY_CONF, "dnd_until", u, sizeof u) ? strtol(u, 0, 10) : 0;
    if (!usetting_get(SET_FOR, g_for, sizeof g_for)) k_strlcpy(g_for, "1h", sizeof g_for);
}

int wm_notify_dnd(void) { return g_dnd; }

// When it lifts, from now and `dnd_for` -- written whenever it is
// switched on, from here, Settings or `config`, so it is never stale.
static void write_until(int on) {
    long until = 0;
    if (on) {
        long now = (long)time(0);
        if (!k_strcmp(g_for, "1h")) until = now + 3600;
        else if (!k_strcmp(g_for, "4h")) until = now + 4 * 3600;
    }
    char u[24];
    snprintf(u, sizeof u, "%ld", until);
    wm_conf_set(NOTIFY_CONF, "dnd_until", u);
    g_until = until;
}


// The write lands on the worker (wm_conf.h): the switch shows what was asked
// now, and the registry is read back once the write has taken.
static void dnd_written(int rc, void *ctx) {
    (void)rc; (void)ctx;
    read_settings();
    changed();
}

static void set_dnd(int on) {
    write_until(on);
    g_dnd = on;
    wm_setting_set(SET_DND, on ? "on" : "off", dnd_written, 0);
    wm_logf("notify: do not disturb %s%s\n", on ? "on" : "off", on && g_until ? " for a while" : "");
}

// The app's own setting, keyed by its name made fit for a key (a person's
// name has spaces). An app is written down the first time it notifies, so
// System Settings can list every one.
static void app_key(const char *app, char *out, int cap) {
    int n = 0;
    for (const char *p = "app."; *p && n < cap - 1; p++) out[n++] = *p;
    for (const char *p = app; *p && n < cap - 1; p++) {
        char c = *p;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                 c == '.' || c == '-' || c == '_';
        out[n++] = ok ? c : '_';
    }
    out[n] = 0;
}

enum { POLICY_ON, POLICY_QUIET, POLICY_OFF };
static int policy_of(const char *app) {
    char key[WIN_NOTIFY_APP_MAX + 4], v[16];
    app_key(app, key, sizeof key);
    if (!key[4]) return POLICY_ON;
    if (!wm_conf_get(NOTIFY_CONF, key, v, sizeof v)) {
        wm_conf_set(NOTIFY_CONF, key, "on");
        return POLICY_ON;
    }
    return !k_strcmp(v, "off") ? POLICY_OFF : !k_strcmp(v, "quiet") ? POLICY_QUIET : POLICY_ON;
}

// --- history -----------------------------------------------------------------

static int unread_count(void) {
    int n = 0;
    for (int i = 0; i < g_nrows; i++) n += g_rows[i].unread;
    return n;
}

// EVERY CHANGE TO THE STORE COMES THROUGH HERE: the history published again
// for the desktop shell (base/unotifyview.h), and the shell TOLD, whether or
// not the clock's card is up -- its clock carries the mark, a dot for unread,
// the bell-slash while Do not disturb is on (deskshell's tray.c).
static struct notify_view *g_view;
static int g_view_failed;
static int g_view_for = -1;   // the shell's pid the object was made (and granted) for; 0 none
static int g_news_owed;       // WIN_SHELL_NEWS_NOTIFY not taken yet: told again next frame

static void fill(void);

// ONE OBJECT PER SHELL: a shell gone is shut out by a new object under the
// name, since its grant would let in whatever process gets its pid next.
static void own_view(void) {
    int host = wm_shell_host_pid();
    if (g_view_failed || (g_view && host == g_view_for)) return;
    notify_view_release(g_view);
    g_view = notify_view_create();
    if (!g_view) {
        g_view_failed = 1;
        wm_logf("notify: no history object -- the clock's card will show none\n");
        return;
    }
    g_view_for = host;
    if (host && !notify_view_grant(host)) wm_logf("notify: the history was not granted to the shell (pid %d)\n", host);
    fill();
    g_news_owed = 1;   // a new shell reads it for its clock's mark
}

// OWED, NOT DROPPED: a shell whose inbox is not there yet is told next frame.
static void tell_news(void) {
    int pid = wm_shell_host_pid();
    if (!g_news_owed || !pid || !g_view) return;
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_SHELL_NEWS;
    ev.a = WIN_SHELL_NEWS_NOTIFY;
    ev.b = (int32_t)g_view->serial;
    if (wm_client_push_event(pid, &ev)) g_news_owed = 0;
}

void wm_notify_shell_ready(void) { own_view(); }

static void publish(void) {
    own_view();
    if (!g_view) return;
    fill();
    g_news_owed = 1;
    tell_news();
}

static void fill(void) {
    notify_view_begin(g_view);
    g_view->dnd = (uint32_t)g_dnd;
    g_view->dnd_until = g_until;
    k_strlcpy(g_view->dnd_for, g_for, sizeof g_view->dnd_for);
    int n = 0;
    for (int i = g_nrows - 1; i >= 0 && n < NOTIFY_VIEW_ROWS; i--, n++) {
        const struct nf_row *r = &g_rows[i];
        struct notify_view_row *o = &g_view->r[n];
        o->id = r->id;
        o->unread = (uint32_t)r->unread;
        o->when = r->when;
        k_strlcpy(o->app, r->app, sizeof o->app);
        k_strlcpy(o->icon, r->icon, sizeof o->icon);
        k_strlcpy(o->title, r->title, sizeof o->title);
        k_strlcpy(o->body, r->body, sizeof o->body);
    }
    g_view->count = (uint32_t)n;
    g_view->ntoasts = (uint32_t)crash_notice_fill_view(g_view->t, NOTIFY_VIEW_TOASTS);
    notify_view_commit(g_view);
}

// THE POP-UPS' CHANGES ARE ALWAYS TOLD: the shell draws them whether or not
// the clock's card is up.
void wm_notify_toasts_changed(void) {
    own_view();
    if (!g_view) return;
    fill();
    int pid = wm_shell_host_pid();
    if (!pid) return;
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_SHELL_NEWS;
    ev.a = WIN_SHELL_NEWS_TOASTS;
    ev.b = (int32_t)g_view->serial;
    wm_client_push_event(pid, &ev);
}

static void changed(void) { publish(); }



static void drop_row(int i) {
    free(g_rows[i].target);
    for (int k = i; k < g_nrows - 1; k++) g_rows[k] = g_rows[k + 1];
    g_nrows--;
}

static int row_of(uint32_t id) {
    for (int i = 0; i < g_nrows; i++) if (g_rows[i].id == id) return i;
    return -1;
}

static uint32_t add_row(const struct nf_note *n, uint32_t id) {
    if (g_nrows >= HISTORY_MAX) {
        wm_logf("notify: history full at %d -- the oldest goes\n", HISTORY_MAX);
        drop_row(0);
    }
    if (!UGROW(g_rows, g_cap, g_nrows + 1)) {
        wm_logf("notify: out of memory -- not kept in the history\n");
        return 0;
    }
    struct nf_row *r = &g_rows[g_nrows++];
    k_memset(r, 0, sizeof *r);
    r->id = id ? id : g_next_id++;
    k_strlcpy(r->app, n->app ? n->app : "Notification", sizeof r->app);
    k_strlcpy(r->icon, n->icon ? n->icon : "tray-bell", sizeof r->icon);
    k_strlcpy(r->title, n->title ? n->title : "", sizeof r->title);
    k_strlcpy(r->body, n->body ? n->body : "", sizeof r->body);
    r->when = time(0);
    r->kind = n->target_kind;
    if (n->target && n->target[0]) {
        size_t l = k_strlen(n->target) + 1;
        r->target = malloc(l);
        if (r->target) k_memcpy(r->target, n->target, l);
        else r->kind = NF_TARGET_NONE;
    }
    r->pid = n->pid;
    r->cid = n->cid;
    r->unread = !card_up();   // the card is open: seen as it arrives
    return r->id;
}

int wm_notify_note(const struct nf_note *n, uint32_t *hist) {
    *hist = 0;
    const char *app = n->app ? n->app : "Notification";
    int critical = n->urgency == WIN_NOTIFY_URGENCY_CRITICAL;
    int policy = policy_of(app);
    if (policy == POLICY_OFF && !critical) {
        wm_logf("notify: %s is off -- \"%s\" not shown\n", app, n->title ? n->title : "");
        return 0;
    }
    if (!n->transient) *hist = add_row(n, 0);
    changed();
    int show = critical || (!g_dnd && policy == POLICY_ON);
    ulogf("wm: notify %s \"%s\" %s\n", app, n->title ? n->title : "",
          show ? "shown" : g_dnd ? "held (do not disturb)" : "held (quiet)");
    return show;
}

void wm_notify_forget(uint32_t hist) {
    int i = hist ? row_of(hist) : -1;
    if (i < 0) return;
    drop_row(i);
    changed();
}

void wm_notify_answer(int pid, uint32_t id, int action) {
    if (pid <= 0 || !id) return;
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_NOTIFY;
    ev.a = (int32_t)id;
    ev.b = action;
    wm_client_push_event(pid, &ev);
}

// --- the server half -----------------------------------------------------

// One notification being assembled per sender; grown on demand.
struct nf_asm {
    int pid;
    char app[WIN_NOTIFY_APP_MAX], icon[WIN_NOTIFY_ICON_MAX];
    char title[WIN_NOTIFY_TITLE_MAX], body[WIN_NOTIFY_BODY_MAX];
    char action[WIN_NOTIFY_ACTIONS][WIN_NOTIFY_ACTION_MAX];
};
static struct nf_asm *g_asm;
static int g_nasm, g_asm_cap;

static struct nf_asm *asm_of(int pid, int make) {
    for (int i = 0; i < g_nasm; i++) if (g_asm[i].pid == pid) return &g_asm[i];
    if (!make || !UGROW(g_asm, g_asm_cap, g_nasm + 1)) return 0;
    struct nf_asm *a = &g_asm[g_nasm++];
    k_memset(a, 0, sizeof *a);
    a->pid = pid;
    return a;
}

static void asm_done(int pid) {
    for (int i = 0; i < g_nasm; i++)
        if (g_asm[i].pid == pid) { g_asm[i] = g_asm[--g_nasm]; return; }
}

// Appends a piece; a field past its bound is CUT, never refused (the
// sender cut between characters already, so this only ever trims a
// misbehaving one).
static void append(char *dst, int cap, const char *piece) {
    int l = (int)k_strlen(dst);
    if (l < cap - 1) k_strlcpy(dst + l, piece, (size_t)(cap - l));
}

static uint32_t post(int pid, struct nf_asm *a, int flags, uint32_t replaces) {
    if (!a->title[0]) return 0;
    // A sender may name its own icon; otherwise the app's, by its window.
    const char *icon = a->icon[0] ? a->icon : 0;
    if (!icon) {
        for (int i = 0; i < window_count; i++)
            if (windows[i]->client_pid == pid && !windows[i]->popup) { icon = wm_window_icon_name(i); break; }
    }
    // REPLACED IN PLACE: the old card and row go, and the new one takes
    // their id, so the sender's answer still names it.
    uint32_t id = 0;
    if (replaces) {
        int r = row_of(replaces);
        if (r >= 0 && g_rows[r].pid == pid) { id = replaces; drop_row(r); }
        crash_notice_drop_client(pid, replaces);
    }
    if (!id) id = g_next_id++;
    const char *acts[WIN_NOTIFY_ACTIONS];
    int nact = 0;
    for (int k = 0; k < WIN_NOTIFY_ACTIONS; k++) if (a->action[k][0]) acts[nact++] = a->action[k];
    crash_notice_client(pid, id, a->app[0] ? a->app : "Notification", icon, a->title, a->body,
                        acts, nact, flags & WIN_NOTIFY_URGENCY_MASK, (flags & WIN_NOTIFY_F_TRANSIENT) != 0);
    return id;
}

int wm_notify_piece(int pid, int a, int b, int c, const char *text, int *reply) {
    int field = a & 0xff;
    if (field == WIN_NOTIFY_FIELD_END) {
        struct nf_asm *as = asm_of(pid, 1);
        *reply = as ? (int)post(pid, as, b, (uint32_t)c) : 0;
        asm_done(pid);
        return 1;
    }
    struct nf_asm *as = asm_of(pid, 1);
    if (!as) return 0;
    if (field == WIN_NOTIFY_FIELD_APP) append(as->app, sizeof as->app, text);
    else if (field == WIN_NOTIFY_FIELD_ICON) append(as->icon, sizeof as->icon, text);
    else if (field == WIN_NOTIFY_FIELD_TITLE) append(as->title, sizeof as->title, text);
    else if (field == WIN_NOTIFY_FIELD_BODY) append(as->body, sizeof as->body, text);
    else if (field >= WIN_NOTIFY_FIELD_ACTION && field < WIN_NOTIFY_FIELD_ACTION + WIN_NOTIFY_ACTIONS)
        append(as->action[field - WIN_NOTIFY_FIELD_ACTION], WIN_NOTIFY_ACTION_MAX, text);
    return 0;
}

void wm_notify_close_request(int pid, uint32_t id) {
    int r = row_of(id);
    if (r >= 0 && g_rows[r].pid == pid) wm_notify_forget(id);
    crash_notice_drop_client(pid, id);
}

// --- the start and the poll ------------------------------------------------

void wm_notify_init(void) {
    read_settings();
    g_seen_gen = wm_setting_generation();
    changed();
}

void wm_notify_poll(void) {
    own_view();   // a shell come or gone: its own object
    tell_news();
    uint32_t gen = wm_setting_generation();
    if (gen != g_seen_gen) {
        g_seen_gen = gen;
        int was = g_dnd;
        read_settings();
        if (was != g_dnd) {
            write_until(g_dnd);   // switched elsewhere: it lasts from now
            changed();
        }
    }
    // DO NOT DISTURB LIFTS ON ITS OWN when its hour is up.
    if (g_dnd && g_until && (long)time(0) >= g_until) {
        set_dnd(0);
        changed();
    }
}

// --- the clock card's asks ---------------------------------------------------
//
// The desktop shell draws the history in the clock's card (its notify_panel.c)
// and asks for each change; what a row is about is done here, where the store
// is. Only while that card is up, as Start's rows are run only while it shows.

void wm_notify_panel_opened(void) {
    for (int i = 0; i < g_nrows; i++) g_rows[i].unread = 0;   // seen
    changed();
}

static void act_on(int i) {
    struct nf_row r = g_rows[i];
    g_rows[i].target = 0;           // the copy owns it now
    drop_row(i);
    changed();
    if (r.kind == NF_TARGET_FILE && r.target) {
        int pid = uopen_spawn(r.target);
        if (pid > 0) wm_track_launched(pid);
    } else if (r.kind == NF_TARGET_REPORT && r.target) {
        char args[300];
        snprintf(args, sizeof args, "--report %s", r.target);
        wm_spawn("/bin/wm/apps/crashreports", args, 0, 0);
    } else if (r.kind == NF_TARGET_CLIENT) {
        wm_notify_answer(r.pid, r.cid, WIN_NOTIFY_CLICKED);
        crash_notice_drop_client(r.pid, r.cid);
    }
    free(r.target);
}

static void clear_all(void) {
    // Clearing answers nobody: a client's notification CLOSED, as KDE's
    // Clear All closes each one.
    for (int i = 0; i < g_nrows; i++)
        if (g_rows[i].kind == NF_TARGET_CLIENT) wm_notify_answer(g_rows[i].pid, g_rows[i].cid, WIN_NOTIFY_CLOSED);
    while (g_nrows) drop_row(g_nrows - 1);
    changed();
}

void wm_notify_shell_request(int what, uint32_t arg) {
    if (!card_up()) return;
    int i = what == WIN_SHELL_NOTE_OPEN || what == WIN_SHELL_NOTE_FORGET ? row_of(arg) : -1;
    switch (what) {
    case WIN_SHELL_NOTE_OPEN:
        if (i < 0) return;
        act_on(i);
        wm_cards_close();
        return;
    case WIN_SHELL_NOTE_FORGET:
        if (i < 0) return;
        if (g_rows[i].kind == NF_TARGET_CLIENT) wm_notify_answer(g_rows[i].pid, g_rows[i].cid, WIN_NOTIFY_CLOSED);
        drop_row(i);
        changed();
        return;
    case WIN_SHELL_NOTE_CLEAR:
        if (g_nrows) clear_all();
        return;
    case WIN_SHELL_NOTE_DND:
        set_dnd(arg != 0);
        changed();
        return;
    case WIN_SHELL_NOTE_DND_FOR:
        if (arg > 2) return;
        wm_setting_set(SET_FOR, FOR_KEYS[arg], 0, 0);
        k_strlcpy(g_for, FOR_KEYS[arg], sizeof g_for);
        set_dnd(1);
        changed();
        return;
    }
}

int wm_notify_state(int *unread, int *dnd, int *open, int button[4]) {
    *unread = unread_count();
    *dnd = g_dnd;
    *open = wm_cards_open_as(WIN_CARD_CALENDAR);
    if (!tray_clock_rect(&button[0], &button[1], &button[2], &button[3]))
        button[0] = button[1] = button[2] = button[3] = 0;
    return g_nrows;
}
