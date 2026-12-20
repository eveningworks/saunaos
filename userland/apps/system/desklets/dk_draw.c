// One desklet's pixels -- see desklets_internal.h.
//
// THE WINDOW'S PIXELS ARE ARGB (abi/win_proto.h's WIN_REQ_DESKLET), and
// nothing in ugfx draws alpha: it blends INTO what is there. So the frame
// is drawn twice, onto black and onto white, and each pixel's alpha is
// what the two disagree by -- a pixel that shows its ground fully differs
// by 255, an opaque one not at all:
//
//   alpha = 255 - (white - black),   colour = black * 255 / alpha
//
// (black is the colour already multiplied by its alpha). Every blend ugfx
// and uui do -- anti-aliased text, rounded corners, a glass tint -- comes
// out right with no alpha-aware drawing anywhere in the toolkit.
//
// ONLY WHAT CHANGED IS WORKED OUT AGAIN. The plugin draws all of its content
// each frame, but the ground under it is kept (`kb`, `kw`) and the content
// compared with the last frame's: the alpha, and the shadow under the ink,
// are redone in the rect that differs, and `out` keeps the rest. No plugin
// declares anything, so none can declare too little.
#include "desklets_internal.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "media/icon_cache.h"
#include <stdlib.h>
#include <string.h>

static const char *const BTN_ICON[DK_BTN_COUNT] = { "tb-drag", "tb-resize", "tb-gear", "tb-close",
                                                     "tb-check" };

void dk_card_rect(const struct dk *k, int *x, int *y, int *w, int *h) {
    *x = k->card_x;
    *y = k->card_y;
    *w = k->cw;
    *h = k->ch;
}

int dk_strip_shown(const struct dk *k) {
    return k->strip && k->drag != DK_DRAG_MOVE && k->drag != DK_DRAG_RESIZE;
}

int dk_btn_rect(const struct dk *k, int b, int *x, int *y, int *w, int *h) {
    if (!dk_strip_shown(k) || b < 0 || b >= DK_BTN_COUNT) return 0;
    int s = dk_btn(), gap = ugfx_px(6);
    *x = k->strip_x;
    *y = k->strip_y + b * (s + gap);
    *w = *h = s;
    return 1;
}

static int ensure(struct ugfx_surface *s, int w, int h) {
    if (s->pixels && s->w == w && s->h == h) return 1;
    free(s->pixels);
    uint32_t *px = malloc((size_t)w * (size_t)h * 4);
    if (!px) { memset(s, 0, sizeof *s); return 0; }
    *s = ugfx_surface_for_pixels(px, w, h);
    return 1;
}

void dk_draw_free(struct dk *k) {
    struct ugfx_surface *all[] = { &k->gb, &k->gw, &k->kb, &k->kw, &k->out };
    for (unsigned i = 0; i < sizeof all / sizeof all[0]; i++) {
        free(all[i]->pixels);
        memset(all[i], 0, sizeof *all[i]);
    }
    k->kept = 0;
}

// A soft shadow round the card: rings of black, faint, widening.
static void shadow(struct ugfx_surface *s, int x, int y, int w, int h, int r) {
    int m = dk_margin();
    for (int i = m; i >= 1; i--) {
        uint8_t a = (uint8_t)(6 + 4 * (m - i) / (m ? m : 1));
        uui_glass_round_rect(s, x - i, y - i + ugfx_px(2), w + 2 * i, h + 2 * i, r + i, 0, a, 0);
    }
}

static void ground(struct dk *k, struct ugfx_surface *s) {
    int x, y, w, h, r = dk_radius();
    dk_card_rect(k, &x, &y, &w, &h);
    switch (k->d.look) {
    case UDESKLET_GLASS:
        shadow(s, x, y, w, h, r);
        // THE TINT ONLY: the compositor blurs what is beneath (WIN_DESKLET_BLUR).
        uui_glass_round_rect(s, x, y, w, h, r, ugfx_rgb(28, 30, 44), 140, 140);
        uui_glass_round_rect(s, x, y, w, h, r, ugfx_rgb(255, 255, 255), 0, 36);
        break;
    case UDESKLET_LIGHT:
        shadow(s, x, y, w, h, r);
        uui_fill_round_rect(s, x, y, w, h, r, ugfx_rgb(246, 246, 248));
        uui_glass_round_rect(s, x, y, w, h, r, UTHEME_OUTLINE, 0, 160);
        break;
    default:   // on the wallpaper: no ground, a shadow under the ink (finish())
        break;
    }
}

