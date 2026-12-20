// `gui watch`: a rect of the COMPOSED frame, recorded each time it changes.
//
// For a test about motion -- a tray icon that animates, a live wallpaper,
// a demo's spinning cube -- where host screendumps sample a moving picture
// at the host's pace and under load miss it. The compositor hashes the
// rect of its back buffer after every frame that drew into it and keeps
// (frame, time, hash) whenever the hash differs from the last: Weston's
// test plugin capturing its output at repaint, kept to a hash. It reads
// what reached the screen, so it sees the WM's own drawing (the tray) as
// well as a client's.
//
// THE POINTER IS IN THE PICTURE when the cursor is software-drawn: a
// test parks it outside the rect, or its sprite is a change.
#include "wm_debug_internal.h"
#include "base/ugrow.h"
#include "ui/ugfx.h"

// THE REPLY IS ONE DIAG_REPLY_MAX (16 KiB) BUFFER, so the record is a
// COUNT plus the latest changes, never the whole list: a watch on
// something that moves would pass that in seconds and arrive truncated.
#define WATCH_RECENT 32

// `in_us`: from the last injected event the loop took to this frame being
// composed, -1 when there has been none since the watch was armed. FROM THE
// LAST EVENT, so to time a key, hold it (`key C; wait MS; keyup C`): a tap's
// release is an event of its own, taken before a client has drawn its answer.
struct change { uint32_t frame; uint32_t ms; uint64_t hash; long long in_us; };

struct watch {
    int id, x, y, w, h;
    uint64_t armed_ns, last;
    uint32_t armed_frame, frames, hashed, changes;
    struct change recent[WATCH_RECENT];   // a ring, the last WATCH_RECENT
};

static struct watch *g_w;
static int g_nw, g_wcap, g_next_id;

// The colour channels only: the X byte of a 32bpp pixel is not picture.
// A word a pixel, FNV-1a's step on 32 bits: a watched rect is hashed on
// every frame that touches it, inside the compositor being measured.
// RE-CLAMPED HERE, not only when armed: a mode change since can have
// left the back buffer smaller than the rect.
static uint64_t hash_rect(const struct ugfx_surface *s, int x, int y, int w, int h) {
    if (x + w > s->w) w = s->w - x;
    if (y + h > s->h) h = s->h - y;
    uint64_t v = 1469598103934665603ull;
    for (int r = 0; r < h; r++) {
        const uint32_t *px = s->pixels + (size_t)(y + r) * s->w + x;
        for (int c = 0; c < w; c++) {
            v ^= px[c] & 0xFFFFFFu;   // the X byte is not picture
            v *= 1099511628211ull;
        }
    }
    return v;
}

static void record(struct watch *wt, uint32_t frame, uint64_t now_ns, uint64_t h) {
    uint64_t in = wm_debug_input_taken_ns();
    wt->last = h;
    wt->recent[wt->changes++ % WATCH_RECENT] =
        (struct change){ frame, (uint32_t)((now_ns - wt->armed_ns) / 1000000), h,
                         in > wt->armed_ns && in <= now_ns ? (long long)((now_ns - in) / 1000) : -1 };
}

void wm_debug_frame_watch(uint32_t frame) {
    if (!g_nw) return;
    const struct ugfx_surface *back = &g_wm_screen.back;
    int dx, dy, dw, dh;
    if (!back->pixels || !ugfx_damage(back, &dx, &dy, &dw, &dh)) return;
    uint64_t now = sys_monotonic_ns();
    for (int i = 0; i < g_nw; i++) {
        struct watch *wt = &g_w[i];
        wt->frames++;
        if (wt->x >= back->w || wt->y >= back->h) continue;   // off a screen that shrank
        if (dx >= wt->x + wt->w || dx + dw <= wt->x || dy >= wt->y + wt->h || dy + dh <= wt->y)
            continue;   // drew nothing of it: the same picture by construction
        wt->hashed++;
        uint64_t h = hash_rect(back, wt->x, wt->y, wt->w, wt->h);
        if (h != wt->last) record(wt, frame, now, h);
    }
}

static struct watch *find(int id) {
    for (int i = 0; i < g_nw; i++)
        if (g_w[i].id == id) return &g_w[i];
    return 0;
}

