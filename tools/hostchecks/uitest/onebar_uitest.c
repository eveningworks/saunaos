// The menu bar folded behind a toolbar's ≡ (ui/uui_menubar.h, "FOLDED"): it takes no room and has no
// titles; ≡'s popup is the bar's menus as submenus, then "Show the menu bar", ticked only while the
// bar shows; a command chosen in a submenu reaches the app as from the bar; and the arrows never walk
// out of the popup into the hidden titles, as they did from any popup with titles behind it.
#include <stdio.h>
#include <string.h>
#include "uitest.h"
#include "ui/uui_menubar.h"
#include "ui/ugfx.h"
#include "keyboard.h"

static const struct uui_menu_item file[] = { UUI_MENU("Open...", 11, "Ctrl+O"), UUI_MENU("Exit", 12, 0) };
static const struct uui_menu_item view[] = { UUI_MENU("Details", 21, 0), UUI_MENU("Timeline", 22, 0) };
static const struct uui_menu_item bar[] = { UUI_SUBMENU("File", file), UUI_SUBMENU("View", view) };

static struct uui_menubar m;
static struct uui_item items[1];
static struct uitest_win win;

// Ink in the tick gutter of the popup's last row -- the tick, when the row is ticked.
static int gutter_ink(void) {
    const struct uui_menu_level *lv = &m.level[0];
    int rx, ry, rw, rh;
    uui_menubar_item_rect(&m, 0, lv->count - 1, &rx, &ry, &rw, &rh);
    uitest_frame(&win);
    uint32_t ground = uitest_pixel_at(&win, rx + rw - 2, ry + rh / 2);
    int n = 0, gw = ugfx_char_h() * 3 / 2;
    for (int y = ry + 2; y < ry + rh - 2; y++)
        for (int x = rx + 2; x < rx + gw; x++) n += uitest_pixel_at(&win, x, y) != ground;
    return n;
}

