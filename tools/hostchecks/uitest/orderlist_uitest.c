// ROWS WHOSE ORDER IS THE PERSON'S (ui/uui_orderlist.h): a press picks a row, a drag asks for the move the
// line shows -- counted from the row's old place, so the gap under itself is no move -- Alt+arrows and Del ask
// too, and the list changes nothing itself. With more rows than fit it scrolls by the wheel and the thumb,
// the thumb's drag carries no row, and a row dragged past the edge scrolls. One event a drag, however many
// motions it took.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "keyboard.h"
#include "ui/ugfx.h"
#include "ui/uui_orderlist.h"
#include "uitest.h"

#define ROWS 20
static struct uui_orderrow g_rows[ROWS];
static char g_names[ROWS][16];
static struct uui_orderlist g_l;
static struct uui_item g_items[] = { { .ops = &uui_orderlist_ops, .widget = &g_l, .id = 1, .name = "list" } };
static struct uui_focusable g_f[] = { { &g_l, &uui_orderlist_ops } };
static struct uui_focus g_focus;
static struct uitest_win g_win;

static void expect(const char *what, enum uui_order_event want, int row, int to) {
    int r = -1, t = -1;
    enum uui_order_event e = uui_orderlist_take(&g_l, &r, &t);
    char d[96];
    snprintf(d, sizeof d, "event %d row %d to %d, want %d %d %d", e, r, t, want, row, to);
    utest_check_detail(e == want && (e == UUI_ORDER_NONE || (r == row && (e != UUI_ORDER_MOVE || t == to))), what, d);
}
static int mid(int row) { return g_l.y + (row - g_l.top) * uui_orderlist_row_h() + uui_orderlist_row_h() / 2; }

int main(void) {
    uitest_begin("orderlist", "rows whose order is the person's");
    for (int i = 0; i < ROWS; i++) {
        snprintf(g_names[i], sizeof g_names[i], "row %d", i);
        g_rows[i] = (struct uui_orderrow){ g_names[i], 2, { 0xFF0000, 0x00FF00 } };
    }
    uui_orderlist_init(&g_l);
    g_l.rows = g_rows;
    g_l.count = 4;
    g_l.current = 0;
    uitest_window(&g_win, g_items, 1, 0, 260, 200);
    uui_orderlist_ops.set_geometry(&g_l, 10, 10, 240, 180);
    uui_focus_init(&g_focus, g_f, 1);
    uitest_set_focus(&g_win, &g_focus);
    uui_focus_set(&g_focus, 0);
    int rh = uui_orderlist_row_h();
    uitest_frame(&g_win);
    uitest_keep(&g_win, "four");
    int red = 0, green = 0;
    for (int x = 10; x < 250; x++) {
        red += (uitest_pixel_at(&g_win, x, mid(1)) & 0xFFFFFF) == 0xFF0000;
        green += (uitest_pixel_at(&g_win, x, mid(1)) & 0xFFFFFF) == 0x00FF00;
    }
    utest_checkf(red > 10 && red == green, "a row shows its two swatches (%d, %d)", red, green);

    uitest_click_at(&g_win, 60, mid(2));
    expect("a click asks for the row to be current", UUI_ORDER_PICK, 2, 0);
    utest_check(g_l.current == 0, "...and changes nothing itself");
    expect("...once", UUI_ORDER_NONE, 0, 0);
    g_l.current = 2;
    uitest_drag_at(&g_win, 60, mid(2), 60, mid(0) - rh / 2 + 2, 30);
    expect("dragged to the top, in thirty motions, it is one move", UUI_ORDER_MOVE, 2, 0);
    uitest_drag_at(&g_win, 60, mid(2), 60, mid(3) + rh / 2, 10);
    expect("dragged below the last, it is to be the last", UUI_ORDER_MOVE, 2, 3);
    uitest_drag_at(&g_win, 60, mid(2), 60, mid(2) + rh / 2 + 1, 10);
    expect("dropped in the gap below itself, it stays", UUI_ORDER_NONE, 0, 0);
    uitest_click_at(&g_win, 60, mid(3) + rh);
    expect("a click below the rows asks for nothing", UUI_ORDER_NONE, 0, 0);

    uitest_key(&g_win, KEY_ARROW_UP, 0);
    expect("Up picks the row above", UUI_ORDER_PICK, 1, 0);
    uitest_key(&g_win, KEY_ARROW_DOWN, KEY_MOD_ALT);
    expect("Alt+Down moves the current row down", UUI_ORDER_MOVE, 2, 3);
    uitest_key(&g_win, KEY_DELETE, 0);
    expect("Del asks for it to be taken out", UUI_ORDER_REMOVE, 2, 0);
    g_l.current = 3;
    uitest_key(&g_win, KEY_ARROW_DOWN, KEY_MOD_ALT);
    expect("...and at the end there is nowhere further", UUI_ORDER_NONE, 0, 0);

    // More rows than fit.
    g_l.count = ROWS;
    g_l.current = 0;
    g_l.top = 0;
    uitest_frame(&g_win);
    uitest_keep(&g_win, "twenty");
    int bx = g_l.x + g_l.w - uui_sbar_width() / 2;
    uitest_wheel_at(&g_win, 60, mid(1), -3);
    utest_checkf(g_l.top == 3, "the wheel turned down moves the rows on (top %d)", g_l.top);
    uitest_wheel_at(&g_win, 60, mid(4), 9);
    utest_checkf(g_l.top == 0, "...and back (top %d)", g_l.top);
    uitest_drag_at(&g_win, bx, g_l.y + 4, bx, g_l.y + 100, 12);
    utest_checkf(g_l.top > 3, "the thumb's drag scrolls (top %d)", g_l.top);
    expect("...and carries no row", UUI_ORDER_NONE, 0, 0);
    uitest_click_at(&g_win, bx, g_l.y + 3);
    utest_checkf(g_l.top < ROWS - g_l.h / rh, "the trough above the thumb pages up (top %d)", g_l.top);
    g_l.top = 0;
    g_l.current = 1;
    uitest_frame(&g_win);
    uitest_press_at(&g_win, 60, mid(1));
    uitest_motion_at(&g_win, 60, g_l.y + g_l.h / 2, 1);
    for (int i = 0; i < 40; i++) uitest_motion_at(&g_win, 60, g_l.y + g_l.h + 5 + (i & 1), 1);
    utest_checkf(g_l.top == ROWS - g_l.h / rh, "a row held past the lower edge scrolls to the end (top %d)", g_l.top);
    uitest_release_at(&g_win, 60, g_l.y + g_l.h + 5);
    expect("...and dropped there is the last", UUI_ORDER_MOVE, 1, ROWS - 1);

    uitest_window_free(&g_win);
    return uitest_end();
}
