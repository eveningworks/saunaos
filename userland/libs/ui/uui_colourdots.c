// See ui/uui_colourdots.h.
#include "ui/uui_colourdots.h"
#include "ui/uui_widget.h"
#include "ui/uui_describe.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "keyboard.h" // KEY_* codes, as delivered by WIN_EV_KEY

// A dot is a line of text tall; the ring around the chosen one sits a gap
// outside it, inside the control's height.
static int dot_px(void) { return ugfx_char_h(); }
static int ring_gap(void) { return ugfx_px(3); }
static int ring_w(void) { return ugfx_px(2); }

// One choice's width: the ring's diameter, a gap, its name.
static int item_w(const struct uui_colourdots *cd, int i) {
    const char *t = cd->labels && cd->labels[i] ? cd->labels[i] : "";
    return dot_px() + 2 * (ring_gap() + ring_w()) + ugfx_char_w() / 2 + ugfx_text_width(t);
}
static int spacing(void) { return ugfx_char_w() * 2; }

static int item_x(const struct uui_colourdots *cd, int i) {
    int x = 0;
    for (int k = 0; k < i; k++) x += item_w(cd, k) + spacing();
    return x;
}

void uui_colourdots_init(struct uui_colourdots *cd, const char *const *labels,
                         const uint32_t *colours, int count, int selected) {
    *cd = (struct uui_colourdots){ .labels = labels, .colours = colours, .count = count,
                                   .selected = selected, .hovered = -1, .armed = -1,
                                   .bg = UUI_COLOR_UNSET, .fg = UUI_COLOR_UNSET };
}

void uui_colourdots_natural_size(const struct uui_colourdots *cd, int *out_w, int *out_h) {
    *out_w = cd->count > 0 ? item_x(cd, cd->count - 1) + item_w(cd, cd->count - 1) : 0;
    *out_h = dot_px() + 2 * (ring_gap() + ring_w());
}

void uui_colourdots_set_geometry(struct uui_colourdots *cd, int x, int y) {
    cd->x = x;
    cd->y = y;
    uui_colourdots_natural_size(cd, &cd->w, &cd->h);
}

int uui_colourdots_at(const struct uui_colourdots *cd, int cx, int cy) {
    if (!uui_hit(cd->x, cd->y, cd->w, cd->h, cx, cy)) return -1;
    for (int i = 0; i < cd->count; i++) {
        int x = cd->x + item_x(cd, i);
        if (cx >= x && cx < x + item_w(cd, i)) return i;
    }
    return -1;   // between two
}

void uui_colourdots_draw(struct ugfx_surface *s, const struct uui_colourdots *cd) {
    uint32_t bg = UUI_COLOR(cd->bg, UTHEME_WHITE);
    uint32_t fg = UUI_COLOR(cd->fg, UTHEME_TEXT);
    uint32_t off = uui_state_bg(fg, UUI_STATE_DISABLED);
    int ring = dot_px() + 2 * (ring_gap() + ring_w());
    for (int i = 0; i < cd->count; i++) {
        int x = cd->x + item_x(cd, i), y = cd->y;
        uint32_t c = cd->colours ? cd->colours[i] & 0xFFFFFF : off;
        if (cd->disabled) c = ugfx_blend(bg, c, 110);
        // THE RING: the accent round the chosen one, the outline grey round
        // a hovered or pressed one, cut from `bg` so the dot stands apart.
        uint32_t rc = 0;
        if (i == cd->selected) rc = cd->disabled ? off : UTHEME_ACCENT;
        else if (!cd->disabled && (i == cd->armed || i == cd->hovered)) rc = UTHEME_OUTLINE;
        if (rc) {
            uui_fill_round_rect(s, x, y, ring, ring, UUI_CAPSULE, rc);
            uui_fill_round_rect(s, x + ring_w(), y + ring_w(), ring - 2 * ring_w(), ring - 2 * ring_w(),
                                UUI_CAPSULE, bg);
        }
        int d = ring_gap() + ring_w();
        // A hairline edge, so a colour close to `bg` still reads as a dot.
        uui_fill_round_rect(s, x + d, y + d, dot_px(), dot_px(), UUI_CAPSULE, ugfx_blend(c, fg, 40));
        uui_fill_round_rect(s, x + d + 1, y + d + 1, dot_px() - 2, dot_px() - 2, UUI_CAPSULE, c);
        const char *t = cd->labels && cd->labels[i] ? cd->labels[i] : "";
        int tx = x + ring + ugfx_char_w() / 2;
        ugfx_draw_string_clipped(s, tx, y + (cd->h - ugfx_char_h()) / 2, item_w(cd, i) - (tx - x), t,
                                 cd->disabled ? off : fg, bg);
    }
    if (cd->focused && !cd->disabled)
        uui_focus_ring(s, cd->x - 2, cd->y - 2, cd->w + 4, cd->h + 4);
}

