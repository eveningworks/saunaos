// See uui_orderlist.h.
#include "ui/uui_orderlist.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_describe.h"
#include "ui/uui_primitives.h"
#include "keyboard.h"

#define DRAG_PX 4   // how far a press moves before it is a drag

int uui_orderlist_row_h(void) { return ugfx_char_h() + utheme_pad(); }

void uui_orderlist_init(struct uui_orderlist *l) {
    *l = (struct uui_orderlist){ .current = -1, .show_rows = 5, .hot = -1, .press = -1 };
    uui_sbar_init(&l->sb);
}

enum uui_order_event uui_orderlist_take(struct uui_orderlist *l, int *row, int *to) {
    enum uui_order_event e = l->ev;
    if (row) *row = l->ev_row;
    if (to) *to = l->ev_to;
    l->ev = UUI_ORDER_NONE;
    return e;
}

static int ask(struct uui_orderlist *l, enum uui_order_event e, int row, int to) {
    l->ev = e;
    l->ev_row = row;
    l->ev_to = to;
    return 1;
}

// --- geometry ------------------------------------------------------------

static int visible(const struct uui_orderlist *l) { return l->h / uui_orderlist_row_h(); }

static struct uui_sbar *sbar(struct uui_orderlist *l) {
    int max = l->count - visible(l);
    if (l->top > max) l->top = max;
    if (l->top < 0) l->top = 0;
    uui_sbar_place(&l->sb, l->x + l->w - uui_sbar_width(), l->y, l->h);
    uui_sbar_set(&l->sb, l->count, visible(l), l->top);
    return &l->sb;
}

static int rows_w(struct uui_orderlist *l) { return l->w - (uui_sbar_shown(sbar(l)) ? uui_sbar_width() : 0); }

static int row_at(struct uui_orderlist *l, int cx, int cy) {
    if (!uui_hit(l->x, l->y, rows_w(l), l->h, cx, cy)) return -1;
    int i = l->top + (cy - l->y) / uui_orderlist_row_h();
    return i < l->count ? i : -1;
}

// The gap a drag at `cy` drops into, 0..count.
static int gap_at(const struct uui_orderlist *l, int cy) {
    int rh = uui_orderlist_row_h(), d = cy - l->y + rh / 2;
    int g = l->top + (d < 0 ? 0 : d / rh);
    return g > l->count ? l->count : g;
}

void uui_orderlist_show(struct uui_orderlist *l, int row) {
    if (row < 0) return;
    if (row < l->top) l->top = row;
    if (visible(l) > 0 && row >= l->top + visible(l)) l->top = row - visible(l) + 1;
}

// --- drawing ---------------------------------------------------------------

static void grip(struct ugfx_surface *s, int x, int y, int h, uint32_t c) {
    int d = ugfx_px(2), step = ugfx_px(4);
    for (int i = -1; i <= 1; i++)
        for (int k = 0; k < 2; k++) ugfx_fill_rect(s, x + k * step, y + h / 2 + i * step - d / 2, d, d, c);
}

