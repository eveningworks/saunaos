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
#include "desklets_internal.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "media/icon_cache.h"
#include <stdlib.h>
#include <string.h>

static const char *const BTN_ICON[DK_BTN_COUNT] = { "tb-drag", "tb-resize", "tb-gear", "tb-close",
                                                     "tb-check" };

void dk_card_rect(const struct dk *k, int *x, int *y, int *w, int *h) {
    *x = dk_margin() + (k->strip && k->strip_left ? dk_strip_w() : 0);
    *y = dk_margin();
    *w = k->cw;
    *h = k->ch;
}

int dk_btn_rect(const struct dk *k, int b, int *x, int *y, int *w, int *h) {
    if (!k->strip || b < 0 || b >= DK_BTN_COUNT) return 0;
    int cx, cy, cw, ch;
    dk_card_rect(k, &cx, &cy, &cw, &ch);
    int s = dk_btn(), gap = ugfx_px(6);
    *x = k->strip_left ? dk_margin() : cx + cw + (dk_strip_w() - s);
    *y = cy + b * (s + gap);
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
    free(k->gb.pixels); free(k->gw.pixels); free(k->cb.pixels); free(k->cw_.pixels);
    memset(&k->gb, 0, sizeof k->gb); memset(&k->gw, 0, sizeof k->gw);
    memset(&k->cb, 0, sizeof k->cb); memset(&k->cw_, 0, sizeof k->cw_);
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

// The plugin's content, drawn into its own surface over a copy of the
// ground, then laid back.
static void content(struct dk *k, struct ugfx_surface *g, struct ugfx_surface *c) {
    int x, y, w, h;
    dk_card_rect(k, &x, &y, &w, &h);
    int px = x + dk_pad(), py = y + dk_pad();
    // CLIPPED TO THE WINDOW: the toolkit caps a buffer at the screen, so a
    // card saved on a bigger one may not fit until dk_place() shrinks it.
    int cols = c->w < g->w - px ? c->w : g->w - px, rows = c->h < g->h - py ? c->h : g->h - py;
    if (cols <= 0 || rows <= 0) return;
    for (int j = 0; j < rows; j++)
        memcpy(c->pixels + (size_t)j * c->w, g->pixels + (size_t)(py + j) * g->w + px, (size_t)cols * 4);
    k->plugin->draw(&k->d, c);
    for (int j = 0; j < rows; j++)
        memcpy(g->pixels + (size_t)(py + j) * g->w + px, c->pixels + (size_t)j * c->w, (size_t)cols * 4);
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
// darkened beneath it, so white text reads on a bright sky.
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

void dk_draw(struct dk *k, struct ugfx_surface *s) {
    int w = s->w, h = s->h;
    if (!ensure(&k->gb, w, h) || !ensure(&k->gw, w, h) ||
        !ensure(&k->cb, k->d.w, k->d.h) || !ensure(&k->cw_, k->d.w, k->d.h))
        return;
    struct ugfx_surface *g[2] = { &k->gb, &k->gw };
    struct ugfx_surface *c[2] = { &k->cb, &k->cw_ };
    for (int i = 0; i < 2; i++) {
        ugfx_fill(g[i], i ? ugfx_rgb(255, 255, 255) : 0);
        ground(k, g[i]);
        content(k, g[i], c[i]);
        strip(k, g[i]);
    }
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
        uint32_t b = k->gb.pixels[i], wh = k->gw.pixels[i];
        int dr = (int)((wh >> 16) & 0xFF) - (int)((b >> 16) & 0xFF);
        int dg = (int)((wh >> 8) & 0xFF) - (int)((b >> 8) & 0xFF);
        int db = (int)(wh & 0xFF) - (int)(b & 0xFF);
        int d = dr > dg ? dr : dg;
        if (db > d) d = db;
        if (d < 0) d = 0;
        unsigned a = 255u - (unsigned)(d > 255 ? 255 : d);
        if (!a) { s->pixels[i] = 0; continue; }
        unsigned rr = ((b >> 16) & 0xFF) * 255u / a, gg = ((b >> 8) & 0xFF) * 255u / a, bb = (b & 0xFF) * 255u / a;
        if (rr > 255) rr = 255;
        if (gg > 255) gg = 255;
        if (bb > 255) bb = 255;
        s->pixels[i] = (a << 24) | (rr << 16) | (gg << 8) | bb;
    }
    if (k->d.look == UDESKLET_WALLPAPER) ink_shadow(s->pixels, w, h);
    ugfx_mark_dirty_rect(s, 0, 0, w, h);
}
