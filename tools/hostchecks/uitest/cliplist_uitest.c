// CLIPBOARD HISTORY'S ROWS (ui/uui_cliplist.h): the Super+V panel's list.
// One row per copy across the whole width; the hovered and the focused row
// show their Pin and Remove buttons, and only those; a pinned row shows its
// pin anyway; a picture's thumbnail is drawn; arrows move the focus.
//
// THE BUTTONS ARE READ FROM PIXELS too: a row reporting a button rect while
// drawing none would pass a check of the rects alone.
#include <stdio.h>
#include <string.h>

#include "uitest.h"
#include "rt/sys.h"
#include "keyboard.h"
#include "media/uimg.h"
#include "ui/uui_cliplist.h"
#include "ui/uui_scrollbar.h"

#define W 420
#define H 320
#define ROWS 12

#ifndef SYS_O_WRITE   // abi/syscall_abi.h's, which this build does not reach
#define SYS_O_WRITE 1
#define SYS_O_CREAT 2
#define SYS_O_TRUNC 4
#endif

// STAND-IN ICONS: the harness's root has no /usr/share/icons, and a button
// must draw SOMETHING for its pixels to be read. A 2x2 opaque QOI each, as
// iconcache_uitest writes them.
static void stand_in(const char *name) {
    char path[96];
    snprintf(path, sizeof path, "/usr/share/icons/%s.qoi", name);
    uint8_t q[14 + 4 * 5 + 8] = { 'q', 'o', 'i', 'f', 0, 0, 0, 2, 0, 0, 0, 2, 4, 0 };
    int n = 14;
    for (int i = 0; i < 4; i++) { q[n++] = 0xFF; q[n++] = 40; q[n++] = 40; q[n++] = 40; q[n++] = 255; }
    for (int i = 0; i < 7; i++) q[n++] = 0;
    q[n++] = 1;
    int fd = sys_open(path, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC);
    if (fd >= 0) { sys_write(fd, q, (size_t)n); sys_close(fd); }
}

// Pixels in the rect that differ from its top-left one: ink drawn there.
static int inked(struct uitest_win *win, int x, int y, int w, int h) {
    uint32_t ground = uitest_pixel_at(win, x, y);
    int n = 0;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) n += uitest_pixel_at(win, x + i, y + j) != ground;
    return n;
}

