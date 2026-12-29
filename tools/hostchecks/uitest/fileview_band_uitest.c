// THE SELECTION RECTANGLE IN THE DETAILS VIEW (ui/uui_fileview.h), from a row as
// from empty space: Dolphin's and Explorer's -- a drag that starts off a row's
// icon and name draws it, one that starts ON them carries the file, and a click
// anywhere on the row chooses it either way.
//
// THE MARKS ARE COMPARED WHOLE, one bit a file, never counted: a rectangle that
// marked the wrong two rows has the right count.
#include <stdio.h>
#include <string.h>

#include "uitest.h"
#include "keyboard.h"
#include "rt/sys.h"
#include "ui/uui_fileview.h"

#define DIR "/home/band"
#define N 6
#define W 640
#define H 400

static struct uui_fileview fv;
static struct uitest_win win;
static struct uui_item g_items[] = { { .ops = &uui_fileview_ops, .widget = &fv, .name = "files", .id = 1 } };
static int g_opened;
static void on_open(void *ctx, const char *path) { (void)ctx; (void)path; g_opened++; }

static int row(int file) {
    char name[16];
    snprintf(name, sizeof name, "f%d.txt", file);
    return uui_fileview_row_of(&fv, name);
}
static int y_of(int file) {
    const struct uui_table *t = &fv.table;
    int rh = uui_table_row_h(t);
    return t->y + uui_table_header_h(t) + (uui_table_view_row(t, row(file)) - t->top) * rh + rh / 2;
}
static unsigned marks(void) {
    unsigned m = 0;
    for (int f = 0; f < N; f++) if (uui_fileview_is_marked(&fv, row(f))) m |= 1u << f;
    return m;
}
static int press(int x, int y, unsigned mods) { int c; return uui_router_press(&win.router, x, y, mods, &c); }
static void move(int x, int y) { int c; uui_router_motion(&win.router, x, y, 1, 0, &c); }
static void up(int x, int y) { int c; uui_router_release(&win.router, x, y, &c); uitest_advance_ms(2000); }
static void sweep(int x0, int y0, int x1, int y1) {
    for (int k = 1; k <= 8; k++) move(x0 + (x1 - x0) * k / 8, y0 + (y1 - y0) * k / 8);
}
static void click(int x, int y, unsigned mods) { press(x, y, mods); up(x, y); }
static int banding(void) { int x, y, w, h; return rb_rect(&fv.band, &x, &y, &w, &h); }

