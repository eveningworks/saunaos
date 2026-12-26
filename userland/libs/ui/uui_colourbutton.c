// See uui_colourbutton.h.
#include "ui/uui_colourbutton.h"
#include <stdlib.h>
#include <string.h>
#include "ui/ustyle.h"
#include "ui/utheme.h"
#include "ui/uui_describe.h"
#include "ui/uui_primitives.h"

// --- the button ------------------------------------------------------------

void uui_colourbutton_init(struct uui_colourbutton *c) {
    memset(c, 0, sizeof *c);
    uui_button_init(&c->b, 0, 0, 0, 0, "", UUI_ROLE(control_bg), UUI_ROLE(text), 0);
}

void uui_colourbutton_set(struct uui_colourbutton *c, const char *name, uint32_t rgb) {
    c->b.label = name;
    c->rgb = rgb & 0xFFFFFF;
}

int uui_colourbutton_take(struct uui_colourbutton *c) {
    int was = c->clicked;
    c->clicked = 0;
    return was;
}

static struct uui_button *of(const void *w) { return &((struct uui_colourbutton *)w)->b; }

static void cb_draw(struct ugfx_surface *s, const void *w) {
    const struct uui_colourbutton *c = w;
    struct uui_button face = c->b;      // the button without its label: that stands at the left here
    face.label = "";
    uui_button_ops.draw(s, &face);
    const struct uui_button *b = &c->b;
    int pad = utheme_pad(), ch = ugfx_char_h(), sw = ch * 3 / 2, sh = ch * 7 / 8, x = b->x + pad, y = b->y + (b->h - sh) / 2;
    ugfx_fill_rect(s, x, y, sw, sh, UTHEME_OUTLINE);
    ugfx_fill_rect(s, x + 1, y + 1, sw - 2, sh - 2, c->rgb);
    x += sw + pad;
    ugfx_draw_string_clipped(s, x, b->y + (b->h - ch) / 2, b->x + b->w - pad - x, b->label,
                             b->disabled ? utheme_current()->text_muted : UTHEME_TEXT, UGFX_TRANSPARENT);
}

static void cb_natural(const void *w, int *ow, int *oh) {
    (void)w;
    if (ow) *ow = ugfx_char_h() * 3 / 2 + 3 * utheme_pad() + ugfx_char_w() * 10;
    if (oh) *oh = utheme_control_h();
}
static void cb_geometry(void *w, int x, int y, int width, int height) { uui_button_ops.set_geometry(of(w), x, y, width, height); }
static void cb_bounds(const void *w, int *x, int *y, int *ow, int *oh) { uui_button_ops.bounds(of(w), x, y, ow, oh); }
static int  cb_hit(const void *w, int cx, int cy) { return uui_button_ops.hit(of(w), cx, cy); }
static int  cb_press(void *w, int cx, int cy, unsigned mods) { return uui_button_ops.press(of(w), cx, cy, mods); }
static int  cb_motion(void *w, int cx, int cy, unsigned buttons) { return uui_button_ops.motion(of(w), cx, cy, buttons); }
static int  cb_release(void *w, int cx, int cy) {
    int committed = uui_button_ops.release(of(w), cx, cy);
    if (committed) ((struct uui_colourbutton *)w)->clicked = 1;
    return committed;
}
static int  cb_key(void *w, int key, unsigned mods) {
    int committed = uui_button_ops.key(of(w), key, mods);
    if (committed) ((struct uui_colourbutton *)w)->clicked = 1;
    return committed;
}
static void cb_set_focused(void *w, int focused) { uui_button_ops.set_focused(of(w), focused); }
static int  cb_accepts_focus(const void *w) { return uui_button_ops.accepts_focus(of(w)); }
static void cb_describe(const void *w, const struct uui_describe *d) {
    uui_describe_int(d, "rgb", (int)((const struct uui_colourbutton *)w)->rgb);
}

const struct uui_widget_ops uui_colourbutton_ops = {
    .natural_size  = cb_natural,
    .set_geometry  = cb_geometry,
    .bounds        = cb_bounds,
    .draw          = cb_draw,
    .hit           = cb_hit,
    .press         = cb_press,
    .motion        = cb_motion,
    .release       = cb_release,
    .key           = cb_key,
    .set_focused   = cb_set_focused,
    .accepts_focus = cb_accepts_focus,
    .describe      = cb_describe,
};

// --- the window --------------------------------------------------------------

enum { CA_OK = 1, CA_CANCEL, CA_FROM, CA_PICK = 10 };

static struct uui_colourask *g_q;   // one at a time, as ui/uui_nameask.c's

// The dropdown's first item is "An exact colour"; the names follow it.
static void tell(struct uui_colourask *q) {
    int name = q->count ? uui_dropdown_selected(&q->from) - 1 : -1;
    q->change(q->ctx, name, q->pick.rgb);
}

