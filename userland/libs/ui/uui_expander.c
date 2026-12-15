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
    uui_expander_set_body(e, 0, 0);
}

void uui_expander_set_body(struct uui_expander *e, struct uui_item *items, int count) {
    // ONE PIXEL between rows, the hairline's, as uui_section's body.
    e->body = (struct uui_layout){ .dir = UUI_COLUMN, .items = items, .count = count,
                                   .gap = 1, .gap_unit = UUI_PX };
    e->kid = (struct uui_item){ .ops = &uui_layout_ops, .widget = &e->body,
                                .flags = UUI_FILL_W };
}

static int shows_body(const struct uui_expander *e) { return e->open && e->body.count > 0; }
static int header_h(const struct uui_expander *e) {
    return 2 * pad_y() + line_h() * (has_sub(e) ? 2 : 1);
}

static void natural(const void *w, int *ow, int *oh) {
    const struct uui_expander *e = w;
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int tw = ugfx_text_width(e->title ? e->title : "");
    ugfx_set_font(was);
    *ow = 2 * pad_x() + tw + 2 * ugfx_char_h();
    *oh = header_h(e);
    if (shows_body(e)) {
        int bw = 0, bh = 0;
        // Through the ops, which mark the body NESTED (uui_section.c).
        uui_layout_ops.natural_size((void *)&e->body, &bw, &bh);
        if (bw + 2 > *ow) *ow = bw + 2;
        *oh += 1 + bh + 1;   // the hairline, the rows, the card's bottom edge
    }
}

static void geometry(void *w, int x, int y, int width, int height) {
    struct uui_expander *e = w;
    e->x = x; e->y = y; e->w = width; e->h = height;
    e->head_h = shows_body(e) ? header_h(e) : height;
    if (shows_body(e)) {
        int by = y + e->head_h + 1;
        uui_layout_ops.set_geometry(&e->body, x + 1, by, width - 2, y + height - by - 1);
    }
}

static struct uui_item *children(void *w, int *n) {
    struct uui_expander *e = w;
    if (!shows_body(e)) { *n = 0; return NULL; }
    *n = 1;
    return &e->kid;
}

// Only the header toggles; the rows under it are the router's.
static int in_header(const struct uui_expander *e, int cx, int cy) {
    return uui_hit(e->x, e->y, e->w, e->head_h, cx, cy);
}

static void bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_expander *e = w;
    *x = e->x; *y = e->y; *ow = e->w; *oh = e->h;
}

// The card, the header's words and chevron, and a hairline under the
// header and between each two shown rows -- under the rows, which the
// router paints next. Also the plain `draw` while there are no rows.
static void paint(struct ugfx_surface *s, void *w) {
    const struct uui_expander *e = w;
    if (e->w <= 2 || e->h <= 2) return;
    uint32_t card = UTHEME_WHITE, fg = UTHEME_TEXT;
    uint32_t dim = uui_state_bg(fg, UUI_STATE_DISABLED);
    int r = 2 * uui_control_radius(0);   // a card, as uui_setting_row's
    uui_fill_round_rect(s, e->x, e->y, e->w, e->h, r, UTHEME_SEPARATOR);
    uui_fill_round_rect(s, e->x + 1, e->y + 1, e->w - 2, e->h - 2, r > 1 ? r - 1 : 0, card);
    int hh = e->head_h > 0 ? e->head_h : e->h;
    uint32_t head = card;
    if (!e->disabled && (e->armed || e->hovered)) {
        // The header alone lights; its top corners follow the card's.
        head = uui_state_bg(card, e->armed ? UUI_STATE_PRESSED : UUI_STATE_HOVER);
        if (shows_body(e)) {
            uui_fill_round_rect(s, e->x + 1, e->y + 1, e->w - 2, hh - 1, r > 1 ? r - 1 : 0, head);
            ugfx_fill_rect(s, e->x + 1, e->y + hh - r, e->w - 2, r, head);   // square bottom
        } else {
            uui_fill_round_rect(s, e->x + 1, e->y + 1, e->w - 2, e->h - 2, r > 1 ? r - 1 : 0, head);
        }
    }
    card = head;
    int cw = 2 * ugfx_char_h();
    int tx = e->x + pad_x(), tw = e->w - 2 * pad_x() - cw;
    int ty = e->y + (hh - line_h() * (has_sub(e) ? 2 : 1)) / 2;
    if (tw > 0) {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
        ugfx_draw_string_clipped(s, tx, ty, tw, e->title ? e->title : "",
                                 e->disabled ? dim : fg, card);
        ugfx_set_font(was);
        if (has_sub(e))
            ugfx_draw_string_clipped(s, tx, ty + line_h(), tw, e->subtitle, dim, card);
    }
    int chx = e->x + e->w - pad_x() - ugfx_char_h() / 2, chy = e->y + hh / 2;
    if (e->open) uui_draw_chevron_up(s, chx, chy, ugfx_char_h() / 2, e->disabled ? dim : fg);
    else         uui_draw_chevron(s, chx, chy, ugfx_char_h() / 2, 1, e->disabled ? dim : fg);
    if (shows_body(e)) {
        ugfx_fill_rect(s, e->x + 1, e->y + hh, e->w - 2, 1, UTHEME_SEPARATOR);
        int inset = ugfx_char_w(), first = 1;
        for (int i = 0; i < e->body.count; i++) {
            const struct uui_item *it = &e->body.items[i];
            if (it->hidden || !it->ops || !it->ops->bounds) continue;
            int ix, iy, iw, ih;
            it->ops->bounds(it->widget, &ix, &iy, &iw, &ih);
            if (!first) ugfx_fill_rect(s, e->x + inset, iy - 1, e->w - 2 * inset, 1, UTHEME_SEPARATOR);
            first = 0;
        }
    }
    if (e->focused && !e->disabled) uui_focus_ring(s, e->x, e->y, e->w, hh);
}

static void draw(struct ugfx_surface *s, const void *w) { paint(s, (void *)w); }

static int hit(const void *w, int cx, int cy) {
    const struct uui_expander *e = w;
    return uui_hit(e->x, e->y, e->w, e->h, cx, cy);
}

static int press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_expander *e = w;
    if (e->disabled || !in_header(e, cx, cy)) return 0;
    e->armed = 1;
    return 1;
}

static int motion(void *w, int cx, int cy, unsigned buttons) {
    (void)buttons;
    struct uui_expander *e = w;
    int h = !e->disabled && in_header(e, cx, cy);
    if (h == e->hovered) return 0;
    e->hovered = h;
    return 1;
}

// Toggled only when released over the row that was pressed.
static int release(void *w, int cx, int cy) {
    struct uui_expander *e = w;
    if (e->armed && in_header(e, cx, cy)) e->open = !e->open;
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
    .children      = children,
    .children_begin = paint,
    .hit           = hit,
    .press         = press,
    .motion        = motion,
    .release       = release,
    .key           = key,
    .set_focused   = set_focused,
    .accepts_focus = accepts_focus,
};
