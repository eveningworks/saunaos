// Interaction states and the button painter. Split out of uui.c --
// see ui/uui_primitives.h.
#include "ui/uui_primitives.h"
#include <stdlib.h>
#include "ui/utheme.h"
#include "ui/ustyle.h"
#include "ui/ugfx_pix.h"

#define UUI_PRESSED_NUDGE 1

// Wash strengths out of 255, carried over from apps/ui/ui_primitives.c
// unchanged so a client's controls feel identical to the desktop's.
// Deliberately gentle: the guidelines want feedback that is
// unmistakable when you look for it and invisible when you don't -- a
// hover that shouts is worse than none, because the cursor is over
// SOMETHING at all times.
#define UUI_HOVER_ALPHA    22
#define UUI_PRESSED_ALPHA  46
#define UUI_DISABLED_ALPHA 110
#define UUI_ICON_OFF_ALPHA 186

// Which way to shift, read from the control's own brightness rather
// than assumed. A light control has to go DARKER to register; only a
// dark one goes lighter. See uui.h's header comment for the bug that
// this exists to prevent.
static uint32_t shift_from(uint32_t base, uint8_t alpha) {
    uint32_t toward = (ugfx_luminance(base) > 128) ? ugfx_rgb(0, 0, 0)
                                                    : ugfx_rgb(255, 255, 255);
    return ugfx_blend(base, toward, alpha);
}

uint32_t uui_icon_off(uint32_t ink) { return ugfx_blend(ink, UTHEME_PANEL_BG, UUI_ICON_OFF_ALPHA); }

uint32_t uui_state_bg(uint32_t base, enum uui_state state) {
    switch (state) {
    case UUI_STATE_HOVER:    return shift_from(base, UUI_HOVER_ALPHA);
    case UUI_STATE_PRESSED:  return shift_from(base, UUI_PRESSED_ALPHA);
    case UUI_STATE_DISABLED: return ugfx_blend(base, UTHEME_PANEL_BG,
                                                UUI_DISABLED_ALPHA);
    case UUI_STATE_REST:
    default:                 return base;
    }
}

int uui_icon_is_glyph(const char *icon) {
    return icon && icon[0] == 't' && icon[1] == 'b' && icon[2] == '-';
}

int uui_glyph_ink(const char *icon, uint32_t fg, uint32_t bg, uint32_t *ink) {
    if (!uui_icon_is_glyph(icon)) return 0;
    if (ugfx_luminance(bg) >= 128) return 0;
    *ink = ugfx_blend(fg, bg, 40);
    return 1;
}

int uui_hit(int x, int y, int w, int h, int px, int py) {
    return px >= x && px < x + w && py >= y && py < y + h;
}

// The squared distance from (px, py) to the segment a-b, all in 1/16 px.
static long long seg_dist2(long long px, long long py, long long ax, long long ay,
                           long long bx, long long by) {
    long long dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
    long long t = len2 ? (px - ax) * dx + (py - ay) * dy : 0;
    if (t < 0) t = 0;
    if (t > len2) t = len2;
    long long nx = ax + (len2 ? dx * t / len2 : 0), ny = ay + (len2 ? dy * t / len2 : 0);
    return (px - nx) * (px - nx) + (py - ny) * (py - ny);
}

// THE COVERAGE IS COMPUTED ONCE PER SIZE AND DIRECTION: sixteen samples a
// pixel, each two segment distances, is too dear for every parent row of
// a tree on every hover repaint. A few masks are kept, the oldest replaced.
struct chev_mask { int size, open, r; unsigned char *a; };
static struct chev_mask g_chev[4];
static int g_chev_next;

