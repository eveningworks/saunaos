// See ui/uui_segmented.h.
#include "ui/uui_segmented.h"
#include "ui/uui_widget.h"
#include "ui/uui_describe.h"
#include "ui/utheme.h"
#include "ui/ustyle.h"
#include "keyboard.h" // KEY_* codes, as delivered by WIN_EV_KEY

static int count_of(const struct uui_segmented *sg) {
    return sg->count < UUI_SEGMENTED_MAX ? sg->count : UUI_SEGMENTED_MAX;
}

static int chip_px(void) { return ugfx_char_h() - 2; }
static int has_chip(const struct uui_segmented *sg, int i) {
    return sg->chips && sg->chips[i] != UUI_SEG_NONE;
}

// A theme may draw the segments as buttons side by side, the chosen one held
// down and its label bold -- so a label is measured bold there.
static int themed(void) { return ustyle_face(USTYLE_SEGMENT, UUI_STATE_REST) && ustyle_face(USTYLE_SEGMENT, USTYLE_CHECKED); }

static int label_w(const struct uui_segmented *sg, int i) {
    const struct ugfx_font *was = themed() ? ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD)) : 0;
    int w = sg->options[i] ? ugfx_text_width(sg->options[i]) : 0;
    if (was) ugfx_set_font(was);
    if (has_chip(sg, i)) w += chip_px() + ugfx_char_w() / 2;
    return w + 2 * UUI_PAD_X;
}

static int seg_w(const struct uui_segmented *sg) {
    int widest = 0;
    for (int i = 0; i < count_of(sg); i++)
        if (label_w(sg, i) > widest) widest = label_w(sg, i);
    return widest;
}

// Segment i's left edge from the control's, and its width -- the one
// place `snug` is decided, so hit test, paint and describe agree.
static int seg_x(const struct uui_segmented *sg, int i) {
    if (!sg->snug) return i * seg_w(sg);
    int x = 0;
    for (int k = 0; k < i; k++) x += label_w(sg, k);
    return x;
}
static int seg_wi(const struct uui_segmented *sg, int i) {
    return sg->snug ? label_w(sg, i) : seg_w(sg);
}

// The chip: the colour in a framed rounded square, or a checkerboard.
static void draw_chip(struct ugfx_surface *s, int x, int y, uint32_t c, uint32_t edge) {
    int n = chip_px(), r = uui_control_radius(2);
    uui_fill_round_rect(s, x, y, n, n, r, edge);
    if (c == UUI_SEG_CHECKER) {
        int q = n / 2;
        uui_fill_round_rect(s, x + 1, y + 1, n - 2, n - 2, r > 1 ? r - 1 : 0, 0xFFFFFF);
        ugfx_fill_rect(s, x + 1, y + 1, q - 1, q - 1, 0xC8C8C8);
        ugfx_fill_rect(s, x + q, y + q, n - q - 1, n - q - 1, 0xC8C8C8);
    } else {
        uui_fill_round_rect(s, x + 1, y + 1, n - 2, n - 2, r > 1 ? r - 1 : 0, c & 0xFFFFFF);
    }
}

void uui_segmented_init(struct uui_segmented *sg, const char *const *options,
                        int count, int selected) {
    *sg = (struct uui_segmented){ .options = options, .count = count,
                                  .selected = selected, .hovered = -1, .armed = -1,
                                  .bg = UUI_COLOR_UNSET, .fg = UUI_COLOR_UNSET };
}

void uui_segmented_natural_size(const struct uui_segmented *sg, int *out_w, int *out_h) {
    *out_w = seg_x(sg, count_of(sg));
    *out_h = utheme_control_h();
}

void uui_segmented_set_geometry(struct uui_segmented *sg, int x, int y) {
    sg->x = x;
    sg->y = y;
    uui_segmented_natural_size(sg, &sg->w, &sg->h);
}

int uui_segmented_at(const struct uui_segmented *sg, int cx, int cy) {
    if (!uui_hit(sg->x, sg->y, sg->w, sg->h, cx, cy)) return -1;
    for (int i = 0; i < count_of(sg); i++)
        if (cx - sg->x < seg_x(sg, i) + seg_wi(sg, i)) return i;
    return -1;
}