static void ol_draw(struct ugfx_surface *s, const void *w) {
    struct uui_orderlist *l = (struct uui_orderlist *)w;
    int rh = uui_orderlist_row_h(), rw = rows_w(l), ch = ugfx_char_h(), pad = utheme_pad();
    uint32_t ground = UTHEME_WHITE;
    if (l->well) {
        uui_well_draw(s, l->well, l->x, l->y, l->w, l->h);
        ugfx_fill_rect(s, l->x, l->y, l->w, l->h, ground);
    } else {
        uui_control_frame(s, l->x, l->y, l->w, l->h, ground, UTHEME_OUTLINE);
    }
    struct ugfx_clip saved;
    ugfx_clip_save(s, &saved);
    ugfx_clip_intersect(s, l->x, l->y, l->w, l->h);
    if (!l->count && l->empty)
        ugfx_draw_string_clipped(s, l->x + pad, l->y + (rh - ch) / 2, l->w - 2 * pad, l->empty, utheme_current()->text_muted, UGFX_TRANSPARENT);
    for (int i = l->top; i < l->count && (i - l->top) * rh < l->h; i++) {
        const struct uui_orderrow *r = &l->rows[i];
        int y = l->y + (i - l->top) * rh, cur = i == l->current, hot = i == l->hot && !l->dragging;
        if (!uui_row_draw(s, l->x, y, rw, rh, ground, cur ? (l->focused ? UUI_CHOSEN_FOCUSED : 1) : 0, hot)) {
            if (cur) uui_select_fill(s, l->x + 1, y + 1, rw - 2, rh - 2, l->focused);
            else if (hot) uui_fill_round_rect(s, l->x + 1, y + 1, rw - 2, rh - 2, uui_select_radius(0), uui_row_hover_bg(ground));
        }
        uint32_t ink = cur ? UTHEME_SELECTION_TEXT : UTHEME_TEXT;
        grip(s, l->x + pad, y, rh, ugfx_blend(cur ? UTHEME_SELECTION : ground, ink, 110));
        int sw = ch * 3 / 2, sh = ch * 7 / 8, right = l->x + rw - pad;
        for (int k = r->nswatch - 1; k >= 0; k--) {
            right -= sw;
            ugfx_fill_rect(s, right, y + (rh - sh) / 2, sw, sh, UTHEME_OUTLINE);
            ugfx_fill_rect(s, right + 1, y + (rh - sh) / 2 + 1, sw - 2, sh - 2, r->swatch[k]);
            right -= pad / 2;
        }
        int tx = l->x + 2 * pad + ugfx_px(6);
        ugfx_draw_string_clipped(s, tx, y + (rh - ch) / 2, right - tx, r->label, ink, UGFX_TRANSPARENT);
    }
    if (l->dragging) {
        int gy = l->y + (l->drop_at - l->top) * rh - 1;
        if (gy < l->y) gy = l->y;
        if (gy > l->y + l->h - 2) gy = l->y + l->h - 2;
        ugfx_fill_rect(s, l->x + 2, gy, rw - 4, 2, UTHEME_ACCENT);
    }
    uui_sbar_draw(sbar(l), s, ground, UTHEME_TEXT);
    ugfx_clip_restore(s, &saved);
}

// --- input -------------------------------------------------------------------

static int ol_press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_orderlist *l = w;
    // Forgotten first: a press on the bar must not carry the row pressed before it.
    l->press = -1;
    l->dragging = 0;
    int r = uui_sbar_press(sbar(l), cx, cy);
    if (r & UUI_SBAR_MOVED) l->top = l->sb.top;
    if (r & UUI_SBAR_TOOK) return 1;
    int row = row_at(l, cx, cy);
    if (row < 0) return 0;
    l->press = row;
    l->press_y = cy;
    return row != l->current ? ask(l, UUI_ORDER_PICK, row, row) : 1;
}

static int ol_motion(void *w, int cx, int cy, unsigned buttons) {
    struct uui_orderlist *l = w;
    if (buttons && l->sb.grab < 0) {
        if (l->press < 0) return 0;
        if (!l->dragging && (cy - l->press_y > DRAG_PX || l->press_y - cy > DRAG_PX)) { l->dragging = 1; l->drop_at = -1; }
        if (!l->dragging) return 0;
        // Past an edge it scrolls, a row a motion.
        int top = l->top;
        if (cy < l->y && l->top > 0) l->top--;
        if (cy >= l->y + l->h && l->top < l->count - visible(l)) l->top++;
        int g = gap_at(l, cy);
        if (g == l->drop_at && top == l->top) return 0;
        l->drop_at = g;
        return 1;
    }
    int r = uui_sbar_motion(sbar(l), cx, cy, buttons);
    if (r & UUI_SBAR_MOVED) l->top = l->sb.top;
    int row = buttons || (r & UUI_SBAR_TOOK) ? -1 : row_at(l, cx, cy), was = l->hot;
    l->hot = row;
    return (r & (UUI_SBAR_MOVED | UUI_SBAR_REDRAW)) || row != was;
}

