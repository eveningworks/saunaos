// See ui/uui_section.h.
#include "ui/uui_section.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"

static int has_title(const struct uui_section *sc) { return sc->title && sc->title[0]; }
// The heading's line and the gap under it; 0 with no heading.
static int head_h(const struct uui_section *sc) {
    return has_title(sc) ? ugfx_char_h() + 2 + ugfx_char_h() / 2 : 0;
}

void uui_section_init(struct uui_section *sc, const char *title,
                      struct uui_item *items, int count) {
    *sc = (struct uui_section){ .title = title };
    // ONE PIXEL between rows, the hairline's: a layout's default gap is
    // a few, and the rows carry their own padding.
    sc->body = (struct uui_layout){ .dir = UUI_COLUMN, .items = items, .count = count,
                                    .gap = 1, .gap_unit = UUI_PX };
    sc->kid = (struct uui_item){ .ops = &uui_layout_ops, .widget = &sc->body,
                                 .flags = UUI_FILL_W };
}

int uui_section_card_y(const struct uui_section *sc) { return sc->y + head_h(sc); }

static void natural(const void *w, int *ow, int *oh) {
    const struct uui_section *sc = w;
    int bw = 0, bh = 0;
    // Through the ops, which mark the body NESTED -- measured directly it
    // would count a window edge's margin it is never given.
    uui_layout_ops.natural_size((void *)&sc->body, &bw, &bh);
    *ow = bw + 2;
    *oh = head_h(sc) + bh + 2;
}

static void geometry(void *w, int x, int y, int width, int height) {
    struct uui_section *sc = w;
    sc->x = x; sc->y = y; sc->w = width; sc->h = height;
    int cy = y + head_h(sc);
    // Inside the card's 1 px edge.
    uui_layout_ops.set_geometry(&sc->body, x + 1, cy + 1, width - 2, y + height - cy - 2);
}

static void bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_section *sc = w;
    *x = sc->x; *y = sc->y; *ow = sc->w; *oh = sc->h;
}

static struct uui_item *children(void *w, int *n) {
    struct uui_section *sc = w;
    *n = 1;
    return &sc->kid;
}

// The heading and the card, then a hairline in the pixel above every
// shown row but the first -- under the rows, which the router paints next.
static void paint(struct ugfx_surface *s, void *w) {
    const struct uui_section *sc = w;
    int cy = uui_section_card_y(sc), ch = sc->y + sc->h - cy;
    if (has_title(sc)) {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
        ugfx_draw_string_clipped(s, sc->x + ugfx_px(2), sc->y, sc->w, sc->title,
                                 UTHEME_TEXT, UTHEME_PANEL_BG);
        ugfx_set_font(was);
    }
    if (ch <= 2) return;
    int r = 2 * uui_control_radius(0);   // a card: Windows 11's 8 over a control's 4
    uui_fill_round_rect(s, sc->x, cy, sc->w, ch, r, UTHEME_SEPARATOR);
    uui_fill_round_rect(s, sc->x + 1, cy + 1, sc->w - 2, ch - 2, r > 1 ? r - 1 : 0, UTHEME_WHITE);
    int inset = ugfx_char_w(), first = 1;
    for (int i = 0; i < sc->body.count; i++) {
        const struct uui_item *it = &sc->body.items[i];
        if (it->hidden || !it->ops || !it->ops->bounds) continue;
        int ix, iy, iw, ih;
        it->ops->bounds(it->widget, &ix, &iy, &iw, &ih);
        if (!first) ugfx_fill_rect(s, sc->x + inset, iy - 1, sc->w - 2 * inset, 1, UTHEME_SEPARATOR);
        first = 0;
    }
}

const struct uui_widget_ops uui_section_ops = {
    .natural_size   = natural,
    .set_geometry   = geometry,
    .bounds         = bounds,
    .children       = children,
    .children_begin = paint,
};
