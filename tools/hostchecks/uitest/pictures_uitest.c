// What Retro Launcher's redesign asked of three widgets (2026-12-27):
//   - uui_grid's `click_opens`: one click opens a cell, where a plain grid
//     wants two; a press that leaves the cell opens nothing;
//   - uui_grid's wheel: a grid of tall cells moves one row a notch, not the
//     two that skip most of what was on the screen;
//   - uui_grid's sections: cells parted under headings that scroll with them,
//     found by a click, stepped over by the keys, their title and action clicked;
//   - uui_textbox's `icon`: the text, the caret and a click move right by the
//     same amount, and without one the field is as it was;
//   - uui_tree's picture tiles: such a row's picture is drawn, at the size the
//     tree says, its label clear of it, and a tree with no tiles is unmoved.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "media/uimg.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_grid.h"
#include "keyboard.h"
#include "ui/uui_textbox.h"
#include "ui/uui_tree.h"
#include "ui/uui_widget.h"
#include "uitest.h"

static void cell(struct ugfx_surface *s, void *ctx, int i, int x, int y, int w, int h, int state) {
    (void)ctx; (void)i; (void)state;
    ugfx_draw_string_clipped(s, x + 4, y + 4, w - 8, "cell", UTHEME_TEXT, UTHEME_PANEL_BG);
    (void)h;
}

static void grid_checks(void) {
    static struct uui_grid g;
    struct uui_item it[] = { { .ops = &uui_grid_ops, .widget = &g, .id = 1, .name = "grid" } };
    struct uitest_win win;
    uui_grid_init(&g, 90, 60);
    uui_grid_set(&g, 60, cell, 0);
    uitest_window(&win, it, 1, 0, 300, 400);
    uui_grid_ops.set_geometry(&g, 0, 0, 300, 400);
    uitest_frame(&win);

    uitest_click_in(&win, "grid", 30, 30);
    uitest_check_int("a plain grid: one click selects", g.selected, 0);
    uitest_check_int("...and opens nothing", uui_grid_take(&g), -1);
    g.click_opens = 1;
    uitest_click_in(&win, "grid", 130, 30);
    uitest_check_int("click_opens: one click opens the cell under it", uui_grid_take(&g), 1);
    uitest_check_int("...once", uui_grid_take(&g), -1);
    uui_grid_ops.press(&g, 30, 30, 0);
    uui_grid_ops.release(&g, 130, 30);
    uitest_check_int("a press let go over another cell opens neither", uui_grid_take(&g), -1);

    uui_grid_ops.wheel(&g, -1);
    uitest_check_int("a notch over small cells is two rows", g.scroll, 2 * g.cell_h);
    g.scroll = 0;
    g.cell_h = 180;
    uui_grid_ops.wheel(&g, -1);
    uitest_check_int("...and over cells a view holds two of, one", g.scroll, 180);
    uitest_window_free(&win);
}

