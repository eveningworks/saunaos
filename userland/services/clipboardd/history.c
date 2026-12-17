// clipboardd's HISTORY: what Super+V lists -- the last CLIP_HIST_KEEP
// copies and every pinned one -- published as summaries in the
// CLIP_HIST_NAME object (base/uclip_page.h) for the compositor to draw.
//
// HOW A COPY IS SEEN: every copier wakes the page's serial as it commits
// (media/uclip.c), and this file's thread parks on that word and keeps
// what the page holds when it runs. **TWO COPIES BEFORE IT RUNS KEEP ONLY
// THE SECOND** -- a person cannot copy that fast, a program can; the page
// holds one clipboard, and a ring of commits in it was not worth its
// size. The 1 s timeout only notices a copier too old to wake it.
//
// WHAT IS KEPT is the payload BY REFERENCE where one exists: an object of
// a large copy is held, not copied (clipboardd.c's object_hold()), and a
// picture's file is spared by the sweep while an entry names it; an inline
// copy, at most the page's 64 KiB, is copied. A copy past
// CLIP_HIST_MAX_BYTES is not kept, Windows' rule.
//
// PINS ARE FILES in the account's ~/.local/share/clipboard, one per pin
// ("<id>-<when>.pin": a struct pin_head, then the payload; a picture's
// pixels beside it as the same name's .qoi), loaded at start, so a pin
// outlives the session. The rest is RAM and goes with the session.
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "rt/sys.h"
#include "syscall_abi.h"
#include "proc_info.h"
#include "base/ugrow.h"
#include "clipboardd.h"

#define PIN_MAGIC "CLIPPIN1"

struct pin_head {
    char     magic[8];
    uint32_t kind, count;
    int64_t  when;
    uint64_t len;
    char     source[24];
};

struct hent {
    struct clip_hist_entry s;   // the summary, as published
    char    *data;              // the payload, malloc'd; NULL when `object` holds it
    uint32_t object;            // a held object of a large copy, or 0
    char     pin[64];           // the pin's file name in g_pindir, "" when not pinned
    int      pin_owed;          // pinned, its file not written yet (hist_flush())
};

static struct hent *g_h;        // NEWEST FIRST
static int g_nh, g_caph;
static uint32_t g_next_id;
static volatile struct clip_hist *g_pub;
static int g_pubfd = -1;
static char g_pindir[256];      // "" when the account has no home to keep pins in
static uint32_t g_seen;         // the page serial last looked at
static uint32_t g_restored;     // the serial a restore committed: not a new copy
static pthread_t g_thread;
static int g_running;

// --- publishing -------------------------------------------------------------

static void publish(void) {
    if (!g_pub) return;
    __atomic_store_n(&g_pub->seq, g_pub->seq + 1u, __ATOMIC_RELEASE);
    int n = g_nh < CLIP_HIST_SLOTS ? g_nh : CLIP_HIST_SLOTS;
    for (int i = 0; i < n; i++) memcpy((void *)&g_pub->e[i], &g_h[i].s, sizeof g_h[i].s);
    g_pub->count = (uint32_t)n;
    g_pub->serial++;
    __atomic_store_n(&g_pub->seq, g_pub->seq + 1u, __ATOMIC_RELEASE);
}

// --- one entry --------------------------------------------------------------

static int image_in_dir(const char *path) {
    size_t n = strlen(g_imgdir);
    return !strncmp(path, g_imgdir, n) && path[n] == '/';
}

// The summary's preview from the payload (uclip_page.h says what it is).
static void make_preview(struct clip_hist_entry *s, const char *data, uint64_t len) {
    memset(s->preview, 0, sizeof s->preview);
    if (s->kind == CLIP_KIND_FILES) {
        // WHOLE PATHS only, as many as fit: half a path names another file.
        size_t o = 0;
        const char *p = data, *end = data + len;
        for (uint32_t i = 0; i < s->count && p < end; i++) {
            size_t l = strnlen(p, (size_t)(end - p));
            if (o + l + 1 > sizeof s->preview - 1) break;
            memcpy(s->preview + o, p, l);
            o += l + 1;
            p += l + 1;
        }
        return;
    }
    size_t n = len < sizeof s->preview - 1 ? (size_t)len : sizeof s->preview - 1;
    if (n < len)   // cut on a character: back off a UTF-8 continuation
        while (n > 0 && ((unsigned char)data[n] & 0xC0) == 0x80) n--;
    memcpy(s->preview, data, n);
    s->preview[n] = '\0';
}

static void pin_path(const struct hent *h, const char *ext, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s%s", g_pindir, h->pin, ext);
}

