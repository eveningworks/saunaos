// A SIDEBAR'S OVERLAY BAR FLOATS, it reserves nothing (the File Manager's
// places column, `bar_overlay`): with more rows than fit, the selected
// row's rounded pill ends where it ends with room for them all -- not a
// classic bar's width short of it, which left a gap of chrome between the
// pill and a three-pixel thumb -- and the thumb is drawn off the box's
// right edge, where the divider beside it is. A right-aligned note stays
// put too. Asserted on pixels: the pill's right edge in both frames.
//
// A THEME THAT DRAWS THE BAR (Classic 95) gets it flush with the box, in a
// strip the rows give up -- floating, its opaque trough hid a drive's free
// space and left a gap on three sides. And an arrow held down is drawn
// pressed, in a widget on uui_sbar and in one that draws its bar itself.
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/utheme_file.h"
#include "ui/ustyle.h"
#include "ui/uui_grid.h"
#include "ui/uui_scrollbar.h"
#include "ui/uui_widget.h"
#include "ui/uui_tree.h"
#include "uitest.h"

#define ROWS 12
static struct uui_tree_node g_nodes[ROWS];
static char g_names[ROWS][16];
static struct uui_tree g_tree;
static struct uui_item g_items[] = {
    { .ops = &uui_tree_ops, .widget = &g_tree, .id = 1, .name = "tree" },
};

// The rightmost x on row `ry`'s middle line that is the selection's fill.
static int pill_right(struct uitest_win *win, int ry, int w) {
    uint32_t sel = UTHEME_SELECTION & 0xFFFFFF;
    for (int x = w - 1; x >= 0; x--)
        if ((uitest_pixel_at(win, x, ry) & 0xFFFFFF) == sel) return x;
    return -1;
}

// Is the `n` x `n` square at (x, y) the theme's part `f`, dot for dot?
static int is_part(struct uitest_win *win, const struct ustyle_face *f, int x, int y, int n) {
    static uint32_t want[64 * 64];
    if (!f || n <= 0 || n > 64) return 0;
    struct ugfx_surface s = { .pixels = want, .w = n, .h = n };
    ustyle_draw(&s, f, 0, 0, n, n, UTHEME_BUTTON_BG);
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++)
            if ((uitest_pixel_at(win, x + i, y + j) ^ want[j * n + i]) & 0xFFFFFF) return 0;
    return 1;
}

static void themed_bar(struct uitest_win *win, int W, int rh) {
    struct utheme t;
    if (!utheme_load("classic-95", &t, 0)) { utest_check(0, "Classic 95 loads"); return; }
    utheme_push(&t);
    const struct ustyle_face *up = ustyle_face(USTYLE_SCROLL_UP, 0), *dn = ustyle_face(USTYLE_SCROLL_DOWN, 0);
    const struct ustyle_face *up_in = ustyle_face(USTYLE_SCROLL_UP, UUI_STATE_PRESSED);
    const struct ustyle_face *dn_in = ustyle_face(USTYLE_SCROLL_DOWN, UUI_STATE_PRESSED);
    int a = uui_scrollbar_overlay_width(), H = 6 * rh;
    g_tree.h = H;
    g_tree.top = 0;
    g_tree.selected = 0;
    uitest_frame(win);
    utest_check(is_part(win, up, W - a, 0, a), "Classic 95: the up arrow is flush with the box's top and right");
    utest_check(is_part(win, dn, W - a, H - a, a), "...and the down arrow with its bottom");
    int pill = pill_right(win, rh / 2, W);
    utest_checkf(pill > 0 && pill < W - a, "...and the rows end before the bar (row to %d, bar from %d)", pill, W - a);
    uitest_check_int("a press beside the bar is a row's", uui_tree_hit(&g_tree, W - a - 1, rh / 2), 0);

    uitest_press_at(win, W - a / 2, H - a / 2);
    uitest_frame(win);
    uitest_check_int("the down arrow scrolls a row", g_tree.top, 1);
    utest_check(is_part(win, dn_in, W - a, H - a, a), "...and is drawn pressed while it is held");
    utest_check(is_part(win, up, W - a, 0, a), "...the other one not");
    uitest_motion_at(win, W / 2, H / 2, 1);
    uitest_frame(win);
    utest_check(is_part(win, dn, W - a, H - a, a), "it comes up while the pointer is off it");
    uitest_motion_at(win, W - a / 2, H - a / 2, 1);
    uitest_frame(win);
    utest_check(is_part(win, dn_in, W - a, H - a, a), "...and goes down again on the way back");
    uitest_release_at(win, W - a / 2, H - a / 2);
    uitest_frame(win);
    utest_check(is_part(win, dn, W - a, H - a, a), "let go, it is up");
    g_tree.top = 0;
    uitest_press_at(win, W - a / 2, a / 2);
    uitest_frame(win);
    utest_check(is_part(win, up_in, W - a, 0, a), "the up arrow goes down at the top too, where nothing scrolls");
    uitest_motion_at(win, W / 2, H / 2, 0);   // the release was never heard
    uitest_frame(win);
    utest_check(is_part(win, up, W - a, 0, a), "a move with no button lets it go");
    utheme_pop();
}

