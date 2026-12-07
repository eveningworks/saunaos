// A submenu row's current value -- "Speed  Pentium >", the DOS window's Machine menu (dosapp16.c) --
// is its `accel`, drawn before the arrow: the popup is wide enough for the label, the value and the
// arrow, and the value's ink is there between the label and the arrow. Without it a submenu's accel
// was never measured or drawn, and the row read "Speed >" whatever was chosen.
#include <stdio.h>
#include "uitest.h"
#include "ui/uui_menubar.h"
#include "ui/ugfx.h"

static const struct uui_menu_item speeds[] = { UUI_MENU("Auto", 10, 0), UUI_MENU("Like a Pentium, 90 MHz", 11, 0) };
static const struct uui_menu_item with[] = {
    { "Speed", "Pentium", 1, speeds, 2, 0, 0, 0 },
    UUI_MENU("Run again", 2, 0),
};
static const struct uui_menu_item without[] = {
    UUI_SUBMENU("Speed", speeds),
    UUI_MENU("Run again", 2, 0),
};
static const struct uui_menu_item bar_with[] = { UUI_SUBMENU("Machine", with) };
static const struct uui_menu_item bar_without[] = { UUI_SUBMENU("Machine", without) };

static struct uui_menubar m;
static struct uui_item items[1];
static struct uitest_win win;

// Opens Machine on a bar of these, and answers its first row's rect and the popup's width.
static void open_on(const struct uui_menu_item *bar, int *rx, int *ry, int *rw, int *rh, int *pw) {
    uui_menubar_init(&m, bar, 1);
    items[0] = (struct uui_item){ .ops = &uui_menubar_ops, .widget = &m, .id = 1, .name = "menu" };
    uitest_window(&win, items, 1, 0, 640, 400);
    uui_menubar_set_geometry(&m, 0, 0, 640, uui_menubar_height(&m));
    uui_menubar_set_bounds(&m, 0, 0, 640, 400);
    int tx, ty, tw, th;
    uui_menubar_title_rect(&m, 0, &tx, &ty, &tw, &th);
    uitest_click_at(&win, tx + tw / 2, ty + th / 2);
    uitest_frame(&win);
    int px, py, ph;
    uui_menubar_popup_rect(&m, 0, &px, &py, pw, &ph);
    uui_menubar_item_rect(&m, 0, 0, rx, ry, rw, rh);
}

// Pixels in the row's band from x0 to x1 that are not the row's own ground (its right edge's colour).
static int ink(int x0, int x1, int ry, int rh) {
    uint32_t ground = uitest_pixel_at(&win, x1, ry + 2);
    int n = 0;
    for (int y = ry + 2; y < ry + rh - 2; y++)
        for (int x = x0; x < x1; x++) n += uitest_pixel_at(&win, x, y) != ground;
    return n;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("menuvalue", "a submenu row's current value, before its arrow");
    int rx, ry, rw, rh, pw_with, pw_without;
    open_on(bar_without, &rx, &ry, &rw, &rh, &pw_without);
    // Past the label, short of the arrow's column: the same band in both menus.
    int x0 = rx + ugfx_char_h() * 2 + ugfx_text_width("Speed"), x1 = rx + rw - ugfx_char_h() * 2;
    int bare = ink(x0, x1, ry, rh);
    uitest_window_free(&win);
    open_on(bar_with, &rx, &ry, &rw, &rh, &pw_with);
    int vw = ugfx_text_width("Pentium");
    char d[96];
    snprintf(d, sizeof d, "popup %d px with the value, %d without, the value %d px", pw_with, pw_without, vw);
    utest_check_detail(pw_with >= pw_without + vw,
                       "the popup is wide enough for the label, the value and the arrow", d);
    x1 = rx + rw - ugfx_char_h() * 2;
    int shown = ink(x0, x1, ry, rh);
    snprintf(d, sizeof d, "%d pixels of ink between the label and the arrow (%d without a value)", shown, bare);
    utest_check_detail(shown > bare + 50, "the value is drawn between the label and the arrow", d);
    uitest_window_free(&win);
    return uitest_end();
}