static void draw_buttons(struct ugfx_surface *s, const struct uui_segmented *sg, uint32_t fg) {
    for (int i = 0; i < count_of(sg); i++) {
        int x = sg->x + seg_x(sg, i), w = seg_wi(sg, i), on = i == sg->selected;
        enum uui_state st = sg->disabled ? UUI_STATE_DISABLED : i == sg->armed ? UUI_STATE_PRESSED
                          : i == sg->hovered ? UUI_STATE_HOVER : UUI_STATE_REST;
        const struct ustyle_face *f = ustyle_face(USTYLE_SEGMENT, (on ? USTYLE_CHECKED : 0u) | (unsigned)st);
        if (!f) continue;
        ustyle_draw(s, f, x, sg->y, w, sg->h, UTHEME_BUTTON_BG);
        const struct ugfx_font *was = on ? ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD)) : 0;
        const char *t = sg->options[i] ? sg->options[i] : "";
        int cw = has_chip(sg, i) ? chip_px() + ugfx_char_w() / 2 : 0;
        int tx = x + (w - ugfx_text_width(t) - cw) / 2;
        if (tx < x + 2) tx = x + 2;
        if (cw) draw_chip(s, tx + f->nudge, sg->y + (sg->h - chip_px()) / 2 + f->nudge, sg->chips[i], fg);
        ustyle_draw_text(s, f, tx + cw + f->nudge, sg->y + (sg->h - ugfx_char_h()) / 2 + f->nudge, x + w - 2 - tx - cw, t, fg);
        if (was) ugfx_set_font(was);
        int in = ustyle_metric(USTYLE_M_FOCUS_IN, 3);
        if (on && sg->focused && !sg->disabled) uui_focus_ring(s, x + in, sg->y + in, w - 2 * in, sg->h - 2 * in);
    }
}

void uui_segmented_draw(struct ugfx_surface *s, const struct uui_segmented *sg) {
    uint32_t fg = UUI_COLOR(sg->fg, UTHEME_TEXT);
    if (themed()) { draw_buttons(s, sg, fg); return; }
    uint32_t face = UTHEME_WHITE;
    uint32_t edge = uui_state_bg(fg, UUI_STATE_DISABLED);
    // DISABLED, THE CHOICE STILL SHOWS: the chosen segment keeps a grey
    // fill a step off the face and a label between that and the text --
    // it was filled AND lettered in `edge`, a blank box (settings_test).
    uint32_t off_bg = uui_state_bg(face, UUI_STATE_PRESSED);
    uint32_t off_fg = ugfx_blend(face, fg, 150);
    if (sg->disabled) fg = edge;
    int n = count_of(sg);

    // The outer capsule-ish frame, then each face inset by the 1px edge
    // so neighbours share one divider line.
    uui_fill_round_rect(s, sg->x, sg->y, sg->w, sg->h, uui_control_radius(0), edge);
    uui_fill_round_rect(s, sg->x + 1, sg->y + 1, sg->w - 2, sg->h - 2, uui_control_radius(1), face);
    for (int i = 0; i < n; i++) {
        int x = sg->x + seg_x(sg, i), sw = seg_wi(sg, i);
        int chosen = i == sg->selected;
        uint32_t bg = chosen ? (sg->disabled ? off_bg : UTHEME_ACCENT) : face;
        if (!sg->disabled && !chosen) {
            if (i == sg->armed) bg = uui_state_bg(face, UUI_STATE_PRESSED);
            else if (i == sg->hovered) bg = uui_state_bg(face, UUI_STATE_HOVER);
        }
        if (bg != face) {
            // An END segment rounds its OUTER corners only: a rounded
            // fill, then its inner half squared off again.
            int l = i == 0, r = i == n - 1, fy = sg->y + 1, fh = sg->h - 2;
            if (l || r) {
                uui_fill_round_rect(s, x + l, fy, sw - l - r, fh, uui_control_radius(1), bg);
                if (l && !r) ugfx_fill_rect(s, x + sw / 2, fy, sw - sw / 2, fh, bg);
                if (r && !l) ugfx_fill_rect(s, x, fy, sw / 2, fh, bg);
            } else {
                ugfx_fill_rect(s, x, fy, sw, fh, bg);
            }
        }
        if (i > 0 && !chosen && i - 1 != sg->selected)
            ugfx_fill_rect(s, x, sg->y + 4, 1, sg->h - 8, edge);
        const char *t = sg->options[i] ? sg->options[i] : "";
        int tw = ugfx_text_width(t);
        int cw = has_chip(sg, i) ? chip_px() + ugfx_char_w() / 2 : 0;
        int tx = x + (sw - tw - cw) / 2;
        if (tx < x + 2) tx = x + 2;
        if (cw) {
            draw_chip(s, tx, sg->y + (sg->h - chip_px()) / 2, sg->chips[i], edge);
            tx += cw;
        }
        ugfx_draw_string_clipped(s, tx, sg->y + (sg->h - ugfx_char_h()) / 2, sw - 4, t,
                                 !chosen ? fg : sg->disabled ? off_fg : UTHEME_ACCENT_TEXT, bg);
    }
    // Round the WHOLE control, outside it: the chosen segment is
    // accent-filled, so a ring on it would not show (focusring_uitest.c).
    if (sg->focused && !sg->disabled)
        uui_focus_ring(s, sg->x - 2, sg->y - 2, sg->w + 4, sg->h + 4);
}

