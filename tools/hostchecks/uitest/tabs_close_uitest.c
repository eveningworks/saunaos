// A TAB'S CLOSE BOX AND THE MIDDLE BUTTON, in the shared strip (uui_tabs:
// Terminal, Notepad, Paint, and once System Update):
//   - the cross is the outline set's, three quarters of a line tall -- not
//     the half-line hairline diagonal it was ("way too small");
//   - under the pointer the box lights as a rounded target exactly where it
//     is hit (the describe op's `close` rect): inside lit, beside it not;
//   - a middle click on a tab closes it through on_close, as its cross does;
//     on the strip's empty end, or pressed on one tab and let go on another,
//     nothing closes.
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "ui/ugfx.h"
#include "ui/utheme.h"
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
static int g_closed = -1, g_closes;

static void on_close(void *ctx, int i) { (void)ctx; g_closed = i; g_closes++; }

struct find { const char *part; int index, x, y, w, h, found; };
static void on_line(void *ctx, const char *line) {
    struct find *f = ctx;
    char part[48];
    int i, x, y, w, h;
    if (sscanf(line, "t: layout k.%47s %d %d %d %d %d", part, &i, &x, &y, &w, &h) == 6 &&
        !strcmp(part, f->part) && i == f->index) {
        f->x = x; f->y = y; f->w = w; f->h = h; f->found = 1;
    } else if (f->index < 0 && sscanf(line, "t: layout k.%47s %d %d %d %d", part, &x, &y, &w, &h) == 5 &&
               !strcmp(part, f->part)) {
        f->x = x; f->y = y; f->w = w; f->h = h; f->found = 1;
    }
}
static int part(const char *name, int i, int *x, int *y, int *w, int *h) {
    struct find f = { name, i, 0, 0, 0, 0, 0 };
    struct uui_describe d = { on_line, &f, "t", "k" };
    uui_tabs_ops.describe(&g_tabs, &d);
    *x = f.x; *y = f.y; *w = f.w; *h = f.h;
    return f.found;
}

static unsigned luma(uint32_t c) { return ((c >> 16) & 0xFF) + ((c >> 8) & 0xFF) + (c & 0xFF); }

static void middle(struct uitest_win *win, int x0, int y0, int x1, int y1) {
    int ch = 0;
    uui_router_middle(&win->router, x0, y0, 0, &ch);
    uui_router_middle(&win->router, x1, y1, 1, &ch);
}

int main(void) {
    uitest_begin("tabs_close", "a tab's close box and a middle click");
    uui_tabs_init(&g_tabs, g_tab, 3, 0);
    g_tabs.on_close = on_close;
    g_tabs.show_new = 1;
    struct uitest_win win;
    int H = uui_tabs_height();
    uitest_window(&win, g_items, 1, 0, 600, H + 20);
    uui_tabs_set_geometry(&g_tabs, 0, 0, 600, H);
    uitest_motion_at(&win, 590, H + 10, 0);
    uitest_frame(&win);

    // The cross: its ink's extent inside tab 1's close box.
    int bx, by, bw, bh;
    utest_check(part("close", 1, &bx, &by, &bw, &bh), "tab 1 reports its close box");
    uint32_t ground = uitest_pixel_at(&win, bx + 1, by + 1);
    int x0 = 9999, x1 = -1;
    for (int y = by; y < by + bh; y++)
        for (int x = bx; x < bx + bw; x++)
            if (luma(uitest_pixel_at(&win, x, y)) + 120 < luma(ground)) {
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
            }
    int span = x1 - x0 + 1, want = ugfx_char_h() * 2 / 3;
    utest_checkf(x1 >= 0 && span >= want, "the cross is at least two thirds of a line wide (%d px, want %d)", span, want);

    // The "+" is the crosses' twin: the same centre line, the same glyph size.
    {
        int nx, ny, nw, nh;
        utest_check(part("new", -1, &nx, &ny, &nw, &nh), "the strip reports its +");
        int c0 = 9999, c1 = -1, cy0 = 9999, cy1 = -1, p0 = 9999, p1 = -1, py0 = 9999, py1 = -1;
        uint32_t g2 = uitest_pixel_at(&win, nx + 2, ny + nh / 2);   // the strip's ground beside the glyph
        for (int y = ny + 1; y < ny + nh - 2; y++)   // clear of the strip's baseline
            for (int x = nx; x < nx + nw; x++)
                if (luma(uitest_pixel_at(&win, x, y)) + 120 < luma(g2)) {
                    if (x < p0) p0 = x;
                    if (x > p1) p1 = x;
                    if (y < py0) py0 = y;
                    if (y > py1) py1 = y;
                }
        for (int y = by; y < by + bh; y++)
            for (int x = bx; x < bx + bw; x++)
                if (luma(uitest_pixel_at(&win, x, y)) + 120 < luma(ground)) {
                    if (x < c0) c0 = x;
                    if (x > c1) c1 = x;
                    if (y < cy0) cy0 = y;
                    if (y > cy1) cy1 = y;
                }
        utest_checkf(p1 >= 0 && py0 + py1 == cy0 + cy1,
                     "the + sits on the crosses' centre line (+ rows %d-%d, cross rows %d-%d)", py0, py1, cy0, cy1);
        int pe = p1 - p0, ce = c1 - c0;
        utest_checkf(p1 >= 0 && pe - ce <= 1 && ce - pe <= 1, "...and is the cross's size (+ %d px, cross %d px)", pe + 1, ce + 1);
    }

    // Lit where it is hit, and only there -- against the tab hovered on its
    // label, which lights the whole tab.
    uitest_motion_at(&win, bx - bw, by + bh / 2, 0);
    uitest_frame(&win);
    uint32_t in_rest = uitest_pixel_at(&win, bx + 2, by + bh / 2);
    uint32_t out_rest = uitest_pixel_at(&win, bx - 2, by + bh / 2);
    uitest_motion_at(&win, bx + bw / 2, by + bh / 2, 0);
    uitest_frame(&win);
    uint32_t in_lit = uitest_pixel_at(&win, bx + 2, by + bh / 2);
    uint32_t out_lit = uitest_pixel_at(&win, bx - 2, by + bh / 2);
    utest_checkf(in_lit != in_rest && out_lit == out_rest,
                 "the hovered close box lights inside its hit rect only (in %06x->%06x, beside %06x->%06x)",
                 in_rest & 0xFFFFFF, in_lit & 0xFFFFFF, out_rest & 0xFFFFFF, out_lit & 0xFFFFFF);
    uitest_motion_at(&win, 590, H + 10, 0);

    // The middle button.
    int tx, ty, tw, th, sx, sy, sw, sh;
    part("slot", 2, &tx, &ty, &tw, &th);
    part("slot", 1, &sx, &sy, &sw, &sh);
    middle(&win, tx + 6, ty + th / 2, tx + 6, ty + th / 2);
    uitest_check_int("a middle click on tab 2 closes it", g_closed, 2);
    g_closed = -1;
    g_closes = 0;
    middle(&win, 590, H / 2, 590, H / 2);
    uitest_check_int("a middle click on the strip's empty end closes nothing", g_closes, 0);
    middle(&win, sx + 6, sy + sh / 2, tx + 6, ty + th / 2);
    uitest_check_int("pressed on tab 1, let go on tab 2: nothing closes", g_closes, 0);
    g_tab[0].closable = 0;
    middle(&win, 6, H / 2, 6, H / 2);
    uitest_check_int("a tab with no close box is not closed by it", g_closes, 0);

    uitest_window_free(&win);
    return uitest_end();
}
