// uui_sumlist -- sums and their answers; see ui/uui_sumlist.h.
#include "ui/uui_sumlist.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_primitives.h"
#include "ui/uui_scrollbar.h"
#include "ui/uui_describe.h"
#include <string.h>

static int pad(void) { return ugfx_px(10); }

int uui_sumlist_row_h(void) { return 2 * ugfx_char_h() + ugfx_px(18); }

// Right-aligned, or elided at its END when it does not fit: a sum's start
// is what tells it from its neighbours.
static void right_text(struct ugfx_surface *s, int x, int y, int room, const char *t, uint32_t ink) {
    int w = ugfx_text_width(t);
    if (w <= room) ugfx_draw_string(s, x + room - w, y, t, ink, UGFX_TRANSPARENT);
    else ugfx_draw_string_elided(s, x, y, room, t, ink, UGFX_TRANSPARENT);
}

static void cell(struct ugfx_surface *s, void *ctx, int index, int x, int y, int w, int h, int state) {
    (void)state;   // the selection is a ring: the row keeps its ordinary ink
    const struct uui_sumlist *l = ctx;
    if (index < 0 || index >= l->count) return;
    const struct uui_sumlist_row *r = &l->rows[index];
    int lh = ugfx_char_h(), room = w - 2 * pad();
    if (room <= 0) return;
    int ty = y + (h - 2 * lh - ugfx_px(2)) / 2;
    right_text(s, x + pad(), ty, room, r->sum ? r->sum : "", utheme_current()->text_muted);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    right_text(s, x + pad(), ty + lh + ugfx_px(2), room, r->answer ? r->answer : "", UTHEME_TEXT);
    ugfx_set_font(was);
}

void uui_sumlist_init(struct uui_sumlist *l) {
    memset(l, 0, sizeof *l);
    l->taken = -1;
    uui_grid_init(&l->grid, ugfx_px(160), uui_sumlist_row_h());
    l->grid.ring = 1;
    uui_grid_set(&l->grid, 0, cell, l);
}

void uui_sumlist_set(struct uui_sumlist *l, const struct uui_sumlist_row *rows, int count) {
    l->rows = rows;
    l->count = count;
    l->taken = -1;
    l->grid.cell_h = uui_sumlist_row_h();
    uui_grid_set(&l->grid, count, cell, l);
    l->grid.selected = -1;
    l->grid.scroll = 0;
}

int uui_sumlist_take(struct uui_sumlist *l) {
    int r = l->taken;
    l->taken = -1;
    return r < l->count ? r : -1;
}

int uui_sumlist_row_at(const struct uui_sumlist *l, int cx, int cy) {
    const struct uui_grid *g = &l->grid;
    if (!uui_hit(g->x, g->y, g->w - uui_scrollbar_overlay_width(), g->h, cx, cy)) return -1;
    int row = (cy - g->y + g->scroll) / g->cell_h;
    return row < l->count ? row : -1;
}

// --- ops: the grid's, with the row as wide as the list ------------------------

static void sl_natural(const void *w, int *ow, int *oh) {
    (void)w;
    *ow = ugfx_px(220) + uui_scrollbar_overlay_width();
    *oh = uui_sumlist_row_h() * 4;
}

static void sl_geometry(void *w, int x, int y, int ww, int hh) {
    struct uui_sumlist *l = w;
    // ONE COLUMN: the cell is the list's width less the overlay bar.
    int cw = ww - uui_scrollbar_overlay_width();
    l->grid.cell_w = cw > 1 ? cw : 1;
    l->grid.cell_h = uui_sumlist_row_h();
    uui_grid_ops.set_geometry(w, x, y, ww, hh);
}

static void sl_draw(struct ugfx_surface *s, const void *w) {
    const struct uui_sumlist *l = w;
    const struct uui_grid *g = &l->grid;
    uui_grid_ops.draw(s, w);
    if (l->count || !l->empty) return;
    int tw = ugfx_text_width(l->empty), room = g->w - 2 * pad();
    ugfx_draw_string_elided(s, g->x + (tw < room ? (g->w - tw) / 2 : pad()), g->y + uui_sumlist_row_h(),
                            room, l->empty, utheme_current()->text_muted, UGFX_TRANSPARENT);
}

static int sl_key(void *w, int key, unsigned mods) {
    struct uui_sumlist *l = w;
    int used = uui_grid_ops.key(w, key, mods);
    int row = uui_grid_take(&l->grid);
    if (row >= 0) l->taken = row;
    return used;
}

static void sl_focused(void *w, int f) {
    struct uui_sumlist *l = w;
    // The first row IN VIEW: Tab into a scrolled list must not scroll it back.
    if (f && l->grid.selected < 0 && l->count) {
        int top = (l->grid.scroll + l->grid.cell_h - 1) / l->grid.cell_h;
        l->grid.selected = top < l->count ? top : l->count - 1;
    }
    if (!f) l->grid.selected = -1;
    uui_grid_ops.set_focused(w, f);
}

static int sl_release(void *w, int cx, int cy) {
    struct uui_sumlist *l = w;
    int armed = l->grid.bar_drag ? -1 : l->grid.armed;
    int used = uui_grid_ops.release(w, cx, cy);
    (void)uui_grid_take(&l->grid);   // a double click is two clicks, each its own
    if (armed >= 0 && uui_sumlist_row_at(l, cx, cy) == armed) l->taken = armed;
    return used;
}

static void sl_bounds(const void *w, int *x, int *y, int *ow, int *oh) { uui_grid_ops.bounds(w, x, y, ow, oh); }
static int  sl_hit(const void *w, int cx, int cy) { return uui_grid_ops.hit(w, cx, cy); }
static int  sl_accepts(const void *w) { return uui_grid_ops.accepts_focus(w); }
static int  sl_press(void *w, int cx, int cy, unsigned mods) { return uui_grid_ops.press(w, cx, cy, mods); }
static int  sl_motion(void *w, int cx, int cy, unsigned b) { return uui_grid_ops.motion(w, cx, cy, b); }
static int  sl_wheel(void *w, int notches) { return uui_grid_ops.wheel(w, notches); }

static void sl_describe(const void *w, const struct uui_describe *d) {
    uui_grid_ops.describe(w, d);
    uui_describe_int(d, "count", ((const struct uui_sumlist *)w)->count);
}

const struct uui_widget_ops uui_sumlist_ops = {
    .natural_size = sl_natural,
    .set_geometry = sl_geometry,
    .bounds = sl_bounds,
    .draw = sl_draw,
    .hit = sl_hit,
    .key = sl_key,
    .set_focused = sl_focused,
    .accepts_focus = sl_accepts,
    .press = sl_press,
    .motion = sl_motion,
    .release = sl_release,
    .wheel = sl_wheel,
    .describe = sl_describe,
};
