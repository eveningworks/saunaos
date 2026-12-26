// The two shapes Task Manager's one bar and icon rail brought to the toolkit: uui_sidebar's
// icons_only (square cells, the label in a tooltip that answers a resting pointer and goes on a
// press), and a toolbar's hosted text field with UUI_FILL_W, which gives way before any item folds.
#include <stdio.h>
#include <string.h>
#include "uitest.h"
#include "rt/sys.h"
#include "ui/uui_sidebar.h"
#include "ui/uui_toolbar.h"
#include "ui/uui_textbox.h"
#include "ui/uui_segmented.h"
#include "ui/ugfx.h"

static const struct uui_sidebar_row rows[] = {
    { .kind = UUI_SIDEBAR_ITEM, .label = "Processes", .icon = "tb-details", .id = 0 },
    { .kind = UUI_SIDEBAR_ITEM, .label = "A page with quite a long name", .icon = "tb-details", .id = 1 },
    { .kind = UUI_SIDEBAR_ITEM, .label = "Services", .icon = "tb-details", .id = 2 },
};
static struct uui_sidebar rail;
#ifndef SYS_O_WRITE   // abi/syscall_abi.h's, which this build does not reach
#define SYS_O_WRITE 1
#define SYS_O_CREAT 2
#define SYS_O_TRUNC 4
#endif

// The harness's root has no icons: a 2x2 dark glyph, as cliplist_uitest writes them.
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

static struct uui_item items[1];
static struct uitest_win win;

static struct uui_textbox field;
static struct uui_segmented seg;
static const char *const VIEWS[] = { "Grouped", "Tree", "List" };
static struct uui_item controls[2];
static const struct uui_toolbar_item bar[] = {
    { .code = 0, .flags = UUI_TB_CONTROL },
    { .code = 1, .flags = UUI_TB_CONTROL },
    { "tb-stop", "Stop it", 10, "Stop", UUI_TB_END, 0, 0 },
    { "tb-close", "Close it", 11, "Close", 0, 0, 0 },
};
static struct uui_toolbar tb;

static void rail_checks(void) {
    uui_sidebar_init(&rail, 0, 0, 0, 0, rows, 3);
    int full_w, icon_w, h;
    uui_sidebar_natural_size(&rail, &full_w, &h);
    rail.icons_only = 1;
    uui_sidebar_natural_size(&rail, &icon_w, &h);
    int rh = uui_sidebar_row_h(&rail);
    utest_checkf(icon_w < full_w && icon_w >= rh && icon_w <= rh * 3 / 2,
                 "icons only: as wide as a row is tall, whatever the labels (%d, a row %d, labelled %d)", icon_w, rh, full_w);

    items[0] = (struct uui_item){ .ops = &uui_sidebar_ops, .widget = &rail, .id = 1, .name = "rail" };
    uitest_window(&win, items, 1, 0, 400, 300);
    uui_sidebar_ops.set_geometry(&rail, 0, 0, icon_w, 300);

    // The icon is all a row has: on a dark ground its glyph turns light.
    rail.bg = 0x202020;
    rail.fg = 0xE0E0E0;
    uitest_frame(&win);
    int light = 0;
    for (int y = 2 * rh + 4; y < 3 * rh - 4; y++)
        for (int x = 8; x < icon_w - 8; x++) light += (uitest_pixel_at(&win, x, y) & 0xFF) > 0x80;
    utest_checkf(light > 10, "a glyph shows on a dark rail (%d light pixels)", light);

    uitest_motion_at(&win, icon_w / 2, rh + rh / 2, 0);
    utest_check(uui_sidebar_tip_waiting(&rail), "a pointer on a row has its tooltip waiting");
    utest_check(!win.router.dmg_all, "...and a hover repaints the rail, not the window");
    uui_sidebar_tick(&rail);
    utest_check(!rail.tip.shown, "...not up at once");
    uitest_advance_ms(2000);
    utest_check(uui_sidebar_tick(&rail) && rail.tip.shown && rail.tip.key == 1, "...and up once it has rested");
    utest_check(!uui_sidebar_tip_waiting(&rail), "...with nothing left to wait for");
    uitest_click_at(&win, icon_w / 2, rh + rh / 2);
    utest_check(uui_sidebar_selected_id(&rail) == 1, "a press chooses the page");
    uitest_advance_ms(2000);
    uui_sidebar_tick(&rail);
    utest_check(!rail.tip.shown, "...and the tooltip stays down until the pointer moves to another");
    uitest_motion_at(&win, icon_w / 2, rh * 3 + rh, 0);
    utest_check(!uui_sidebar_tip_waiting(&rail), "below the last row there is no tooltip");
    uitest_window_free(&win);
}

static int width_of(int i) { int x, y, w, h; return uui_toolbar_item_rect(&tb, i, &x, &y, &w, &h) ? w : -1; }

static void bar_checks(void) {
    uui_textbox_init(&field, "");
    uui_segmented_init(&seg, VIEWS, 3, 0);
    controls[0] = (struct uui_item){ .ops = &uui_textbox_ops, .widget = &field, .name = "field", .main_cells = 30, .flags = UUI_FILL_W };
    controls[1] = (struct uui_item){ .ops = &uui_segmented_ops, .widget = &seg, .name = "view" };
    uui_toolbar_init(&tb, bar, 4);
    tb.controls = controls;
    tb.control_count = 2;
    tb.overflow = 1;
    int nw, nh, x1, x2, y, w1, w2, h;
    uui_toolbar_natural_size(&tb, &nw, &nh);
    uui_toolbar_ops.set_geometry(&tb, 0, 0, nw, nh);
    int full = width_of(0), view = width_of(1);
    int least = uui_toolbar_least_width(&tb);
    uui_toolbar_ops.set_geometry(&tb, 0, 0, least, nh);
    utest_check(uui_toolbar_shown(&tb) == 4, "at its least width nothing folds");
    uui_toolbar_ops.set_geometry(&tb, 0, 0, least - 1, nh);
    utest_check(uui_toolbar_shown(&tb) < 4, "...and a pixel under it, something does");

    int squeeze = full - ugfx_char_h() * 5 - 4;   // nearly all the field can give
    uui_toolbar_ops.set_geometry(&tb, 0, 0, nw - squeeze, nh);
    utest_checkf(uui_toolbar_shown(&tb) == 4, "a filling field gives way before anything folds (%d of 4 shown)", uui_toolbar_shown(&tb));
    utest_checkf(width_of(0) < full && width_of(0) >= ugfx_char_h() * 5, "...the field is narrower (%d of %d)", width_of(0), full);
    utest_checkf(width_of(1) == view, "...and the view switch beside it keeps its width (%d of %d)", width_of(1), view);
    uui_toolbar_item_rect(&tb, 1, &x1, &y, &w1, &h);
    uui_toolbar_item_rect(&tb, 2, &x2, &y, &w2, &h);
    utest_checkf(x1 + w1 <= x2, "...clear of the buttons (%d, they start at %d)", x1 + w1, x2);

    uui_toolbar_ops.set_geometry(&tb, 0, 0, nw - full, nh);
    utest_check(uui_toolbar_shown(&tb) < 4, "past what it can give, the bar folds as ever");
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("rail", "an icons-only sidebar, and a toolbar's filling field");
    sys_mkdir("/usr");
    sys_mkdir("/usr/share");
    sys_mkdir("/usr/share/icons");
    stand_in("tb-details");
    rail_checks();
    bar_checks();
    return uitest_end();
}