static const struct chev_mask *chevron_mask(int size, int open) {
    for (unsigned i = 0; i < sizeof g_chev / sizeof g_chev[0]; i++)
        if (g_chev[i].a && g_chev[i].size == size && g_chev[i].open == open) return &g_chev[i];
    int r = size / 2 + 2, side = 2 * r + 1;
    unsigned char *a = malloc((size_t)side * (size_t)side);
    if (!a) return 0;
    // In sixteenths of a pixel, about the centre of the mask's middle pixel.
    long long ox = r * 16LL + 8, oy = r * 16LL + 8, l = size * 8LL, k = size * 4LL;
    long long ax, ay, bx, by, ex, ey;
    if (open) { ax = ox - l; ay = oy - k; bx = ox; by = oy + k; ex = ox + l; ey = oy - k; }
    else      { ax = ox - k; ay = oy - l; bx = ox + k; by = oy; ex = ox - k; ey = oy + l; }
    long long hw = size * 16LL / 11;           // half the stroke: 0.8 px at size 9
    if (hw < 10) hw = 10;
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++) {
            int in = 0;
            for (int sy = 0; sy < 4; sy++)
                for (int sx = 0; sx < 4; sx++) {
                    long long px = x * 16LL + sx * 4 + 2, py = y * 16LL + sy * 4 + 2;
                    long long d = seg_dist2(px, py, ax, ay, bx, by), e = seg_dist2(px, py, bx, by, ex, ey);
                    in += (d < e ? d : e) <= hw * hw;
                }
            a[y * side + x] = (unsigned char)(in * 255 / 16);
        }
    struct chev_mask *m = &g_chev[g_chev_next];
    g_chev_next = (g_chev_next + 1) % (int)(sizeof g_chev / sizeof g_chev[0]);
    free(m->a);
    *m = (struct chev_mask){ size, open, r, a };
    return m;
}

void uui_draw_chevron(struct ugfx_surface *s, int cx, int cy, int size, int open, uint32_t c) {
    if (size < 4) size = 4;
    const struct chev_mask *m = chevron_mask(size, !!open);
    if (!m) return;
    int side = 2 * m->r + 1;
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++) {
            unsigned char v = m->a[y * side + x];
            if (v) ugfx_blend_pixel(s, cx - m->r + x, cy - m->r + y, c, v);
        }
}

void uui_draw_chevron_up(struct ugfx_surface *s, int cx, int cy, int size, uint32_t c) {
    if (size < 4) size = 4;
    const struct chev_mask *m = chevron_mask(size, 1);   // the down mask, read bottom up
    if (!m) return;
    int side = 2 * m->r + 1;
    for (int y = 0; y < side; y++)
        for (int x = 0; x < side; x++) {
            unsigned char v = m->a[(side - 1 - y) * side + x];
            if (v) ugfx_blend_pixel(s, cx - m->r + x, cy - m->r + y, c, v);
        }
}

const struct ustyle_face *uui_button_face(uint32_t bg, enum uui_state state) {
    return ustyle_face(bg == UTHEME_ACCENT ? USTYLE_BUTTON_DEFAULT : USTYLE_BUTTON, state);
}

void uui_button_draw(struct ugfx_surface *s, int x, int y, int w, int h,
                      const char *label, uint32_t bg, uint32_t fg,
                      enum uui_state state) {
    const struct ustyle_face *f = uui_button_face(bg, state);
    if (f) {
        ustyle_draw(s, f, x, y, w, h, bg);
        ustyle_draw_label(s, f, x, y, w, h, label, fg);
        return;
    }
    uint32_t fill = uui_state_bg(bg, state);
    uui_fill_round_rect(s, x, y, w, h, uui_control_radius(0), fill);
    uui_button_draw_label(s, x, y, w, h, label, fg, fill, state);
}

void uui_button_draw_label(struct ugfx_surface *s, int x, int y, int w, int h,
                           const char *label, uint32_t fg, uint32_t fill,
                           enum uui_state state) {
    if (!label) return;

    int lx = x + (w - ugfx_text_width(label)) / 2;
    int ly = y + (h - ugfx_char_h()) / 2;
    // The nudge is what makes a press feel physical; the darker fill on
    // its own reads as a colour change.
    if (state == UUI_STATE_PRESSED) { lx += UUI_PRESSED_NUDGE; ly += UUI_PRESSED_NUDGE; }
    // A disabled button's LABEL fades as well as its face -- the face
    // alone moved a few levels and read as live (uui_checkbox fades its
    // label the same way).
    if (state == UUI_STATE_DISABLED) fg = uui_state_bg(fg, UUI_STATE_DISABLED);
    ugfx_draw_string_clipped(s, lx, ly, w, label, fg, fill);
}

