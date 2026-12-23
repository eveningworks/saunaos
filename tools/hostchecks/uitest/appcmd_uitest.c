// desc.on_command (ui/uapp.h, docs/design/app-commands-design.md): one door
// for every way a command is given. A small app of its own -- a menu bar, a
// toolbar with a ≡, a button and a text field -- run headless by uapp
// (tools/lib/uitest/uitest_app.h), each route driven and the code that
// reached on_command read back.
//
// Stage 1b's standard commands too (ui/uui_stdcmd.h): a .ui file's std=
// rows as the builder fills them in, and File > Exit, Help > Keyboard
// shortcuts and Help > About carried out by uapp, never delivered.
//
// THE APP IS IN THIS FILE: it defines uitest_app_main itself, so no
// `uitest-app:` line, and the test reads its widgets' rects straight from
// the structs (one process, the app parked while the test runs).
#include <stdio.h>
#include <string.h>

#include "uitest_app.h"
#include "ui/uapp.h"
#include "ui/uui_keycapture.h"
#include "ui/uui_menubar.h"
#include "ui/uui_toolbar.h"
#include "ui/uui_button.h"
#include "ui/uui_textbox.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_layout.h"
#include "ui/uui_focus.h"
#include "ui/uui_builder.h"
#include "ui/utheme.h"
#include "base/ulog.h"
#include "keyboard.h"

enum { CMD_SAVE = 10, CMD_COPY, CMD_GONE, CMD_NEXT, CMD_FIND, CMD_ACT, CMD_DEL, CMD_RECENT, CMD_ONE };

static const struct uui_menu_item RECENT_M[] = {
    UUI_MENU("notes.txt", CMD_ONE, "Ctrl+1"),   // enabled itself, in a greyed branch
};
static const struct uui_menu_item FILE_M[] = {
    UUI_MENU("Save", CMD_SAVE, "Ctrl+S"),
    UUI_SUBMENU_CODE("Recent", RECENT_M, CMD_RECENT),   // always DISABLED
    UUI_MENU_SEP,
    UUI_MENU("Exit", UUI_CMD_QUIT, "Alt+F4"),   // std=quit, as the builder makes it
};
static const struct uui_menu_item HELP_M[] = {
    UUI_MENU("Keyboard shortcuts", UUI_CMD_KEYS, "F1"),
    UUI_MENU("About Commands", UUI_CMD_ABOUT, 0),
};
static const struct uui_menu_item EDIT_M[] = {
    UUI_MENU("Copy", CMD_COPY, "Ctrl-C"),   // the older C menus' dash
    UUI_MENU("Gone", CMD_GONE, "Ctrl+G"),   // always DISABLED
    UUI_MENU("Delete", CMD_DEL, "Del"),
    UUI_MENU("Next", CMD_NEXT, "F8"),
};
static const struct uui_menu_item BAR[] = {
    UUI_SUBMENU("File", FILE_M),
    UUI_SUBMENU("Edit", EDIT_M),
    UUI_SUBMENU("Help", HELP_M),
};
static const struct uui_toolbar_item TB[] = {
    { "tb-save", "Save", CMD_SAVE, 0, 0, 0, 0 },
    { "tb-find", "Find", CMD_FIND, 0, 0, "Ctrl+F", 0 },
    { "tb-menu", "Menu", UUI_CMD_MENU, 0, UUI_TB_END, "Alt+M", 0 },
};

static struct uui_menubar g_menu;
static struct uui_toolbar g_tb;
static struct uui_button g_act;
static struct uui_textbox g_field;
static struct uui_dropdown g_pick;
static struct uui_keycapture g_cap;
static struct uapp *g_rec_app;
static const char *const PICKS[] = { "One", "Two", "Three" };
static struct uui_item g_items[5];
static struct uui_layout g_root;
static struct uui_focusable g_ring[3];
static struct uui_focus g_focus;

static void on_command(struct uapp *a, int code) {
    (void)a;
    ulogf("appcmd: command %d\n", code);
}

