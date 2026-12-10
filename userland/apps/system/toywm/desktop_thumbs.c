// The desktop's thumbnails: a picture's or a video's own, and the
// pictures a folder holds, read from the cache /bin/thumb fills, on the
// worker. Split out of desktop.c, which keeps the icons;
// desktop_internal.h is the glue.
#include "desktop.h"
#include "desktop_internal.h"
#include "wm_internal.h"
#include "apps/system/toywm/wm_watch.h"   // WM_TOPIC_THUMBS: the cache changed
#include "apps/system/toywm/wm_log.h"
#include "base/ufiletype.h"
#include "base/ufolderopts.h"
#include "base/ulistdir.h"
#include "base/uworker.h"
#include "base/upath.h"
#include "base/uargbatch.h"   // a long path list split across spawns
#include "media/uimg.h"
#include "media/uthumb.h"
#include "caltime.h"          // cal_rtc_to_epoch(), for a file's age
#include "kapi.h"
#include "rt/sys.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// THUMBNAILS, by item: a picture's or a video's own, and up to two of
// the pictures inside a folder. Loaded on the poll, never while drawing,
// and ONLY from the cache: /bin/thumb makes them (media/uthumb.h says why
// the compositor never decodes someone else's file).
static struct uimg *g_thumb;
static struct uimg (*g_peek)[DESKTOP_PEEKS];
static uint8_t *g_thumb_asked;   // /bin/thumb already asked about it
// When each item last changed: a file still being copied grows a block at
// a time, and asking at every step ran /bin/thumb once per block. An item
// is asked about only once it has kept still for THUMB_SETTLE_TICKS.
static uint64_t *g_thumb_changed;
static uint64_t g_thumb_due;     // a refresh owed then, for what was too fresh; 0 none
#define THUMB_SETTLE_TICKS 100   // a second
static uint32_t g_files_epoch;   // moves when the list or the icon size does

// --- thumbnails ------------------------------------------------------------

static int has_thumb_type(const char *name) {
    const char *t = ufiletype_icon(name, 0);
    return k_strcmp(t, "file-image") == 0 || k_strcmp(t, "file-video") == 0;
}

// A picture or a video the File Manager would show as itself: thumbnails
// on, and the file inside their size cap (ufolderopts).
static int wants_thumb(const struct ulist_entry *e) {
    return has_thumb_type(e->name) && ufolderopts_thumb_ok(&g_fo, e->size);
}

void desktop_thumb_forget(int i) {
    uimg_free(&g_thumb[i]);
    for (int k = 0; k < DESKTOP_PEEKS; k++) uimg_free(&g_peek[i][k]);
    g_thumb_asked[i] = 0;
    g_thumb_changed[i] = sys_ticks();
    g_files_epoch++;
}

// Written in the last two seconds? Then a thumbnail made now could carry
// the SAME second as its source, and the cache's strictly-newer rule
// (media/uthumb.c) would refuse it for good -- so it waits.
static int too_fresh(const struct rtc_time *m) {
    struct rtc_time now;
    if (sys_gettime(&now) != 0) return 0;
    return cal_rtc_to_epoch(&now) < cal_rtc_to_epoch(m) + 2;
}

void desktop_thumbs_reset(void) {
    for (int i = 0; i < g_item_cap; i++) {
        uimg_free(&g_thumb[i]);
        for (int k = 0; k < DESKTOP_PEEKS; k++) uimg_free(&g_peek[i][k]);
        g_thumb_asked[i] = 0;
        g_thumb_changed[i] = sys_ticks();   // a new list may hold a file still arriving
    }
    g_files_epoch++;
}

// The paths to ask /bin/thumb about at one size, grown as they are found.
struct thumb_asks {
    char **path;
    int n, cap;
};

static void ask_add(struct thumb_asks *a, const char *path) {
    char *copy = 0;
    if (a->n == a->cap) {
        int cap = a->cap ? a->cap * 2 : 16;
        char **p = realloc(a->path, (size_t)cap * sizeof *p);
        if (!p) goto none;
        a->path = p;
        a->cap = cap;
    }
    if (!(copy = strdup(path))) goto none;
    a->path[a->n++] = copy;
    return;
none:   // its item stays without a thumbnail until the list changes
    wm_logf("desktop: no memory to ask for the thumbnail of %s", path);
}