// --- ops ----------------------------------------------------------------

static void op_natural(const void *w, int *ow, int *oh) { uui_colourdots_natural_size(w, ow, oh); }
static void op_geometry(void *w, int x, int y, int width, int height) {
    (void)width; (void)height;   // its size is its own
    uui_colourdots_set_geometry(w, x, y);
}
static void op_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_colourdots *cd = w;
    *x = cd->x; *y = cd->y; *ow = cd->w; *oh = cd->h;
}
static void op_draw(struct ugfx_surface *s, const void *w) { uui_colourdots_draw(s, w); }
static int op_hit(const void *w, int cx, int cy) { return uui_colourdots_at(w, cx, cy) >= 0; }

static int op_press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_colourdots *cd = w;
    if (cd->disabled) return 0;
    cd->armed = uui_colourdots_at(cd, cx, cy);
    return cd->armed >= 0;
}
static int op_motion(void *w, int cx, int cy, unsigned buttons) {
    (void)buttons;
    struct uui_colourdots *cd = w;
    int h = cd->disabled ? -1 : uui_colourdots_at(cd, cx, cy);
    if (h == cd->hovered) return 0;
    cd->hovered = h;
    return 1;
}
// Chosen only if released over the one that was pressed -- dragging off
// cancels, as it does a button.
static int op_release(void *w, int cx, int cy) {
    struct uui_colourdots *cd = w;
    int at = uui_colourdots_at(cd, cx, cy);
    if (cd->armed >= 0 && at == cd->armed) cd->selected = at;
    cd->armed = -1;
    return 1;
}
static int op_key(void *w, int key, unsigned mods) {
    (void)mods;
    struct uui_colourdots *cd = w;
    int n = cd->count, to = cd->selected;
    if (cd->disabled || n <= 0) return 0;
    switch (key) {
    case KEY_ARROW_LEFT:  to = to > 0 ? to - 1 : 0; break;
    case KEY_ARROW_RIGHT: to = to < n - 1 ? to + 1 : n - 1; break;
    case KEY_HOME:        to = 0; break;
    case KEY_END:         to = n - 1; break;
    default:              return 0;
    }
    if (to < 0) to = 0;
    cd->selected = to;
    return 1;
}
static void op_set_focused(void *w, int f) { ((struct uui_colourdots *)w)->focused = f; }
static int op_accepts_focus(const void *w) {
    const struct uui_colourdots *cd = w;
    return !cd->disabled && cd->count > 0;
}
static void op_describe(const void *w, const struct uui_describe *d) {
    const struct uui_colourdots *cd = w;
    for (int i = 0; i < cd->count; i++)
        uui_describe_rect_i(d, "slot", i, cd->x + item_x(cd, i), cd->y, item_w(cd, i), cd->h);
    uui_describe_int(d, "selected", cd->selected);
}

const struct uui_widget_ops uui_colourdots_ops = {
    .natural_size = op_natural,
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