static unsigned grey_unknown(int code) {
    return code == 11 || code == 12 || code == 21 || code == 22 ? 0 : UUI_MI_DISABLED;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("onebar", "the menu bar folded behind a toolbar's menu button");
    uui_menubar_init(&m, bar, 2);
    items[0] = (struct uui_item){ .ops = &uui_menubar_ops, .widget = &m, .id = 1, .name = "menu" };
    uitest_window(&win, items, 1, 0, 640, 400);
    uui_menubar_set_bounds(&m, 0, 0, 640, 400);
    int shown_h = uui_menubar_height(&m);

    uui_menubar_set_folded(&m, 1);
    char d[128];
    snprintf(d, sizeof d, "height %d folded, %d shown", uui_menubar_height(&m), shown_h);
    utest_check_detail(uui_menubar_height(&m) == 0 && shown_h > 0, "a folded bar takes no room", d);
    uui_menubar_set_geometry(&m, 0, 0, 640, 0);
    // The caller's garbage in, an EMPTY rect out: a caller that hit-tested
    // the answer without checking it opened File wherever the stack said.
    int gx = 10, gy = 10, gw = 1000, gh = 1000;
    int r = uui_menubar_title_rect(&m, 0, &gx, &gy, &gw, &gh);
    snprintf(d, sizeof d, "returned %d, rect %d,%d %dx%d", r, gx, gy, gw, gh);
    utest_check_detail(!r && gw == 0 && gh == 0, "a folded bar has no titles, and says so with an empty rect", d);
    int code;
    utest_check(!uui_menubar_key(&m, KEY_F10, &code) && !uui_menubar_is_open(&m),
                "F10 opens nothing while the bar is folded");

    // ≡ at the window's right end.
    uui_menubar_open_folded(&m, 600, 4, 32, 28);
    const struct uui_menu_level *lv = &m.level[0];
    int rows_ok = m.depth == 1 && lv->count == 4 && !strcmp(lv->items[0].label, "File") &&
                  !strcmp(lv->items[1].label, "View") && !lv->items[2].label &&
                  lv->items[3].code == UUI_MENU_SHOW_BAR;
    snprintf(d, sizeof d, "depth %d, %d rows", m.depth, lv->count);
    utest_check_detail(rows_ok, "the popup is the bar's menus, a separator and Show the menu bar", d);
    int px, py, pw, ph;
    uui_menubar_popup_rect(&m, 0, &px, &py, &pw, &ph);
    snprintf(d, sizeof d, "popup %d..%d, the button ends at 632", px, px + pw);
    utest_check_detail(px + pw <= 640 && px + pw >= 600, "it opens leftwards from the button at the right end", d);
    int folded_ink = gutter_ink();

    // Down to the toggle (File, View, the toggle -- the separator skipped), then Right and Left:
    // with titles behind it, a popup used to walk out into them.
    // The pointer anywhere in the window while ≡ is open: it may open a
    // submenu from a row, never one of the hidden titles.
    int bad = 0;
    for (int y = 0; y < 400 && !bad; y += 3)
        for (int x = 0; x < 640 && !bad; x += 3) {
            uitest_motion_at(&win, x, y, 0);
            if (m.open_root >= 0) bad = 1, snprintf(d, sizeof d, "title %d opened at %d,%d", m.open_root, x, y);
        }
    if (!bad) snprintf(d, sizeof d, "no title opened");
    utest_check_detail(!bad, "the pointer over an open ≡ never opens a hidden title", d);
    uui_menubar_close(&m);
    uui_menubar_open_folded(&m, 600, 4, 32, 28);
    lv = &m.level[0];

    for (int i = 0; i < 3; i++) uui_menubar_key(&m, KEY_ARROW_DOWN, &code);
    uui_menubar_key(&m, KEY_ARROW_RIGHT, &code);
    snprintf(d, sizeof d, "depth %d, root %d, row %d", m.depth, m.open_root, m.level[0].hot);
    utest_check_detail(m.depth == 1 && m.open_root < 0 && m.level[0].items == lv->items,
                       "Right on a plain row stays in the popup", d);
    uui_menubar_key(&m, KEY_ARROW_LEFT, &code);
    snprintf(d, sizeof d, "depth %d, root %d", m.depth, m.open_root);
    utest_check_detail(m.depth == 1 && m.open_root < 0, "Left at the top stays in the popup", d);

    // Enter on the toggle commits UUI_MENU_SHOW_BAR, and the bar does not flip itself.
    uui_menubar_key(&m, '\r', &code);
    snprintf(d, sizeof d, "code %d, folded %d", code, m.folded);
    utest_check_detail(code == UUI_MENU_SHOW_BAR && m.folded, "Show the menu bar commits its code", d);

    // A command from a submenu, by the pointer: View's row opens it, Details commits on release.
    uui_menubar_open_folded(&m, 600, 4, 32, 28);
    int rx, ry, rw, rh;
    uui_menubar_item_rect(&m, 0, 1, &rx, &ry, &rw, &rh);
    uitest_motion_at(&win, rx + rw / 2, ry + rh / 2, 0);
    int opened = m.depth == 2;
    uui_menubar_item_rect(&m, 1, 0, &rx, &ry, &rw, &rh);
    uitest_click_at(&win, rx + rw / 2, ry + rh / 2);
    code = uui_menubar_take_code(&m);
    snprintf(d, sizeof d, "submenu opened %d, code %d", opened, code);
    utest_check_detail(opened && code == 21, "View > Details reaches the app as from the bar", d);

    // Shown again: the toggle's row is ticked.
    uui_menubar_set_folded(&m, 0);
    uui_menubar_open_folded(&m, 600, 4, 32, 28);
    int shown_ink = gutter_ink();
    snprintf(d, sizeof d, "%d pixels in its gutter shown, %d folded", shown_ink, folded_ink);
    utest_check_detail(shown_ink > folded_ink + 10, "Show the menu bar is ticked only while the bar shows", d);
    uui_menubar_close(&m);

    // An app that greys every code it does not know (Disks' refusal()): the
    // popup's rows are the bar's titles, code 0, and must not be asked.
    m.item_flags = grey_unknown;
    uui_menubar_set_folded(&m, 1);
    uui_menubar_open_folded(&m, 600, 4, 32, 28);
    uui_menubar_key(&m, KEY_ARROW_DOWN, &code);   // the first row a key may land on
    uui_menubar_key(&m, KEY_ARROW_RIGHT, &code);
    snprintf(d, sizeof d, "depth %d, hot %d", m.depth, m.level[0].hot);
    utest_check_detail(m.depth == 2, "an app that greys unknown codes still opens File from ≡", d);
    uui_menubar_close(&m);
    m.item_flags = 0;

    uitest_window_free(&win);
    return uitest_end();
}
