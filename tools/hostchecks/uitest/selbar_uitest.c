// uui_selbar -- the floating selection bar -- through the real router, floating over a button that
// stands for the listing under it: hidden at 0, "N selected" with its card bottom-centre over the box;
// a greyed action commits nothing; a live one and the close commit their codes; a press on the card
// (a gap in it too) reaches nothing beneath; the item under it does not hear a hover where the card is
// (UUI_FLOATING) and does beside it; the keys walk past a greyed button; a count change says so.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include "uitest.h"
#include "ui/uui_button.h"
#include "ui/uui_selbar.h"
#include "ui/uui_menubar.h"
#include "keyboard.h"

#define UNDER_ID 7
#define BAR_ID 9
enum { C_COPY = 100, C_MOVE, C_RENAME, C_DELETE, C_CLEAR };

static const struct uui_selbar_action ACTS[] = {
    { "tb-copy", "Copy", "Copy (Ctrl+C)", C_COPY, 0 },
    { "tb-move", "Move to...", 0, C_MOVE, 0 },
    { "tb-rename", "Rename", "Rename (F2)", C_RENAME, 0 },
    { "tb-delete", "Delete", "Delete (Del)", C_DELETE, 0 },
};
static int g_count;
static unsigned flags(int code) { return code == C_RENAME && g_count != 1 ? UUI_MI_DISABLED : 0; }

static void oki(const char *name, int got, int want) {
    char d[64];
    snprintf(d, sizeof d, "got %d, want %d", got, want);
    utest_check_detail(got == want, name, d);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("selbar", "the floating selection bar");
    struct uui_selbar b;
    uui_selbar_init(&b, ACTS, 4, C_CLEAR);
    b.item_flags = flags;
    // The listing's stand-in: a button the size of the box, under the card.
    struct uui_button under;
    uui_button_init(&under, 0, 0, 800, 500, "Listing", UUI_COLOR_UNSET, UUI_COLOR_UNSET, UNDER_ID);
    struct uui_item items[] = {
        { .ops = &uui_button_ops, .widget = &under, .id = UNDER_ID, .name = "under" },
        { .ops = &uui_selbar_ops, .widget = &b, .id = BAR_ID, .flags = UUI_FLOATING, .name = "selbar" },
    };
    struct uitest_win win;
    uitest_window(&win, items, 2, 0, 800, 500);

    int x, y, w, h;
    oki("nothing selected: no card", uui_selbar_item_rect(&b, 0, &x, &y, &w, &h), 0);
    oki("...and its rect is nothing to repaint", uui_selbar_rect(&b, &x, &y, &w, &h), 0);
    oki("two selected: the count changed", uui_selbar_set_count(&b, g_count = 2), 1);
    oki("...and the same count again did not", uui_selbar_set_count(&b, 2), 0);
    utest_check_detail(!strcmp(b.label, "2 selected"), "the pill says \"2 selected\"", b.label);
    uui_selbar_place(&b, 0, 0, 800, 500);
    uitest_frame(&win);
    utest_check_detail(b.x > 0 && b.x + b.w < 800 && b.x + b.w / 2 >= 399 && b.x + b.w / 2 <= 401,
                       "the card is centred across the box", "");
    utest_check_detail(b.y + b.h < 500 && b.y + b.h > 500 - uui_selbar_room(),
                       "...and sits at its foot, inside the room a view keeps under its last row", "");

    // Rename greyed for two: a click on it commits nothing.
    oki("Rename's button is there", uui_selbar_item_rect(&b, 2, &x, &y, &w, &h), 1);
    oki("a click on greyed Rename is the bar's", uitest_click_at(&win, x + w / 2, y + h / 2), BAR_ID);
    oki("...and commits nothing", uui_selbar_take_code(&b), -1);
    uui_selbar_item_rect(&b, 0, &x, &y, &w, &h);
    uitest_click_at(&win, x + w / 2, y + h / 2);
    oki("a click on Copy commits Copy", uui_selbar_take_code(&b), C_COPY);
    uui_selbar_item_rect(&b, 3, &x, &y, &w, &h);
    uitest_click_at(&win, x + w / 2, y + h / 2);
    oki("a click on Delete commits Delete", uui_selbar_take_code(&b), C_DELETE);
    uui_selbar_item_rect(&b, 4, &x, &y, &w, &h);
    uitest_click_at(&win, x + w / 2, y + h / 2);
    oki("a click on the close commits the clear", uui_selbar_take_code(&b), C_CLEAR);
    uui_selbar_item_rect(&b, -1, &x, &y, &w, &h);
    oki("a click on the pill (no button) is still the bar's, never the listing's",
        uitest_click_at(&win, x + w / 2, y + h / 2), BAR_ID);
    oki("...and commits nothing", uui_selbar_take_code(&b), -1);
    oki("a click beside the card reaches the listing", uitest_click_at(&win, 20, b.y + b.h / 2), UNDER_ID);

    // Hover: the listing under the card is told nowhere.
    uitest_motion_at(&win, 20, 20, 0);
    oki("the pointer on the listing lights it", under.hovered, 1);
    uui_selbar_item_rect(&b, 0, &x, &y, &w, &h);
    uitest_motion_at(&win, x + w / 2, y + h / 2, 0);
    oki("...and on the card, the listing under it is not lit", under.hovered, 0);
    oki("...the card's button is", b.hot, 0);

    // One selected: Rename comes alive; the keys walk the live buttons.
    oki("one selected: changed", uui_selbar_set_count(&b, g_count = 1), 1);
    uui_selbar_place(&b, 0, 0, 800, 500);
    uui_selbar_item_rect(&b, 2, &x, &y, &w, &h);
    uitest_click_at(&win, x + w / 2, y + h / 2);
    oki("Rename commits with one selected", uui_selbar_take_code(&b), C_RENAME);
    uui_selbar_set_count(&b, g_count = 3);
    uui_selbar_ops.set_focused(&b, 1);
    b.key_at = 1;
    uui_selbar_ops.key(&b, KEY_ARROW_RIGHT, 0);
    oki("Right from Move skips greyed Rename to Delete", b.key_at, 3);
    uui_selbar_ops.key(&b, '\n', 0);
    oki("...and Enter commits it", uui_selbar_take_code(&b), C_DELETE);
    uui_selbar_ops.key(&b, 0x1B, 0);
    oki("Esc commits the clear", uui_selbar_take_code(&b), C_CLEAR);
    oki("none selected: changed, and hidden", uui_selbar_set_count(&b, g_count = 0) * 10 +
        !uui_selbar_rect(&b, &x, &y, &w, &h), 11);

    uitest_window_free(&win);
    return uitest_end();
}
