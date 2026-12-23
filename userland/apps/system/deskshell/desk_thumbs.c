// The desktop's thumbnails: a picture's or a video's own, and the pictures a
// folder holds. See desk_internal.h.
//
// THE SHELL DECODES NOBODY'S FILE: /bin/thumb makes them (media/uthumb.h says
// why) and only its cache is read here, on the worker. What is missing is asked
// of it ONCE an item; its writes move the cache's folder, which the compositor
// says, and the next round finds them.
#include "desk_internal.h"
#include "base/uargbatch.h"
#include "base/ufiletype.h"
#include "base/ugrow.h"
#include "base/ulog.h"
#include "base/upath.h"
#include "media/uthumb.h"
#include "caltime.h"
#include "rt/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A file still being copied grows a block at a time: it is asked about once it
// has kept still this long, ticks.
#define SETTLE 100

static uint64_t g_due;     // ticks: a round owed to what was too fresh; 0 none
static int g_busy, g_again;
static unsigned g_gen;     // moves with every reset: a round begun before one is of no use

static int shows_itself(const struct ufolderopts *fo, const struct ulist_entry *e) {
    const char *t = ufiletype_icon(e->name, 0);
    return (!strcmp(t, "file-image") || !strcmp(t, "file-video")) && ufolderopts_thumb_ok(fo, e->size);
}

// Written in the last two seconds: a thumbnail made now could carry the same
// second as its source, which the cache's strictly-newer rule refuses for good.
static int too_fresh(const struct rtc_time *m) {
    struct rtc_time now;
    return sys_gettime(&now) == 0 && cal_rtc_to_epoch(&now) < cal_rtc_to_epoch(m) + 2;
}

void desk_thumbs_forget(int i) {
    uimg_free(&desk_items[i].thumb);
    for (int k = 0; k < DESK_PEEKS; k++) uimg_free(&desk_items[i].peek[k]);
    desk_items[i].asked = 0;
}

void desk_thumbs_reset(void) {
    g_gen++;
    for (int i = 0; i < desk_item_n; i++) desk_thumbs_forget(i);
    desk_thumbs_refresh();
}

struct want {
    struct ulist_entry e;
    int ask;                         // in: /bin/thumb may be asked about it
    unsigned have;                   // in, bit k: peek k is shown
    struct uimg thumb, peek[DESK_PEEKS];
    int asked, waiting;
};
struct paths { char **p; int n, cap; };
struct round {
    struct want *w;
    int n, px, peek_px;
    unsigned gen;
    struct ufolderopts fo;
    struct paths ask[2];             // out: for /bin/thumb, at each size
};

static void ask_for(struct paths *a, const char *path) {
    if (UGROW(a->p, a->cap, a->n + 1) && (a->p[a->n] = strdup(path))) a->n++;
    else ulogf("desktop: no memory to ask for the thumbnail of %s\n", path);
}

static void peek(struct round *r, struct want *w, const char *dir) {
    struct ulist_entry *kid = malloc(32 * sizeof *kid);   // the first pictures of one short listing
    int n = kid ? ulistdir_first(dir, kid, 32) : 0, got = 0;
    for (int k = 0; k < n && got < DESK_PEEKS; k++) {
        if (kid[k].is_dir || !shows_itself(&r->fo, &kid[k]) || (!r->fo.hidden && kid[k].name[0] == '.')) continue;
        char *path = upath_join(dir, kid[k].name);
        if (!path) continue;
        if (!(w->have & (1u << got)) && uthumb_load_cached(path, &kid[k].modified, r->peek_px, &w->peek[got]) != 0) {
            if (too_fresh(&kid[k].modified)) w->waiting = 1;
            else if (w->ask) ask_for(&r->ask[1], path);
        }
        free(path);
        got++;
    }
    free(kid);
    w->asked = w->ask && !w->waiting;
}

static void round_run(void *ctx) {
    struct round *r = ctx;
    for (int i = 0; i < r->n; i++) {
        struct want *w = &r->w[i];
        char *path = desk_path(w->e.name);
        if (!path) continue;
        if (w->e.is_dir) {
            peek(r, w, path);
        } else {
            if (uthumb_load_cached(path, &w->e.modified, r->px, &w->thumb) != 0 && w->ask) ask_for(&r->ask[0], path);
            w->asked = w->ask;
        }
        free(path);
    }
}

