// uitest-app: userland/apps/apps/calculator
//
// Calculator's REAL main(), its .ui file, its engine and its handlers,
// headless on the host (tools/lib/uitest/uitest_app.h, stage 2), driven
// by its widget map's names. Moved down from tools/tests/gui/
// calculator_client_test.py, whose checks these are; that tool keeps the
// ring-3 process on the real screen.
//
// THE FIRST PART READS NO DIGIT: each check is a round trip on the display's pixels:
// a key changes them, and returning to the same state restores them
// EXACTLY -- arithmetic and rendering in one assertion, and stricter than
// reading a number, since it also catches the right number drawn in the
// wrong place -- and a press dragged OFF a button and released must not
// commit (docs/gui-guidelines.md). The second part, the history and the
// clipboard, asks the display what it says (calc_display_text()): the first
// has shown that what it says is what is drawn.
#include <stdlib.h>
#include <string.h>

#include "uitest_app.h"
#include "keyboard.h"
#include "apps/apps/calculator/calc_display.h"

#define HISTORY "/home/user/.local/state/calculator/history"

// The display's numeric strip: the lower two thirds of the display item,
// as calculator_client_test.py takes it.
static int dx, dy, dw, dh;

static uint32_t *strip(void) {
    int sh = dh * 2 / 3, sy = dy + dh - sh;
    uint32_t *px = malloc((size_t)dw * (size_t)sh * sizeof *px);
    if (!px) return NULL;
    for (int y = 0; y < sh; y++)
        for (int x = 0; x < dw; x++) px[y * dw + x] = uitest_app_pixel(dx + x, sy + y);
    return px;
}

static int same(const uint32_t *a, const uint32_t *b) {
    return a && b && !memcmp(a, b, (size_t)dw * (size_t)(dh * 2 / 3) * sizeof *a);
}

static void shows(const char *what, const char *text, const char *sum) {
    utest_checkf(!strcmp(calc_display_text(), text) && !strcmp(calc_display_sum(), sum),
                 "%s shows \"%s\" over \"%s\" (got \"%s\" over \"%s\")", what, sum, text,
                 calc_display_sum(), calc_display_text());
}

// Row `n` of the History list, a click on it.
static void click_row(int n) {
    int x, y, w, h;
    uitest_app_widget("sums", &x, &y, &w, &h);
    int row = 2 * ugfx_char_h() + ugfx_px(18);
    uitest_app_click_at(x + w / 2, y + n * row + row / 2);
}

static void history_part(void) {
    int narrow = uitest_app_w();
    uitest_app_key(27, 0);
    utest_check(!uitest_app_has_widget("sums"), "the History panel is shut in a new account");
    uitest_app_type("2+3*4\n");
    shows("2+3*4 Enter", "14", "2 + 3 \xC3\x97 4 =");
    uitest_app_type("249-15%\n");
    shows("249-15% Enter", "211.65", "249 \xE2\x88\x92 15 % =");
    uitest_app_type("8\n");   // no sum: not remembered

    uitest_app_key(8, KEY_MOD_CTRL);   // Ctrl+H
    utest_check(uitest_app_has_widget("sums") && uitest_app_w() > narrow, "Ctrl+H opens it and the window widens");
    int x, y, w, h;
    uitest_app_widget("sums", &x, &y, &w, &h);
    utest_check(x > narrow - 1 && x + w <= uitest_app_w() && y + h <= uitest_app_h(), "...with the list inside it");
    uitest_app_keep("history");
    click_row(1);
    shows("a click on the second sum", "14", "2 + 3 \xC3\x97 4 =");
    uitest_app_type("+1\n");
    shows("+1 Enter after it: the Enter is the sum's, not the list's", "15", "14 + 1 =");
    uitest_app_type("5/0\n");
    shows("5/0 Enter", "Cannot divide by zero", "5 \xC3\xB7 0 =");
    uitest_app_key(27, 0);
    uitest_app_type("7+3");
    click_row(0);   // the focus in the list, which has no use for a typed =
    uitest_app_type("2*4=");
    shows("a typed = after a click in the list", "8", "2 \xC3\x97 4 =");

    static char file[512];
    uitest_read_file(HISTORY, file, sizeof file);
    int lines = 0;
    for (const char *p = file; *p; p++) lines += *p == '\n';
    // 7+3 from the first part, once though worked out twice in a row; not 8, nor 5/0.
    utest_checkf(lines == 5 && !strncmp(file, "2*4\t", 4), "the five sums are saved, newest first (%d lines)", lines);
    // The keyboard in the list: Tab to it, Down, Enter.
    uitest_app_key('\t', 0);
    uitest_app_key(KEY_ARROW_DOWN, 0);
    uitest_app_key(KEY_ARROW_DOWN, 0);
    uitest_app_key('\n', 0);
    shows("Tab, Down twice, Enter", "211.65", "249 \xE2\x88\x92 15 % =");

    uitest_app_click("clear_history");
    uitest_read_file(HISTORY, file, sizeof file);
    utest_check(!file[0], "Clear history empties the file");
    // Nothing in the panel can use an Enter now, so a click there leaves it the sum's.
    uitest_app_key(27, 0);
    uitest_app_type("2+3");
    click_row(2);
    uitest_app_key('\n', 0);
    shows("Enter after a click in the empty panel", "5", "2 + 3 =");
    uitest_app_click("clear_history");
    uitest_app_key(8, KEY_MOD_CTRL);
    utest_check(uitest_app_w() == narrow && !uitest_app_has_widget("sums"), "Ctrl+H again shuts it, as narrow as before");
}

