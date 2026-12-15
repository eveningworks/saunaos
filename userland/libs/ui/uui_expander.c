// See ui/uui_expander.h.
#include "ui/uui_expander.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "keyboard.h" // KEY_* codes, as delivered by WIN_EV_KEY

static int pad_x(void) { return ugfx_char_w(); }
static int pad_y(void) { return ugfx_char_h() / 2 + 2; }
static int line_h(void) { return ugfx_char_h() + 2; }
static int has_sub(const struct uui_expander *e) { return e->subtitle && e->subtitle[0]; }

void uui_expander_init(struct uui_expander *e, const char *title, const char *subtitle,
                       int open) {
    *e = (struct uui_expander){ .title = title, .subtitle = subtitle, .open = open };
}

static void natural(const void *w, int *ow, int *oh) {
    const struct uui_expander *e = w;
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int tw = ugfx_text_width(e->title ? e->title : "");
    ugfx_set_font(was);
    *ow = 2 * pad_x() + tw + 2 * ugfx_char_h();
    *oh = 2 * pad_y() + line_h() * (has_sub(e) ? 2 : 1);
}

static void geometry(void *w, int x, int y, int width, int height) {
    struct uui_expander *e = w;
    e->x = x; e->y = y; e->w = width; e->h = height;
}

static void bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_expander *e = w;
    *x = e->x; *y = e->y; *ow = e->w; *oh = e->h;
}

static void draw(struct ugfx_surface *s, const void *w) {
    const struct uui_expander *e = w;
    if (e->w <= 2 || e->h <= 2) return;
    uint32_t card = UTHEME_WHITE, fg = UTHEME_TEXT;
    uint32_t dim = uui_state_bg(fg, UUI_STATE_DISABLED);
    if (!e->disabled && (e->armed || e->hovered))
        card = uui_state_bg(card, e->armed ? UUI_STATE_PRESSED : UUI_STATE_HOVER);
    int r = 2 * uui_control_radius(0);   // a card, as uui_setting_row's
    uui_fill_round_rect(s, e->x, e->y, e->w, e->h, r, UTHEME_SEPARATOR);
    uui_fill_round_rect(s, e->x + 1, e->y + 1, e->w - 2, e->h - 2, r > 1 ? r - 1 : 0, card);
    int cw = 2 * ugfx_char_h();
    int tx = e->x + pad_x(), tw = e->w - 2 * pad_x() - cw;
    int ty = e->y + (e->h - line_h() * (has_sub(e) ? 2 : 1)) / 2;
    if (tw > 0) {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
        ugfx_draw_string_clipped(s, tx, ty, tw, e->title ? e->title : "",
                                 e->disabled ? dim : fg, card);
        ugfx_set_font(was);
        if (has_sub(e))
            ugfx_draw_string_clipped(s, tx, ty + line_h(), tw, e->subtitle, dim, card);
    }
    uui_draw_chevron(s, e->x + e->w - pad_x() - ugfx_char_h() / 2, e->y + e->h / 2,
                     ugfx_char_h() / 2, e->open, e->disabled ? dim : fg);
    if (e->focused && !e->disabled) uui_focus_ring(s, e->x, e->y, e->w, e->h);
}

static int hit(const void *w, int cx, int cy) {
    const struct uui_expander *e = w;
    return uui_hit(e->x, e->y, e->w, e->h, cx, cy);
}

static int press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_expander *e = w;
    if (e->disabled || !hit(e, cx, cy)) return 0;
    e->armed = 1;
    return 1;
}

static int motion(void *w, int cx, int cy, unsigned buttons) {
    (void)buttons;
    struct uui_expander *e = w;
    int h = !e->disabled && hit(e, cx, cy);
    if (h == e->hovered) return 0;
    e->hovered = h;
    return 1;
}

// Toggled only when released over the row that was pressed.
static int release(void *w, int cx, int cy) {
    struct uui_expander *e = w;
    if (e->armed && hit(e, cx, cy)) e->open = !e->open;
    e->armed = 0;
    return 1;
}

static int key(void *w, int k, unsigned mods) {
    (void)mods;
    struct uui_expander *e = w;
    if (e->disabled) return 0;
    if (k == ' ' || k == '\n' || k == '\r') { e->open = !e->open; return 1; }
    if (k == KEY_ARROW_RIGHT && !e->open) { e->open = 1; return 1; }
    if (k == KEY_ARROW_LEFT && e->open) { e->open = 0; return 1; }
    return 0;
}

static void set_focused(void *w, int f) { ((struct uui_expander *)w)->focused = f; }
static int accepts_focus(const void *w) { return !((const struct uui_expander *)w)->disabled; }

const struct uui_widget_ops uui_expander_ops = {
    .natural_size  = natural,
    .set_geometry  = geometry,
    .bounds        = bounds,
    .draw          = draw,
    .hit           = hit,
    .press         = press,
    .motion        = motion,
    .release       = release,
    .key           = key,
    .set_focused   = set_focused,
    .accepts_focus = accepts_focus,
};