static void ca_close(struct uapp_window *w) {
    struct uui_colourask *q = g_q;
    uapp_window_close(w);
    if (!q) return;
    q->win = 0;
    uui_colourpick_free(&q->pick);
    free(q->labels);
    q->labels = 0;
    g_q = 0;
}

static void ca_cancel(struct uapp_window *w) {
    struct uui_colourask *q = g_q;
    if (q) q->change(q->ctx, q->first, q->first_rgb);
    ca_close(w);
}

static void ca_on_action(struct uapp_window *w, int code) {
    if (code == CA_OK) ca_close(w);
    else if (code == CA_CANCEL) ca_cancel(w);
}

static void ca_on_widget(struct uapp_window *w, int id, int reason) {
    (void)reason;
    struct uui_colourask *q = g_q;
    if (!q) return;
    if (id == CA_FROM) {
        int i = uui_dropdown_selected(&q->from) - 1;
        if (i >= 0) uui_colourpick_set(&q->pick, q->names[i].rgb);
    } else if (uui_colourpick_on_widget(&q->pick, id)) {
        // Picked by eye or by number, it is that colour and no name's.
        if (q->count) uui_dropdown_set_selected(&q->from, 0);
    } else return;
    tell(q);
    uapp_window_redraw(w);
}

int uui_colourask_is_open(const struct uui_colourask *q) { return q->win && uapp_window_is_open(q->win); }

void uui_colourask_open(struct uui_colourask *q, struct uapp *a, const char *title,
                        const struct uui_colourname *names, int count, int name, uint32_t rgb,
                        void (*change)(void *ctx, int name, uint32_t rgb), void *ctx) {
    if (g_q) return;
    const char **labels = malloc(sizeof *labels * (size_t)(count + 1));
    if (!labels) return;
    memset(q, 0, sizeof *q);
    q->labels = labels;
    labels[0] = "An exact colour";
    for (int i = 0; i < count; i++) labels[i + 1] = names[i].label;
    q->names = names;
    q->count = count;
    q->first = name;
    q->first_rgb = rgb;
    q->change = change;
    q->ctx = ctx;
    uui_dropdown_init(&q->from, 0, 0, 0, 0, labels, count + 1);
    uui_dropdown_set_selected(&q->from, name + 1);
    uui_colourpick_init(&q->pick, CA_PICK, name >= 0 ? names[name].rgb : rgb);
    uui_colourpick_show_swatch(&q->pick, 1);
    uui_button_init(&q->ok, 0, 0, 0, 0, "OK", UUI_ROLE(accent), UUI_ROLE(accent_text), CA_OK);
    uui_button_init(&q->cancel, 0, 0, 0, 0, "Cancel", UUI_ROLE(control_bg), UUI_ROLE(text), CA_CANCEL);
    q->btns[0] = (struct uui_item){ .ops = &uui_button_ops, .widget = &q->cancel, .id = CA_CANCEL, .name = "colourask_cancel" };
    q->btns[1] = (struct uui_item){ .ops = &uui_button_ops, .widget = &q->ok, .id = CA_OK, .name = "colourask_ok" };
    q->btn_row = (struct uui_layout){ .dir = UUI_ROW, .items = q->btns, .count = 2 };
    int n = 0, f = 0;
    if (count) {
        q->items[n++] = (struct uui_item){ .ops = &uui_dropdown_ops, .widget = &q->from, .id = CA_FROM, .flags = UUI_FILL_W, .name = "colourask_from" };
        q->focus_items[f++] = (struct uui_focusable){ &q->from, &uui_dropdown_focus_ops };
    }
    q->items[n++] = uui_colourpick_item(&q->pick);
    q->items[n++] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &q->btn_row, .flags = UUI_CENTER };
    q->layout = (struct uui_layout){ .dir = UUI_COLUMN, .items = q->items, .count = n };
    f += uui_colourpick_focusables(&q->pick, q->focus_items + f, UUI_COLOURPICK_FOCUSABLES);
    q->focus_items[f++] = (struct uui_focusable){ &q->cancel, &uui_button_ops };
    q->focus_items[f++] = (struct uui_focusable){ &q->ok, &uui_button_ops };
    uui_focus_init(&q->focus, q->focus_items, f);
    uui_focus_set(&q->focus, 0);
    int w = 0, h = 0;
    uui_layout_natural_size(&q->layout, &w, &h);
    if (w < ugfx_char_w() * 34) w = ugfx_char_w() * 34;
    g_q = q;
    q->win = uapp_window_open(a, &(struct uapp_window_desc){
        .title = title, .w = w, .h = h, .flags = UAPP_WIN_MODAL,
        .widgets = q->items, .widget_count = n, .layout = &q->layout, .focus = &q->focus,
        .on_action = ca_on_action, .on_widget = ca_on_widget, .on_close = ca_cancel,
        .log_prefix = "colourask", .default_button = &q->ok,
    });
    if (!q->win) { uui_colourpick_free(&q->pick); free(q->labels); q->labels = 0; g_q = 0; }
}