struct box { int x0, y0, x1, y1; };   // half-open; empty when x1 <= x0

static void box_add(struct box *b, int x0, int y0, int x1, int y1) {
    if (b->x1 <= b->x0) { *b = (struct box){ x0, y0, x1, y1 }; return; }
    if (x0 < b->x0) b->x0 = x0;
    if (y0 < b->y0) b->y0 = y0;
    if (x1 > b->x1) b->x1 = x1;
    if (y1 > b->y1) b->y1 = y1;
}

static struct box box_grown(struct box b, int by, int w, int h) {
    b.x0 = b.x0 > by ? b.x0 - by : 0;
    b.y0 = b.y0 > by ? b.y0 - by : 0;
    b.x1 = b.x1 + by < w ? b.x1 + by : w;
    b.y1 = b.y1 + by < h ? b.y1 + by : h;
    return b;
}

// The plugin draws into a surface of its own, one for every desklet: it is
// used within a frame and never kept.
static int scratch(struct ugfx_surface *c, int w, int h) {
    static uint32_t *px;
    static size_t cap;
    size_t need = (size_t)w * (size_t)h;
    if (need > cap) {
        uint32_t *p = realloc(px, need * 4);
        if (!p) return 0;
        px = p;
        cap = need;
    }
    *c = ugfx_surface_for_pixels(px, w, h);
    return 1;
}

// The plugin's content, drawn over a copy of the ground and laid into the
// frame `g`. The ground is `keep`, taken from `g` first when `fresh`; when
// not, `g` holds the last frame, and `diff` grows by what differs from it.
static void content(struct dk *k, struct ugfx_surface *g, struct ugfx_surface *keep,
                    struct ugfx_surface *c, int fresh, struct box *diff) {
    int x, y, w, h;
    dk_card_rect(k, &x, &y, &w, &h);
    int px = x + dk_pad(), py = y + dk_pad();
    // CLIPPED TO THE WINDOW: the toolkit caps a buffer at the screen, so a
    // card saved on a bigger one may not fit until dk_place() shrinks it.
    int cols = c->w < g->w - px ? c->w : g->w - px, rows = c->h < g->h - py ? c->h : g->h - py;
    if (cols <= 0 || rows <= 0) return;
    if (fresh) {
        ugfx_fill(keep, 0);   // what the window cuts off is still the plugin's to draw on
        for (int j = 0; j < rows; j++)
            memcpy(keep->pixels + (size_t)j * keep->w, g->pixels + (size_t)(py + j) * g->w + px,
                   (size_t)cols * 4);
    }
    memcpy(c->pixels, keep->pixels, (size_t)c->w * (size_t)c->h * 4);
    k->plugin->draw(&k->d, c);
    for (int j = 0; j < rows; j++) {
        uint32_t *was = g->pixels + (size_t)(py + j) * g->w + px;
        const uint32_t *now = c->pixels + (size_t)j * c->w;
        if (!memcmp(was, now, (size_t)cols * 4)) continue;
        int l = 0, r = cols - 1;
        while (was[l] == now[l]) l++;
        while (was[r] == now[r]) r--;
        box_add(diff, px + l, py + j, px + r + 1, py + j + 1);
        memcpy(was + l, now + l, (size_t)(r + 1 - l) * 4);
    }
}