static int ol_release(void *w, int cx, int cy) {
    (void)cx; (void)cy;
    struct uui_orderlist *l = w;
    if (l->sb.grab >= 0) { uui_sbar_release(&l->sb); return 1; }
    int from = l->press, dragged = l->dragging;
    l->press = -1;
    l->dragging = 0;
    if (!dragged || from < 0) return 0;
    // The gap below the row itself is where it stands already.
    int to = l->drop_at > from ? l->drop_at - 1 : l->drop_at;
    if (to >= 0 && to != from && from < l->count) ask(l, UUI_ORDER_MOVE, from, to);
    return 1;
}

static int ol_key(void *w, int key, unsigned mods) {
    struct uui_orderlist *l = w;
    if (!l->count) return 0;
    int cur = l->current, to = cur;
    if (key == KEY_ARROW_UP) to = cur < 0 ? 0 : cur - 1;
    else if (key == KEY_ARROW_DOWN) to = cur + 1;
    else if (key == KEY_HOME) to = 0;
    else if (key == KEY_END) to = l->count - 1;
    else if (key == KEY_DELETE && cur >= 0) return ask(l, UUI_ORDER_REMOVE, cur, cur);
    else return 0;
    if (to < 0 || to >= l->count || to == cur) return 1;   // at an end: the list's key all the same
    uui_orderlist_show(l, to);
    return ask(l, (mods & KEY_MOD_ALT) && cur >= 0 ? UUI_ORDER_MOVE : UUI_ORDER_PICK, (mods & KEY_MOD_ALT) && cur >= 0 ? cur : to, to);
}

static int ol_wheel(void *w, int notches) {
    struct uui_orderlist *l = w;
    int before = l->top;
    l->top -= notches;
    sbar(l);
    return l->top != before;
}

static void ol_set_focused(void *w, int focused) { ((struct uui_orderlist *)w)->focused = focused; }

static int ol_accepts_focus(const void *w) { return ((const struct uui_orderlist *)w)->count > 0; }

static void ol_natural(const void *w, int *ow, int *oh) {
    const struct uui_orderlist *l = w;
    if (ow) *ow = ugfx_char_w() * 24 + 2 * uui_well();
    if (oh) *oh = uui_orderlist_row_h() * l->show_rows + 2 * uui_well();
}

static void ol_geometry(void *w, int x, int y, int width, int height) {
    struct uui_orderlist *l = w;
    uui_well_take(&l->well, &x, &y, &width, &height);
    l->x = x; l->y = y; l->w = width; l->h = height;
}

static void ol_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_orderlist *l = w;
    *x = l->x - l->well; *y = l->y - l->well; *ow = l->w + 2 * l->well; *oh = l->h + 2 * l->well;
}

// The WHOLE RECT, not the rows: the scrollbar's strip is the widget's too.
static int ol_hit(const void *w, int cx, int cy) {
    const struct uui_orderlist *l = w;
    return uui_hit(l->x, l->y, l->w, l->h, cx, cy);
}

static void ol_describe(const void *w, const struct uui_describe *d) {
    struct uui_orderlist *l = (struct uui_orderlist *)w;
    int rh = uui_orderlist_row_h(), rw = rows_w(l);
    uui_describe_int(d, "count", l->count);
    uui_describe_int(d, "current", l->current);
    for (int i = l->top; i < l->count && (i - l->top + 1) * rh <= l->h; i++)
        uui_describe_rect_i(d, "row", i, l->x, l->y + (i - l->top) * rh, rw, rh);
}

const struct uui_widget_ops uui_orderlist_ops = {
    .natural_size = ol_natural,
    .set_geometry = ol_geometry,
    .bounds       = ol_bounds,
    .draw         = ol_draw,
    .hit          = ol_hit,
    .press        = ol_press,
    .motion       = ol_motion,
    .release      = ol_release,
    .wheel        = ol_wheel,
    .key          = ol_key,
    .set_focused  = ol_set_focused,
    .accepts_focus = ol_accepts_focus,
    .describe     = ol_describe,
};
