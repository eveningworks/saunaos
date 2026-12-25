// A failure screen with a menu. See fail_menu.h.
#include "fail_menu.h"
#include "fail_screen.h"
#include "display.h"
#include "vga.h"

static int g_rows_y;   // where the rows start; 0 while closed
static const struct fail_menu *g_menu;
static int g_sel;

static void repaint(void) {
    g_rows_y = 0;
    fail_menu_draw(g_menu, g_sel);
}

int fail_menu_draw(const struct fail_menu *m, int sel) {
    int whole = !g_rows_y;
    g_menu = m;
    g_sel = sel;
    if (whole) {
        vga_lend(repaint);
        display_power_set(1);
        display_flip(0);
        display_cursor_show(0);
        if (!fail_screen_open(m->title, FAIL_BAND_AMBER)) { vga_lend(0); return 0; }
        fail_screen_line(FAIL_TEXT, "%s", m->text);
        fail_screen_gap();
        if (m->found) {
            fail_screen_label(FAIL_AMBER, "Found: ", m->found);
            if (m->advice) fail_screen_line(FAIL_TEXT, "%s", m->advice);
            fail_screen_gap();
        }
        g_rows_y = fail_screen_y(-1);
    }
    fail_screen_y(g_rows_y);
    for (int i = 0; i < m->count; i++)
        fail_screen_row(i == sel ? FAIL_BAND_AMBER : 0, i + 1, m->rows[i].label, m->rows[i].note);
    if (whole) {
        fail_screen_gap();
        fail_screen_line(FAIL_DIM, "%s", m->keys);
        if (m->error) fail_screen_line(FAIL_DIM, "First error: %s", m->error);
    }
    fail_screen_show();
    return 1;
}

void fail_menu_close(void) {
    if (!g_rows_y) return;
    g_rows_y = 0;
    vga_lend(0);
    vga_present_force();
}
