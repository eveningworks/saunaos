// tree_picture_uitest.c -- a picture tile before a row's label (uui_tree's `tile`): one the tile's own size is the
// tile, its corners rounded; a smaller one stands on the pale ground. Retro Launcher's sidebar draws both.
#include <stdlib.h>
#include "media/uimg.h"
#include "ui/ugfx.h"
#include "ui/uui_tree.h"
#include "ui/uui_widget.h"
#include "uitest.h"

#define RED 0xFFD01010u
static struct uui_tree_node g_nodes[2];
static struct uui_tree g_tree;
static struct uui_item g_items[] = { { .ops = &uui_tree_ops, .widget = &g_tree, .id = 1, .name = "tree" } };

static struct uimg solid(int w, int h) {
    struct uimg im = { .w = w, .h = h, .px = malloc(sizeof(uint32_t) * (size_t)(w * h)) };
    for (int i = 0; i < w * h; i++) im.px[i] = RED;
    return im;
}

// The red pixels of row `row`, and the box they fill.
static int red(struct uitest_win *win, int row, int rh, int W, int box[4]) {
    int n = 0;
    box[0] = W; box[1] = 1 << 20; box[2] = box[3] = -1;
    for (int y = row * rh; y < (row + 1) * rh; y++)
        for (int x = 0; x < W; x++) {
            if ((uitest_pixel_at(win, x, y) & 0xFFFFFF) != (RED & 0xFFFFFF)) continue;
            n++;
            if (x < box[0]) box[0] = x;
            if (y < box[1]) box[1] = y;
            if (x > box[2]) box[2] = x;
            if (y > box[3]) box[3] = y;
        }
    return n;
}

int main(void) {
    uitest_begin("tree_picture", "a tree's picture tiles");
    int W = 200, tw = 40, th = 30, b[4];
    struct uimg whole = solid(tw, th), small = solid(16, 16);
    g_nodes[0] = (struct uui_tree_node){ .label = "Whole", .id = 1, .tile = 1, .img = &whole };
    g_nodes[1] = (struct uui_tree_node){ .label = "Small", .id = 2, .tile = 1, .img = &small };
    uui_tree_init(&g_tree, 0, 0, 0, 0, g_nodes, 2);
    g_tree.tile_w = tw;
    g_tree.tile_h = th;
    g_tree.row_h = th + 8;
    int rh = uui_tree_row_h(&g_tree);
    struct uitest_win win;
    uitest_window(&win, g_items, 1, 0, W, 2 * rh + 20);
    g_tree.x = g_tree.y = 0; g_tree.w = W; g_tree.h = 2 * rh + 20;
    uitest_frame(&win);

    int n = red(&win, 0, rh, W, b);
    utest_checkf(b[2] - b[0] + 1 == tw && b[3] - b[1] + 1 == th, "a picture of the tile's size fills it (%d x %d of %d x %d)",
                 b[2] - b[0] + 1, b[3] - b[1] + 1, tw, th);
    int corners = 0;
    for (int k = 0; k < 4; k++)
        corners += (uitest_pixel_at(&win, k & 1 ? b[2] : b[0], k & 2 ? b[3] : b[1]) & 0xFFFFFF) == (RED & 0xFFFFFF);
    utest_checkf(!corners && n < tw * th && n > tw * th - 60, "...its four corners rounded off (%d square, %d of %d red)", corners,
                 n, tw * th);
    n = red(&win, 1, rh, W, b);
    utest_checkf(n == 16 * 16, "a smaller one is drawn as it is, square (%d red)", n);

    uitest_window_free(&win);
    uimg_free(&whole);
    uimg_free(&small);
    return uitest_end();
}