// Ctrl+M, the menu bar shown and folded: the pad gives it the room, so its
// last row is never cut off.
static void bar_part(void) {
    int h = uitest_app_h(), x, y, w, eh, foot, was;
    uitest_app_widget("equals", &x, &y, &w, &eh);
    foot = h - (y + eh);
    was = eh;
    uitest_app_key(0x0D, KEY_MOD_CTRL);
    uitest_app_widget("equals", &x, &y, &w, &eh);
    utest_checkf(eh < was, "Ctrl+M shows the menu bar, the keys giving it the room (%d -> %d)", was, eh);
    utest_checkf(uitest_app_h() == h && h - (y + eh) == foot, "the menu bar shown leaves the pad whole (%d below)",
                 h - (y + eh));
    uitest_app_key(0x0D, KEY_MOD_CTRL);
}

static void long_sums(void) {
    int x, y, w, h;
    uitest_app_widget("display", &x, &y, &w, &h);
    uitest_app_key(27, 0);
    uint32_t edge = uitest_app_pixel(x + 3, y + h / 2);
    for (int i = 0; i < 12; i++) uitest_app_type("123456789+");
    int spill = 0;
    for (int j = y + h / 4; j < y + h * 3 / 4; j++) spill += uitest_app_pixel(x + 3, j) != edge;
    utest_checkf(!spill, "a sum far longer than the display stays inside its frame (%d pixels out)", spill);
    uitest_app_keep("long");
    uitest_app_key(27, 0);
}

int main(void) {
    uitest_begin("calculator_app", "Calculator's own main, headless: buttons, keys, the display");
    char *argv[] = { "calculator", NULL };
    if (!uitest_app_start(1, argv)) return uitest_end();
    utest_check(!strcmp(uitest_app_title(), "Calculator"), "the window is titled Calculator");
    if (!uitest_app_widget("display", &dx, &dy, &dw, &dh)) return uitest_end();
    uint32_t *zero = strip();
    // The pad fills its row, and is as tall as calculator.ui says (15 lines):
    // the menu bar folds behind the menu button BEFORE the window is sized,
    // or the pad is taller by it.
    int ex, ey, ew, eh, cx, cy, cw, ch;
    uitest_app_widget("equals", &ex, &ey, &ew, &eh);
    uitest_app_widget("clear", &cx, &cy, &cw, &ch);
    utest_checkf(ey + eh - cy == 15 * ugfx_char_h(), "the pad opens 15 lines tall (%d of %d)", ey + eh - cy,
                 15 * ugfx_char_h());
    utest_checkf(uitest_app_h() - (ey + eh) <= dx && uitest_app_w() - (ex + ew) == dx && ex + ew == dx + dw,
                 "the pad ends at the display's edge and the window at the pad (%d below, %d right of %d)",
                 uitest_app_h() - (ey + eh), uitest_app_w() - (ex + ew), dx);

    // --- the buttons are DRAWN, not just clickable -------------------------
    // A Calculator once shipped with no visible buttons: every click still
    // changed the display. A face pixel away from the label must differ from
    // the panel between the display and the grid.
    int x, y, w, h;
    uitest_app_widget("seven", &x, &y, &w, &h);
    uint32_t digit = uitest_app_pixel(x + 3, y + 3);
    uitest_app_widget("divide", &x, &y, &w, &h);
    uint32_t op = uitest_app_pixel(x + 3, y + 3);
    uint32_t gap = uitest_app_pixel(dx + 2, dy + dh + 1);
    utest_check(digit != gap && op != gap, "the buttons are drawn, not just clickable");
    utest_check(op != digit, "operator buttons are tinted differently from digits");

    // --- mouse arithmetic ---------------------------------------------------------
    uitest_app_click("seven");
    uint32_t *seven = strip();
    utest_check(!same(seven, zero), "a click on a button repaints the display");
    uitest_app_click("plus");
    uitest_app_click("three");
    uitest_app_click("equals");
    uint32_t *ten = strip();
    utest_check(!same(ten, seven) && !same(ten, zero), "7 + 3 = renders a result unlike either input");
    uitest_app_click("clear");
    uint32_t *cleared = strip();
    utest_check(same(cleared, zero), "C restores the display to exactly its first pixels");

    // --- the keyboard agrees with the mouse ------------------------------------------
    uitest_app_type("7+3");
    uitest_app_key('\n', 0);
    uint32_t *kb = strip();
    utest_check(same(kb, ten), "the keyboard's 7 + 3 Enter draws exactly the mouse's result");
    uitest_app_click("clear");

    // --- a press dragged OFF a button and released commits nothing ---------------------
    uitest_app_widget("nine", &x, &y, &w, &h);
    uitest_app_press_at(x + w / 2, y + h / 2);
    uitest_app_move_to(uitest_app_w() + 40, uitest_app_h() + 40, 1);
    uitest_app_release_at(uitest_app_w() + 40, uitest_app_h() + 40);
    uint32_t *dragged = strip();
    utest_check(same(dragged, zero), "a press on 9 dragged off and released leaves the display unchanged");
    // ...and the same button still works after the cancelled press.
    uitest_app_click("nine");
    uint32_t *nine = strip();
    utest_check(!same(nine, zero), "...and 9 still works after the cancelled press");

    uitest_app_keep("final");
    history_part();
    bar_part();
    long_sums();
    int status = uitest_app_close();
    uitest_check_int("closing the window ends the app cleanly", status, 0);
    free(zero); free(seven); free(ten); free(cleared); free(kb); free(dragged); free(nine);
    return uitest_end();
}