static void spawn_batch(char *const *argv, void *ctx) { (void)ctx; desk_spawn(argv); }

static void take(struct want *w, uint64_t now) {
    int i = desk_item_of(w->e.name), shown = 0;
    // Another file by now: asked about afresh by the listing that brought it.
    if (i < 0 || desk_items[i].e.size != w->e.size ||
        memcmp(&desk_items[i].e.modified, &w->e.modified, sizeof w->e.modified))
        return;
    struct desk_item *it = &desk_items[i];
    if (w->thumb.px && !it->thumb.px) { it->thumb = w->thumb; memset(&w->thumb, 0, sizeof w->thumb); shown = 1; }
    for (int k = 0; k < DESK_PEEKS; k++)
        if (w->peek[k].px && !it->peek[k].px) { it->peek[k] = w->peek[k]; memset(&w->peek[k], 0, sizeof w->peek[k]); shown = 1; }
    if (shown) desk_redraw_item(i);
    if (w->waiting) g_due = now + SETTLE;   // a folder's own contents have no watch here
    if (w->asked) it->asked = 1;
}

static void round_done(void *ctx) {
    struct round *r = ctx;
    uint64_t now = sys_ticks();
    int still = r->gen == g_gen;   // else made at the size, or by the options, that were
    for (int i = 0; i < r->n; i++) {
        if (still) take(&r->w[i], now);
        uimg_free(&r->w[i].thumb);
        for (int k = 0; k < DESK_PEEKS; k++) uimg_free(&r->w[i].peek[k]);
    }
    for (int s = 0; s < 2; s++) {
        char px[12];
        snprintf(px, sizeof px, "%d", s ? r->peek_px : r->px);
        char *const head[] = { "/bin/thumb", "-q", "-s", px };
        if (still && r->ask[s].n) {
            int runs = uargbatch(head, 4, r->ask[s].p, r->ask[s].n, spawn_batch, 0);
            ulogf("desktop: asked /bin/thumb for %d thumbnail(s) at %s px in %d run(s)\n", r->ask[s].n, px, runs);
        }
        desk_items_free_list(r->ask[s].p, r->ask[s].n);
    }
    free(r->w);
    free(r);
    g_busy = 0;
    if (g_again || !still) { g_again = 0; desk_thumbs_refresh(); }
}

void desk_thumbs_refresh(void) {
    if (g_busy) { g_again = 1; return; }
    struct round *r = calloc(1, sizeof *r);
    if (r) r->w = calloc(desk_item_n ? (size_t)desk_item_n : 1, sizeof *r->w);
    if (!r || !r->w) { free(r); ulogf("desktop: no memory for thumbnails\n"); return; }
    uint64_t now = sys_ticks();
    g_due = 0;
    r->gen = g_gen;
    r->px = desk_conf.icon_px;
    r->peek_px = desk_conf.icon_px * 9 / 20;
    r->fo = desk_conf.fo;
    for (int i = 0; i < desk_item_n; i++) {
        const struct desk_item *it = &desk_items[i];
        if (desk_is_app(i) || (it->e.is_dir ? it->peek[DESK_PEEKS - 1].px != 0 : it->thumb.px || !shows_itself(&r->fo, &it->e)))
            continue;
        int settled = now - it->changed >= SETTLE && (it->e.is_dir || !too_fresh(&it->e.modified));
        if (!settled && !it->asked) g_due = now + SETTLE;
        struct want *w = &r->w[r->n++];
        w->e = it->e;
        w->ask = settled && !it->asked;
        for (int k = 0; k < DESK_PEEKS; k++) if (it->peek[k].px) w->have |= 1u << k;
    }
    if (!r->n) { free(r->w); free(r); return; }
    g_busy = 1;
    desk_work(round_run, round_done, r);
}

int desk_thumbs_next_ms(void) {
    if (!g_due) return -1;
    uint64_t now = sys_ticks();
    return g_due <= now ? 1 : (int)((g_due - now) * 1000 / USER_HZ) + 1;
}
void desk_thumbs_tick(void) { if (g_due && sys_ticks() >= g_due) desk_thumbs_refresh(); }