// --- ops ----------------------------------------------------------------

static void op_natural(const void *w, int *ow, int *oh) { uui_segmented_natural_size(w, ow, oh); }
static void op_geometry(void *w, int x, int y, int width, int height) {
    (void)width;                 // its width is its own
    struct uui_segmented *sg = w;
    uui_segmented_set_geometry(sg, x, y);
    if (height > 0) sg->h = height;   // a bar's is lower than a control's (utheme_bar_h())
}
static void op_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_segmented *sg = w;
    *x = sg->x; *y = sg->y; *ow = sg->w; *oh = sg->h;
}
static void op_draw(struct ugfx_surface *s, const void *w) { uui_segmented_draw(s, w); }
static int op_hit(const void *w, int cx, int cy) { return uui_segmented_at(w, cx, cy) >= 0; }

static int op_press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_segmented *sg = w;
    if (sg->disabled) return 0;
    sg->armed = uui_segmented_at(sg, cx, cy);
    return sg->armed >= 0;
}
static int op_motion(void *w, int cx, int cy, unsigned buttons) {
    (void)buttons;
    struct uui_segmented *sg = w;
    int h = sg->disabled ? -1 : uui_segmented_at(sg, cx, cy);
    if (h == sg->hovered) return 0;
    sg->hovered = h;
    return 1;
}
// Chosen only if released over the segment that was pressed -- dragging
// off cancels, as it does a button.
static int op_release(void *w, int cx, int cy) {
    struct uui_segmented *sg = w;
    int at = uui_segmented_at(sg, cx, cy);
    if (sg->armed >= 0 && at == sg->armed) sg->selected = at;
    sg->armed = -1;
    return 1;
}
static int op_key(void *w, int key, unsigned mods) {
    (void)mods;
    struct uui_segmented *sg = w;
    int n = count_of(sg), to = sg->selected;
    if (sg->disabled || n <= 0) return 0;
    switch (key) {
    case KEY_ARROW_LEFT:  to = to > 0 ? to - 1 : 0; break;
    case KEY_ARROW_RIGHT: to = to < n - 1 ? to + 1 : n - 1; break;
    case KEY_HOME:        to = 0; break;
    case KEY_END:         to = n - 1; break;
    default:              return 0;
    }
    if (to < 0) to = 0;
    sg->selected = to;
    return 1;
}
static void op_set_focused(void *w, int f) { ((struct uui_segmented *)w)->focused = f; }
static int op_accepts_focus(const void *w) {
    const struct uui_segmented *sg = w;
    return !sg->disabled && sg->count > 0;
}
static void op_describe(const void *w, const struct uui_describe *d) {
    const struct uui_segmented *sg = w;
    for (int i = 0; i < count_of(sg); i++)
        uui_describe_rect_i(d, "slot", i, sg->x + seg_x(sg, i), sg->y, seg_wi(sg, i), sg->h);
    uui_describe_int(d, "selected", sg->selected);
}

const struct uui_widget_ops uui_segmented_ops = {
    .natural_size = op_natural,
    .one_line     = 1,
    .set_geometry = op_geometry,
    .bounds       = op_bounds,
    .draw         = op_draw,
    .hit          = op_hit,
    .press        = op_press,
    .motion       = op_motion,
    .release      = op_release,
    .key          = op_key,
    .set_focused  = op_set_focused,
    .accepts_focus = op_accepts_focus,
    .describe     = op_describe,
};
