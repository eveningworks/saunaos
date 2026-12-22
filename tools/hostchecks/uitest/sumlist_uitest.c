// THE CALCULATOR'S REMEMBERED SUMS (ui/uui_sumlist.h). A click takes a row
// on its release and a press dragged off takes none; Enter takes the focused
// one; nothing is selected until then. The sum and the answer are both drawn
// against the right edge -- read from pixels, a long one elided inside the
// row. In a SCROLLED list a click takes the row under the pointer, and the
// focus arriving marks the first row in view, scrolling nothing.
#include <stdio.h>
#include <string.h>

#include "uitest.h"
#include "keyboard.h"
#include "ui/uui_sumlist.h"
#include "ui/uui_scrollbar.h"

#define W 260
#define H 300
#define ROWS 20

static struct uui_sumlist sl;
static struct uitest_win win;

// Columns of the rect with ink in them: the first and the last, from x.
static void ink(int x, int y, int w, int h, int *first, int *last) {
    uint32_t ground = uitest_pixel_at(&win, x, y);
    *first = w;
    *last = -1;
    for (int i = 0; i < w; i++)
        for (int j = 0; j < h; j++)
            if (uitest_pixel_at(&win, x + i, y + j) != ground) {
                if (i < *first) *first = i;
                *last = i;
            }
}

int main(void) {
    uitest_begin("sumlist", "the Calculator's remembered sums: click, Enter, right-aligned");
    static struct uui_sumlist_row rows[ROWS];
    static char sum[ROWS][96], answer[ROWS][32];
    for (int i = 0; i < ROWS; i++) {
        snprintf(sum[i], sizeof sum[i], "%d + %d", i, i);
        snprintf(answer[i], sizeof answer[i], "%d", 2 * i);
        rows[i] = (struct uui_sumlist_row){ sum[i], answer[i] };
    }
    for (int i = 0; i < 9; i++) strcat(sum[2], " + 1000000");
    uui_sumlist_init(&sl);
    uui_sumlist_set(&sl, rows, ROWS);
    struct uui_item it = { .ops = &uui_sumlist_ops, .widget = &sl, .id = 1, .name = "sumlist" };
    it.ops->set_geometry(it.widget, 10, 10, W - 20, H - 20);
    uitest_window(&win, &it, 1, NULL, W, H);
    struct uui_focusable ff = { &sl, &uui_sumlist_ops };
    struct uui_focus focus;
    uui_focus_init(&focus, &ff, 1);
    uitest_set_focus(&win, &focus);
    uitest_frame(&win);

    int x, y, w, h, a, b, c, d;
    utest_check(sl.grid.selected == -1 && uui_sumlist_take(&sl) == -1, "nothing is selected or taken at first");
    uui_grid_cell_rect(&sl.grid, 1, &x, &y, &w, &h);
    ink(x, y, w, h / 2, &a, &b);
    ink(x, y + h / 2, w, h / 2, &c, &d);
    utest_checkf(a > w / 2 && c > a && b >= w - ugfx_px(14) && d >= w - ugfx_px(14),
                 "sum and answer end at the right edge (%d..%d and %d..%d of %d)", a, b, c, d, w);
    uui_grid_cell_rect(&sl.grid, 2, &x, &y, &w, &h);
    ink(x, y, w, h / 2, &a, &b);
    utest_checkf(a >= ugfx_px(8) && b < w - ugfx_px(6), "a sum too long for its row is elided inside it (%d..%d of %d)", a, b, w);

    // A click takes; a press dragged off does not.
    uui_grid_cell_rect(&sl.grid, 1, &x, &y, &w, &h);
    uitest_press_at(&win, x + 20, y + h / 2);
    utest_check(sl.taken == -1, "a press takes nothing yet");
    uitest_release_at(&win, x + 20, y + h / 2);
    utest_check(uui_sumlist_take(&sl) == 1 && uui_sumlist_take(&sl) == -1, "its release takes the row, once");
    uitest_press_at(&win, x + 20, y + h / 2);
    uitest_motion_at(&win, x + 20, y + h / 2 + 2 * h, 1);
    uitest_release_at(&win, x + 20, y + h / 2 + 2 * h);
    utest_check(uui_sumlist_take(&sl) == -1, "a press dragged to another row takes neither");

    // The keyboard.
    uitest_key(&win, KEY_END, 0);
    uitest_key(&win, '\n', 0);
    utest_check(uui_sumlist_take(&sl) == ROWS - 1, "End, Enter takes the last");
    utest_check(sl.grid.selected == ROWS - 1, "...and marks it");
    uui_focus_set(&focus, -1);
    utest_check(sl.grid.selected == -1, "...until the focus goes");

    // Scrolled, unfocused, nothing selected.
    uui_focus_set(&focus, -1);
    uui_sumlist_set(&sl, rows, ROWS);
    sl.grid.scroll = 5 * sl.grid.cell_h;
    uitest_frame(&win);
    uitest_press_at(&win, x + 20, 10 + sl.grid.cell_h * 2 + 8);
    uitest_release_at(&win, x + 20, 10 + sl.grid.cell_h * 2 + 8);
    int took = uui_sumlist_take(&sl);
    utest_checkf(took == 7 && sl.grid.scroll == 5 * sl.grid.cell_h, "a click in a scrolled list takes the row it shows there (%d)", took);
    uui_focus_set(&focus, -1);
    uui_focus_set(&focus, 0);
    utest_checkf(sl.grid.selected == 5 && sl.grid.scroll == 5 * sl.grid.cell_h,
                 "the focus arriving marks the first row in view (%d) and scrolls nothing", sl.grid.selected);
    uitest_press_at(&win, 10 + W - 20 - uui_scrollbar_overlay_width() / 2, H - 20);
    uitest_release_at(&win, 10 + W - 20 - uui_scrollbar_overlay_width() / 2, H - 20);
    utest_check(uui_sumlist_take(&sl) == -1, "a click on the scrollbar takes no row");

    // Empty: a sentence, and nothing to focus.
    sl.empty = "None yet";
    uui_sumlist_set(&sl, NULL, 0);
    uitest_frame(&win);
    ink(10, 10, W - 20, H - 20, &a, &b);
    utest_check(b > a && !uui_sumlist_ops.accepts_focus(&sl), "an empty list says so and takes no focus");
    uitest_window_free(&win);
    return uitest_end();
}