// ROUNDED LIKE THE CONTROL IT RINGS: a square ring over a rounded button
// squared its corners off, so the focused button looked another shape
// from its neighbours.
void uui_focus_ring(struct ugfx_surface *s, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    const struct ustyle_face *f = ustyle_face(USTYLE_FOCUS, UUI_STATE_REST);
    if (f) { ustyle_draw(s, f, x, y, w, h, UTHEME_ACCENT); return; }
    uui_stroke_round_rect(s, x, y, w, h, uui_control_radius(0), UTHEME_ACCENT);
}

// --- the rounded rect --------------------------------------------------
//
// THE SHAPE, in one rasteriser for every caller. It lived in
// uui_scrollbar.c until the taskbar's tray grew a pressed pill and
// became its second real caller.

// Sixteen sub-samples a pixel, in eighths; a corner is a handful of pixels,
// so a few hundred compares.
uint8_t uui_disc_coverage(int r, int rad, int px, int py) {
    if (rad <= 0) return 0;
    int in = 0;
    for (int sy = 0; sy < 4; sy++) {
        for (int sx = 0; sx < 4; sx++) {
            int cx = 8 * px + 2 * sx + 1 - 8 * r;
            int cy = 8 * py + 2 * sy + 1 - 8 * r;
            if (cx * cx + cy * cy <= 64 * rad * rad) in++;
        }
    }
    return (uint8_t)(in * 255 / 16);
}