int main(void) {
    uitest_begin("cliplist", "clipboard history's rows: one column, buttons on the hot and focused row");
    sys_mkdir("/usr/share/icons");
    stand_in("tb-pin");
    stand_in("tb-delete");
    stand_in("file-text");
    stand_in("file-image");
    static struct uui_cliplist_row rows[ROWS];
    static char text[ROWS][32];
    static uint32_t px[40 * 20];
    for (int i = 0; i < 40 * 20; i++) px[i] = 0xFFC03020u;   // a red picture
    static struct uimg pic = { 40, 20, px, 0 };
    for (int i = 0; i < ROWS; i++) {
        snprintf(text[i], sizeof text[i], "copy %02d", i);
        rows[i] = (struct uui_cliplist_row){ i == 2 ? UUI_CLIPLIST_IMAGE : UUI_CLIPLIST_TEXT, text[i],
                                             "Notepad \xC2\xB7 Just now", i == 2 ? &pic : 0, i == 4 };
    }
    static struct uui_cliplist cl;
    uui_cliplist_init(&cl);
    uui_cliplist_set(&cl, rows, ROWS);
    struct uui_item it = { .ops = &uui_cliplist_ops, .widget = &cl, .id = 1, .name = "cliplist" };
    it.ops->set_geometry(it.widget, 10, 10, W - 20, H - 20);
    struct uitest_win win;
    uitest_window(&win, &it, 1, NULL, W, H);
    struct uui_focusable ff = { &cl, &uui_cliplist_ops };
    struct uui_focus focus;
    uui_focus_init(&focus, &ff, 1);
    uitest_set_focus(&win, &focus);
    uui_focus_set(&focus, 0);
    uitest_frame(&win);

    int x, y, w, h;
    utest_check(uui_grid_columns(&cl.grid) == 1, "one column");
    utest_check(uui_grid_cell_rect(&cl.grid, 0, &x, &y, &w, &h) && w >= W - 20 - 2 * uui_scrollbar_overlay_width(),
                "a row is as wide as the list, less its bar");
    utest_check(uui_cliplist_focused(&cl) == 0, "the first row is focused");

    // The focused row's buttons, drawn; row 1's not.
    int bx, by, bw, bh;
    utest_check(uui_cliplist_button_rect(&cl, 0, UUI_CLIPLIST_BTN_PIN, &bx, &by, &bw, &bh) &&
                inked(&win, bx, by, bw, bh) > 10, "the focused row shows its Pin button");
    int has_remove = uui_cliplist_button_rect(&cl, 0, UUI_CLIPLIST_BTN_REMOVE, &bx, &by, &bw, &bh);
    utest_check(has_remove && inked(&win, bx, by, bw, bh) > 10, "...and its Remove button");
    if (!has_remove) bx = x + w - ugfx_px(8) - ugfx_px(28), bw = ugfx_px(28);   // where it belongs
    utest_check(!uui_cliplist_button_rect(&cl, 1, UUI_CLIPLIST_BTN_REMOVE, &bx, &by, &bw, &bh),
                "another row has none");
    int x1, y1, w1, h1;
    uui_grid_cell_rect(&cl.grid, 1, &x1, &y1, &w1, &h1);
    int rx = x1 + w1 - (x + w - bx), rwid = bw;
    utest_check(inked(&win, rx + 2, y1 + 6, rwid - 4, h1 - 12) == 0, "...and draws none where they would be");

    // Hover row 1: its buttons appear, and the pointer on Remove names it.
    uitest_motion_at(&win, x1 + 40, y1 + h1 / 2, 0);
    uitest_frame(&win);
    utest_check(cl.grid.hot == 1 && uui_cliplist_button_rect(&cl, 1, UUI_CLIPLIST_BTN_REMOVE, &bx, &by, &bw, &bh),
                "hovering a row shows its buttons");
    int row = -1;
    utest_check(uui_cliplist_button_at(&cl, bx + bw / 2, by + bh / 2, &row) == UUI_CLIPLIST_BTN_REMOVE && row == 1,
                "...and the Remove button is found under the pointer");
    utest_check(uui_cliplist_button_at(&cl, x1 + 40, y1 + h1 / 2, &row) == UUI_CLIPLIST_BTN_NONE && row == 1 &&
                uui_cliplist_row_at(&cl, x1 + 40, y1 + h1 / 2) == 1, "the row's body is the row, no button");

    // A pinned row away from the pointer and the focus still shows its pin.
    int x4, y4, w4, h4;
    uui_grid_cell_rect(&cl.grid, 4, &x4, &y4, &w4, &h4);
    utest_check(inked(&win, x4 + w4 - ugfx_px(8) - ugfx_px(28), y4 + 4, ugfx_px(28), h4 - 8) > 10,
                "a pinned row shows its pin");

    // The picture's row draws the thumbnail.
    int x2, y2, w2, h2, red = 0;
    uui_grid_cell_rect(&cl.grid, 2, &x2, &y2, &w2, &h2);
    for (int j = y2; j < y2 + h2; j++)
        for (int i = x2; i < x2 + w2 / 2; i++) red += uitest_pixel_at(&win, i, j) == 0xC03020u ||
                                                      uitest_pixel_at(&win, i, j) == 0xFFC03020u;
    utest_checkf(red > 200, "a picture's row draws its thumbnail (%d red pixels)", red);

    // Down moves the focus; End reaches the last row.
    uitest_key(&win, KEY_ARROW_DOWN, 0);
    utest_check(uui_cliplist_focused(&cl) == 1, "Down focuses the next row");
    uitest_key(&win, KEY_END, 0);
    utest_check(uui_cliplist_focused(&cl) == ROWS - 1, "End the last");

    // A reset after a removal keeps the focus where it was, clamped.
    uui_cliplist_reset(&cl, rows, ROWS - 1, ROWS - 1);
    utest_check(uui_cliplist_focused(&cl) == ROWS - 2, "a reset clamps the focus to the rows left");
    uui_cliplist_reset(&cl, rows, 0, 0);
    utest_check(uui_cliplist_focused(&cl) == -1, "...and an empty list has none");
    uitest_window_free(&win);
    return uitest_end();
}