// The app's right-click menu: a greyed row, then one that acts.
static const struct uui_menu_item CTX_M[] = {
    UUI_MENU("Gone", CMD_GONE, "Ctrl+G"),
    UUI_MENU("Next", CMD_NEXT, "F8"),
};
static int g_ctx_armed;
static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    (void)a; (void)x; (void)y;
    g_ctx_armed = (buttons & 0x2) != 0;
}
static void on_release(struct uapp *a, int x, int y, unsigned buttons) {
    (void)buttons;
    if (g_ctx_armed) uapp_context_menu(a, CTX_M, 2, x, y);
    g_ctx_armed = 0;
}

// The app's content claims F8 while this is set (Qt's ShortcutOverride).
static int g_claim_f8;
static int wants_key(struct uapp *a, int key, unsigned mods) {
    (void)a; (void)mods;
    return g_claim_f8 && key == KEY_F8;
}

static void recording(void *ctx, int on) { (void)ctx; uapp_inhibit_shortcuts(g_rec_app, on); }

static void on_key(struct uapp *a, int key, unsigned mods) {
    g_rec_app = a;
    ulogf("appcmd: key %d mods %u\n", key, mods);
}

// Refused the first time, so the test goes on: what File > Exit must reach.
static int on_close(struct uapp *a) {
    static int asked;
    (void)a;
    ulog("appcmd: on_close\n");
    return asked++ > 0;
}

static unsigned item_flags(int code) { return code == CMD_GONE || code == CMD_RECENT ? UUI_MI_DISABLED : 0; }

int uitest_app_main(int argc, char **argv) {
    (void)argc; (void)argv;
    uui_menubar_init(&g_menu, BAR, 3);
    uui_toolbar_init(&g_tb, TB, 3);
    uui_button_init(&g_act, 0, 0, 0, 0, "Act", UUI_ROLE(control_bg), UUI_ROLE(text), CMD_ACT);
    uui_textbox_init(&g_field, "some text");
    // No ids on the bars: uapp gives them theirs.
    g_items[0] = (struct uui_item){ .ops = &uui_menubar_ops, .widget = &g_menu, .flags = UUI_FILL_W, .name = "menu" };
    g_items[1] = (struct uui_item){ .ops = &uui_toolbar_ops, .widget = &g_tb, .flags = UUI_FILL_W, .name = "toolbar" };
    g_items[2] = (struct uui_item){ .ops = &uui_button_ops, .widget = &g_act, .id = 1, .name = "act" };
    g_items[3] = (struct uui_item){ .ops = &uui_textbox_ops, .widget = &g_field, .flags = UUI_FILL_W,
                                    .id = 2, .name = "field" };
    uui_dropdown_init(&g_pick, 0, 0, 0, 0, PICKS, 3);
    g_items[4] = (struct uui_item){ .ops = &uui_dropdown_ops, .widget = &g_pick, .id = 3, .name = "pick" };
    g_root = (struct uui_layout){ .dir = UUI_COLUMN, .items = g_items, .count = 5 };
    g_ring[0] = (struct uui_focusable){ &g_act, &uui_button_ops };
    g_ring[1] = (struct uui_focusable){ &g_field, &uui_textbox_focus_ops };
    uui_keycapture_init(&g_cap, "");
    g_cap.on_arm = recording;
    g_ring[2] = (struct uui_focusable){ &g_cap, &uui_keycapture_ops };
    uui_focus_init(&g_focus, g_ring, 3);
    struct uapp_desc desc = {
        .title = "Commands", .app_id = "appcmd", .cells_w = 60, .cells_h = 20,
        .layout = &g_root, .widgets = g_items, .widget_count = 5, .focus = &g_focus,
        .on_command = on_command, .item_flags = item_flags, .on_key = on_key, .on_close = on_close,
        .wants_key = wants_key, .on_press = on_press, .on_release = on_release,
        .about = "Tests the commands",
    };
    return uapp_run(&desc);
}

