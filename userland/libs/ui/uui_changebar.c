// See ui/uui_changebar.h.
#include "ui/uui_changebar.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"

// The shadow's margin round the card, and the card's own padding.
static int shade(void) { return ugfx_px(4); }
static int pad(void)   { return ugfx_char_h() / 2 + 2; }
static int gap(void)   { return ugfx_char_w(); }
static int dot(void)   { return ugfx_char_h() / 3 + 2; }

static void kid_natural(const struct uui_item *k, int *w, int *h) {
    *w = *h = 0;
    if (k->ops && k->ops->natural_size) k->ops->natural_size(k->widget, w, h);
}

void uui_changebar_init(struct uui_changebar *b, const char *text,
                        struct uui_item first, struct uui_item second) {
    *b = (struct uui_changebar){ .text = text };
    b->kids[0] = first;
    b->kids[1] = second;
}

void uui_changebar_card(const struct uui_changebar *b, int *x, int *y, int *w, int *h) {
    *x = b->x + shade();
    *y = b->y + shade();
    *w = b->w - 2 * shade();
    *h = b->h - 2 * shade();
}

static void natural(const void *w, int *ow, int *oh) {
    const struct uui_changebar *b = w;
    int aw, ah, bw, bh;
    kid_natural(&b->kids[0], &aw, &ah);
    kid_natural(&b->kids[1], &bw, &bh);
    int ch = ah > bh ? ah : bh;
    if (ch < ugfx_char_h()) ch = ugfx_char_h();
    *ow = 2 * shade() + 2 * pad() + dot() + gap() + ugfx_text_width(b->text ? b->text : "") +
          3 * gap() + aw + gap() / 2 + bw;
    *oh = 2 * shade() + 2 * pad() + ch;
}

// The buttons from the card's right edge, centred on its height; the
// text takes what is left.
static void geometry(void *w, int x, int y, int width, int height) {
    struct uui_changebar *b = w;
    b->x = x; b->y = y; b->w = width; b->h = height;
    int cx, cy, cw, ch;
    uui_changebar_card(b, &cx, &cy, &cw, &ch);
    int right = cx + cw - pad();
    for (int i = 1; i >= 0; i--) {
        const struct uui_item *k = &b->kids[i];
        int kw, kh;
        kid_natural(k, &kw, &kh);
        right -= kw;
        if (k->ops && k->ops->set_geometry)
            k->ops->set_geometry(k->widget, right, cy + (ch - kh) / 2, kw, kh);
        right -= gap() / 2;
    }
}

static void bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_changebar *b = w;
    *x = b->x; *y = b->y; *ow = b->w; *oh = b->h;
}

static struct uui_item *children(void *w, int *n) {
    struct uui_changebar *b = w;
    *n = 2;
    return b->kids;
}

static int hit(const void *w, int px, int py) {
    const struct uui_changebar *b = w;
    int x, y, cw, ch;
    uui_changebar_card(b, &x, &y, &cw, &ch);
    return uui_hit(x, y, cw, ch, px, py);
}

// TAKEN AND DROPPED: a press on the card between the buttons is the
// bar's, or it would act on the page under it. widget-ops-ok: no
// release, so the router names nothing for it -- the buttons are what
// report.
static int press(void *w, int px, int py, unsigned mods) {
    (void)mods;
    return hit(w, px, py);
}

static void paint(struct ugfx_surface *s, void *w) {
    const struct uui_changebar *b = w;
    int x, y, cw, ch;
    uui_changebar_card(b, &x, &y, &cw, &ch);
    if (cw <= 0 || ch <= 0) return;
    int r = 2 * uui_control_radius(0);   // a card: Windows 11's 8 over a control's 4
    // A soft shadow, a few widening rings of glass, down a little -- the
    // window has no compositor shadow to lend a widget inside it.
    for (int k = shade(); k >= 1; k--)
        uui_glass_round_rect(s, x - k, y - k + ugfx_px(2), cw + 2 * k, ch + 2 * k, r + k,
                             ugfx_rgb(0, 0, 0), 8, 0);
    uui_fill_round_rect(s, x, y, cw, ch, r, UTHEME_SEPARATOR);
    uui_fill_round_rect(s, x + 1, y + 1, cw - 2, ch - 2, r > 1 ? r - 1 : 0, UTHEME_WHITE);
    int d = dot(), tx = x + pad();
    uui_fill_round_rect(s, tx, y + (ch - d) / 2, d, d, UUI_CAPSULE, UTHEME_ACCENT);
    tx += d + gap();
    int room = b->kids[0].ops && b->kids[0].ops->bounds ? 0 : cw;
    if (!room) {
        int kx, ky, kw, kh;
        b->kids[0].ops->bounds(b->kids[0].widget, &kx, &ky, &kw, &kh);
        room = kx - gap() - tx;
    }
    if (room > 0 && b->text)
        ugfx_draw_string_clipped(s, tx, y + (ch - ugfx_char_h()) / 2, room, b->text,
                                 UTHEME_TEXT, UTHEME_WHITE);
}

const struct uui_widget_ops uui_changebar_ops = {
    .natural_size   = natural,
    .set_geometry   = geometry,
    .bounds         = bounds,
    .children       = children,
    .children_begin = paint,
    .hit            = hit,
    .press          = press,
};
