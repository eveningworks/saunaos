// The one bar in an app WITHOUT on_command (ui/uui_onebar.h's four calls),
// run headless by uapp: Ctrl+M arrives as Enter's 0x0D, and with a button
// focused it must reach the app's on_key -- not press the button -- and an
// on_command app's bar must be folded before its first layout, not at its
// first resize.
//
// THE APP IS IN THIS FILE (uitest_app_main): a menu bar, a toolbar with a
// ≡, a lone button in the focus ring; on_key and on_widget as Disks has them.
#include <stdio.h>
#include <string.h>

#include "uitest_app.h"
#include "ui/uapp.h"
#include "ui/uui_menubar.h"
#include "ui/uui_toolbar.h"
#include "ui/uui_onebar.h"
#include "ui/uui_button.h"
#include "ui/uui_focus.h"
#include "ui/uui_layout.h"
#include "ui/utheme.h"
#include "base/ulog.h"
#include "keyboard.h"

enum { CMD_OPEN = 1, CMD_MENU, CMD_ACT };

static const struct uui_menu_item FILE_ROWS[] = { UUI_MENU("Open", CMD_OPEN, 0) };
static const struct uui_menu_item BAR[] = { UUI_SUBMENU("File", FILE_ROWS) };
static const struct uui_toolbar_item TB[] = {
    { "tb-open", "Open", CMD_OPEN, 0, 0, 0, 0 },
    { "tb-menu", "Menu", CMD_MENU, 0, UUI_TB_END, 0, 0 },
};

static struct uui_menubar g_menu;
static struct uui_toolbar g_tb;
static struct uui_button g_act;
static struct uui_item g_items[3];
static struct uui_layout g_root;
static struct uui_focusable g_ring[1];
static struct uui_focus g_focus;

static void on_widget(struct uapp *a, int id, int reason) {
    (void)reason;
    int code = id == 1 ? uui_menubar_take_code(&g_menu) : id == 2 ? uui_toolbar_take_code(&g_tb) : 0;
    if (uui_onebar_command(&g_menu, "onebarapp", code)) { uapp_redraw(a); return; }
    if (code == CMD_MENU) uui_onebar_open(&g_menu, &g_tb, CMD_MENU);
    uapp_redraw(a);
}

static void on_action(struct uapp *a, int code) {
    (void)a;
    ulogf("onebarapp: pressed %d\n", code);
}

static void on_key(struct uapp *a, int key, unsigned mods) {
    int code;
    if (uui_menubar_key(&g_menu, key, &code)) { uapp_redraw(a); return; }
    if (uui_onebar_key(&g_menu, "onebarapp", key, mods)) uapp_redraw(a);
}

int uitest_app_main(int argc, char **argv) {
    (void)argc; (void)argv;
    uui_menubar_init(&g_menu, BAR, 1);
    uui_onebar_load(&g_menu, "onebarapp");
    uui_toolbar_init(&g_tb, TB, 2);
    uui_button_init(&g_act, 0, 0, 0, 0, "Act", UUI_ROLE(control_bg), UUI_ROLE(text), CMD_ACT);
    g_items[0] = (struct uui_item){ .ops = &uui_menubar_ops, .widget = &g_menu, .flags = UUI_FILL_W, .id = 1, .name = "menu" };
    g_items[1] = (struct uui_item){ .ops = &uui_toolbar_ops, .widget = &g_tb, .flags = UUI_FILL_W, .id = 2, .name = "toolbar" };
    g_items[2] = (struct uui_item){ .ops = &uui_button_ops, .widget = &g_act, .id = 3, .name = "act" };
    g_root = (struct uui_layout){ .dir = UUI_COLUMN, .items = g_items, .count = 3 };
    g_ring[0] = (struct uui_focusable){ &g_act, &uui_button_ops };
    uui_focus_init(&g_focus, g_ring, 1);
    g_focus.current = 0;
    struct uapp_desc desc = {
        .title = "One bar", .app_id = "onebarapp", .cells_w = 50, .cells_h = 12,
        .layout = &g_root, .widgets = g_items, .widget_count = 3, .focus = &g_focus,
        .on_widget = on_widget, .on_action = on_action, .on_key = on_key,
    };
    return uapp_run(&desc);
}

static int pressed_since(size_t mark) {
    char line[96];
    return uitest_log_find(mark, "onebarapp: pressed ", line, sizeof line);
}

int main(void) {
    uitest_begin("onebarapp", "the one bar's Ctrl+M in an app without on_command, past a focused button");
    char *argv[] = { "onebarapp", NULL };
    if (!uitest_app_start(1, argv)) return uitest_end();
    char d[96];

    utest_check(g_menu.folded && uui_menubar_height(&g_menu) == 0, "it opens folded: no menu bar row");

    // The control: the button really has the focus, and Enter presses it.
    size_t m = uitest_log_mark();
    uitest_app_key('\r', 0);
    utest_check(pressed_since(m), "control: Enter presses the focused button");

    m = uitest_log_mark();
    uitest_app_key(0x0D, KEY_MOD_CTRL);
    snprintf(d, sizeof d, "folded %d, pressed %d", g_menu.folded, pressed_since(m));
    utest_check_detail(!g_menu.folded && !pressed_since(m),
                       "Ctrl+M with the button focused shows the menu bar, and presses nothing", d);
    uitest_app_key(0x0D, KEY_MOD_CTRL);
    utest_check(g_menu.folded, "Ctrl+M folds it again");
    return uitest_end();
}
