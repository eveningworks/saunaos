// uui_herocard -- a status card at the top of a page (uui_herocard.h).
#include "ui/uui_herocard.h"
#include "ui/ugfx.h"
#include "ui/utextflow.h"
#include "ui/utheme.h"
#include "ui/uui_describe.h"
#include "ui/uui_primitives.h"
#include "media/icon_cache.h"
#include "media/uimg.h"
#include "keyboard.h"     // KEY_INSERT, KEY_MOD_CTRL
#include <string.h>

void uui_herocard_init(struct uui_herocard *c) {
    memset(c, 0, sizeof *c);
    uui_para_init(&c->detail, "");
    uui_progress_init(&c->bar);
    c->title = "";
}

void uui_herocard_free(struct uui_herocard *c) { uui_para_free(&c->detail); }

void uui_herocard_set(struct uui_herocard *c, const char *icon, const char *title, const char *detail) {
    c->icon = icon;
    c->title = title ? title : "";
    if (strcmp(c->detail.text, detail ? detail : "")) {
        uint32_t bg = c->detail.bg;
        uui_para_free(&c->detail);
        uui_para_init(&c->detail, detail);
        c->detail.bg = bg;
    }
}

void uui_herocard_set_width(struct uui_herocard *c, int w) { c->wrap_w = w; }

int uui_herocard_key(struct uui_herocard *c, int key, unsigned mods) {
    int copy = key == 0x03 || (key == KEY_INSERT && (mods & KEY_MOD_CTRL));
    if (!copy || !uui_edit_has_selection(&c->detail.ed)) return 0;
    return uui_para_key(&c->detail, key, mods);
}

// --- geometry --------------------------------------------------------------

static uint32_t face_colour(void);

static int pad(void) { return ugfx_char_w() * 3 / 2; }
static int icon_size(void) { return ugfx_char_h() * 2 + 4; }
static int bar_h(void) { return ugfx_px(8); }

static void button_size(const struct uui_button *b, int *w, int *h) {
    *w = *h = 0;
    if (!b->label) return;
    *w = ugfx_text_width(b->label) + ugfx_char_w() * 3;
    *h = ugfx_char_h() + ugfx_char_w();
}

// The buttons' total width, gaps included, and the tallest.
static int buttons_w(const struct uui_herocard *c, int *tallest) {
    int total = 0;
    *tallest = 0;
    for (int i = 0; i < 2; i++) {
        int w, h;
        button_size(&c->button[i], &w, &h);
        if (!w) continue;
        total += w + (total ? ugfx_char_w() : 0);
        if (h > *tallest) *tallest = h;
    }
    return total;
}

static int detail_lines(const struct uui_herocard *c, int w) {
    if (!c->detail.len) return 0;
    int widest = 0;
    return utextflow_measure(c->detail.text, c->detail.len, w > 0 ? w : 1, &widest);
}

// The height of the text column at text width `tw`.
static int text_h(const struct uui_herocard *c, int tw) {
    int lh = ugfx_char_h();
    int h = lh + 2 + detail_lines(c, tw) * lh;   // the bold title, then the detail
    if (c->show_bar) h += lh / 2 + bar_h();
    return h;
}

static int height_at(const struct uui_herocard *c, int w) {
    int tall, bw = buttons_w(c, &tall);
    int tw = w - pad() * 3 - icon_size() - (bw ? bw + pad() : 0);
    int h = text_h(c, tw);
    if (icon_size() > h) h = icon_size();
    if (tall > h) h = tall;
    return h + pad() * 2;
}

static void hc_natural(const void *w, int *ow, int *oh) {
    const struct uui_herocard *c = w;
    int width = c->wrap_w > 0 ? c->wrap_w : ugfx_char_advance('n') * 72;
    *ow = width;
    *oh = height_at(c, width);
}

