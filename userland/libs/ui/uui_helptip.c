// A ? that explains a setting -- see ui/uui_helptip.h.
#include "ui/uui_helptip.h"

#include <string.h>
#include "ui/uui_popup.h"
#include "ui/utextflow.h"
#include "ui/utheme.h"

void uui_helptip_init(struct uui_helptip *h) { *h = (struct uui_helptip){ .key = -1, .armed = -1, .dismissed = -1 }; }

int uui_helptip_size(void) { return ugfx_char_h() * 4 / 5; }

static int pad(void) { return ugfx_char_w(); }
// The text's width in the bubble: a short paragraph's measure (a cell is wider than most letters).
static int text_w(void) { return ugfx_char_w() * 24; }
static int title_gap(void) { return ugfx_char_h() / 3; }

void uui_helptip_draw_button(struct ugfx_surface *s, const struct uui_helptip *h, int key, int x, int y) {
    int d = uui_helptip_size(), r = d / 2, lit = h->key == key || h->armed == key;
    uint32_t ground = lit ? UTHEME_ACCENT : UTHEME_WHITE;
    uint32_t ink = lit ? UTHEME_ACCENT_TEXT : ugfx_blend(UTHEME_TEXT, UTHEME_WHITE, 100);
    ugfx_fill_circle(s, x + r, y + r, r, lit ? UTHEME_ACCENT : UTHEME_BORDER);
    ugfx_fill_circle(s, x + r, y + r, r - 1, ground);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_caption());
    int qw = ugfx_text_width("?");
    ugfx_draw_string_clipped(s, x + (d - qw + 1) / 2, y + (d - ugfx_char_h() + 1) / 2, d, "?", ink, UGFX_TRANSPARENT);
    ugfx_set_font(was);
}

// The bubble's size for its title and text: the text wrapped to text_w().
static void bubble_size(const struct uui_helptip *h, int *w, int *hh) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int tw = ugfx_text_width(h->title ? h->title : "");
    ugfx_set_font(was);
    int widest = 0, n = h->text ? utextflow_measure(h->text, (int)strlen(h->text), text_w(), &widest) : 0;
    int inner = widest > tw ? widest : tw;
    if (inner > text_w()) inner = text_w();
    *w = inner + pad() * 2;
    *hh = pad() + ugfx_char_h() + title_gap() + n * ugfx_char_h() + pad();
}

void uui_helptip_close(struct uui_helptip *h) {
    if (h->popup) uui_popup_close(h->popup);
    h->popup = 0;
    h->key = -1;
}

// The compositor took the bubble down -- a press outside it, the ? itself among them. The id is dead
// already; that ?'s own press, if it was one, must not open it again.
static void bubble_done(void *owner) {
    struct uui_helptip *h = owner;
    h->dismissed = h->key;
    h->popup = 0;
    h->key = -1;
}

void uui_helptip_press(struct uui_helptip *h, int key) {
    int was_up = h->key == key || h->dismissed == key;
    h->dismissed = -1;
    if (h->key >= 0) uui_helptip_close(h);
    h->armed = was_up ? -1 : key;
}

int uui_helptip_release(struct uui_helptip *h, int key, int ax, int ay, int aw, int ah, const char *title,
                        const char *text) {
    int armed = h->armed;
    h->armed = -1;
    h->dismissed = -1;
    if (armed < 0) return 0;
    if (armed != key) return 1;                       // released off it: the press is cancelled
    h->key = key;
    h->ax = ax; h->ay = ay; h->aw = aw; h->ah = ah;
    h->title = title;
    h->text = text;
    int w, hh, px = ax, py = ay + ah + ugfx_px(4);
    bubble_size(h, &w, &hh);
    h->popup = uui_popup_open(ax, ay, aw, ah, w, hh, UUI_POPUP_BELOW, UUI_POPUP_GRAB, bubble_done, h, &px, &py);
    h->bx = px; h->by = py; h->bw = w; h->bh = hh;   // in the window, uui_helptip_draw() moves it inside its edges
    return 1;
}

int uui_helptip_key(struct uui_helptip *h, int key) {
    if (key != 27 || h->key < 0) return 0;
    uui_helptip_close(h);
    return 1;
}