static void strip(struct dk *k, struct ugfx_surface *s) {
    for (int b = 0; b < DK_BTN_COUNT; b++) {
        int x, y, w, h;
        if (!dk_btn_rect(k, b, &x, &y, &w, &h)) return;
        // DONE IN THE ACCENT: the one that ends edit mode.
        uint32_t face = b == DK_BTN_DONE ? UTHEME_ACCENT : ugfx_rgb(236, 236, 236);
        if (b == k->pressed_btn) face = uui_state_bg(face, UUI_STATE_PRESSED);
        else if (b == k->hover_btn) face = uui_state_bg(face, UUI_STATE_HOVER);
        uui_glass_round_rect(s, x, y + ugfx_px(1), w, h, uui_control_radius(0), 0, 60, 0);   // its shadow
        uui_fill_round_rect(s, x, y, w, h, uui_control_radius(0), face);
        const struct uimg *ico = icon_get(BTN_ICON[b], ugfx_px(16));
        uint32_t ink = b == DK_BTN_REMOVE ? utheme_action(UTHEME_ACT_DANGER)
                     : b == DK_BTN_DONE ? UTHEME_ACCENT_TEXT : UTHEME_TEXT;
        if (ico) ugfx_blit_tinted(s, x + (w - ico->w) / 2, y + (h - ico->h) / 2, ico->w, ico->h,
                                  ico->px, ico->w, ink);
    }
}

// The ON THE WALLPAPER look's shadow: the ink's own alpha, spread and
// darkened beneath it, so white text reads on a bright sky. A pixel reads
// ink up to INK_REACH away.
#define INK_REACH (ugfx_px(1) + ugfx_px(2))
static void ink_shadow(uint32_t *px, int w, int h) {
    uint8_t *a = malloc((size_t)w * (size_t)h), *t = malloc((size_t)w * (size_t)h);
    if (!a || !t) { free(a); free(t); return; }
    int off = ugfx_px(1), r = ugfx_px(2);
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            int si = i - off, sj = j - off;
            a[(size_t)j * w + i] = si >= 0 && sj >= 0 ? (uint8_t)(px[(size_t)sj * w + si] >> 24) : 0;
        }
    // A box blur, across then down.
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            int sum = 0, n = 0;
            for (int d = -r; d <= r; d++)
                if (i + d >= 0 && i + d < w) sum += a[(size_t)j * w + i + d], n++;
            t[(size_t)j * w + i] = (uint8_t)(sum / n);
        }
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            int sum = 0, n = 0;
            for (int d = -r; d <= r; d++)
                if (j + d >= 0 && j + d < h) sum += t[(size_t)(j + d) * w + i], n++;
            a[(size_t)j * w + i] = (uint8_t)(sum / n);
        }
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
        uint32_t p = px[i];
        unsigned ia = p >> 24, sa = a[i] * 200u / 255u;   // the shadow, black at most 78 %
        unsigned oa = ia + sa * (255u - ia) / 255u;
        if (!oa) continue;
        unsigned rr = ((p >> 16) & 0xFF) * ia / oa, gg = ((p >> 8) & 0xFF) * ia / oa, bb = (p & 0xFF) * ia / oa;
        px[i] = (oa << 24) | (rr << 16) | (gg << 8) | bb;
    }
    free(a);
    free(t);
}

// `b` of the frame as ARGB, from the two grounds, into `to`, whose first
// pixel is b's corner.
static void to_argb(const struct dk *k, struct box b, uint32_t *to, size_t stride) {
    for (int j = b.y0; j < b.y1; j++) {
        const uint32_t *bl = k->gb.pixels + (size_t)j * k->gb.w, *wt = k->gw.pixels + (size_t)j * k->gw.w;
        uint32_t *row = to + (size_t)(j - b.y0) * stride;
        for (int i = b.x0; i < b.x1; i++) {
            uint32_t p = bl[i], wh = wt[i];
            int dr = (int)((wh >> 16) & 0xFF) - (int)((p >> 16) & 0xFF);
            int dg = (int)((wh >> 8) & 0xFF) - (int)((p >> 8) & 0xFF);
            int db = (int)(wh & 0xFF) - (int)(p & 0xFF);
            int d = dr > dg ? dr : dg;
            if (db > d) d = db;
            if (d < 0) d = 0;
            unsigned a = 255u - (unsigned)(d > 255 ? 255 : d);
            if (!a) { row[i - b.x0] = 0; continue; }
            unsigned rr = ((p >> 16) & 0xFF) * 255u / a, gg = ((p >> 8) & 0xFF) * 255u / a, bb = (p & 0xFF) * 255u / a;
            if (rr > 255) rr = 255;
            if (gg > 255) gg = 255;
            if (bb > 255) bb = 255;
            row[i - b.x0] = (a << 24) | (rr << 16) | (gg << 8) | bb;
        }
    }
}

