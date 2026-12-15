// See ui/uui_link.h.
#include "ui/uui_link.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"

void uui_link_init(struct uui_link *l, const char *text) {
    *l = (struct uui_link){ .text = text };
}

static int has_text(const struct uui_link *l) { return l->text && l->text[0]; }

static void natural(const void *w, int *ow, int *oh) {
    const struct uui_link *l = w;
    const struct ugfx_font *was = ugfx_set_font(l->font);
    *ow = has_text(l) ? ugfx_text_width(l->text) : 0;
    *oh = ugfx_char_h();
    ugfx_set_font(was);
}

static void geometry(void *w, int x, int y, int width, int height) {
    struct uui_link *l = w;
    l->x = x; l->y = y; l->w = width; l->h = height;
}

static void bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_link *l = w;
    *x = l->x; *y = l->y; *ow = l->w; *oh = l->h;
}

// Muted at rest; the text colour, underlined, while hovered or pressed.
static void draw(struct ugfx_surface *s, const void *w) {
    const struct uui_link *l = w;
    if (!has_text(l) || l->w <= 0) return;
    const struct ugfx_font *was = ugfx_set_font(l->font);
    int lit = l->hovered || l->armed;
    uint32_t fg = lit ? UTHEME_TEXT : utheme_current()->text_muted;
    int th = ugfx_char_h(), ty = l->h > th ? l->y + (l->h - th) / 2 : l->y;
    ugfx_draw_string_clipped(s, l->x, ty, l->w, l->text, fg, UTHEME_PANEL_BG);
    if (lit) {
        int tw = ugfx_text_width(l->text);
        int lw = tw < l->w ? tw : l->w, t = th / 16 > 1 ? th / 16 : 1;
        ugfx_fill_rect(s, l->x, ty + th - t, lw, t, fg);
    }
    ugfx_set_font(was);
    if (l->focused) uui_focus_ring(s, l->x - ugfx_px(2), l->y, l->w + ugfx_px(4), l->h);
}

static int hit(const void *w, int cx, int cy) {
    const struct uui_link *l = w;
    return has_text(l) && uui_hit(l->x, l->y, l->w, l->h, cx, cy);
}

static int press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_link *l = w;
    if (!hit(l, cx, cy)) return 0;
    l->armed = 1;
    return 1;
}

static int motion(void *w, int cx, int cy, unsigned buttons) {
    (void)buttons;
    struct uui_link *l = w;
    int h = hit(l, cx, cy);
    if (h == l->hovered) return 0;
    l->hovered = h;
    return 1;
}

// Reports only when released over the link that was pressed.
static int release(void *w, int cx, int cy) {
    struct uui_link *l = w;
    int fire = l->armed && hit(l, cx, cy);
    l->armed = 0;
    if (fire) l->activated = 1;
    return fire;
}

static int key(void *w, int k, unsigned mods) {
    (void)mods;
    struct uui_link *l = w;
    if (k != '\n' && k != '\r' && k != ' ') return 0;
    l->activated = 1;
    return 1;
}

static int cursor(const void *w, int cx, int cy) {
    return hit(w, cx, cy) ? WIN_CURSOR_HAND : WIN_CURSOR_DEFAULT;
}

static void set_focused(void *w, int f) { ((struct uui_link *)w)->focused = f; }
static int accepts_focus(const void *w) { return has_text(w); }

const struct uui_widget_ops uui_link_ops = {
    .natural_size  = natural,
    .set_geometry  = geometry,
    .bounds        = bounds,
    .draw          = draw,
    .hit           = hit,
    .press         = press,
    .motion        = motion,
    .release       = release,
    .key           = key,
    .cursor        = cursor,
    .set_focused   = set_focused,
    .accepts_focus = accepts_focus,
};