// ---- thumbnails, loaded on the worker ------------------------------------
//
// Every missing thumbnail the cache has now is loaded; the rest are asked
// of /bin/thumb ONCE per item and list -- its writes move the cache's
// watch, which brings this round again to load them. THE LOADS ARE THE
// WORKER'S (a QOI read each, and a folder's short listing): the frame
// snapshots what each item needs, and installs what came back only if the
// list is the one it snapshotted (g_files_epoch) -- else it asks again.
struct thumb_item {
    int i, dir, ask, settled;
    char *path;
    struct ulist_entry e;              // the item's entry, as listed
    unsigned peek_have;                // bit k: peek k is already shown
    struct uimg thumb;                 // out
    struct uimg peek[DESKTOP_PEEKS];   // out
    int asked, waiting;                // out
};
static struct thumb_job {
    struct uworker_job job;            // first: the worker hands this pointer back
    struct thumb_item *it;
    int n, px, peek_px, again;
    uint64_t epoch;
    struct ufolderopts fo;             // the Folder Options in force when asked
    struct thumb_asks want[2];         // out: paths for /bin/thumb, at each size
} g_tj;

static int wants_thumb_fo(const struct ufolderopts *fo, const struct ulist_entry *e) {
    return has_thumb_type(e->name) && ufolderopts_thumb_ok(fo, e->size);
}

static void thumbs_run(struct uworker_job *j) {
    struct thumb_job *t = (struct thumb_job *)j;
    for (int n = 0; n < t->n; n++) {
        struct thumb_item *it = &t->it[n];
        if (!it->dir) {
            if (uthumb_load_cached(it->path, &it->e.modified, t->px, &it->thumb) != 0 && it->ask)
                ask_add(&t->want[0], it->path);
            it->asked = it->ask;
            continue;
        }
        // A folder: its first pictures, by name, from one short listing.
        static struct ulist_entry kids[32];   // the worker's alone
        int m = ulistdir_first(it->path, kids, 32), got = 0;
        for (int k = 0; k < m && got < DESKTOP_PEEKS; k++) {
            if (kids[k].is_dir || !wants_thumb_fo(&t->fo, &kids[k])) continue;
            if (!t->fo.hidden && kids[k].name[0] == '.') continue;
            char *kid = upath_join(it->path, kids[k].name);
            if (!kid) continue;
            if ((it->peek_have & (1u << got)) ||
                uthumb_load_cached(kid, &kids[k].modified, t->peek_px, &it->peek[got]) == 0) {
                // shown, or loaded now
            } else if (too_fresh(&kids[k].modified)) {
                it->waiting = 1;
            } else if (it->ask) {
                ask_add(&t->want[1], kid);
            }
            free(kid);
            got++;
        }
        it->asked = it->ask && !it->waiting;
    }
}

static void thumbs_job_free(struct thumb_job *t) {
    for (int n = 0; n < t->n; n++) {
        uimg_free(&t->it[n].thumb);
        for (int k = 0; k < DESKTOP_PEEKS; k++) uimg_free(&t->it[n].peek[k]);
        free(t->it[n].path);
    }
    free(t->it);
    t->it = 0;
    t->n = 0;
    for (int s = 0; s < 2; s++) { desktop_paths_free(t->want[s].path, t->want[s].n); t->want[s] = (struct thumb_asks){ 0 }; }
}