static void unpin_files(struct hent *h) {
    if (!h->pin[0]) return;
    char p[400];
    pin_path(h, ".pin", p, sizeof p);
    unlink(p);
    pin_path(h, ".qoi", p, sizeof p);
    unlink(p);
    h->pin[0] = '\0';
}

static void drop(int i) {
    struct hent *h = &g_h[i];
    if (h->object) object_hold(h->object, 0);
    free(h->data);
    memmove(&g_h[i], &g_h[i + 1], (size_t)(g_nh - i - 1) * sizeof *g_h);
    g_nh--;
}

// The payload's bytes, mapped or held; `*unmap` says to object_unmap() it.
static const char *payload(const struct hent *h, int *unmap) {
    *unmap = 0;
    if (h->data) return h->data;
    void *p = object_map(h->object, h->s.len);
    *unmap = p != 0;
    return (const char *)p;
}

// The oldest unpinned past CLIP_HIST_KEEP go.
static void trim(void) {
    int kept = 0;
    for (int i = 0; i < g_nh; i++) {
        if (g_h[i].s.flags & CLIP_HIST_PINNED) continue;
        if (++kept > CLIP_HIST_KEEP) { drop(i); i--; }
    }
}

static int same_payload(const struct hent *h, uint32_t kind, uint32_t count, uint64_t len,
                        const char *data) {
    if (h->s.kind != kind || h->s.count != count || h->s.len != len || !h->data) return 0;
    return !memcmp(h->data, data, len);
}

static void to_top(int i) {
    if (i <= 0) return;
    struct hent t = g_h[i];
    memmove(&g_h[1], &g_h[0], (size_t)i * sizeof *g_h);
    g_h[0] = t;
}

static void proc_name(uint32_t pid, char *out, size_t cap) {
    out[0] = '\0';
    if (!pid) return;
    struct proc_info pi;
    for (int i = 0; sys_proc_info(i, &pi) == 0; i++)
        if ((uint32_t)pi.pid == pid) {
            snprintf(out, cap, "%.*s", (int)sizeof pi.name, pi.name);
            return;
        }
}

// --- seeing a copy ----------------------------------------------------------

// The page's clipboard, if it is new, becomes the newest entry. Under g_lock.
static void take_page(void) {
    struct { uint32_t op, kind, count, len, serial, where, object, src; } h;
    static char inl[CLIP_BYTES];
    int ok = 0;
    for (int tries = 0; tries < 64 && !ok; tries++) {
        uint32_t s1 = __atomic_load_n(&g_page->seq, __ATOMIC_ACQUIRE);
        if (s1 & 1u) continue;
        h.op = g_page->op; h.kind = g_page->kind; h.count = g_page->count; h.len = g_page->len;
        h.serial = g_page->serial; h.where = g_page->where; h.object = g_page->object;
        h.src = g_page->src_pid;
        if (h.where == CLIP_INLINE)
            for (uint32_t i = 0; i < h.len && i < CLIP_BYTES; i++) inl[i] = g_page->data[i];
        ok = __atomic_load_n(&g_page->seq, __ATOMIC_ACQUIRE) == s1;
    }
    if (!ok || h.serial == g_seen) return;
    g_seen = h.serial;
    if (h.serial == g_restored || h.op == CLIP_OP_NONE || !h.count || !h.len) return;
    if (h.len > CLIP_HIST_MAX_BYTES || (h.where == CLIP_INLINE && h.len > CLIP_BYTES)) return;

    struct hent e;
    memset(&e, 0, sizeof e);
    e.s.kind = h.kind;
    e.s.count = h.count;
    e.s.len = h.len;
    e.s.when = (int64_t)time(0);
    proc_name(h.src, e.s.source, sizeof e.s.source);
    const char *bytes;
    void *map = 0;
    if (h.where == CLIP_OBJECT) {
        map = object_map(h.object, h.len);
        if (!map) return;   // replaced and gone already
        bytes = (const char *)map;
        e.object = h.object;
    } else {
        // THE SAME COPY AGAIN moves the old entry up rather than listing
        // it twice, as KDE's Klipper does.
        for (int i = 0; i < g_nh; i++)
            if (same_payload(&g_h[i], h.kind, h.count, h.len, inl)) {
                g_h[i].s.when = e.s.when;
                if (e.s.source[0]) memcpy(g_h[i].s.source, e.s.source, sizeof e.s.source);
                to_top(i);
                publish();
                return;
            }
        e.data = malloc(h.len);
        if (!e.data) return;
        memcpy(e.data, inl, h.len);
        bytes = e.data;
    }
    make_preview(&e.s, bytes, h.len);
    if (map) object_unmap(map, h.len);
    // A picture's file is in the account's folder, or it is not kept: the
    // sweep spares only what is there.
    if (h.kind == CLIP_KIND_IMAGE && !image_in_dir(e.s.preview)) { free(e.data); return; }
    if (!UGROW(g_h, g_caph, g_nh + 1)) { free(e.data); return; }
    if (e.object) object_hold(e.object, 1);
    e.s.id = ++g_next_id;
    memmove(&g_h[1], &g_h[0], (size_t)g_nh * sizeof *g_h);
    g_h[0] = e;
    g_nh++;
    trim();
    publish();
}

