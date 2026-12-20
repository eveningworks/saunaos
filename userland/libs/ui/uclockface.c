// An analog clock's face -- see uclockface.h.
//
// EVERY LENGTH IS A FRACTION OF THE RADIUS, in fixed point, and every shape
// is placed between pixels (ugfx_fill_polygon_fx()): a hand whose corners
// snapped to pixels would change width as it turns.
#include "ui/uclockface.h"
#include "ui/uui_primitives.h"
#include <stdio.h>

#define F(permille) ((fx_t)((permille) * (int64_t)FX_ONE / 1000))   // of the radius

#define STATION_DIAL ugfx_rgb(251, 251, 252)
#define STATION_RIM  ugfx_rgb(196, 199, 206)
#define STATION_INK  ugfx_rgb(23, 24, 28)
#define STATION_RED  ugfx_rgb(216, 52, 44)

struct face {
    struct ugfx_surface *s;
    fx_t cx, cy, r;
};

// `along` the direction `turn` (0 at 12, clockwise) and `across` it.
static void at(const struct face *c, fx_t turn, fx_t along, fx_t across, fx_t *x, fx_t *y) {
    fx_t sn = fx_sin(turn), cs = fx_cos(turn);
    *x = c->cx + fx_mul(along, sn) + fx_mul(across, cs);
    *y = c->cy - fx_mul(along, cs) + fx_mul(across, sn);
}

// A bar from `from` to `to` along `turn`, `w0` wide at its start and `w1`
// at its end. THIN ONES ARE KEPT A PIXEL WIDE, or a small face loses them.
static void bar(const struct face *c, fx_t turn, int from, int to, int w0, int w1, uint32_t color) {
    fx_t a = fx_mul(c->r, F(from)), b = fx_mul(c->r, F(to));
    fx_t h0 = fx_mul(c->r, F(w0)) / 2, h1 = fx_mul(c->r, F(w1)) / 2, xs[4], ys[4];
    if (h0 < FX_HALF) h0 = FX_HALF;
    if (h1 < FX_HALF) h1 = FX_HALF;
    at(c, turn, a, -h0, &xs[0], &ys[0]);
    at(c, turn, b, -h1, &xs[1], &ys[1]);
    at(c, turn, b, h1, &xs[2], &ys[2]);
    at(c, turn, a, h0, &xs[3], &ys[3]);
    ugfx_fill_polygon_fx(c->s, xs, ys, 4, color);
}

static void dot(const struct face *c, fx_t turn, int along, int radius, uint32_t color) {
    fx_t x, y, r = fx_mul(c->r, F(radius));
    if (r < FX_HALF) r = FX_HALF;
    at(c, turn, fx_mul(c->r, F(along)), 0, &x, &y);
    ugfx_fill_annulus_fx(c->s, x, y, r, 0, color);
}

static void round_bar(const struct face *c, fx_t turn, int from, int to, int w, uint32_t color) {
    bar(c, turn, from, to, w, w, color);
    dot(c, turn, from, w / 2, color);
    dot(c, turn, to, w / 2, color);
}

static void minimal(const struct face *c, const struct uclockface *f, fx_t th, fx_t tm, fx_t ts) {
    for (int i = 0; i < 12; i++) {
        int big = i % 3 == 0;
        round_bar(c, i * FX_ONE / 12, big ? 800 : 880, 960, big ? 40 : 22, big ? f->ink : f->muted);
    }
    round_bar(c, th, 0, 500, 75, f->ink);
    round_bar(c, tm, 0, 760, 50, f->ink);
    if (f->second >= 0) bar(c, ts, -160, 840, 20, 20, f->second_ink);
    dot(c, 0, 0, 55, f->second >= 0 ? f->second_ink : f->ink);
}

// The largest of the ready faces no taller than `room`; NULL when none is.
static const struct ugfx_font *numeral_font(int room) {
    const struct ugfx_font *was = ugfx_font_current(), *best = 0;
    const struct ugfx_font *const all[] = { ugfx_font_caption(), was, ugfx_font_title(), ugfx_font_display() };
    int best_h = 0;
    for (unsigned i = 0; i < sizeof all / sizeof all[0]; i++) {
        ugfx_set_font(all[i]);
        int h = ugfx_char_h();
        if (h <= room && h > best_h) { best = all[i]; best_h = h; }
    }
    ugfx_set_font(was);
    return best;
}

