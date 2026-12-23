// A TAB DRAGGED ALONG THE SHARED STRIP (ui/uui_tabs.h's on_move, over
// ui/uui_tabdrag.h, which the compositor's title-bar tabs use too):
//   - held, it is drawn under the pointer and its neighbours where the order
//     would put them; the owner hears nothing until the drop, then once;
//   - its place changes at the middle of a neighbour, both ways, and coming
//     back undoes it;
//   - a click that trembles selects and moves nothing; a drag from the close
//     box, or in a strip with no on_move, is no drag.
//
// What a broken version would still pass, and what stops it: tabs of ONE
// width hide a layout that takes the held tab's width for another's, so no
// two are alike; a move reported off by one passes on a swap of two, so one
// tab crosses two others, and one crosses back over two.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "ui/ugfx.h"
#include "ui/uui_widget.h"
#include "ui/uui_tabs.h"
#include "ui/uui_describe.h"
#include "uitest.h"

static struct uui_tab g_tab[4];
static struct uui_tabs g_tabs;
static struct uui_item g_items[] = { { .ops = &uui_tabs_ops, .widget = &g_tabs, .id = 1, .name = "tabs" } };
static int g_moves, g_selects, g_closes;

static void on_move(void *ctx, int from, int to) {
    (void)ctx;
    g_moves++;
    uui_tabdrag_move(g_tab, sizeof g_tab[0], from, to);
}
static void on_select(void *ctx, int i) { (void)ctx; (void)i; g_selects++; }
static void on_close(void *ctx, int i) { (void)ctx; (void)i; g_closes++; }

static struct uitest_win win;
static int H;

// The four in order again, the pointer off the strip so its widths thaw.
static void fill(void) {
    if (H) uitest_motion_at(&win, 5, H + 15, 0);
    static const char *const name[4] = { "one", "two two", "three three three", "four" };
    for (int i = 0; i < 4; i++) g_tab[i] = (struct uui_tab){ .label = name[i], .closable = 1 };
    g_tabs.selected = 0;
    g_moves = g_selects = g_closes = 0;
}

static const char *order(void) {
    static char b[8];
    for (int i = 0; i < 4; i++) b[i] = g_tab[i].label[0] == 't' ? g_tab[i].label[1] == 'w' ? '2' : '3' : g_tab[i].label[0] == 'o' ? '1' : '4';
    return b;
}

struct slot { int index, x, w; };
static void on_line(void *ctx, const char *line) {
    struct slot *s = ctx;
    int i, x, y, w, h;
    if (sscanf(line, "t: layout k.slot %d %d %d %d %d", &i, &x, &y, &w, &h) == 5 && i == s->index) { s->x = x; s->w = w; }
}
// Where tab `i` is drawn.
static struct slot at(int i) {
    struct slot s = { i, -1, 0 };
    struct uui_describe d = { on_line, &s, "t", "k" };
    uui_tabs_ops.describe(&g_tabs, &d);
    return s;
}

static void press(int x) { uitest_motion_at(&win, x, H / 2, 0); uitest_press_at(&win, x, H / 2); }
static void to(int x) { uitest_motion_at(&win, x, H / 2, 1); uitest_frame(&win); }
static void release(int x) { uitest_release_at(&win, x, H / 2); }

