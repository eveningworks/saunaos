// A VIEW SWITCH'S ACCENT CAPSULE SLIDES to the item just latched (ui/uui_toolbar.h,
// UUI_TB_PILL), and what it leaves is the strip as it always was.
//
// THE CAPSULE IS MEASURED, not sampled: the run of accent pixels along one line
// above the glyphs, its left end and its width, frame by frame. And the frame a
// slide ends on is compared WHOLE with a strip that never moved.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uitest.h"
#include "ui/utheme.h"
#include "ui/uui_anim.h"
#include "ui/uui_menubar.h"
#include "ui/uui_toolbar.h"

#define W 200
#define H 60

static int g_on = 1;
static unsigned flags(int code) { return code == g_on ? UUI_MI_CHECKED : 0; }
static const struct uui_toolbar_item ITEMS[] = {
    { "tb-icons", "Icons", 1, 0, UUI_TB_PILL, 0, 0 },
    { "tb-details", "Details", 2, 0, UUI_TB_PILL, 0, 0 },
};
static struct uui_toolbar bar, still;
static struct uui_item g_items[] = { { .ops = &uui_toolbar_ops, .widget = &bar, .name = "bar", .id = 1 } };
static struct uui_item g_still[] = { { .ops = &uui_toolbar_ops, .widget = &still, .name = "still", .id = 1 } };
static struct uitest_win win, other;

static void strip(struct uui_toolbar *t) {
    uui_toolbar_init(t, ITEMS, 2);
    t->item_flags = flags;
    t->accent_latch = t->edgeless = 1;
    uui_toolbar_ops.set_geometry(t, 0, 0, W, uui_toolbar_height(t));
}
// The capsule along a line just inside its top: its left end, -1 none, and width.
static int capsule(int *w) {
    int x, y, iw, ih, left = -1, n = 0;
    uui_toolbar_item_rect(&bar, 0, &x, &y, &iw, &ih);
    int line = y + ugfx_px(2) + 1;
    for (int i = 0; i < W; i++)
        if (uitest_pixel_at(&win, i, line) == UTHEME_ACCENT) { if (left < 0) left = i; n++; }
    *w = n;
    return left;
}
// One frame `ms` later; whether it asked for another.
static int frame(int ms) { uitest_advance_ms(ms); uitest_frame(&win); return uui_anim_take(); }
static int as_still(void) {
    strip(&still);
    uitest_frame(&other);
    uui_anim_take();
    int out = 0;
    for (int i = 0; i < W * H; i++)
        if (win.pixels[i] != other.pixels[i] && !out++)
            printf("  first difference at %d,%d: %06x, still %06x\n", i % W, i / W, (unsigned)win.pixels[i], (unsigned)other.pixels[i]);
    return !out;
}

int main(void) {
    uitest_begin("toolbar_slide", "a view switch's capsule slides to the item latched");
    strip(&bar);
    strip(&still);
    uitest_window(&win, g_items, 1, 0, W, H);
    uitest_window(&other, g_still, 1, 0, W, H);
    int w0, w, more = frame(0), left = capsule(&w0);
    utest_checkf(left >= 0 && w0 > 4 && !more, "at rest: on the first item, no frame asked for (%d, %d wide)", left, w0);
    g_on = 2;
    more = frame(500);                    // the frame that also draws the new view: a slow one
    int x = capsule(&w);
    utest_checkf(more && x == left && w == w0, "latched: it has not jumped (%d)", x);
    int prev = x, steps = 0, fell = 0, narrow = 0;
    more = frame(300);                    // ...whose time is not the slide's
    utest_checkf(more && capsule(&w) == left, "the clock starts at the next frame (%d)", capsule(&w));
    uitest_keep(&win, "start");
    int mid = -1;
    for (int k = 0; k < 40 && more; k++) {
        more = frame(16);
        x = capsule(&w);
        if (x < prev) fell++;
        if (more && (w < w0 - 1 || w > w0 + 1)) narrow++;
        if (k == 3) { mid = x; uitest_keep(&win, "mid"); }
        prev = x;
        steps++;
    }
    int ix, iy, iw, ih, target;
    uui_toolbar_item_rect(&bar, 1, &ix, &iy, &iw, &ih);
    target = left + ix;
    uui_toolbar_item_rect(&bar, 0, &ix, &iy, &iw, &ih);
    target -= ix;
    utest_checkf(!more && steps >= 11 && steps <= 15, "it takes 200 ms and then asks for nothing (%d frames)", steps);
    utest_checkf(!fell && !narrow && mid > left + 4 && mid < target, "one way, one width, through the middle (%d < %d < %d)", left, mid, target);
    utest_checkf(x == target && as_still(), "and ends as a strip that never moved (%d)", x);

    // Back, and changed again half way: from where it is.
    g_on = 1;
    frame(0);
    frame(16);
    for (int k = 0; k < 3; k++) frame(16);
    int at = capsule(&w);
    g_on = 2;
    more = frame(16);
    utest_checkf(more && at < target && at > left && capsule(&w) == at, "changed half way, it turns where it is (%d, %d)", at, capsule(&w));
    for (int k = 0; k < 40 && frame(16); k++) { }
    utest_checkf(capsule(&w) == target && as_still(), "and is home again (%d)", capsule(&w));

    // Animations off: there at once.
    uitest_setting("desktop.animations", "off");
    g_on = 1;
    more = frame(16);
    utest_checkf(!more && capsule(&w) == left && as_still(), "animations off: at once, and no frame asked for (%d)", capsule(&w));
    uitest_window_free(&win);
    uitest_window_free(&other);
    return uitest_end();
}