// THE ARC'S COVERAGE, COMPUTED ONCE PER RADIUS: r x r bytes, row by row
// inward from the corner. Sixteen samples a pixel on every draw was more
// than half of what a small button cost. A radius past the table (a big
// capsule) is computed where it is drawn; NULL there. Published whole, so
// a second thread drawing sees a complete mask or makes its own.
#define ARC_CACHED 24
static const uint8_t *arc_mask(int r) {
    static uint8_t *g_arc[ARC_CACHED + 1];
    if (r < 1 || r > ARC_CACHED) return 0;
    uint8_t *m = __atomic_load_n(&g_arc[r], __ATOMIC_ACQUIRE);
    if (m) return m;
    m = malloc((size_t)r * (size_t)r);
    if (!m) return 0;
    for (int py = 0; py < r; py++)
        for (int px = 0; px < r; px++) m[py * r + px] = uui_disc_coverage(r, r, px, py);
    uint8_t *was = 0;
    if (!__atomic_compare_exchange_n(&g_arc[r], &was, m, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        free(m);
        return was;
    }
    return m;
}

uint8_t uui_arc_coverage(int r, int px, int py) {
    const uint8_t *m = arc_mask(r);
    return m ? m[py * r + px] : uui_disc_coverage(r, r, px, py);
}

// A requested radius resolved against the rect it has to fit in. Half
// the SHORT axis is the ceiling, which is what makes UUI_CAPSULE and
// "any radius too big for this rect" the same answer -- and what lets
// one function round a vertical thumb and a horizontal one without
// knowing which it has.
static int clamp_radius(int req, int w, int h) {
    int max = (w < h ? w : h) / 2;
    if (req < 0 || req > max) return max;   // UUI_CAPSULE, or clamped
    return req;
}

void uui_glass_round_rect(struct ugfx_surface *s, int x, int y, int w, int h,
                          int radius, uint32_t c, uint8_t fill_a, uint8_t edge_a) {
    if (w <= 2 || h <= 2) return;
    int r = clamp_radius(radius, w, h);
    for (int j = 0; j < h; j++) {
        int cy = j < r ? j : (j >= h - r ? h - 1 - j : -1);
        if (cy < 0 && j != 0 && j != h - 1) {
            // A straight row: an edge pixel, a constant run, an edge pixel.
            ugfx_blend_pixel(s, x, y + j, c, edge_a);
            ugfx_blend_hspan(s, x + 1, y + j, w - 2, c, 0, fill_a);
            ugfx_blend_pixel(s, x + w - 1, y + j, c, edge_a);
            continue;
        }
        for (int i = 0; i < w; i++) {
            int cx = i < r ? i : (i >= w - r ? w - 1 - i : -1);
            int outer, inner;
            if (cx >= 0 && cy >= 0) {
                outer = uui_disc_coverage(r, r, cx, cy);
                inner = uui_disc_coverage(r, r - 1, cx, cy);
            } else {
                outer = 255;
                inner = (i == 0 || j == 0 || i == w - 1 || j == h - 1) ? 0 : 255;
            }
            int a = (fill_a * inner + edge_a * (outer - inner)) / 255;
            if (a > 0) ugfx_blend_pixel(s, x + i, y + j, c, (uint8_t)a);
        }
    }
}

void uui_soft_shadow(struct ugfx_surface *s, int x, int y, int w, int h, int radius, int reach, int drop,
                     uint8_t outer_a, uint8_t inner_a) {
    for (int i = reach; i >= 1; i--) {
        uint8_t a = (uint8_t)(outer_a + (inner_a - outer_a) * (reach - i) / reach);
        uui_glass_round_rect(s, x - i, y - i + drop, w + 2 * i, h + 2 * i, radius + i, 0, a, 0);
    }
}

static inline uint32_t mix(uint32_t under, uint32_t over, unsigned a) {
    unsigned r = (((under >> 16) & 0xFF) * (255 - a) + ((over >> 16) & 0xFF) * a + 127) / 255;
    unsigned g = (((under >> 8) & 0xFF) * (255 - a) + ((over >> 8) & 0xFF) * a + 127) / 255;
    unsigned b = ((under & 0xFF) * (255 - a) + (over & 0xFF) * a + 127) / 255;
    return r << 16 | g << 8 | b;
}

void uui_backdrop_round_rect(struct ugfx_surface *s, int x, int y, int w, int h,
                             int radius, const uint32_t *backdrop, uint32_t c,
                             uint8_t tint_a) {
    if (!s || !s->pixels || w <= 0 || h <= 0) return;
    int r = clamp_radius(radius, w, h);
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    if (s->clip_active) {
        if (x0 < s->clip_x0) x0 = s->clip_x0;
        if (y0 < s->clip_y0) y0 = s->clip_y0;
        if (x1 > s->clip_x1) x1 = s->clip_x1;
        if (y1 > s->clip_y1) y1 = s->clip_y1;
    }
    if (x1 <= x0 || y1 <= y0) return;
    uint32_t stride = (uint32_t)s->w;
    const struct ugfx_pix_ops *pix = ugfx_pix();
    for (int py = y0; py < y1; py++) {
        int j = py - y;
        int cy = j < r ? j : (j >= h - r ? h - 1 - j : -1);
        uint32_t *row = s->pixels + (uint32_t)py * stride;
        const uint32_t *brow = backdrop ? backdrop + (uint32_t)py * stride : row;
        // The run between the corners is one tint; a corner pixel also
        // blends its arc against what was there.
        int m0 = x0, m1 = x1;
        if (cy >= 0) {
            if (m0 < x + r) m0 = x + r;
            if (m1 > x + w - r) m1 = x + w - r;
            if (m1 < m0) m1 = m0;
        }
        if (m1 > m0) pix->mix_const(row + m0, brow + m0, c, tint_a, m1 - m0);
        for (int px = x0; px < x1; px++) {
            if (px == m0 && m1 > m0) { px = m1 - 1; continue; }
            int i = px - x;
            uint32_t v = mix(brow[px], c, tint_a);
            int cx = i < r ? i : (i >= w - r ? w - 1 - i : -1);
            if (cx >= 0 && cy >= 0) {
                uint8_t cov = uui_arc_coverage(r, cx, cy);
                if (cov < 255) v = mix(row[px], v, cov);
            }
            row[px] = v;
        }
    }
    ugfx_mark_dirty_rect(s, x0, y0, x1 - x0, y1 - y0);
}

void uui_fill_round_rect(struct ugfx_surface *s, int x, int y, int w, int h,
                         int radius, uint32_t c) {
    if (w <= 0 || h <= 0) return;
    int r = clamp_radius(radius, w, h);
    if (r < 1) { ugfx_fill_rect(s, x, y, w, h, c); return; }

    ugfx_fill_rect(s, x, y + r, w, h - 2 * r, c);          // the waist
    ugfx_fill_rect(s, x + r, y, w - 2 * r, r, c);          // between the top corners
    ugfx_fill_rect(s, x + r, y + h - r, w - 2 * r, r, c);  // and the bottom ones

    const uint8_t *m = arc_mask(r);
    for (int py = 0; py < r; py++) {
        for (int px = 0; px < r; px++) {
            uint8_t cov = m ? m[py * r + px] : uui_disc_coverage(r, r, px, py);
            if (!cov) continue;
            ugfx_blend_pixel(s, x + px, y + py, c, cov);
            ugfx_blend_pixel(s, x + w - 1 - px, y + py, c, cov);
            ugfx_blend_pixel(s, x + px, y + h - 1 - py, c, cov);
            ugfx_blend_pixel(s, x + w - 1 - px, y + h - 1 - py, c, cov);
        }
    }
}

int uui_row_draw(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t ground, int selected, int hovered) {
    if (!selected && !hovered) return 0;
    const struct ustyle_face *f = ustyle_face(USTYLE_ROW, selected ? USTYLE_CHECKED : UUI_STATE_HOVER);
    if (f) ustyle_draw(s, f, x, y, w, h, ground);
    if (f && selected == UUI_CHOSEN_FOCUSED) uui_row_ring(s, x, y, w, h);
    return f != 0;
}

void uui_row_ring(struct ugfx_surface *s, int x, int y, int w, int h) {
    const struct ustyle_face *f = ustyle_face(USTYLE_ROW, USTYLE_CHECKED) ? ustyle_face(USTYLE_FOCUS, USTYLE_CHECKED) : 0;
    if (f) ustyle_draw(s, f, x, y, w, h, UTHEME_ACCENT);
    else uui_focus_ring(s, x, y, w, h);
}

uint32_t uui_row_hover_bg(uint32_t ground) {
    return ustyle_face(USTYLE_ROW, UUI_STATE_HOVER) ? ground : uui_state_bg(ground, UUI_STATE_HOVER);
}

void uui_select_fill(struct ugfx_surface *s, int x, int y, int w, int h, int focused) {
    if (uui_row_draw(s, x, y, w, h, UTHEME_WHITE, focused ? UUI_CHOSEN_FOCUSED : 1, 0)) return;
    uint32_t edge = focused ? UTHEME_ACCENT : ugfx_blend(UTHEME_WHITE, UTHEME_ACCENT, 130);
    uui_fill_round_rect(s, x, y, w, h, uui_select_radius(0), edge);
    uui_fill_round_rect(s, x + 1, y + 1, w - 2, h - 2, uui_select_radius(1), UTHEME_SELECTION);
}

void uui_band_fill(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t a, uint32_t b) {
    int step = ugfx_px(4);
    for (int i = 0; i < w; i += step)
        ugfx_fill_rect(s, x + i, y, i + step > w ? w - i : step, h, ugfx_blend(a, b, (uint8_t)(i * 255 / w)));
}

void uui_card_frame(struct ugfx_surface *s, int x, int y, int w, int h, int radius, uint32_t edge, uint32_t ground) {
    const struct ustyle_face *f = ustyle_face(USTYLE_GROUP, UUI_STATE_REST);
    if (f) { ustyle_draw(s, f, x, y, w, h, ground); return; }
    uui_fill_round_rect(s, x, y, w, h, radius, edge);
    uui_fill_round_rect(s, x + 1, y + 1, w - 2, h - 2, radius > 1 ? radius - 1 : 0, ground);
}

int uui_well(void) {
    return ustyle_face(USTYLE_LIST, UUI_STATE_REST) ? ustyle_metric(USTYLE_M_FIELD_FRAME, 1) : 0;
}

void uui_well_take(uint8_t *well, int *x, int *y, int *w, int *h) {
    int in = uui_well();
    if (*w <= 2 * in || *h <= 2 * in) in = 0;
    *well = (uint8_t)in;
    *x += in; *y += in; *w -= 2 * in; *h -= 2 * in;
}

void uui_well_draw(struct ugfx_surface *s, int well, int x, int y, int w, int h) {
    const struct ustyle_face *f = well ? ustyle_face(USTYLE_LIST, UUI_STATE_REST) : 0;
    if (f) ustyle_draw(s, f, x - well, y - well, w + 2 * well, h + 2 * well, UTHEME_WHITE);
}

int uui_tool_draw(struct ugfx_surface *s, int x, int y, int w, int h, enum uui_state st, int on, uint32_t ground,
                  uint32_t *ink, int *nudge) {
    if (!ustyle_face(USTYLE_TOOL, USTYLE_CHECKED)) return 0;
    const struct ustyle_face *f = ustyle_face(USTYLE_TOOL, (on ? USTYLE_CHECKED : 0u) | (unsigned)st);
    if (!f) return 1;
    ustyle_draw(s, f, x, y, w, h, ground);
    *ink = UUI_COLOR(f->text, *ink);
    *nudge = f->nudge;
    return 1;
}

void uui_thumb_size(int sz, int *w, int *h) {
    int themed = ustyle_face(USTYLE_SLIDER_THUMB, UUI_STATE_REST) != 0;
    *w = themed ? ustyle_metric(USTYLE_M_SLIDER_W, sz) : sz;
    *h = themed ? ustyle_metric(USTYLE_M_SLIDER_H, sz) : sz;
}

int uui_slide_draw(struct ugfx_surface *s, int x0, int x1, int cx, int y, enum uui_state st) {
    const struct ustyle_face *thumb = ustyle_face(USTYLE_SLIDER_THUMB, st), *track = ustyle_face(USTYLE_SLIDER_TRACK, st);
    if (!thumb || !track) return 0;
    int w, h, th = 4;
    uui_thumb_size(0, &w, &h);
    // A third down the thumb, whose foot points at the ticks: Windows' place.
    ustyle_draw(s, track, x0, y + h / 3, x1 - x0, th, UTHEME_PANEL_BG);
    ustyle_draw(s, thumb, cx - w / 2, y, w, h, UTHEME_BUTTON_BG);
    return 1;
}

void uui_knob(struct ugfx_surface *s, int cx, int cy, int sz, uint32_t c, enum uui_state state) {
    int r = uui_control_radius(0) ? UUI_CAPSULE : 0;
    int x = cx - sz / 2, y = cy - sz / 2;
    int live = state == UUI_STATE_HOVER || state == UUI_STATE_PRESSED;
    int d = sz * (live ? 11 : 9) / 16;
    if ((d ^ sz) & 1) d++;                  // the same parity, or the core sits off centre
    uui_fill_round_rect(s, x, y, sz, sz, r, ugfx_blend(UTHEME_WHITE, UTHEME_BORDER, 140));
    uui_fill_round_rect(s, x + 1, y + 1, sz - 2, sz - 2, r, UTHEME_WHITE);
    uui_fill_round_rect(s, x + (sz - d) / 2, y + (sz - d) / 2, d, d, r, uui_state_bg(c, state));
}

void uui_blit_round_rect(struct ugfx_surface *s, int x, int y, int w, int h,
                         int radius, const uint32_t *px, int stride) {
    if (w <= 0 || h <= 0) return;
    int r = clamp_radius(radius, w, h);
    if (r < 1) { ugfx_blit(s, x, y, w, h, px, stride); return; }
    ugfx_blit(s, x, y + r, w, h - 2 * r, px + (size_t)r * (size_t)stride, stride);
    ugfx_blit(s, x + r, y, w - 2 * r, r, px + r, stride);
    ugfx_blit(s, x + r, y + h - r, w - 2 * r, r, px + (size_t)(h - r) * (size_t)stride + r, stride);
    for (int q = 0; q < 4; q++)
        for (int py = 0; py < r; py++)
            for (int qx = 0; qx < r; qx++) {
                uint8_t cov = uui_arc_coverage(r, qx, py);
                if (!cov) continue;
                int ix = (q & 1) ? w - 1 - qx : qx, iy = (q & 2) ? h - 1 - py : py;
                ugfx_blend_pixel(s, x + ix, y + iy, px[(size_t)iy * (size_t)stride + ix], cov);
            }
}

// A one-pixel OUTLINE of the same shape: the straight runs, then each
// corner as the ring between the outer disc and the one a pixel inside
// it, so it lies exactly on the edge uui_fill_round_rect() draws.
void uui_stroke_round_rect(struct ugfx_surface *s, int x, int y, int w, int h,
                           int radius, uint32_t c) {
    if (w <= 0 || h <= 0) return;
    int r = clamp_radius(radius, w, h);
    if (r < 1) { ugfx_draw_rect(s, x, y, w, h, c); return; }
    ugfx_fill_rect(s, x + r, y, w - 2 * r, 1, c);
    ugfx_fill_rect(s, x + r, y + h - 1, w - 2 * r, 1, c);
    ugfx_fill_rect(s, x, y + r, 1, h - 2 * r, c);
    ugfx_fill_rect(s, x + w - 1, y + r, 1, h - 2 * r, c);
    for (int q = 0; q < 4; q++) {
        for (int py = 0; py < r; py++) {
            for (int px = 0; px < r; px++) {
                int out = uui_arc_coverage(r, px, py);
                int in = (px > 0 && py > 0 && r > 1) ? uui_arc_coverage(r - 1, px - 1, py - 1) : 0;
                int cov = out - in;
                if (cov <= 0) continue;
                int sx = (q & 1) ? x + w - 1 - px : x + px;
                int sy = (q & 2) ? y + h - 1 - py : y + py;
                ugfx_blend_pixel(s, sx, sy, c, (uint8_t)cov);
            }
        }
    }
}

int uui_control_radius(int in) {
    int r = utheme_radius(UTHEME_R_CONTROL) - in;
    return r > 0 ? r : 0;
}

void uui_control_frame(struct ugfx_surface *s, int x, int y, int w, int h,
                       uint32_t fill, uint32_t border) {
    int r = uui_control_radius(0);
    if (r <= 0) {
        ugfx_fill_rect(s, x, y, w, h, fill);
        ugfx_draw_rect(s, x, y, w, h, border);
        return;
    }
    uui_fill_round_rect(s, x, y, w, h, r, border);
    uui_fill_round_rect(s, x + 1, y + 1, w - 2, h - 2, uui_control_radius(1), fill);
}

void uui_field_frame(struct ugfx_surface *s, int x, int y, int w, int h,
                     uint32_t fill, uint32_t border, int disabled) {
    const struct ustyle_face *f = ustyle_face(USTYLE_FIELD, disabled ? UUI_STATE_DISABLED : UUI_STATE_REST);
    if (f) ustyle_draw(s, f, x, y, w, h, fill);
    else uui_control_frame(s, x, y, w, h, fill, border);
}

uint32_t uui_field_bg(uint32_t bg, int disabled) {
    if (!disabled) return bg;
    // A theme's disabled field is the page's colour (Windows'), not a wash.
    return ustyle_face(USTYLE_FIELD, UUI_STATE_DISABLED) ? UTHEME_PANEL_BG : uui_state_bg(bg, UUI_STATE_DISABLED);
}

int uui_select_radius(int in) {
    int r = utheme_radius(UTHEME_R_SELECTION) - in;
    return r > 0 ? r : 0;
}