// Three columns of 90; sections of 1, none, 5 and 4 cells: rows 0 | 1-3, 4-5 | 6-8, 9.
static void section_checks(void) {
    static struct uui_grid g;
    static const struct uui_grid_section SEC[] = {
        { .title = "All", .note = "10", .action = "Sort", .count = 1, .big = 1 },
        { .title = "None", .count = 0, .opens = 1 },
        { .title = "Five", .count = 5, .opens = 1 },
        { .title = "Four", .count = 4 },
    };
    struct uui_item it[] = { { .ops = &uui_grid_ops, .widget = &g, .id = 1, .name = "grid" } };
    struct uitest_win win;
    uui_grid_init(&g, 90, 60);
    g.click_opens = 1;
    uui_grid_set_sections(&g, SEC, 4);
    uui_grid_set(&g, 10, cell, 0);
    uitest_window(&win, it, 1, 0, 300, 200);
    uui_grid_ops.set_geometry(&g, 0, 0, 300, 200);
    uitest_frame(&win);
    int x, y, w, h, at[10][2], col = uui_grid_cell_width(&g), ok = 1;
    // Each cell is where a click finds it, from the scroll that shows it, and starts its section's row.
    for (int i = 0; i < 10; i++) {
        uui_grid_select(&g, i);
        ok &= uui_grid_cell_rect(&g, i, &x, &y, &w, &h) && y >= 0 && y + h <= 200;
        at[i][0] = x;
        at[i][1] = y + g.scroll;
        uui_grid_ops.press(&g, x + w / 2, y + h / 2, 0);
        uui_grid_ops.release(&g, x + w / 2, y + h / 2);
        ok &= uui_grid_take(&g) == i;
    }
    utest_check_detail(ok, "sections: every cell is brought whole into view and clicked where it is", "a cell is not");
    utest_check_detail(at[1][0] == 0 && at[4][0] == 0 && at[6][0] == 0 && at[9][0] == 0 && at[3][0] == 2 * col,
                       "...each section starts a row of its own", "it does not");
    utest_check_detail(at[1][1] > at[0][1] + 60 && at[6][1] > at[4][1] + 60 && at[4][1] == at[1][1] + 60,
                       "...with room for its heading over it, and none inside it", "no room");

    static const struct { int from, key, to; const char *why; } KEYS[] = {
        { 0, KEY_ARROW_DOWN, 1, "Down over a heading, and over a section with nothing in it" },
        { 1, KEY_ARROW_UP, 0, "...Up back" },
        { 3, KEY_ARROW_UP, 0, "Up to a shorter row: its last" },
        { 3, KEY_ARROW_DOWN, 5, "Down to a shorter row of its own section: its last" },
        { 5, KEY_ARROW_DOWN, 7, "Down keeps the column" },
        { 9, KEY_ARROW_DOWN, 9, "Down on the last row stays" },
        { 0, KEY_PAGE_DOWN, 6, "Page Down is the rows a view holds" },
        { 6, KEY_PAGE_DOWN, 9, "...and the last cell past the end" },
        { 9, KEY_PAGE_UP, 1, "Page Up goes back over headings" },
        { 9, KEY_HOME, 0, "Home" },
    };
    for (unsigned i = 0; i < sizeof KEYS / sizeof KEYS[0]; i++) {
        uui_grid_select(&g, KEYS[i].from);
        uui_grid_ops.key(&g, KEYS[i].key, 0);
        uitest_check_int(KEYS[i].why, g.selected, KEYS[i].to);
    }
    uitest_check_int("the first cell brings the page's title with it", g.scroll, 0);

    int action = -1;
    ok = uui_grid_heading_rect(&g, 0, 1, &x, &y, &w, &h);
    uui_grid_ops.press(&g, x + w / 2, y + h / 2, 0);
    uui_grid_ops.release(&g, x + w / 2, y + h / 2);
    utest_check_detail(ok && uui_grid_take_heading(&g, &action) == 0 && action == 1, "a heading's action is clicked", "not taken");
    uitest_check_int("...once", uui_grid_take_heading(&g, 0), -1);
    uui_grid_heading_rect(&g, 0, 0, &x, &y, &w, &h);
    uui_grid_ops.press(&g, x + 2, y + 2, 0);
    uui_grid_ops.release(&g, x + 2, y + 2);
    uitest_check_int("a title that opens nothing is not", uui_grid_take_heading(&g, 0), -1);
    ok = uui_grid_heading_rect(&g, 2, 0, &x, &y, &w, &h);
    uui_grid_ops.press(&g, x + 2, y + 2, 0);
    uui_grid_ops.release(&g, x + 2, y + 2);
    utest_check_detail(ok && uui_grid_take_heading(&g, &action) == 2 && !action, "one that opens is", "not taken");
    uitest_check_int("...and opens no cell", uui_grid_take(&g), -1);
    uitest_window_free(&win);
}