static void thumbs_refresh(void) {
    if (uworker_busy(&g_tj.job)) { g_tj.again = 1; return; }
    uint64_t now = sys_ticks();
    g_thumb_due = 0;
    g_tj.it = calloc(g_file_count > 0 ? (size_t)g_file_count : 1, sizeof *g_tj.it);
    if (!g_tj.it) { wm_logf("desktop: no memory to refresh thumbnails"); return; }
    g_tj.n = 0;
    for (int i = 0; i < g_file_count; i++) {
        if (desktop_item_is_launcher(i)) continue;
        // Still changing: loaded if the cache has it, asked about later.
        int settled = now - g_thumb_changed[i] >= THUMB_SETTLE_TICKS &&
                      (desktop_item_is_dir(i) || !too_fresh(&g_files[i].modified));
        if (!settled && !g_thumb_asked[i]) g_thumb_due = now + THUMB_SETTLE_TICKS;
        if (!desktop_item_is_dir(i) && (g_thumb[i].px || !wants_thumb(&g_files[i]))) continue;
        if (desktop_item_is_dir(i) && g_peek[i][DESKTOP_PEEKS - 1].px) continue;
        char *path = desktop_item_path(i);
        if (!path) continue;
        struct thumb_item *it = &g_tj.it[g_tj.n++];
        it->i = i;
        it->dir = desktop_item_is_dir(i);
        it->settled = settled;
        it->ask = settled && !g_thumb_asked[i];
        it->path = path;
        it->e = g_files[i];
        for (int k = 0; k < DESKTOP_PEEKS; k++) if (g_peek[i][k].px) it->peek_have |= 1u << k;
    }
    if (!g_tj.n) { thumbs_job_free(&g_tj); return; }
    g_tj.px = desktop_icon_px();
    g_tj.peek_px = desktop_icon_px() * 9 / 20;
    g_tj.epoch = g_files_epoch;
    g_tj.fo = g_fo;
    g_tj.job.run = thumbs_run;
    uworker_submit(&g_tj.job);
}

// Each frame: what the worker loaded, into the items -- if the list is the
// one asked about -- and the misses asked of /bin/thumb.
static void thumbs_take(void) {
    if (!uworker_take(&g_tj.job)) return;
    if (g_tj.epoch != g_files_epoch) {   // the list moved under it: ask again
        thumbs_job_free(&g_tj);
        thumbs_refresh();
        return;
    }
    uint64_t now = sys_ticks();
    for (int n = 0; n < g_tj.n; n++) {
        struct thumb_item *it = &g_tj.it[n];
        int i = it->i, shown = 0;
        if (it->thumb.px) { g_thumb[i] = it->thumb; k_memset(&it->thumb, 0, sizeof it->thumb); shown = 1; }
        for (int k = 0; k < DESKTOP_PEEKS; k++)
            if (it->peek[k].px && !g_peek[i][k].px) {
                g_peek[i][k] = it->peek[k];
                k_memset(&it->peek[k], 0, sizeof it->peek[k]);
                shown = 1;
            }
        if (shown) { desktop_damage_icon(i); WM_REDRAW(); }
        // A folder's contents have no watch here: a picture still too new
        // to ask about is looked at again shortly.
        if (it->waiting) g_thumb_due = now + THUMB_SETTLE_TICKS;
        if (it->asked) g_thumb_asked[i] = 1;
    }
    // The item thumbnails, then the peeks: as many runs each as a
    // spawn's argument block needs (base/uargbatch.h).
    static char size[2][8];
    k_snprintf(size[0], sizeof size[0], "%d", g_tj.px);
    k_snprintf(size[1], sizeof size[1], "%d", g_tj.peek_px);
    for (int s = 0; s < 2; s++) {
        struct thumb_asks *a = &g_tj.want[s];
        char **items = a->n ? malloc((size_t)a->n * sizeof *items) : 0;
        if (items) {
            for (int j = 0; j < a->n; j++) items[j] = a->path[j];
            char *const head[] = { "/bin/thumb", "-q", "-s", size[s] };
            int runs = uargbatch(head, 4, items, a->n, desktop_spawn_batch, 0);
            wm_logf("desktop: asked /bin/thumb for %d thumbnail(s) at %s px in %d run(s)",
                    a->n, size[s], runs);
        }
        free(items);
    }
    thumbs_job_free(&g_tj);
    if (g_tj.again) { g_tj.again = 0; thumbs_refresh(); }
}


// A rectangle of `c` at `op` (255: opaque) -- a faded icon's frame.
static void fill_op(int x, int y, int w, int h, uint32_t c, uint8_t op) {
    if (op == 255) { ugfx_fill_rect(wm_surface(), x, y, w, h, c); return; }
    for (int r = 0; r < h; r++) ugfx_blend_hspan(wm_surface(), x, y + r, w, c, 0, op);
}