static void cell(struct ugfx_surface *s, void *ctx, int i, int x, int y, int w, int h, int state) {
    (void)s; (void)ctx; (void)i; (void)x; (void)y; (void)w; (void)h; (void)state;
}

// uui_grid keeps no uui_sbar: it hands the painter its own geometry.
static void grid_arrow(void) {
    struct utheme t;
    if (!utheme_load("classic-95", &t, 0)) return;   // said above
    utheme_push(&t);
    static struct uui_grid g;
    static struct uui_item it[] = { { .ops = &uui_grid_ops, .widget = &g, .id = 1, .name = "grid" } };
    struct uitest_win win;
    int W = 200, H = 160, a = uui_scrollbar_overlay_width();
    uitest_window(&win, it, 1, 0, W, H);
    uui_grid_init(&g, 40, 40);
    uui_grid_set(&g, 200, cell, 0);
    g.x = g.y = 0; g.w = W; g.h = H;
    uitest_press_at(&win, W - a / 2, H - a / 2);
    uitest_frame(&win);
    utest_check(g.scroll > 0 && is_part(&win, ustyle_face(USTYLE_SCROLL_DOWN, UUI_STATE_PRESSED), W - a, H - a, a),
                "a grid's down arrow scrolls it and is drawn pressed");
    uitest_release_at(&win, W - a / 2, H - a / 2);
    uitest_frame(&win);
    utest_check(is_part(&win, ustyle_face(USTYLE_SCROLL_DOWN, 0), W - a, H - a, a), "...and up when let go");
    uitest_window_free(&win);
    utheme_pop();
}

int main(void) {
    uitest_begin("treebar", "a sidebar's overlay bar floats over its rows");
    for (int i = 0; i < ROWS; i++) {
        snprintf(g_names[i], sizeof g_names[i], "Place %d", i);
        g_nodes[i] = (struct uui_tree_node){ g_names[i], 0, i + 1 };
    }
    uui_tree_init(&g_tree, 0, 0, 0, 0, g_nodes, ROWS);
    g_tree.sel_style = UUI_SEL_ROUNDED;
    g_tree.bar_overlay = 1;
    g_tree.selected = 0;
    int W = 200, rh = uui_tree_row_h(&g_tree);
    struct uitest_win win;
    uitest_window(&win, g_items, 1, 0, W, ROWS * rh + 40);
    g_tree.x = 0; g_tree.y = 0; g_tree.w = W; g_tree.h = ROWS * rh + 20;   // room for every row
    uitest_frame(&win);
    int all = pill_right(&win, rh / 2, W);
    uitest_check_int("with room for every row there is no bar", uui_tree_scrollbar_visible(&g_tree), 0);

    g_tree.h = 4 * rh;   // a short window: the column scrolls
    uitest_frame(&win);
    int some = pill_right(&win, rh / 2, W);
    uitest_check_int("a short column has a bar", uui_tree_scrollbar_visible(&g_tree), 1);
    utest_checkf(all > 0 && some >= all - 2,
                 "the selected pill ends where it does without a bar (%d, without %d)", some, all);
    // The thumb, off the box's right edge: its columns, on a line through it.
    g_tree.selected = -1;   // nothing lit on the line scanned
    uitest_frame(&win);
    int ty = ugfx_px(6) + 4, t0 = -1, t1 = -1;
    uint32_t ground = uitest_pixel_at(&win, W - 30, 3 * rh + rh / 2) & 0xFFFFFF;
    for (int x = W - 24; x < W; x++)
        if ((uitest_pixel_at(&win, x, ty) & 0xFFFFFF) != ground) { if (t0 < 0) t0 = x; t1 = x; }
    utest_checkf(t0 > 0 && t1 < W - 1, "the thumb is drawn, inset from the edge (columns %d-%d of %d)", t0, t1, W);

    // A ROW'S ACTION BUTTON UNDER THE OVERLAY STRIP KEEPS ITS CLICKS (Eject on
    // a drive): row 3 is clear of the thumb, which sits at the top. The rows
    // run under the bar's strip, so the button's right end is inside it --
    // found by hover, as the host loads no icons to look for. Asked first,
    // the bar took both the hover and the press there, and paged the column.
    g_nodes[3].action = "tb-eject";
    uitest_frame(&win);
    int ay = 3 * rh + rh / 2, strip = W - uui_sbar_width() - ugfx_px(3), lit = -1;
    for (int x = W - 1; x >= strip && lit < 0; x--) {
        uitest_motion_at(&win, x, ay, 0);
        if (g_tree.action_hot == 3) lit = x;
    }
    utest_checkf(lit >= 0, "the button lights under the bar's strip (x %d, strip from %d)", lit, strip);
    int top_before = g_tree.top;
    uitest_click_at(&win, lit >= 0 ? lit : strip, ay);
    uitest_check_int("a click there fires the button's action", uui_tree_take_action(&g_tree), 4);
    uitest_check_int("and does not scroll the column", g_tree.top, top_before);
    g_nodes[3].action = 0;
    themed_bar(&win, W, rh);
    uitest_window_free(&win);
    grid_arrow();
    return uitest_end();
}
