// THE ROW A TREE'S RIGHT-CLICK MENU IS ABOUT stays lit while the menu is up
// (ui/uui_tree.h's menu_id): the pointer has gone into the menu, so the hover
// has not. THE APP IS IN THIS FILE, its menu opened both ways an app can: the
// toolkit's own (uui_tree_set_node_menu()) and the app's (uapp_context_menu()
// with uui_tree_menu_opened()).
//
// EVERY CHECK IS OF PIXELS WITH THE POINTER OFF THE TREE'S ROWS: read under the
// pointer, the ordinary hover would pass each of them.
#include <stdio.h>
#include <string.h>

#include "uitest_app.h"
#include "keyboard.h"
#include "ui/uapp.h"
#include "ui/uui_ctxmenu.h"
#include "ui/uui_tree.h"
#include "ui/uui_widget.h"

#define W 420
#define H 260
#define N 6

static struct uui_tree g_tree;
static struct uui_item g_items[1];
static const struct uui_tree_node NODES[N] = {
    { "Home", 0, 10 }, { "Music", 0, 11 }, { "Videos", 0, 12 }, { "Pictures", 0, 13 }, { "Bin", 0, 14 }, { "Boot", 0, 15 },
};
static const struct uui_menu_item ROWS[] = { { .label = "Open", .code = 1 }, { .label = "Rename", .code = 2 } };
static int g_ran, g_own, g_down, g_at_x, g_at_y;

static int menu_run(void *w, int code) { (void)w; g_ran = code; return 0; }
static int node_menu(void *ctx, int id, struct uui_ctxmenu_src *out) {
    (void)ctx; (void)id;
    if (g_own) return 0;
    *out = (struct uui_ctxmenu_src){ .items = ROWS, .count = 2, .run = menu_run };
    return 1;
}

static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    (void)a;
    g_down = (buttons & 0x2) != 0;
    g_at_x = x;
    g_at_y = y;
}
// The app's own: about a row of the tree, or (over the bare right half) about none.
static void on_release(struct uapp *a, int x, int y, unsigned buttons) {
    (void)x; (void)y; (void)buttons;
    if (!g_down) return;
    g_down = 0;
    uapp_context_menu(a, ROWS, 2, g_at_x, g_at_y);
    int n = uui_tree_hit(&g_tree, g_at_x, g_at_y);
    if (n >= 0) uui_tree_menu_opened(&g_tree, NODES[n].id);
}
static void on_command(struct uapp *a, int code) { (void)a; g_ran = code; }

int uitest_app_main(int argc, char **argv) {
    (void)argc; (void)argv;
    uui_tree_init(&g_tree, 0, 0, W / 2, H, NODES, N);
    uui_tree_set_node_menu(&g_tree, node_menu, 0);
    g_items[0] = (struct uui_item){ .ops = &uui_tree_ops, .widget = &g_tree, .name = "tree", .id = 1 };
    struct uapp_desc d = { .title = "Tree", .app_id = "treemenu", .w = W, .h = H,
                           .widgets = g_items, .widget_count = 1,
                           .on_press = on_press, .on_release = on_release, .on_command = on_command };
    return uapp_run(&d);
}

static int row_y(int row) { return row * uui_tree_row_h(&g_tree) + uui_tree_row_h(&g_tree) / 2; }
// The rows lit, a bit each, by a pixel left of the text; row 0 is the selected one.
static unsigned lit(void) {
    uint32_t bare = uitest_app_pixel(2, H - 4);
    unsigned m = 0;
    for (int r = 1; r < N; r++) if (uitest_app_pixel(2, row_y(r)) != bare) m |= 1u << r;
    return m;
}

static void into_menu(void) {
    const struct uui_menu_level *lv = &uui_ctxmenu_menu()->level[0];
    uitest_app_move_to(lv->x + 20, lv->y + 12, 0);
}

static void opened(const char *how, int row) {
    uitest_app_rclick_at(W / 2 - 40, row_y(row));
    utest_checkf(uui_ctxmenu_is_open(), "%s: the menu opens", how);
    into_menu();
    utest_checkf(g_tree.hovered != row && lit() == 1u << row, "%s: its row alone is lit, the pointer in the menu (hover %d, lit %x)",
                 how, g_tree.hovered, lit());
}

int main(void) {
    uitest_begin("tree_menu", "the row a tree's right-click menu is about stays lit while it is up");
    char *argv[] = { "treemenu", NULL };
    if (!uitest_app_start(1, argv)) return uitest_end();
    uint32_t chosen = uitest_app_pixel(2, row_y(0));

    for (g_own = 0; g_own < 2; g_own++) {
        const char *how = g_own ? "the app's menu" : "the toolkit's menu";
        opened(how, 2);
        uitest_app_keep(g_own ? "own" : "toolkit");
        utest_checkf(uui_tree_selected_id(&g_tree) == 10 && uitest_app_pixel(2, row_y(0)) == chosen,
                     "%s: the chosen row is as it was", how);
        uitest_app_key(0x1B, 0);
        utest_checkf(!uui_ctxmenu_is_open() && lit() == 0, "%s: Esc, and it is not lit (%x)", how, lit());

        opened(how, 2);
        const struct uui_menu_level *lv = &uui_ctxmenu_menu()->level[0];
        g_ran = 0;
        uitest_app_click_at(lv->x + 20, lv->y + 12);
        uitest_app_move_to(W - 5, H - 5, 0);
        utest_checkf(g_ran == 1 && !uui_ctxmenu_is_open() && lit() == 0, "%s: a pick runs, and it is not lit (%d, %x)", how, g_ran, lit());

        opened(how, 1);
        uitest_app_click_at(W - 5, H - 5);
        utest_checkf(!uui_ctxmenu_is_open() && lit() == 0, "%s: a click elsewhere, and it is not lit (%x)", how, lit());

        opened(how, 1);
        uitest_app_rclick_at(W / 2 - 40, row_y(5));
        into_menu();
        utest_checkf(!uui_ctxmenu_is_open() || lit() == 1u << 5, "%s: a right-click on another row moves it there (%x)", how, lit());
        uitest_app_key(0x1B, 0);

        // Another menu, about nothing in the tree: the last row stays dark.
        uitest_app_rclick_at(W / 2 + 60, row_y(1));
        into_menu();
        utest_checkf(uui_ctxmenu_is_open() && lit() == 0, "%s: a menu about no row lights none (%x)", how, lit());
        uitest_app_key(0x1B, 0);
    }
    uitest_app_close();
    return uitest_end();
}