// A thumbnail in a thin white frame, centred in the icon's square -- a
// photograph laid on the desktop, Windows' and GNOME's look. A video
// carries a play mark. `op` below 255 fades the picture (a hidden file).
static void draw_thumb(const struct uimg *t, int x, int y, int px, int video, uint8_t op) {
    int tx = x + (px - t->w) / 2, ty = y + (px - t->h) / 2;
    fill_op(tx - 2, ty - 1, t->w + 4, t->h + 4, ugfx_rgb(0, 0, 0), op);
    fill_op(tx - 2, ty - 2, t->w + 4, t->h + 4, ugfx_rgb(255, 255, 255), op);
    ugfx_blit_alpha_faded(wm_surface(), tx, ty, t->w, t->h, t->px, t->w, op);
    if (video) {
        int r = px / 7, cx = tx + t->w / 2, cy = ty + t->h / 2;
        ugfx_fill_circle(wm_surface(), cx, cy, r, ugfx_rgb(20, 22, 28));
        int pts_x[3] = { cx - r / 3, cx - r / 3, cx + r / 2 };
        int pts_y[3] = { cy - r / 2, cy + r / 2, cy };
        ugfx_fill_polygon(wm_surface(), pts_x, pts_y, 3, ugfx_rgb(255, 255, 255));
    }
}

// A folder's peek: its first pictures, small and framed, laid across its
// front -- the folder still reads as a folder, and says what it holds.
static void draw_peeks(int i, int x, int y, int px, uint8_t op) {
    for (int k = 0; k < DESKTOP_PEEKS; k++) {
        const struct uimg *t = &g_peek[i][k];
        if (!t->px) continue;
        int tx = x + px / 2 - t->w / 2 + (k ? px / 6 : -px / 8);
        int ty = y + px / 2 - t->h / 3 + (k ? px / 12 : 0);
        fill_op(tx - 1, ty - 1, t->w + 2, t->h + 2, ugfx_rgb(255, 255, 255), op);
        ugfx_blit_alpha_faded(wm_surface(), tx, ty, t->w, t->h, t->px, t->w, op);
    }
}


// Room for the per-item arrays above, grown with desktop.c's (items_reserve()).
#define THUMBS_GROW(arr) do {                                                  \
        void *n_ = realloc((arr), (size_t)cap * sizeof *(arr));                \
        if (!n_) return 0;                                                     \
        (arr) = n_;                                                            \
        k_memset((arr) + old_cap, 0, (size_t)(cap - old_cap) * sizeof *(arr)); \
    } while (0)
int desktop_thumbs_grow(int old_cap, int cap) {
    THUMBS_GROW(g_thumb);
    THUMBS_GROW(g_peek);
    THUMBS_GROW(g_thumb_asked);
    THUMBS_GROW(g_thumb_changed);
    return 1;
}
#undef THUMBS_GROW

// Once a frame: a refresh when the list, the icon size or the cache
// changed, and a finished job taken.
void desktop_thumbs_poll(void) {
    static uint64_t thumbs_gen;
    if (g_thumb_due && sys_ticks() >= g_thumb_due) { g_thumb_due = 0; g_files_epoch++; }
    uint64_t tg = wm_watch_gen(WM_TOPIC_THUMBS) + g_files_epoch;
    if (tg != thumbs_gen && !desktop_drag_active()) {
        thumbs_gen = tg;
        thumbs_refresh();
    }
    thumbs_take();
}

int desktop_thumb_shown(int i, int *peeks) {
    int n = 0;
    for (int k = 0; k < DESKTOP_PEEKS; k++) n += g_peek[i][k].px != 0;
    if (peeks) *peeks = n;
    return g_thumb[i].px != 0;
}

int desktop_thumb_draw(int i, int x, int y, int px, int video, uint8_t op) {
    if (!g_thumb[i].px) return 0;
    draw_thumb(&g_thumb[i], x, y, px, video, op);
    return 1;
}

void desktop_peeks_draw(int i, int x, int y, int px, uint8_t op) { draw_peeks(i, x, y, px, op); }