static void *watch(void *arg) {
    (void)arg;
    while (!g_stop) {
        uint32_t seen = __atomic_load_n(&g_page->serial, __ATOMIC_ACQUIRE);
        pthread_mutex_lock(&g_lock);
        take_page();
        pthread_mutex_unlock(&g_lock);
        sys_futex_wait(&g_page->serial, seen, 1000);
    }
    return 0;
}

// --- pins -------------------------------------------------------------------

static int write_all(int fd, const void *p, size_t n) {
    const char *c = (const char *)p;
    while (n) {
        ssize_t w = write(fd, c, n);
        if (w <= 0) return 0;
        c += w;
        n -= (size_t)w;
    }
    return 1;
}

static int copy_file(const char *from, const char *to) {
    int in = open(from, O_RDONLY), out = in < 0 ? -1 : open(to, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    static char buf[4096];   // one copy at a time: under g_lock
    ssize_t n;
    int ok = in >= 0 && out >= 0;
    while (ok && (n = read(in, buf, sizeof buf)) > 0) ok = write_all(out, buf, (size_t)n);
    if (in >= 0) close(in);
    if (out >= 0) close(out);
    if (!ok) unlink(to);
    return ok;
}

// Saves entry `h` as a pin. A picture's file goes beside it, and the entry
// then names that copy, which the folder's sweep never touches.
static int pin_save(struct hent *h) {
    if (!g_pindir[0]) return -ENOTSUP;
    mkdir(g_pindir, 0700);
    snprintf(h->pin, sizeof h->pin, "%u-%lld", (unsigned)h->s.id, (long long)h->s.when);
    char path[400], qoi[400];
    pin_path(h, ".pin", path, sizeof path);
    pin_path(h, ".qoi", qoi, sizeof qoi);
    const char *data = 0;
    uint64_t len = h->s.len;
    int unmap = 0;
    if (h->s.kind == CLIP_KIND_IMAGE) {
        if (!copy_file(h->s.preview, qoi)) { h->pin[0] = '\0'; return -EIO; }
        data = qoi;
        len = strlen(qoi) + 1;
    } else if (!(data = payload(h, &unmap))) {
        h->pin[0] = '\0';
        return -EIO;
    }
    struct pin_head ph;
    memset(&ph, 0, sizeof ph);
    memcpy(ph.magic, PIN_MAGIC, 8);
    ph.kind = h->s.kind;
    ph.count = h->s.count;
    ph.when = h->s.when;
    ph.len = len;
    memcpy(ph.source, h->s.source, sizeof ph.source);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    int ok = fd >= 0 && write_all(fd, &ph, sizeof ph) && write_all(fd, data, (size_t)len);
    if (fd >= 0) close(fd);
    if (unmap) object_unmap((void *)data, h->s.len);
    if (!ok) { unpin_files(h); return -EIO; }
    if (h->s.kind == CLIP_KIND_IMAGE) {
        // THE ENTRY NOW NAMES THE PIN'S COPY, held as its own payload.
        char *d = strdup(qoi);
        if (d) {
            free(h->data);
            h->data = d;
            h->s.len = strlen(d) + 1;
            make_preview(&h->s, d, h->s.len);
        }
    }
    return 0;
}

static void pin_load(const char *name) {
    size_t n = strlen(name);
    if (n < 5 || strcmp(name + n - 4, ".pin") || n - 4 >= sizeof g_h[0].pin) return;
    char path[400];
    snprintf(path, sizeof path, "%s/%s", g_pindir, name);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    struct pin_head ph;
    struct hent e;
    memset(&e, 0, sizeof e);
    int ok = read(fd, &ph, sizeof ph) == (ssize_t)sizeof ph && !memcmp(ph.magic, PIN_MAGIC, 8) &&
             ph.len > 0 && ph.len <= CLIP_HIST_MAX_BYTES && ph.count > 0 &&
             (e.data = malloc(ph.len)) != 0 && read(fd, e.data, ph.len) == (ssize_t)ph.len;
    close(fd);
    if (!ok || !UGROW(g_h, g_caph, g_nh + 1)) {
        free(e.data);
        printf("clipboardd: pin %s is unreadable; left alone\n", name);
        return;
    }
    e.s.id = ++g_next_id;
    e.s.kind = ph.kind;
    e.s.count = ph.count;
    e.s.len = ph.len;
    e.s.when = ph.when;
    e.s.flags = CLIP_HIST_PINNED;
    memcpy(e.s.source, ph.source, sizeof e.s.source);
    e.s.source[sizeof e.s.source - 1] = '\0';
    e.data[ph.len - 1] = '\0';   // every kind's payload ends in its NUL
    make_preview(&e.s, e.data, e.s.len);
    memcpy(e.pin, name, n - 4);
    e.pin[n - 4] = '\0';
    g_h[g_nh++] = e;
}

static int by_when(const void *a, const void *b) {
    int64_t x = ((const struct hent *)a)->s.when, y = ((const struct hent *)b)->s.when;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void pins_load(void) {
    struct passwd *pw = getpwuid(g_uid);
    struct stat st;
    // AN ACCOUNT WITH A HOME OF ITS OWN keeps pins; the login screen's has none.
    if (!pw || !pw->pw_dir || strlen(pw->pw_dir) < 2 || stat(pw->pw_dir, &st) != 0 || st.st_uid != g_uid)
        return;
    snprintf(g_pindir, sizeof g_pindir, "%s/.local/share/clipboard", pw->pw_dir);
    DIR *d = opendir(g_pindir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) pin_load(e->d_name);
    closedir(d);
    qsort(g_h, (size_t)g_nh, sizeof *g_h, by_when);
}

// --- requests ----------------------------------------------------------------

static int find(uint32_t id) {
    for (int i = 0; i < g_nh; i++)
        if (g_h[i].s.id == id) return i;
    return -1;
}

static int npinned(void) {
    int n = 0;
    for (int i = 0; i < g_nh; i++) n += (g_h[i].s.flags & CLIP_HIST_PINNED) != 0;
    return n;
}

// Back on the clipboard, AS A COPY -- a cut of files pasted twice would
// find them moved -- and to the top of the list.
static int restore(int i) {
    struct hent *h = &g_h[i];
    char img[320];
    const char *data = h->data;
    uint32_t len = (uint32_t)h->s.len, object = 0;
    if (h->s.kind == CLIP_KIND_IMAGE && h->data && !image_in_dir(h->data)) {
        // A PINNED PICTURE goes back through the account's picture folder,
        // the one place a paster -- a sandboxed one too -- reads it from.
        snprintf(img, sizeof img, "%s/pin-%u-%lld.qoi", g_imgdir, (unsigned)h->s.id, (long long)time(0));
        if (!copy_file(h->data, img)) return -EIO;
        data = img;
        len = (uint32_t)strlen(img) + 1;
    } else if (h->object) {
        object = h->object;
    } else if (len > CLIP_BYTES) {
        if (!(object = object_filled(data, len))) return -ENOMEM;
    }
    uint32_t serial = page_commit(h->s.kind, h->s.count, len, data, object);
    if (!serial) return -EBUSY;
    g_restored = serial;
    h->s.when = (int64_t)time(0);
    to_top(i);
    return 0;
}

// An unpinned picture's pixels go back to the picture folder first: the
// pin's .qoi is about to go, and the entry still names a picture.
static int unpin_image(struct hent *h) {
    char img[320];
    snprintf(img, sizeof img, "%s/hist-%u.qoi", g_imgdir, (unsigned)h->s.id);
    char *d = copy_file(h->data, img) ? strdup(img) : 0;
    if (!d) { unlink(img); return -EIO; }
    free(h->data);
    h->data = d;
    h->s.len = strlen(d) + 1;
    make_preview(&h->s, d, h->s.len);
    return 0;
}

int hist_request(const struct clip_req *req) {
    pthread_mutex_lock(&g_lock);
    int r = -ENOENT, i = req->what == CLIP_REQ_HIST_CLEAR ? 0 : find(req->id);
    if (i >= 0) {
        switch (req->what) {   // dispatch-ok: one case per CLIP_REQ_HIST_*, the protocol bounds it
        case CLIP_REQ_HIST_RESTORE:
            r = restore(i);
            break;
        case CLIP_REQ_HIST_REMOVE:
            unpin_files(&g_h[i]);
            drop(i);
            r = 0;
            break;
        case CLIP_REQ_HIST_PIN:
            if (req->len && !(g_h[i].s.flags & CLIP_HIST_PINNED)) {
                // PINNED NOW, WRITTEN AFTER THE ANSWER (hist_flush()); a
                // write that fails then unpins it and says so.
                r = npinned() >= CLIP_HIST_SLOTS - CLIP_HIST_KEEP ? -ENOSPC : !g_pindir[0] ? -ENOTSUP : 0;
                if (!r) { g_h[i].s.flags |= CLIP_HIST_PINNED; g_h[i].pin_owed = 1; }
            } else if (!req->len && g_h[i].pin_owed) {
                g_h[i].pin_owed = 0;
                g_h[i].s.flags &= ~CLIP_HIST_PINNED;
                trim();
                r = 0;
            } else if (!req->len && (g_h[i].s.flags & CLIP_HIST_PINNED)) {
                if (g_h[i].s.kind == CLIP_KIND_IMAGE && (r = unpin_image(&g_h[i])) != 0) break;
                unpin_files(&g_h[i]);
                g_h[i].s.flags &= ~CLIP_HIST_PINNED;
                trim();
                r = 0;
            } else {
                r = 0;
            }
            break;
        case CLIP_REQ_HIST_CLEAR:
            // PINS STAY, as Windows' Clear all keeps them.
            for (int k = g_nh - 1; k >= 0; k--)
                if (!(g_h[k].s.flags & CLIP_HIST_PINNED)) drop(k);
            r = 0;
            break;
        default:
            r = -EINVAL;
            break;
        }
    }
    if (r == 0) publish();
    pthread_mutex_unlock(&g_lock);
    return r;
}

void hist_flush(void) {
    pthread_mutex_lock(&g_lock);
    int changed = 0;
    for (int i = 0; i < g_nh; i++) {
        if (!g_h[i].pin_owed) continue;
        g_h[i].pin_owed = 0;
        int r = pin_save(&g_h[i]);
        if (r) {
            printf("clipboardd: could not save pin %u (%d); unpinned\n", (unsigned)g_h[i].s.id, r);
            g_h[i].s.flags &= ~CLIP_HIST_PINNED;
        }
        changed = 1;
    }
    if (changed) { trim(); publish(); }
    pthread_mutex_unlock(&g_lock);
}

int hist_names_image(const char *path) {
    for (int i = 0; i < g_nh; i++)
        if (g_h[i].s.kind == CLIP_KIND_IMAGE && g_h[i].data && !strcmp(g_h[i].data, path)) return 1;
    return 0;
}

// --- lifetime -----------------------------------------------------------------

int hist_init(void) {
    sys_shm_unlink(CLIP_HIST_NAME);
    g_pubfd = sys_shm_open(CLIP_HIST_NAME, sizeof(struct clip_hist), SHM_CREATE | SHM_EXCL | SHM_USER);
    if (g_pubfd < 0) {
        printf("clipboardd: cannot create \"%s\" -- no clipboard history\n", CLIP_HIST_NAME);
        return -1;
    }
    void *p = sys_mmap(0, sizeof(struct clip_hist), SYS_PROT_READ | SYS_PROT_WRITE, SYS_MAP_SHARED,
                       g_pubfd, 0);
    if (p == (void *)-1) {
        sys_close(g_pubfd);
        sys_shm_unlink(CLIP_HIST_NAME);
        g_pubfd = -1;
        return -1;
    }
    g_pub = (volatile struct clip_hist *)p;
    pins_load();
    g_seen = g_page->serial;
    publish();
    __atomic_store_n(&g_pub->magic, CLIP_HIST_MAGIC, __ATOMIC_RELEASE);
    if (g_nh) printf("clipboardd: %d pinned item%s\n", g_nh, g_nh == 1 ? "" : "s");
    return 0;
}

void hist_start(void) {
    g_running = pthread_create(&g_thread, 0, watch, 0) == 0;
    if (!g_running) printf("clipboardd: no history thread -- copies will not be kept\n");
}

void hist_stop(void) {
    if (g_running) {
        sys_futex_wake(&g_page->serial, 1);
        pthread_join(g_thread, 0);
        g_running = 0;
    }
    pthread_mutex_lock(&g_lock);
    while (g_nh) drop(g_nh - 1);
    pthread_mutex_unlock(&g_lock);
    if (g_pub) {
        __atomic_store_n(&g_pub->magic, 0, __ATOMIC_RELEASE);
        sys_munmap((void *)g_pub, sizeof(struct clip_hist));
        g_pub = 0;
    }
    if (g_pubfd >= 0) {
        sys_close(g_pubfd);
        sys_shm_unlink(CLIP_HIST_NAME);
        g_pubfd = -1;
    }
}