void uui_helptip_draw(struct ugfx_surface *s, const struct uui_helptip *h) {
    if (h->key < 0) return;
    int w, hh, x, y;
    bubble_size(h, &w, &hh);
    struct ugfx_surface *ps = h->popup ? uui_popup_surface(h->popup) : 0;
    if (ps) {                                         // placed by the compositor: its corners and shadow too
        s = ps;
        x = y = 0;
        ugfx_fill_rect(s, 0, 0, w, hh, UTHEME_WHITE);
    } else {                                          // in the window, under the ?, slid inside its edges
        x = h->ax;
        y = h->ay + h->ah + ugfx_px(4);
        if (x + w > s->w) x = s->w - w;
        if (x < 0) x = 0;
        if (y + hh > s->h) y = h->ay - hh - ugfx_px(4);
        ugfx_fill_rect(s, x, y, w, hh, UTHEME_WHITE);
        struct uui_helptip *m = (struct uui_helptip *)h;   // where a press on it is its own
        m->bx = x; m->by = y;
    }
    ugfx_draw_rect(s, x, y, w, hh, UTHEME_BORDER);
    int tx = x + pad(), ty = y + pad();
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    ugfx_draw_string_clipped(s, tx, ty, w - pad() * 2, h->title ? h->title : "", UTHEME_TEXT, UGFX_TRANSPARENT);
    ugfx_set_font(was);
    ty += ugfx_char_h() + title_gap();
    if (!h->text) return;
    int n = (int)strlen(h->text);
    struct utextflow_line ln = { 0 };
    for (int at = 0; at < n; at = ln.next) {
        utextflow_line(h->text, n, at, text_w(), &ln);
        char buf[256];
        int len = ln.end - ln.start < (int)sizeof buf - 1 ? ln.end - ln.start : (int)sizeof buf - 1;
        memcpy(buf, h->text + ln.start, (size_t)len);
        buf[len] = 0;
        ugfx_draw_string_clipped(s, tx, ty, w - pad() * 2, buf, UTHEME_TEXT, UGFX_TRANSPARENT);
        ty += ugfx_char_h();
        if (ln.last || ln.next <= at) break;
    }
}

// --- the widget: the bubble as an overlay -----------------------------------------------------------

// No place in a layout and never the focus: the ?s are drawn and placed by the owner, and Esc reaches
// an open bubble through the router's overlay key, as an open dropdown's does.
static void ht_natural(const void *w, int *ow, int *oh) { (void)w; *ow = 0; *oh = 0; }
static void ht_geometry(void *w, int x, int y, int ww, int hh) { (void)w; (void)x; (void)y; (void)ww; (void)hh; }
static int ht_accepts_focus(const void *w) { (void)w; return 0; }
// The open bubble, for the layout log a test reads; nothing while none is up.
static void ht_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_helptip *h = w;
    int up = h->key >= 0;
    *x = up ? h->bx : 0; *y = up ? h->by : 0; *ow = up ? h->bw : 0; *oh = up ? h->bh : 0;
}
static void ht_draw(struct ugfx_surface *s, const void *w) { (void)s; (void)w; }
static void ht_draw_overlay(struct ugfx_surface *s, const void *w) { uui_helptip_draw(s, w); }
static int ht_overlay_active(const void *w) { return ((const struct uui_helptip *)w)->key >= 0; }

static int ht_press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_helptip *h = w;
    if (h->key < 0) return 0;
    if (cx < h->bx || cx >= h->bx + h->bw || cy < h->by || cy >= h->by + h->bh) uui_helptip_close(h);
    return 1;                                         // on the bubble or not, nothing under it hears this press
}
static int ht_release(void *w, int cx, int cy) { (void)w; (void)cx; (void)cy; return 1; }
static int ht_key(void *w, int key, unsigned mods) { (void)mods; return uui_helptip_key(w, key); }

const struct uui_widget_ops uui_helptip_ops = {
    .natural_size = ht_natural,
    .set_geometry = ht_geometry,
    .accepts_focus = ht_accepts_focus,
    .bounds = ht_bounds,
    .draw = ht_draw,
    .draw_overlay = ht_draw_overlay,
    .overlay_active = ht_overlay_active,
    .press = ht_press,
    .release = ht_release,
    .key = ht_key,
};
