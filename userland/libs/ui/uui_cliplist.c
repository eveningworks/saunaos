// uui_cliplist -- clipboard history's rows; see ui/uui_cliplist.h.
#include "ui/uui_cliplist.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_primitives.h"
#include "ui/uui_scrollbar.h"
#include "ui/uui_describe.h"
#include "media/icon_cache.h"
#include "media/uimg.h"
#include <string.h>

static int pad(void)   { return ugfx_px(8); }
static int icon_px(void) { return ugfx_px(20); }
static int btn_px(void)  { return ugfx_px(28); }

int uui_cliplist_row_h(void) { return 2 * ugfx_char_h() + ugfx_px(16); }
int uui_cliplist_thumb_h(void) { return uui_cliplist_row_h() - ugfx_px(12); }

static const char *kind_icon(int kind) {
    return kind == UUI_CLIPLIST_FILES ? "files" : kind == UUI_CLIPLIST_IMAGE ? "file-image" : "file-text";
}

static int shows_buttons(const struct uui_cliplist *l, int row) {
    return row >= 0 && row < l->count && (row == l->grid.hot || row == l->grid.selected);
}

int uui_cliplist_button_rect(const struct uui_cliplist *l, int row, int btn, int *x, int *y, int *w, int *h) {
    if (btn == UUI_CLIPLIST_BTN_NONE || !shows_buttons(l, row)) return 0;
    int cx, cy, cw, ch;
    if (!uui_grid_cell_rect(&l->grid, row, &cx, &cy, &cw, &ch)) return 0;
    int b = btn_px(), right = cx + cw - pad();
    *w = *h = b;
    *y = cy + (ch - b) / 2;
    *x = btn == UUI_CLIPLIST_BTN_REMOVE ? right - b : right - 2 * b - ugfx_px(2);
    return 1;
}

int uui_cliplist_row_at(const struct uui_cliplist *l, int cx, int cy) {
    for (int i = 0; i < l->count; i++) {
        int x, y, w, h;
        if (uui_grid_cell_rect(&l->grid, i, &x, &y, &w, &h) && uui_hit(x, y, w, h, cx, cy) &&
            uui_hit(l->grid.x, l->grid.y, l->grid.w - uui_scrollbar_overlay_width(), l->grid.h, cx, cy))
            return i;
    }
    return -1;
}

int uui_cliplist_button_at(const struct uui_cliplist *l, int cx, int cy, int *row) {
    int r = uui_cliplist_row_at(l, cx, cy);
    if (row) *row = r;
    for (int b = UUI_CLIPLIST_BTN_PIN; b <= UUI_CLIPLIST_BTN_REMOVE; b++) {
        int x, y, w, h;
        if (uui_cliplist_button_rect(l, r, b, &x, &y, &w, &h) && uui_hit(x, y, w, h, cx, cy)) return b;
    }
    return UUI_CLIPLIST_BTN_NONE;
}

static void draw_button(struct ugfx_surface *s, const struct uui_cliplist *l, int row, int btn,
                        const char *icon, uint32_t ink) {
    int x, y, w, h;
    if (!uui_cliplist_button_rect(l, row, btn, &x, &y, &w, &h)) return;
    if (l->hot_row == row && l->hot_btn == btn)
        uui_fill_round_rect(s, x, y, w, h, uui_select_radius(0),
                            uui_state_bg(row == l->grid.selected ? UTHEME_SELECTION : UTHEME_ACCENT_SOFT, UUI_STATE_HOVER));
    const struct uimg *im = icon_get(icon, ugfx_px(16));
    if (im) ugfx_blit_tinted(s, x + (w - im->w) / 2, y + (h - im->h) / 2, im->w, im->h, im->px, im->w, ink);
}

static void cell(struct ugfx_surface *s, void *ctx, int index, int x, int y, int w, int h, int state) {
    (void)state;   // the selection is the ring: the row keeps its ordinary ink
    const struct uui_cliplist *l = ctx;
    if (index < 0 || index >= l->count) return;
    const struct uui_cliplist_row *r = &l->rows[index];
    uint32_t ink = UTHEME_TEXT, dim = utheme_current()->text_muted;
    int p = pad(), ip = icon_px(), lh = ugfx_char_h();
    int tx = x + p;
    const struct uimg *ic = icon_get(kind_icon(r->kind), ip);
    if (ic) ugfx_blit_alpha(s, tx, y + (h - ic->h) / 2, ic->w, ic->h, ic->px, ic->w);
    tx += ip + p;
    if (r->thumb && r->thumb->px) {
        int th = r->thumb->h < h ? r->thumb->h : h;
        int ty = y + (h - th) / 2;
        ugfx_blit(s, tx, ty, r->thumb->w, th, r->thumb->px, r->thumb->w);
        uui_stroke_round_rect(s, tx, ty, r->thumb->w, th, 0, UTHEME_BORDER);
        tx += r->thumb->w + p;
    }
    // THE BUTTONS' ROOM is the text's limit on the row that shows them; a
    // pinned row shows the pin alone, in the accent.
    int right = x + w - p;
    if (shows_buttons(l, index)) right -= 2 * btn_px() + ugfx_px(2) + p;
    else if (r->pinned) right -= btn_px();
    int room = right - tx, ty = y + (h - 2 * lh - ugfx_px(2)) / 2;
    if (room > 0) {
        ugfx_draw_string_elided(s, tx, ty, room, r->text ? r->text : "", ink, UGFX_TRANSPARENT);
        ugfx_draw_string_elided(s, tx, ty + lh + ugfx_px(2), room, r->meta ? r->meta : "", dim, UGFX_TRANSPARENT);
    }
    if (shows_buttons(l, index)) {
        draw_button(s, l, index, UUI_CLIPLIST_BTN_PIN, "tb-pin", r->pinned ? UTHEME_ACCENT : dim);
        draw_button(s, l, index, UUI_CLIPLIST_BTN_REMOVE, "tb-delete", dim);
    } else if (r->pinned) {
        const struct uimg *im = icon_get("tb-pin", ugfx_px(16));
        if (im) ugfx_blit_tinted(s, x + w - p - btn_px() + (btn_px() - im->w) / 2, y + (h - im->h) / 2,
                                 im->w, im->h, im->px, im->w, UTHEME_ACCENT);
    }
}

