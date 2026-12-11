// A TREE THAT REORDERS ITS ROWS, AND ITS SCROLLBAR: a drag of the thumb
// scrolls and picks up no row (Retro Launcher's sidebar, 2026-12-11: with
// a folder clicked first, dragging the bar's thumb carried that folder --
// the press on the bar returned before forgetting the last press's row,
// the file view's bug of the same shape). A drag that starts on a row
// still picks it up, so the check cannot pass by turning reordering off.
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "ui/ugfx.h"
#include "ui/uui_widget.h"
#include "ui/uui_tree.h"
#include "uitest.h"

#define ROWS 40

static struct uui_tree_node g_nodes[ROWS];
static char g_names[ROWS][16];
static struct uui_tree g_tree;
static struct uui_item g_items[] = {
    { .ops = &uui_tree_ops, .widget = &g_tree, .id = 1, .name = "tree" },
};
static int g_picked = -1, g_starts;

static int can_drag(void *ctx, int id) {
    (void)ctx;
    g_starts++;
    g_picked = id;
    return 1;
}

static int can_insert(void *ctx, int from, int after, int before) {
    (void)ctx; (void)from; (void)after; (void)before;
    return 1;
}

int main(void) {
    uitest_begin("tree_reorder", "a reordering tree: its thumb drags the view, never the last row clicked");
    for (int i = 0; i < ROWS; i++) {
        snprintf(g_names[i], sizeof g_names[i], "folder %d", i);
        g_nodes[i] = (struct uui_tree_node){ g_names[i], 0, 100 + i };
    }
    uui_tree_init(&g_tree, 0, 0, 0, 0, g_nodes, ROWS);
    uui_tree_set_reorder(&g_tree, can_drag, can_insert, 0);
    struct uitest_win win;
    uitest_window(&win, g_items, 1, 0, 240, 200);
    g_tree.x = 0; g_tree.y = 0; g_tree.w = 240; g_tree.h = 200;
    int rh = uui_tree_row_h(&g_tree), bx = 240 - uui_sbar_width() / 2;
    uitest_frame(&win);
    utest_check(uui_tree_scrollbar_visible(&g_tree), "forty rows in 200 pixels: the tree has a scrollbar");

    // A row clicked, then the thumb (at the bar's top) dragged down.
    uitest_click_at(&win, 60, rh * 2 + rh / 2);
    uitest_drag_at(&win, bx, 4, bx, 120, 8);
    uitest_frame(&win);
    char d[64];
    snprintf(d, sizeof d, "top %d, %d drag(s) started (id %d)", g_tree.top, g_starts, g_picked);
    utest_check_detail(g_tree.top > 0, "the thumb's drag scrolls the tree", d);
    utest_check_detail(g_starts == 0, "...and picks up no row, not the one clicked before", d);

    // A drag from a row still picks that row up.
    int y = rh / 2;
    uitest_drag_at(&win, 60, y, 60, y + 3 * rh, 8);
    snprintf(d, sizeof d, "%d drag(s) started (id %d)", g_starts, g_picked);
    utest_check_detail(g_starts == 1 && g_picked == 100 + g_tree.top, "a drag from a row picks that row up", d);

    uitest_window_free(&win);
    return uitest_end();
}