// The last command logged since `mark`, or -1.
static int command_since(size_t mark) {
    char line[96];
    if (!uitest_log_find(mark, "appcmd: command ", line, sizeof line)) return -1;
    int code = -1;
    sscanf(strstr(line, "command ") + 8, "%d", &code);
    return code;
}

static int key_heard_since(size_t mark) {
    char line[96];
    return uitest_log_find(mark, "appcmd: key ", line, sizeof line);
}

static int key_command(int key, unsigned mods) {
    size_t m = uitest_log_mark();
    uitest_app_key(key, mods);
    return command_since(m);
}

static int click_rect(int x, int y, int w, int h) {
    size_t m = uitest_log_mark();
    uitest_app_click_at(x + w / 2, y + h / 2);
    return command_since(m);
}

// --- std= in a .ui file -------------------------------------------------------

static const char STD_UI[] =
    "window #main title=\"Std Test\" {\n"
    "    column {\n"
    "        toolbar #tb {\n"
    "            item std=open\n"
    "        }\n"
    "    }\n"
    "}\n"
    "menu #bar {\n"
    "    menu \"File\" {\n"
    "        item std=save_as\n"
    "        item \"Leave\" std=quit\n"
    "    }\n"
    "    menu \"Help\" {\n"
    "        item std=about\n"
    "    }\n"
    "}\n";

static const char *parse_error(const char *src) {
    static char err[256];
    struct uui_builder *b = uui_builder_parse("bad", src, strlen(src), 0, 0);
    snprintf(err, sizeof err, "%s", uui_builder_error(b) ? uui_builder_error(b) : "");
    uui_builder_free(b);
    return err;
}

static void check_std_words(void) {
    struct uui_builder *b = uui_builder_parse("std", STD_UI, sizeof STD_UI - 1, 0, 0);
    utest_check(b && !uui_builder_error(b), "a .ui file of std= rows loads with no names table");
    int n = 0;
    const struct uui_menu_item *bar = uui_builder_menu(b, "bar", &n);
    const struct uui_menu_item *file = n == 2 ? bar[0].sub : 0, *help = n == 2 ? bar[1].sub : 0;
    utest_check(file && !strcmp(file[0].label, "Save as...") && !strcmp(file[0].accel, "Ctrl+Shift+S") &&
                file[0].code == UUI_CMD_SAVE_AS,
                "std=save_as fills in the label, the accel and the code");
    utest_check(file && !strcmp(file[1].label, "Leave") && file[1].code == UUI_CMD_QUIT &&
                !strcmp(file[1].accel, "Alt+F4"),
                "a row's own text wins over the standard label; the key stays the standard one");
    utest_check(help && !strcmp(help[0].label, "About Std Test"), "std=about's row is named for the window's title");
    struct uui_toolbar *tb = uui_builder_widget(b, "main", "tb", "toolbar");
    utest_check(tb && tb->count == 1 && tb->items[0].code == UUI_CMD_OPEN && !strcmp(tb->items[0].icon, "tb-open") &&
                !strcmp(tb->items[0].tip, "Open...") && !strcmp(tb->items[0].accel, "Ctrl+O"),
                "a toolbar item's std=open brings its icon, tip and key");
    uui_builder_free(b);
    utest_check(strstr(parse_error("menu #m {\n item std=nope\n}\n"), "no standard command") != 0,
                "an unknown std= word is an error naming the words");
    utest_check(strstr(parse_error("menu #m {\n item std=copy accel=\"Ctrl+K\"\n}\n"), "brings its own key") != 0,
                "std= with accel= beside it is refused: one key per standard command");
    utest_check(strstr(parse_error("menu #m {\n item std=copy command=copy\n}\n"), "no command= beside it") != 0,
                "std= with command= beside it is refused");
}

