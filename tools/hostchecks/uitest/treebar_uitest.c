// A SIDEBAR'S OVERLAY BAR FLOATS, it reserves nothing (the File Manager's
// places column, `bar_overlay`): with more rows than fit, the selected
// row's rounded pill ends where it ends with room for them all -- not a
// classic bar's width short of it, which left a gap of chrome between the
// pill and a three-pixel thumb -- and the thumb is drawn off the box's
// right edge, where the divider beside it is. A right-aligned note stays
// put too. Asserted on pixels: the pill's right edge in both frames.
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "ui/ugfx.h"
#include "ui/utheme.h"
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
    uitest_window_free(&win);
    return uitest_end();
}