void uui_cliplist_init(struct uui_cliplist *l) {
    memset(l, 0, sizeof *l);
    l->hot_row = -1;
    uui_grid_init(&l->grid, ugfx_px(200), uui_cliplist_row_h());
    l->grid.ring = 1;
    uui_grid_set(&l->grid, 0, cell, l);
}

void uui_cliplist_reset(struct uui_cliplist *l, const struct uui_cliplist_row *rows, int count, int focus) {
    l->rows = rows;
    l->count = count;
    l->grid.cell_h = uui_cliplist_row_h();
    l->hot_btn = UUI_CLIPLIST_BTN_NONE;
    l->hot_row = -1;
    uui_grid_set(&l->grid, count, cell, l);
    if (focus >= count) focus = count - 1;
    uui_grid_select(&l->grid, count ? (focus < 0 ? 0 : focus) : -1);
}

void uui_cliplist_set(struct uui_cliplist *l, const struct uui_cliplist_row *rows, int count) {
    uui_cliplist_reset(l, rows, count, 0);
    // AT THE TOP, after the select: selecting row 0 in a list not yet laid
    // out (no height) scrolls it "into view" of nothing.
    l->grid.scroll = 0;
}

int uui_cliplist_focused(const struct uui_cliplist *l) {
    int i = l->grid.selected;
    return i >= 0 && i < l->count ? i : -1;
}

// --- ops: the grid's, with the row as wide as the list ------------------------

static void cl_natural(const void *w, int *ow, int *oh) {
    (void)w;
    *ow = ugfx_px(320) + uui_scrollbar_overlay_width();
    *oh = uui_cliplist_row_h() * 5;
}

static void cl_geometry(void *w, int x, int y, int ww, int hh) {
    struct uui_cliplist *l = w;
    // ONE COLUMN: the cell is the list's width less the overlay bar.
    int cw = ww - uui_scrollbar_overlay_width();
    l->grid.cell_w = cw > 1 ? cw : 1;
    l->grid.cell_h = uui_cliplist_row_h();
    uui_grid_ops.set_geometry(w, x, y, ww, hh);
}

static void cl_bounds(const void *w, int *x, int *y, int *ow, int *oh) { uui_grid_ops.bounds(w, x, y, ow, oh); }
static void cl_draw(struct ugfx_surface *s, const void *w) { uui_grid_ops.draw(s, w); }
static int  cl_hit(const void *w, int cx, int cy) { return uui_grid_ops.hit(w, cx, cy); }
static int  cl_key(void *w, int key, unsigned mods) { return uui_grid_ops.key(w, key, mods); }
static void cl_focused(void *w, int f) { uui_grid_ops.set_focused(w, f); }
static int  cl_accepts(const void *w) { return uui_grid_ops.accepts_focus(w); }
static int  cl_press(void *w, int cx, int cy, unsigned mods) { return uui_grid_ops.press(w, cx, cy, mods); }
static int  cl_release(void *w, int cx, int cy) { return uui_grid_ops.release(w, cx, cy); }
static int  cl_wheel(void *w, int notches) { return uui_grid_ops.wheel(w, notches); }

static int cl_motion(void *w, int cx, int cy, unsigned b) {
    struct uui_cliplist *l = w;
    int moved = uui_grid_ops.motion(w, cx, cy, b);
    int row, btn = b ? UUI_CLIPLIST_BTN_NONE : uui_cliplist_button_at(l, cx, cy, &row);
    if (btn == UUI_CLIPLIST_BTN_NONE) row = -1;
    if (btn != l->hot_btn || row != l->hot_row) {
        l->hot_btn = btn;
        l->hot_row = row;
        moved = 1;
    }
    return moved;
}

static void cl_describe(const void *w, const struct uui_describe *d) {
    uui_grid_ops.describe(w, d);
    const struct uui_cliplist *l = w;
    uui_describe_int(d, "count", l->count);
    uui_describe_int(d, "hot_button", l->hot_btn);
}

const struct uui_widget_ops uui_cliplist_ops = {
    .natural_size = cl_natural,
    .set_geometry = cl_geometry,
    .bounds = cl_bounds,
    .draw = cl_draw,
    .hit = cl_hit,
    .key = cl_key,
    .set_focused = cl_focused,
    .accepts_focus = cl_accepts,
    .press = cl_press,
    .motion = cl_motion,
    .release = cl_release,
    .wheel = cl_wheel,
    .describe = cl_describe,
};