static void textbox_checks(void) {
    static struct uui_textbox f;
    uui_textbox_init(&f, "sauna");
    uui_textbox_set_geometry(&f, 10, 10, 200, 30);
    struct { int x, y; } plain[6], led[6];
    // The leftmost x that lands on each index, found by asking the field.
    for (int pass = 0; pass < 2; pass++) {
        f.icon = pass ? "tb-find" : 0;
        for (int i = 0; i <= 5; i++) {
            int x = 0;
            while (x < 220 && uui_textbox_index_at_x(&f, x) < i) x++;
            if (pass) led[i].x = x; else plain[i].x = x;
        }
    }
    int by = led[1].x - plain[1].x, same = by > ugfx_char_h();
    for (int i = 2; i <= 5; i++) same &= led[i].x - plain[i].x == by;
    char d[64];
    snprintf(d, sizeof d, "moved by %d", by);
    utest_check_detail(same, "an icon moves where every letter is clicked, by one amount past its own width", d);
}

static const uint32_t RED = 0xFFFF0000;
static uint32_t g_px[20 * 12];
static struct uimg g_img = { .w = 20, .h = 12, .px = g_px };
static struct uui_tree_node g_nodes[] = {
    { .label = "Games", .depth = 0, .id = 1, .bold = 1 },
    { .label = "Doom", .depth = 1, .id = 2, .tile = 1, .img = &g_img },
    { .label = "Plain", .depth = 1, .id = 3 },
};

// The columns row `row` has a pixel of `want` in: how many, the first in *x0.
static int columns_of(struct uitest_win *win, int row, int rh, uint32_t want, int *x0) {
    int n = 0;
    *x0 = -1;
    for (int x = 0; x < 240; x++)
        for (int y = row * rh; y < (row + 1) * rh; y++)
            if ((uitest_pixel_at(win, x, y) & 0xFFFFFF) == (want & 0xFFFFFF)) {
                if (*x0 < 0) *x0 = x;
                n++;
                break;
            }
    return n;
}

static void tree_checks(void) {
    static struct uui_tree t;
    struct uui_item it[] = { { .ops = &uui_tree_ops, .widget = &t, .id = 1, .name = "tree" } };
    struct uitest_win win;
    for (int i = 0; i < 20 * 12; i++) g_px[i] = RED;
    uui_tree_init(&t, 0, 0, 0, 0, g_nodes, 3);
    uitest_window(&win, it, 1, 0, 240, 200);
    uui_tree_ops.set_geometry(&t, 0, 0, 240, 200);
    int w0, w1, h, x0;
    uui_tree_natural_size(&t, &w0, &h);
    uitest_frame(&win);
    uitest_check_int("a tree given no tile size draws no picture", columns_of(&win, 1, uui_tree_row_h(&t), RED, &x0), 0);

    t.tile_w = 32;
    t.tile_h = 18;
    uui_tree_natural_size(&t, &w1, &h);
    utest_check(w1 > w0, "tiles ask for room of their own");
    uitest_frame(&win);
    int rh = uui_tree_row_h(&t);
    uitest_check_int("with one, the picture is drawn whole", columns_of(&win, 1, rh, RED, &x0), 20);
    int none;
    uitest_check_int("...on its own row alone", columns_of(&win, 0, rh, RED, &none) + columns_of(&win, 2, rh, RED, &none), 0);
    // The label starts clear of the tile: the ink right of the picture begins past the tile's own edge.
    int edge = x0 + 20 + (32 - 20) / 2, ink = -1;
    for (int x = edge; x < 240 && ink < 0; x++)
        for (int y = rh; y < 2 * rh; y++) {
            uint32_t c = uitest_pixel_at(&win, x, y);
            if (((c >> 16) & 0xFF) + ((c >> 8) & 0xFF) + (c & 0xFF) < 300) { ink = x; break; }
        }
    char d[64];
    snprintf(d, sizeof d, "tile ends at %d, ink at %d", edge, ink);
    utest_check_detail(ink >= edge + 4 && ink < edge + 24, "its label is beside the tile, not on it", d);
    uitest_click_in(&win, "tree", ink + 4, rh + rh / 2);
    uitest_check_int("a click on it chooses the row", t.selected, 1);
    uitest_window_free(&win);
}

int main(void) {
    uitest_begin("pictures", "a grid one click opens, a field with an icon, a tree with picture tiles");
    grid_checks();
    section_checks();
    textbox_checks();
    tree_checks();
    return uitest_end();
}