static void numerals(const struct face *c, const struct uclockface *f, fx_t th, fx_t tm, fx_t ts) {
    int x = fx_round(c->cx - c->r + FX_HALF), size = fx_round(2 * c->r);
    int y = fx_round(c->cy - c->r + FX_HALF);
    if (f->dial_alpha) uui_glass_round_rect(c->s, x, y, size, size, size / 2, f->dial, f->dial_alpha, 0);
    fx_t rim = fx_mul(c->r, F(22));
    if (rim < FX_ONE) rim = FX_ONE;
    ugfx_fill_annulus_fx(c->s, c->cx, c->cy, c->r, c->r - rim, f->muted);
    for (int i = 0; i < 60; i++) {
        if (i % 5 == 0) bar(c, i * FX_ONE / 60, 875, 935, 22, 22, f->ink);
        // The minutes, once there is a pixel between one dot and the next.
        else if (size >= 100) dot(c, i * FX_ONE / 60, 910, 9, f->muted);
    }

    int room = fx_round(fx_mul(c->r, F(320))), step = 1;
    const struct ugfx_font *was = ugfx_font_current(), *font = numeral_font(room);
    if (!font) {
        step = 3;
        font = numeral_font(fx_round(fx_mul(c->r, F(500))));
    }
    if (font) {
        ugfx_set_font(font);
        for (int i = step; i <= 12; i += step) {
            char n[4];
            fx_t nx, ny;
            snprintf(n, sizeof n, "%d", i);
            at(c, i * FX_ONE / 12, fx_mul(c->r, F(720)), 0, &nx, &ny);
            ugfx_draw_string(c->s, fx_round(nx + FX_HALF - fx_from_int(ugfx_text_width(n)) / 2),
                             fx_round(ny + FX_HALF - fx_from_int(ugfx_char_h()) / 2), n, f->ink,
                             UGFX_TRANSPARENT);
        }
        ugfx_set_font(was);
    }

    bar(c, th, -140, 480, 78, 30, f->ink);
    bar(c, tm, -140, 740, 60, 22, f->ink);
    if (f->second >= 0) bar(c, ts, -180, 820, 16, 16, f->second_ink);
    dot(c, 0, 0, 45, f->second >= 0 ? f->second_ink : f->ink);
}

static void station(const struct face *c, const struct uclockface *f, fx_t th, fx_t tm, fx_t ts) {
    ugfx_fill_annulus_fx(c->s, c->cx, c->cy, c->r, 0, STATION_RIM);
    ugfx_fill_annulus_fx(c->s, c->cx, c->cy, c->r - FX_ONE, 0, STATION_DIAL);
    int minutes = fx_round(2 * c->r) >= 80;
    for (int i = 0; i < 60; i++) {
        if (i % 5 == 0) bar(c, i * FX_ONE / 60, 720, 930, 60, 60, STATION_INK);
        else if (minutes) bar(c, i * FX_ONE / 60, 860, 930, 22, 22, STATION_INK);
    }
    bar(c, th, -200, 560, 95, 95, STATION_INK);
    bar(c, tm, -200, 860, 70, 70, STATION_INK);
    if (f->second >= 0) {
        bar(c, ts, -240, 800, 26, 26, STATION_RED);
        dot(c, 0, 0, 50, STATION_RED);
    }
}

void uclockface_draw(struct ugfx_surface *s, int x, int y, int size, const struct uclockface *f) {
    if (size < 8) return;
    // THE SQUARE'S CENTRE, where an integer is a pixel's centre (ugfx.h).
    struct face c = { s, fx_from_int(x) + fx_from_int(size) / 2 - FX_HALF,
                      fx_from_int(y) + fx_from_int(size) / 2 - FX_HALF, fx_from_int(size) / 2 };
    int sec = f->second >= 0 ? f->second : 0;
    fx_t th = (fx_t)((int64_t)((f->hour % 12) * 3600 + f->minute * 60 + sec) * FX_ONE / 43200);
    fx_t tm = (fx_t)((int64_t)(f->minute * 60 + sec) * FX_ONE / 3600);
    fx_t ts = (fx_t)((int64_t)sec * FX_ONE / 60);
    switch (f->style) {
    case UCLOCKFACE_NUMERALS: numerals(&c, f, th, tm, ts); break;
    case UCLOCKFACE_STATION:  station(&c, f, th, tm, ts); break;
    default:                  minimal(&c, f, th, tm, ts); break;
    }
}