int main(void) {
    uitest_begin("tabs_drag", "a tab dragged to another place in its strip");
    uui_tabs_init(&g_tabs, g_tab, 4, 0);
    g_tabs.on_select = on_select;
    g_tabs.on_close = on_close;
    g_tabs.on_move = on_move;
    fill();
    H = uui_tabs_height();
    uitest_window(&win, g_items, 1, 0, 900, H + 20);
    uui_tabs_set_geometry(&g_tabs, 0, 0, 900, H);
    uitest_frame(&win);
    struct slot a = at(0), b = at(1), c = at(2), d = at(3);
    utest_checkf(a.w != b.w && b.w != c.w && a.w != c.w, "the tabs are of different widths (%d %d %d %d)", a.w, b.w, c.w, d.w);

    // One across two and three, to the last place but one.
    int g = 8;
    press(a.x + g);
    to(a.x + g + 2);
    uitest_check_int("two pixels are not a drag", g_tabs.drag.live, 0);
    to(a.x + g + b.w / 2 - 2);
    uitest_check_int("held short of the next tab's middle, it has not passed it", g_tabs.drag.to, 0);
    utest_checkf(at(0).x == b.w / 2 - 2, "...and is drawn where the pointer holds it (%d, want %d)", at(0).x, b.w / 2 - 2);
    to(a.x + g + b.w / 2 + 2);
    uitest_check_int("past the middle, it has", g_tabs.drag.to, 1);
    to(a.x + g + b.w + c.w / 2 + 2);
    uitest_check_int("...and past the one after", g_tabs.drag.to, 2);
    utest_checkf(!g_moves && !strcmp(order(), "1234"), "the owner has heard nothing yet (%d moves, order %s)", g_moves, order());
    release(a.x + g + b.w + c.w / 2 + 2);
    utest_checkf(g_moves == 1 && !strcmp(order(), "2314"), "the drop is one move (%d, order %s, want 2314)", g_moves, order());
    uitest_check_int("...the selected tab still the one held", g_tabs.selected, 2);

    // The last back over two; and out and home again.
    fill();
    press(d.x + g);
    to(d.x + g - c.w - b.w / 2 - 2);
    release(d.x + g - c.w - b.w / 2 - 2);
    utest_checkf(g_moves == 1 && !strcmp(order(), "1423"), "the last tab dragged back over two (%d, order %s, want 1423)", g_moves, order());
    uitest_check_int("a drag selects its tab, once", g_selects, 1);
    uitest_check_int("...which it still is", g_tabs.selected, 1);
    fill();
    press(b.x + g);
    to(b.x + g + c.w);
    to(b.x + g + 1);
    release(b.x + g + 1);
    utest_checkf(!g_moves && !strcmp(order(), "1234"), "dragged out and home again, nothing moves (%d, %s)", g_moves, order());
    press(a.x + g);
    to(5000);
    utest_checkf(at(0).x == b.w + c.w + d.w, "held past the strip's end, it stops at the last place (%d, want %d)", at(0).x, b.w + c.w + d.w);
    release(5000);
    utest_checkf(!strcmp(order(), "2341"), "...and lands there (%s)", order());

    // A flick: the pointer's last step arrives with the release, no motion before it.
    fill();
    press(a.x + g);
    release(a.x + g + b.w + c.w);
    utest_checkf(g_moves == 1 && !strcmp(order(), "2314"), "a flick lands where it was let go (%d, order %s, want 2314)", g_moves, order());

    // Not drags.
    fill();
    press(b.x + g);
    to(b.x + g + 2);
    release(b.x + g + 2);
    utest_checkf(!g_moves && g_tabs.selected == 1, "a click that trembles selects (%d moves, selected %d)", g_moves, g_tabs.selected);
    fill();
    int cross = a.x + a.w - uui_tab_close_size() / 2 - ugfx_char_w() / 2;
    press(cross);
    to(cross + b.w + 20);
    release(cross + b.w + 20);
    utest_checkf(!g_moves && !g_closes, "a drag off the close box neither moves nor closes (%d, %d)", g_moves, g_closes);
    g_tabs.on_move = 0;
    press(a.x + g);
    to(a.x + g + b.w + 20);
    uitest_check_int("a strip with no on_move does not drag", g_tabs.drag.live, 0);
    release(a.x + g + b.w + 20);

    // A tab that goes while another is held.
    g_tabs.on_move = on_move;
    fill();
    press(a.x + g);
    to(a.x + g + b.w);
    g_tabs.count = 3;
    uitest_frame(&win);   // drawn before the drag hears of it
    to(a.x + g + b.w + 4);
    release(a.x + g + b.w + 4);
    uitest_check_int("tabs that change under a drag end it", g_moves, 0);

    g_tabs.count = 4;
    fill();
    press(b.x + g);
    g_tabs.count = 3;     // one went before the pointer moved: index 1 may be another tab
    to(b.x + g + c.w);
    uitest_check_int("...and before it has begun, it never does", g_tabs.drag.live, 0);
    release(b.x + g + c.w);
    uitest_check_int("...nor moves one", g_moves, 0);

    uitest_window_free(&win);
    return uitest_end();
}
