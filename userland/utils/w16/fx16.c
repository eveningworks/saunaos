// fx16.c -- the screen effect (ui/ucrt.h) over a window's picture: a Windows program's client area
// (w16.c) and a DOS program's screen (dosapp16.c), one look from the program's `effect` and `crt_*`
// settings. Run after the picture is drawn at its scale, over its rect only, a scanline per source
// row. The rect as drawn and as effected are kept, so a redraw that changed nothing under the glass
// -- a menu's lit row, the caption on focus -- copies the last result instead of running every pass.
#include "w16_internal.h"

#include <stdlib.h>
#include <string.h>
#include "ui/ugfx.h"
#include "ui/uui_anim.h"

static void rect_copy(uint32_t *dst, const struct ugfx_surface *s, int x, int y, int w, int h, int to_surface) {
    for (int r = 0; r < h; r++) {
        uint32_t *row = s->pixels + (size_t)(y + r) * s->w + x, *k = dst + (size_t)r * w;
        if (to_surface) memcpy(row, k, (size_t)w * 4);
        else memcpy(k, row, (size_t)w * 4);
    }
}

static int rect_same(const uint32_t *k, const struct ugfx_surface *s, int x, int y, int w, int h) {
    for (int r = 0; r < h; r++)
        if (memcmp(s->pixels + (size_t)(y + r) * s->w + x, k + (size_t)r * w, (size_t)w * 4)) return 0;
    return 1;
}

void w16_fx_draw(struct w16_fx *fx, struct ugfx_surface *s, int x, int y, int w, int h, int src_lines, int effect,
                 const struct ucrt_look *look) {
    fx->on = 0;
    if (!effect || !ucrt_look_on(look) || src_lines <= 0) return;
    if (x < 0 || y < 0) return;
    if (x + w > s->w) w = s->w - x;
    if (y + h > s->h) h = s->h - y;
    if (w <= 0 || h <= 0) return;
    int animates = ucrt_animates(look), same_place = fx->kept && x == fx->x && y == fx->y &&
        w == fx->w && h == fx->h && !memcmp(&fx->look, look, sizeof fx->look);
    if (same_place && !animates && rect_same(fx->in, s, x, y, w, h)) {
        rect_copy(fx->out, s, x, y, w, h, 1);
        fx->on = 1;
        return;
    }
    fx->crt.look = *look;
    fx->crt.src_lines = src_lines;
    fx->crt.period = h / src_lines < 2 ? 2 : h / src_lines;
    fx->crt.bezel = 0;
    size_t need = (size_t)w * h;
    if (need > fx->cap) {
        free(fx->in);
        free(fx->out);
        fx->in = malloc(need * 4);
        fx->out = malloc(need * 4);
        fx->cap = fx->in && fx->out ? need : 0;
    }
    fx->kept = 0;
    if (fx->cap && !animates) rect_copy(fx->in, s, x, y, w, h, 0);
    if (ucrt_apply(&fx->crt, s, x, y, w, h) != 0) return;   // no memory: left plain
    if (fx->cap && !animates) {
        rect_copy(fx->out, s, x, y, w, h, 0);
        fx->kept = 1;
        fx->look = *look;
    }
    fx->on = 1;
    fx->x = x; fx->y = y; fx->w = w; fx->h = h;
    if (animates) uui_anim_request();
}

static int on_glass(const struct w16_fx *fx, int x, int y) {
    return fx->on && fx->crt.look.curve != UCRT_CURVE_OFF && x >= fx->x && y >= fx->y && x < fx->x + fx->w &&
           y < fx->y + fx->h;
}

void w16_fx_to_glass(const struct w16_fx *fx, int *x, int *y) {
    if (!on_glass(fx, *x, *y)) return;
    int px, py;
    ucrt_glass_point(&fx->crt, *x - fx->x, *y - fx->y, &px, &py);
    *x = fx->x + px;
    *y = fx->y + py;
}

void w16_fx_from_glass(const struct w16_fx *fx, int *x, int *y) {
    if (!on_glass(fx, *x, *y)) return;
    int sx, sy;
    ucrt_source_point(&fx->crt, *x - fx->x, *y - fx->y, &sx, &sy);
    *x = fx->x + sx;
    *y = fx->y + sy;
}

void w16_fx_free(struct w16_fx *fx) {
    ucrt_free(&fx->crt);
    free(fx->in);
    free(fx->out);
    memset(fx, 0, sizeof *fx);
}