static void drop(struct watch *wt) {
    *wt = g_w[--g_nw];
}

static void report(struct dbg_out *o, const struct watch *wt) {
    dbg_out_printf(o, "{\"id\":%d,\"rect\":[%d,%d,%d,%d],\"frames\":%u,\"hashed\":%u,"
                      "\"changes\":%u,\"recent\":[",
                   wt->id, wt->x, wt->y, wt->w, wt->h, wt->frames, wt->hashed, wt->changes);
    uint32_t first = wt->changes > WATCH_RECENT ? wt->changes - WATCH_RECENT : 0;
    for (uint32_t k = first; k < wt->changes; k++) {
        const struct change *c = &wt->recent[k % WATCH_RECENT];
        dbg_out_printf(o, "%s{\"f\":%u,\"ms\":%u,\"in_us\":%lld,\"h\":\"%016llx\"}", k > first ? "," : "",
                       c->frame - wt->armed_frame, c->ms, c->in_us, (unsigned long long)c->hash);
    }
    dbg_out_write(o, "]}\r\n");
}

// gui watch X Y W H | gui watch ID | gui watch off ID|all | gui watch
int run_watch(struct dbg_out *o, char *p) {
    char *a = next_tok(&p);
    if (!a) {
        dbg_out_write(o, "[");
        for (int i = 0; i < g_nw; i++)
            dbg_out_printf(o, "%s{\"id\":%d,\"rect\":[%d,%d,%d,%d],\"changes\":%u}", i ? "," : "",
                           g_w[i].id, g_w[i].x, g_w[i].y, g_w[i].w, g_w[i].h, g_w[i].changes);
        dbg_out_write(o, "]\r\n");
        return 1;
    }
    if (k_strcmp(a, "off") == 0) {
        char *which = next_tok(&p);
        int id;
        if (which && k_strcmp(which, "all") == 0) {
            while (g_nw) drop(&g_w[g_nw - 1]);
        } else if (which && parse_int(which, &id) && find(id)) {
            drop(find(id));
        } else {
            dbg_out_write(o, "usage: gui watch off ID|all\r\n");
            return 1;
        }
        dbg_out_write(o, "{\"ok\":1}\r\n");
        return 1;
    }
    char *b = next_tok(&p);
    int v[4];
    if (!b) {
        struct watch *wt = parse_int(a, &v[0]) ? find(v[0]) : 0;
        if (!wt) dbg_out_printf(o, "watch: no watch %s\r\n", a);
        else report(o, wt);
        return 1;
    }
    char *c = next_tok(&p), *d = next_tok(&p);
    if (!c || !d || !parse_int(a, &v[0]) || !parse_int(b, &v[1]) || !parse_int(c, &v[2]) ||
        !parse_int(d, &v[3])) {
        dbg_out_write(o, "usage: gui watch X Y W H\r\n");
        return 1;
    }
    int x0 = v[0] < 0 ? 0 : v[0], y0 = v[1] < 0 ? 0 : v[1];
    int x1 = v[0] + v[2] > screen_w ? screen_w : v[0] + v[2];
    int y1 = v[1] + v[3] > screen_h ? screen_h : v[1] + v[3];
    const struct ugfx_surface *back = &g_wm_screen.back;
    if (x1 <= x0 || y1 <= y0 || !back->pixels) {
        dbg_out_write(o, "watch: the rect is empty on this screen\r\n");
        return 1;
    }
    if (!UGROW(g_w, g_wcap, g_nw + 1)) {
        dbg_out_write(o, "watch: out of memory\r\n");
        return 1;
    }
    struct watch *wt = &g_w[g_nw++];
    *wt = (struct watch){ .id = g_next_id++, .x = x0, .y = y0, .w = x1 - x0, .h = y1 - y0,
                          .armed_ns = sys_monotonic_ns(), .armed_frame = wm_scene_frames() };
    // The picture as it stands is the first entry, at frame 0: a still rect
    // reports exactly one, a moving one more.
    record(wt, wm_scene_frames(), wt->armed_ns,
           hash_rect(back, wt->x, wt->y, wt->w, wt->h));
    dbg_out_printf(o, "{\"id\":%d,\"rect\":[%d,%d,%d,%d]}\r\n", wt->id, wt->x, wt->y, wt->w, wt->h);
    return 1;
}