int main(void) {
    uitest_begin("fileview_band", "the details view's selection rectangle: from a row's bare part as from empty space");
    sys_mkdir(DIR);
    for (int f = 0; f < N; f++) {
        char p[64];
        snprintf(p, sizeof p, DIR "/f%d.txt", f);
        uitest_file(p, "x");
    }
    uui_fileview_init(&fv, 0, 0, W, H);
    uui_fileview_set_mode(&fv, UUI_FILEVIEW_DETAILS);
    uui_fileview_set_dir(&fv, DIR);
    fv.on_open = on_open;
    uitest_window(&win, g_items, 1, 0, W, H);
    uui_fileview_set_geometry(&fv, 0, 0, W, H);
    uitest_frame(&win);

    int cx, cw, bare_y = H - 20;
    uui_table_column_rect(&fv.table, 0, &cx, &cw);
    int name = cx + UUI_TABLE_PAD_X + ugfx_char_h() + UUI_TABLE_PAD_X + 6;   // in the name's first letters
    int blank = cx + cw - 20, far = W - 30;                                  // the name column's bare end; the last column
    utest_checkf(row(0) >= 0 && y_of(N - 1) < bare_y && blank > name + 60, "six rows, bare ground under them, room past the names");

    // --- from the row's bare part ---------------------------------------------------
    int from[2] = { blank, far };
    for (int i = 0; i < 2; i++) {
        const char *at = i ? "another column" : "past the name";
        press(from[i], y_of(1), 0);
        sweep(from[i], y_of(1), from[i] - 60, y_of(3));
        utest_checkf(banding() && win.router.dragging == 0, "%s: a drag draws the rectangle, and carries nothing", at);
        utest_checkf(marks() == 0x0E, "%s: the rows it touches are chosen (%x)", at, marks());
        uitest_frame(&win);
        if (!i) uitest_keep(&win, "band");
        sweep(from[i] - 60, y_of(3), from[i] - 60, y_of(2));
        utest_checkf(marks() == 0x06, "%s: pulled back, the row it left is let go (%x)", at, marks());
        up(from[i] - 60, y_of(2));
        utest_checkf(!banding() && marks() == 0x06, "%s: let go, they stay chosen (%x)", at, marks());
    }

    // --- on the icon or the name ------------------------------------------------------
    click(W / 2, bare_y, 0);
    int on[2] = { cx + UUI_TABLE_PAD_X + 4, name };
    for (int i = 0; i < 2; i++) {
        press(on[i], y_of(1), 0);
        sweep(on[i], y_of(1), on[i] + 60, y_of(3));
        utest_checkf(!banding() && win.router.dragging, "on the %s: a drag carries the file", i ? "name" : "icon");
        uui_router_drag_cancel(&win.router);
        up(on[i] + 60, y_of(3));
        click(W / 2, bare_y, 0);
    }

    // --- a click is a click anywhere on the row ------------------------------------------
    click(far, y_of(4), 0);
    utest_checkf(fv.table.selected == row(4), "a click on a row's bare part chooses it (row %d)", fv.table.selected);
    click(far, y_of(1), 0);
    click(far, y_of(2), KEY_MOD_CTRL);
    click(far, y_of(4), KEY_MOD_CTRL);
    unsigned three = marks();
    utest_checkf((three & 0x14) == 0x14, "Ctrl+click there adds (%x)", three);
    click(far, y_of(4), 0);
    utest_checkf(marks() == 0 && fv.table.selected == row(4), "a plain click on one of a set leaves that one (%x)", marks());
    click(far, y_of(2), KEY_MOD_CTRL);
    click(far, y_of(2), KEY_MOD_CTRL);
    click(far, y_of(4), KEY_MOD_CTRL);
    utest_checkf(marks() == 0, "Ctrl+click on each of two takes both out again (%x)", marks());
    g_opened = 0;
    press(far, y_of(3), 0); { int c; uui_router_release(&win.router, far, y_of(3), &c); }
    press(far, y_of(3), 0); up(far, y_of(3));
    utest_checkf(g_opened == 1, "a double click there opens it (%d)", g_opened);

    // A drag from the bare part of a CHOSEN row is a new choice, not a carry.
    click(far, y_of(0), 0);
    click(far, y_of(4), KEY_MOD_SHIFT);
    utest_checkf(marks() == 0x1F, "five chosen (%x)", marks());
    press(far, y_of(1), 0);
    sweep(far, y_of(1), far - 40, y_of(2));
    up(far - 40, y_of(2));
    utest_checkf(marks() == 0x06, "a rectangle from one of them replaces the choice (%x)", marks());

    // --- Ctrl adds to what IS chosen ----------------------------------------------------
    click(far, y_of(0), 0);
    click(far, y_of(1), KEY_MOD_CTRL);
    unsigned base = marks();
    press(W / 2, bare_y, KEY_MOD_CTRL);
    up(W / 2, bare_y);
    utest_checkf(marks() == base, "Ctrl+click on empty space changes nothing (%x -> %x)", base, marks());
    press(far, bare_y, KEY_MOD_CTRL);
    sweep(far, bare_y, far - 40, y_of(5));
    up(far - 40, y_of(5));
    utest_checkf(marks() == (base | 0x20), "Ctrl+drag from empty space adds (%x -> %x)", base, marks());
    press(far, y_of(3), KEY_MOD_CTRL);
    sweep(far, y_of(3), far - 40, y_of(4));
    up(far - 40, y_of(4));
    utest_checkf(marks() == (base | 0x38), "Ctrl+drag from a row's bare part adds (%x)", marks());

    click(W / 2, bare_y, 0);
    click(far, y_of(0), 0);
    press(far, bare_y, KEY_MOD_CTRL);
    sweep(far, bare_y, far - 40, y_of(5));
    up(far - 40, y_of(5));
    utest_checkf(marks() == 0x21, "...and to a lone selection (%x)", marks());

    // --- the icon view's empty space, Ctrl held: the same rule ---------------------------
    uui_fileview_set_mode(&fv, UUI_FILEVIEW_ICONS);
    uui_fileview_set_geometry(&fv, 0, 0, W, H);
    uitest_frame(&win);
    base = marks();
    press(W - 60, bare_y, KEY_MOD_CTRL);
    up(W - 60, bare_y);
    utest_checkf(base && marks() == base, "icons: Ctrl+click on empty space changes nothing (%x -> %x)", base, marks());
    uui_fileview_set_mode(&fv, UUI_FILEVIEW_DETAILS);
    uui_fileview_set_geometry(&fv, 0, 0, W, H);
    uitest_frame(&win);

    // --- single-click mode: a rectangle that ends where it began opens nothing ----------
    click(W / 2, bare_y, 0);
    fv.single_click = 1;
    g_opened = 0;
    press(far, y_of(2), 0);
    sweep(far, y_of(2), far - 60, y_of(4));
    sweep(far - 60, y_of(4), far - 5, y_of(2));
    up(far - 5, y_of(2));
    utest_checkf(g_opened == 0, "single click: a rectangle opens nothing (%d)", g_opened);
    click(far, y_of(2), 0);
    utest_checkf(g_opened == 1, "single click: a click still opens (%d)", g_opened);
    uitest_window_free(&win);
    return uitest_end();
}
