// A menu row's BUTTON (ui/uui_menubar.h's btn_icon -- Windows' jump-list
// pin): a row with one has a rect at its right end, a row without has
// none; the pointer onto it is a change the caller repaints on; a click
// there commits btn_code, a click on the rest of the row its code; and
// the level is widened so a label never runs under it.
#include <string.h>
#include "uitest.h"
#include "ui/uui_menubar.h"

static struct uui_menubar m;

static const struct uui_menu_item ROWS[] = {
    { .label = "Budget 2027.txt", .code = 1, .btn_icon = "tb-unpin", .btn_code = 101, .btn_tip = "Unpin from this list" },
    { .label = "Pin to taskbar", .code = 2 },
    { .label = "a rather long file name for a row.txt", .code = 3, .btn_icon = "tb-pin", .btn_code = 103 },
};
static const struct uui_menu_item PLAIN[] = {
    { .label = "Budget 2027.txt", .code = 1 },
    { .label = "Pin to taskbar", .code = 2 },
    { .label = "a rather long file name for a row.txt", .code = 3 },
};

static int click(int x, int y) {
    uui_menubar_press(&m, x, y);
    return uui_menubar_release(&m, x, y);
}

static void open_rows(void) {
    uui_menubar_init(&m, 0, 0);
    uui_menubar_set_bounds(&m, 0, 0, 1000, 800);
    uui_menubar_open_at(&m, ROWS, 3, 20, 20);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("menubutton", "a menu row's button: its rect, hover, click and room");

    uui_menubar_init(&m, 0, 0);
    uui_menubar_set_bounds(&m, 0, 0, 1000, 800);
    uui_menubar_open_at(&m, PLAIN, 3, 20, 20);
    int px, py, plain_w, ph;
    uui_menubar_popup_rect(&m, 0, &px, &py, &plain_w, &ph);
    uui_menubar_close(&m);

    open_rows();
    int lx, ly, lw, lh, bx, by, bw, bh, rx, ry, rw, rh;
    uui_menubar_popup_rect(&m, 0, &lx, &ly, &lw, &lh);
    utest_check(uui_menubar_row_button_rect(&m, 0, 0, &bx, &by, &bw, &bh) &&
                uui_menubar_item_rect(&m, 0, 0, &rx, &ry, &rw, &rh),
                "a row with a button has its rect");
    utest_check(!uui_menubar_row_button_rect(&m, 0, 1, 0, 0, 0, 0), "a row without one has none");
    utest_checkf(by >= ry && by + bh <= ry + rh && bx + bw <= rx + rw && bx > rx + rw / 2,
                 "it sits inside its row, at the right end (button %d,%d %dx%d in row %d,%d %dx%d)",
                 bx, by, bw, bh, rx, ry, rw, rh);
    utest_checkf(lw >= plain_w + bw, "the level is widened by the button (%d against %d without)", lw, plain_w);

    // Hover: the row first, then its button -- a change either way.
    uui_menubar_motion(&m, rx + 20, ry + rh / 2);
    utest_check(m.level[0].hot == 0 && !uui_menubar_button_hot(&m, 0), "the pointer on the row: hot, button not");
    utest_check(uui_menubar_motion(&m, bx + bw / 2, by + bh / 2) && uui_menubar_button_hot(&m, 0),
                "onto the button: a change, and the button is hot");
    utest_check(uui_menubar_motion(&m, rx + 20, ry + rh / 2) && !uui_menubar_button_hot(&m, 0),
                "off it again: a change back");

    // Clicks.
    uitest_check_int("a click on the button commits btn_code", click(bx + bw / 2, by + bh / 2), 101);
    open_rows();
    uitest_check_int("a click on the rest of the row commits its code", click(rx + 20, ry + rh / 2), 1);
    open_rows();
    uui_menubar_item_rect(&m, 0, 1, &rx, &ry, &rw, &rh);
    uitest_check_int("a row without a button commits its code at its right end too",
                    click(rx + rw - 12, ry + rh / 2), 2);
    return uitest_end();
}