// `out` brought up to date where the grounds changed, `b`. 0 when out of memory.
static int finish(struct dk *k, struct box b) {
    int w = k->out.w, h = k->out.h;
    if (b.x1 <= b.x0) return 1;
    if (k->d.look != UDESKLET_WALLPAPER) {
        to_argb(k, b, k->out.pixels + (size_t)b.y0 * w + b.x0, (size_t)w);
        return 1;
    }
    // THE SHADOW REACHES PAST THE INK: what changes is that much wider than
    // the ink that did, and is made from ink that much wider again.
    struct box to = box_grown(b, INK_REACH, w, h), from = box_grown(to, INK_REACH, w, h);
    int fw = from.x1 - from.x0, fh = from.y1 - from.y0;
    uint32_t *px = malloc((size_t)fw * (size_t)fh * 4);
    if (!px) return 0;
    to_argb(k, from, px, (size_t)fw);
    ink_shadow(px, fw, fh);
    for (int j = to.y0; j < to.y1; j++)
        memcpy(k->out.pixels + (size_t)j * w + to.x0,
               px + (size_t)(j - from.y0) * fw + (to.x0 - from.x0), (size_t)(to.x1 - to.x0) * 4);
    free(px);
    return 1;
}

void dk_draw(struct dk *k, struct ugfx_surface *s) {
    int w = s->w, h = s->h;
    // EVERYTHING ground() AND THE LAYOUT READ: a frame that agrees with the
    // last on all of it has the same ground. The strip lies over the content
    // on a card as wide as the screen, so a frame with one is drawn whole.
    const int32_t of[DK_GROUND_KEY] = { w, h, k->card_x, k->card_y, k->cw, k->ch, k->d.w, k->d.h, k->d.look,
                                        dk_margin(), dk_radius(), dk_pad(), ugfx_px(2), (int32_t)UTHEME_OUTLINE };
    int strip_up = dk_strip_shown(k);
    int fresh = !k->kept || strip_up || memcmp(of, k->ground_of, sizeof of) != 0;
    k->kept = 0;
    struct ugfx_surface c;
    if (!ensure(&k->gb, w, h) || !ensure(&k->gw, w, h) || !ensure(&k->out, w, h) ||
        !ensure(&k->kb, k->d.w, k->d.h) || !ensure(&k->kw, k->d.w, k->d.h) || !scratch(&c, k->d.w, k->d.h))
        return;
    struct box diff = { 0, 0, 0, 0 };
    for (int i = 0; i < 2; i++) {
        struct ugfx_surface *g = i ? &k->gw : &k->gb;
        if (fresh) {
            ugfx_fill(g, i ? ugfx_rgb(255, 255, 255) : 0);
            ground(k, g);
        }
        // BOTH GROUNDS ARE COMPARED: black ink changes nothing on black.
        content(k, g, i ? &k->kw : &k->kb, &c, fresh, &diff);
        if (strip_up) strip(k, g);
    }
    if (fresh) diff = (struct box){ 0, 0, w, h };
    if (finish(k, diff)) {
        k->kept = !strip_up;
        memcpy(k->ground_of, of, sizeof of);
    }
    // ALL OF IT, into a buffer that holds some older frame; the toolkit
    // compares it with the one on screen and damages what differs.
    memcpy(s->pixels, k->out.pixels, (size_t)w * (size_t)h * 4);
    ugfx_mark_dirty_rect(s, 0, 0, w, h);
}