int main(void) {
    uitest_begin("appcmd", "on_command: buttons, menus, toolbars, the ≡ and accel= keys reach one callback");
    check_std_words();
    char *argv[] = { "appcmd", NULL };
    if (!uitest_app_start(1, argv)) return uitest_end();
    int x, y, w, h;

    // --- every route reaches on_command -------------------------------------
    utest_check(uitest_app_widget("act", &x, &y, &w, &h) && click_rect(x, y, w, h) == CMD_ACT,
                "a lone button's click arrives as on_command, with its code");

    utest_check(uui_toolbar_item_rect(&g_tb, 1, &x, &y, &w, &h) && click_rect(x, y, w, h) == CMD_FIND,
                "a toolbar item's click arrives as on_command (the bar had no id; uapp gave it one)");

    // The bar starts FOLDED (no menubar=on in appcmd.conf): ≡ opens its menus.
    utest_check(g_menu.folded, "a menu bar with a ≡ beside it starts folded");
    char lay[64];
    // Below it by the column's gap alone, never by the bar's own row.
    int row = ugfx_char_h() + 7;
    snprintf(lay, sizeof lay, "menu bar %d high at y %d, toolbar at y %d (a shown bar is %d)",
             g_menu.h, g_menu.y, g_tb.y, row);
    utest_check_detail(g_menu.h == 0 && g_tb.y - g_menu.y < row,
                       "...and was folded before its first layout: no row for it above the toolbar", lay);
    size_t m = uitest_log_mark();
    utest_check(uui_toolbar_item_rect(&g_tb, 2, &x, &y, &w, &h), "the ≡ has a rect");
    uitest_app_click_at(x + w / 2, y + h / 2);
    utest_check(uui_menubar_depth(&g_menu) > 0 && command_since(m) < 0,
                "≡ opens the folded menus under it, and on_command never hears UUI_CMD_MENU");
    uitest_app_key(0x1B, 0);
    uitest_app_key(0x1B, 0);
    utest_check(key_command('m', KEY_MOD_ALT) < 0 && uui_menubar_depth(&g_menu) > 0,
                "the ≡'s own accel (Alt+M) opens it too, never on_command");
    uitest_app_key(0x1B, 0);

    utest_check(key_command(KEY_F10, 0) < 0 && uui_menubar_depth(&g_menu) > 0 && g_menu.folded,
                "F10 with the bar folded opens ≡'s menu, and the bar stays folded");
    uitest_app_key(0x1B, 0);
    uitest_app_key(0x1B, 0);

    uitest_app_key('\r', KEY_MOD_CTRL);
    utest_check(g_menu.folded, "Ctrl+Enter is not Ctrl+M: the bar stays folded");
    utest_check(key_command('m', KEY_MOD_CTRL) < 0 && !g_menu.folded,
                "Ctrl+M shows the menu bar, and no command fires");
    // (That the choice is SAVED is uui_onebar's, proved by onebar_test in a
    // guest: the host's stubs keep no person's ~/.config.)

    // F10 opens File, its first row is hot, Enter commits it.
    m = uitest_log_mark();
    uitest_app_key(KEY_F10, 0);
    utest_check(uui_menubar_depth(&g_menu) > 0, "F10 opens the menu bar (offered before the focused widget)");
    uitest_app_key('\n', 0);
    uitest_check_int("the menu's Enter commits File > Save to on_command", command_since(m), CMD_SAVE);

    utest_check(uui_menubar_title_rect(&g_menu, 1, &x, &y, &w, &h), "the Edit title has a rect");
    uitest_app_click_at(x + w / 2, y + h / 2);
    int rx, ry, rw, rh;
    utest_check(uui_menubar_item_rect(&g_menu, 0, 3, &rx, &ry, &rw, &rh) && click_rect(rx, ry, rw, rh) == CMD_NEXT,
                "a menu row's click arrives as on_command");

    // --- the accelerators -----------------------------------------------------
    uitest_check_int("Ctrl+S, an accel=, fires its command", key_command(0x13, KEY_MOD_CTRL), CMD_SAVE);
    uitest_check_int("F8 fires Edit > Next", key_command(KEY_F8, 0), CMD_NEXT);
    uitest_check_int("a toolbar item's accel binds too (Ctrl+F)", key_command(0x06, KEY_MOD_CTRL), CMD_FIND);
    uitest_check_int("\"Del\" binds the Delete key", key_command(KEY_DELETE, 0), CMD_DEL);
    uitest_check_int("Ctrl+Shift+S is not Ctrl+S: modifiers match exactly",
                     key_command(0x13, KEY_MOD_CTRL | KEY_MOD_SHIFT), -1);

    m = uitest_log_mark();
    uitest_app_key(0x07, KEY_MOD_CTRL);
    utest_check(command_since(m) < 0 && !key_heard_since(m),
                "a DISABLED command's key does nothing, and is not passed on to on_key");

    uitest_check_int("a row in a GREYED submenu fires nothing from its key (Ctrl+1)",
                     key_command('1', KEY_MOD_CTRL), -1);

    // A shortcut being recorded hears the keys no other widget may: the ones
    // that go past every widget, the bar's own, the tabs' and an accelerator's.
    static const struct { int key; unsigned mods; const char *want; } REC[] = {
        { 'm', KEY_MOD_CTRL | KEY_MOD_ALT, "Ctrl+Alt+M" }, { 'm', KEY_MOD_CTRL, "Ctrl+M" },
        { '1', KEY_MOD_CTRL, "Ctrl+1" }, { 'b', KEY_MOD_ALT, "Alt+B" },
        { '\t', KEY_MOD_CTRL, "Ctrl+Tab" }, { 0x08, KEY_MOD_CTRL, "Ctrl+Backspace" },
        { 0x13, KEY_MOD_CTRL, "Ctrl+S" },
    };
    uitest_app_key('q', KEY_MOD_ALT);   // on_key: the app, for recording()
    int was_folded = g_menu.folded;
    for (int i = 0; i < (int)(sizeof REC / sizeof REC[0]); i++) {
        uui_focus_set(&g_focus, 2);
        uitest_app_key(' ', 0);   // armed
        m = uitest_log_mark();
        uitest_app_key(REC[i].key, REC[i].mods);
        utest_checkf(!strcmp(g_cap.text, REC[i].want) && command_since(m) < 0, "recording takes %s (\"%s\")", REC[i].want,
                     g_cap.text);
        if (g_cap.armed) uitest_app_key(0x1B, 0);
    }
    utest_check(g_menu.folded == was_folded, "...and the menu bar stayed as it was");
    uui_focus_set(&g_focus, 0);

    // An open drop-down outranks the menu bar's keys.
    uitest_app_click("pick");
    uitest_app_key(KEY_F10, 0);
    utest_check(uui_menubar_depth(&g_menu) == 0, "F10 with a drop-down open does not open the menu bar over it");
    uitest_app_key(0x1B, 0);

    m = uitest_log_mark();
    uitest_app_key(KEY_F4, KEY_MOD_ALT);
    utest_check(command_since(m) < 0 && key_heard_since(m),
                "Alt+F4 in an accel is not bound -- the compositor's -- and reaches on_key");

    // --- the focused widget first ----------------------------------------------
    uitest_app_click("act");                  // focus the button
    uitest_check_int("Ctrl+C with the button focused is Edit > Copy (spelled Ctrl-C)",
                     key_command(0x03, KEY_MOD_CTRL), CMD_COPY);
    uitest_app_click("field");                // focus the text field
    uitest_check_int("Ctrl+C in a focused text field copies there and fires no Edit > Copy",
                     key_command(0x03, KEY_MOD_CTRL), -1);
    uitest_check_int("...and Delete edits the field, not Edit > Delete", key_command(KEY_DELETE, 0), -1);
    uitest_check_int("a key the field declines still reaches the table (F8)", key_command(KEY_F8, 0), CMD_NEXT);

    // --- wants_key: the app's own content first ---------------------------------
    g_claim_f8 = 1;
    m = uitest_log_mark();
    uitest_app_key(KEY_F8, 0);
    utest_check(command_since(m) < 0 && key_heard_since(m),
                "a key wants_key claims skips the table and reaches on_key (F8, Edit > Next's)");
    g_claim_f8 = 0;
    uitest_check_int("...and unclaimed, the same key fires its row again", key_command(KEY_F8, 0), CMD_NEXT);

    // --- uapp_context_menu: the app's right-click menu --------------------------------
    utest_check(uitest_app_widget("field", &x, &y, &w, &h), "the field has a rect");
    int cx = w / 2, cy = y + h + 30;   // below every widget: the app's own content
    uitest_app_rclick_at(cx, cy);
    utest_check(uapp_context_menu_is_open(), "a right-click's release opens the app's menu there");
    m = uitest_log_mark();
    uitest_app_key(KEY_ARROW_DOWN, 0);
    uitest_app_key('\n', 0);
    uitest_check_int("its pick, by the keys, reaches on_command (the greyed row skipped)", command_since(m), CMD_NEXT);
    utest_check(!uapp_context_menu_is_open(), "...and the menu is gone after it");
    uitest_app_rclick_at(cx, cy);
    m = uitest_log_mark();
    uitest_app_key(0x1B, 0);
    utest_check(!uapp_context_menu_is_open() && command_since(m) < 0, "Esc closes it and commits nothing");

    // --- the standard commands uapp carries out ------------------------------------
    m = uitest_log_mark();
    uitest_app_key(KEY_F1, 0);
    char line[160];
    utest_check(command_since(m) < 0 && uitest_log_find(m, "uapp: keys \"Commands -- Keyboard shortcuts\"", line,
                                                        sizeof line),
                "F1 (std=keys) opens the shortcut list, titled for the app, and on_command never hears it");
    utest_check(uitest_log_find(m, "\"Save\" \"File\" [Ctrl]+[S]", line, sizeof line) &&
                uitest_log_find(m, "\"Exit\" \"File\" [Alt]+[F4]", line, sizeof line) &&
                uitest_log_find(m, "\"Next\" \"Edit\" [F8]", line, sizeof line),
                "the list is the accelerators: each row's label, its menu and its keys as caps -- Alt+F4 too");
    utest_check(uitest_log_find(m, "\"notes.txt\" \"File\" [Ctrl]+[1]", line, sizeof line),
                "a submenu's row is listed under the bar's title it lives in");
    utest_check(uitest_log_find(m, "\"Find\" \"Toolbar\" [Ctrl]+[F]", line, sizeof line) &&
                uitest_log_find(m, "\"Open the menu bar\" \"Menus\" [F10]", line, sizeof line) &&
                uitest_log_find(m, "\"Show or fold the menu bar\" \"Menus\" [Ctrl]+[M]", line, sizeof line),
                "a toolbar's own key, F10 and Ctrl+M are listed too");
    utest_check(!uitest_log_find(m, "\"Save\" \"Toolbar\"", line, sizeof line),
                "a command listed once per key (no toolbar row repeating the menu's)");

    utest_check(uui_menubar_title_rect(&g_menu, 2, &x, &y, &w, &h), "the Help title has a rect");
    uitest_app_click_at(x + w / 2, y + h / 2);
    m = uitest_log_mark();
    utest_check(uui_menubar_item_rect(&g_menu, 0, 1, &rx, &ry, &rw, &rh) && click_rect(rx, ry, rw, rh) < 0,
                "Help > About (std=about) is never delivered to on_command");
    utest_check(uitest_log_find(m, "uapp: about \"Commands\" line \"Tests the commands\" version \"SaunaOS ",
                                line, sizeof line),
                "...and opens the About window: the app's name, desc.about's line, the OS version");

    utest_check(uui_menubar_title_rect(&g_menu, 0, &x, &y, &w, &h), "the File title has a rect");
    uitest_app_click_at(x + w / 2, y + h / 2);
    m = uitest_log_mark();
    utest_check(uui_menubar_item_rect(&g_menu, 0, 3, &rx, &ry, &rw, &rh) && click_rect(rx, ry, rw, rh) < 0 &&
                uitest_log_find(m, "appcmd: on_close", line, sizeof line),
                "File > Exit (std=quit) asks on_close, as Alt+F4 does, and is never delivered");

    uitest_app_close();
    return uitest_end();
}