static void hc_geometry(void *w, int x, int y, int ww, int hh) {
    struct uui_herocard *c = w;
    c->x = x; c->y = y; c->w = ww; c->h = hh;
    int tall, bw = buttons_w(c, &tall), p = pad(), is = icon_size(), lh = ugfx_char_h();
    c->text_x = x + p * 2 + is;
    c->text_w = ww - p * 3 - is - (bw ? bw + p : 0);
    int th = text_h(c, c->text_w), top = y + (hh - th) / 2;
    c->icon_y = y + (hh - is) / 2;
    c->nitems = 0;
    c->detail.bg = face_colour();
    int dl = detail_lines(c, c->text_w);
    uui_para_ops.set_geometry(&c->detail, c->text_x, top + lh + 2, c->text_w, dl * lh);
    c->items[c->nitems++] = (struct uui_item){ .ops = &uui_para_ops, .widget = &c->detail };
    if (c->show_bar)
        uui_progress_ops.set_geometry(&c->bar, c->text_x, top + lh + 2 + dl * lh + lh / 2, c->text_w, bar_h());
    // The buttons right-aligned, [1] at the edge.
    int bx = x + ww - p;
    for (int i = 1; i >= 0; i--) {
        int bw1, bh1;
        button_size(&c->button[i], &bw1, &bh1);
        if (!bw1) continue;
        bx -= bw1;
        uui_button_ops.set_geometry(&c->button[i], bx, y + (hh - bh1) / 2, bw1, bh1);
        bx -= ugfx_char_w();
    }
    for (int i = 0; i < 2; i++)
        if (c->button[i].label)
            c->items[c->nitems++] = (struct uui_item){ .ops = &uui_button_ops, .widget = &c->button[i],
                                                       .id = c->button[i].code };
}

static void hc_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_herocard *c = w;
    *x = c->x; *y = c->y; *ow = c->w; *oh = c->h;
}

static int hc_hit(const void *w, int cx, int cy) {
    const struct uui_herocard *c = w;
    return cx >= c->x && cx < c->x + c->w && cy >= c->y && cy < c->y + c->h;
}

// --- drawing ---------------------------------------------------------------

// The card's face and edge: a faint accent over the page (field_bg).
static uint32_t face_colour(void) { return ugfx_blend(utheme_current()->field_bg, UTHEME_ACCENT, 0x10); }

static void hc_draw(struct ugfx_surface *s, const void *w) {
    const struct uui_herocard *c = w;
    uint32_t face = face_colour(), edge = ugfx_blend(utheme_current()->field_bg, UTHEME_ACCENT, 0x48);
    int r = ugfx_px(8);
    uui_fill_round_rect(s, c->x, c->y, c->w, c->h, r, edge);
    uui_fill_round_rect(s, c->x + 1, c->y + 1, c->w - 2, c->h - 2, r - 1, face);
    int is = icon_size(), ix = c->x + pad();
    const struct uimg *im = c->icon ? icon_get(c->icon, is) : 0;
    if (im) ugfx_blit_alpha(s, ix, c->icon_y, im->w, im->h, im->px, im->w);
    int lh = ugfx_char_h(), top = c->detail.y - lh - 2;
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    ugfx_draw_string_elided(s, c->text_x, top, c->text_w, c->title, UTHEME_TEXT, face);
    ugfx_set_font(was);
    if (c->show_bar) uui_progress_draw(s, &c->bar);
}

// A container's own draw is not called by the router: it paints here,
// before its children (ui/uui_route.c).
static void hc_begin(struct ugfx_surface *s, void *w) { hc_draw(s, w); }

static struct uui_item *hc_children(void *w, int *out_count) {
    struct uui_herocard *c = w;
    *out_count = c->nitems;
    return c->items;
}

static void hc_describe(const void *w, const struct uui_describe *d) {
    const struct uui_herocard *c = w;
    for (int i = 0; i < 2; i++)
        if (c->button[i].label)
            uui_describe_rect_i(d, "button", i, c->button[i].x, c->button[i].y, c->button[i].w, c->button[i].h);
    if (c->show_bar) uui_describe_rect(d, "bar", c->bar.x, c->bar.y, c->bar.w, c->bar.h);
    uui_describe_str(d, "title", c->title);
}

const struct uui_widget_ops uui_herocard_ops = {
    .natural_size = hc_natural,
    .set_geometry = hc_geometry,
    .bounds = hc_bounds,
    .draw = hc_draw,
    .hit = hc_hit,
    .children = hc_children,
    .children_begin = hc_begin,
    .describe = hc_describe,
};
