// A TAB'S BELL (uui_tab.bell; the Terminal's background tab whose program
// rang): drawn in amber inside the rect the describe op reports, the title
// after it and whole, the close box kept, and gone with the flag.
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "ui/ugfx.h"
#include "ui/uui_widget.h"
#include "ui/uui_tabs.h"
#include "ui/uui_describe.h"
#include "uitest.h"

static struct uui_tab g_tab[3] = {
    { .label = "one", .closable = 1 }, { .label = "two", .closable = 1 }, { .label = "three", .closable = 1 },
};
static struct uui_tabs g_tabs;
static struct uui_item g_items[] = {
    { .ops = &uui_tabs_ops, .widget = &g_tabs, .id = 1, .name = "tabs" },
};

struct find { const char *part; int index, x, y, w, h, found; };
static void on_line(void *ctx, const char *line) {
    struct find *f = ctx;
    char part[48];
    int i, x, y, w, h;
    if (sscanf(line, "t: layout k.%47s %d %d %d %d %d", part, &i, &x, &y, &w, &h) == 6 &&
        !strcmp(part, f->part) && i == f->index) {
        f->x = x; f->y = y; f->w = w; f->h = h; f->found = 1;
    }
}
static struct find part(const char *name, int i) {
    struct find f = { name, i, 0, 0, 0, 0, 0 };
    struct uui_describe d = { on_line, &f, "t", "k" };
    uui_tabs_ops.describe(&g_tabs, &d);
    return f;
}

static int amber(uint32_t c) { return (int)((c >> 16) & 0xFF) - (int)(c & 0xFF) > 60; }

static int count(struct uitest_win *win, const struct find *f, int want_amber) {
    int n = 0;
    for (int y = f->y; y < f->y + f->h; y++)
        for (int x = f->x; x < f->x + f->w; x++) {
            uint32_t c = uitest_pixel_at(win, x, y);
            unsigned sum = ((c >> 16) & 0xFF) + ((c >> 8) & 0xFF) + (c & 0xFF);
            n += want_amber ? amber(c) : !amber(c) && sum < 240;
        }
    return n;
}

int main(void) {
    uitest_begin("tabs_bell", "a tab's bell");
    uui_tabs_init(&g_tabs, g_tab, 3, 0);
    struct uitest_win win;
    int H = uui_tabs_height();
    uitest_window(&win, g_items, 1, 0, 600, H + 20);
    uui_tabs_set_geometry(&g_tabs, 0, 0, 600, H);
    uitest_motion_at(&win, 590, H + 10, 0);
    uitest_frame(&win);
    struct find slot0 = part("slot", 1), all0 = slot0;
    int ink0 = count(&win, &slot0, 0);
    uitest_check_int("no bell, no amber", count(&win, &all0, 1), 0);
    utest_check(!part("bell", 1).found, "...and none described");

    g_tab[1].bell = 1;
    uitest_frame(&win);
    struct find slot = part("slot", 1), bell = part("bell", 1), shut = part("close", 1);
    utest_check(bell.found && !part("bell", 0).found && !part("bell", 2).found, "the bell is tab 1's alone");
    utest_checkf(slot.w > slot0.w && slot.w - slot0.w < 2 * bell.w,
                 "the tab grew by the bell's room (%d -> %d, bell %d)", slot0.w, slot.w, bell.w);
    utest_check(bell.x > slot.x && bell.y >= slot.y && bell.y + bell.h <= slot.y + slot.h &&
                bell.x + bell.w < shut.x, "it sits inside the tab, clear of the close box");
    int in = count(&win, &bell, 1), whole = count(&win, &slot, 1);
    utest_checkf(in > bell.w * bell.h / 5 && in == whole, "amber, and only in its rect (%d of %d px, tab %d)",
                 in, bell.w * bell.h, whole);
    utest_checkf(count(&win, &slot, 0) == ink0, "the title and the cross are drawn whole beside it (%d, was %d)",
                 count(&win, &slot, 0), ink0);

    g_tab[1].bell = 0;
    uitest_frame(&win);
    uitest_check_int("the flag off, the tab is as it was", part("slot", 1).w, slot0.w);

    uitest_window_free(&win);
    return uitest_end();
}
