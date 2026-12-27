// uui_sbar -- the scrollbar state every scrolling widget embeds -- held
// to docs/gui-guidelines.md's "Scrollbars": the thumb does not jump when
// grabbed, a drag is absolute and clamps, the trough pages, the thumb's
// end is the right end, and hover is the strip's own. On the host
// (tools/lib/uitest/), where the bar's width is Liberation Sans's.
//
// Every position is read back through the PAINTER's own geometry
// (uui_scrollbar_thumb_rect()), not this struct's arithmetic, so a
// conversion the two disagree on fails here rather than on screen.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include "uitest.h"
#include "ui/uui_sbar.h"
#include "ui/uui_scrollbar.h"
#include "ui/utheme.h"

#define X 200
#define Y 40
#define H 300
#define TOTAL 100
#define VISIBLE 10

static void oki(const char *name, int got, int want) {
    char d[64];
    snprintf(d, sizeof d, "got %d, want %d", got, want);
    utest_check_detail(got == want, name, d);
}

// The thumb's top as the PAINTER would draw it now.
static int thumb_y(const struct uui_sbar *b, int *th) {
    int ty, h;
    uui_scrollbar_thumb_rect(b->y, b->h, b->total, b->visible,
                             (b->total - b->visible) - b->top, &ty, &h, b->w, 0);
    if (th) *th = h;
    return ty;
}

// --- the look: a handle in a pale groove, clear of the strip's edges --------
#define LW 40
#define LH 200
#define GROUND 0xFFFFFFu
static uint32_t g_px[LW * LH];
static struct ugfx_surface g_look = { .pixels = g_px, .w = LW, .h = LH };

// Row or column `line` of the bar drawn at the top of its content, across:
// the first and last pixel that is not the ground, as first * 1000 + last;
// -1 for none. `along` runs down the strip.
static int extent(int horiz, int line, int lo, int hi, int down) {
    int a = -1, z = -1;
    for (int i = lo; i < hi; i++) {
        int x = down ? line : i, y = down ? i : line;
        if (horiz) { int t = x; x = y; y = t; }
        if ((g_px[y * LW + x] & 0xFFFFFF) != GROUND) { if (a < 0) a = i; z = i; }
    }
    return a < 0 ? -1 : a * 1000 + z;
}

static void bar(int w, int len, int horiz, int wide, unsigned flags) {
    for (int i = 0; i < LW * LH; i++) g_px[i] = GROUND;
    int total = 100, vis = 40, off = horiz ? 0 : total - vis;
    uui_scrollbar_draw_overlay(&g_look, 0, 0, horiz ? len : w, horiz ? w : len, total, vis, off,
                               GROUND, UTHEME_TEXT, wide, flags | (horiz ? UUI_SCROLLBAR_HORIZ : 0));
}

static uint32_t mid(int w, int y) { return g_px[y * LW + w / 2] & 0xFFFFFF; }

static void look(void) {
    int w = uui_scrollbar_overlay_width(), in = uui_scrollbar_thumb_inset(w), edges = in * 1000 + w - in - 1;
    uitest_setting("desktop.scrollbars", "always");
    utheme_settings_reload();

    bar(w, LH, 0, 0, 0);
    oki("handle and groove are clear of the strip's sides", extent(0, 40, 0, w, 0), edges);
    oki("...the groove as wide as the handle", extent(0, LH - 40, 0, w, 0), edges);
    oki("...and clear of the strip's two ends", extent(0, w / 2, 0, LH, 1), in * 1000 + LH - in - 1);
    // The arc's own corner pixel, of the handle at the top and the groove at the foot.
    oki("both ends are round", (g_px[in * LW + in] & 0xFFFFFF) == GROUND &&
                               (g_px[(LH - in - 1) * LW + in] & 0xFFFFFF) == GROUND, 1);
    uint32_t rest = mid(w, 40), groove = mid(w, LH - 40);
    bar(w, LH, 0, 255, 0);
    uint32_t hover = mid(w, 40), hgroove = mid(w, LH - 40);
    oki("under the pointer handle and groove darken", ugfx_luminance(hover) < ugfx_luminance(rest) &&
                                                      ugfx_luminance(hgroove) < ugfx_luminance(groove), 1);
    oki("...the handle well clear of its groove, at rest too",
        ugfx_luminance(groove) - ugfx_luminance(rest) > 40, 1);
    bar(w, LH, 0, 255, UUI_SCROLLBAR_HELD);
    oki("held, the handle is the accent", (int)mid(w, 40), (int)(UTHEME_ACCENT & 0xFFFFFF));
    oki("...and its groove is not", (int)mid(w, LH - 40), (int)hgroove);

    bar(w, LW, 1, 0, 0);
    oki("lying down, it is clear of the strip's long sides alike", extent(1, 10, 0, w, 0), edges);

    // The thin line of a bar that floats, or of Automatically: on the edge,
    // no groove -- a margin 3 px wide is all it may cover.
    bar(w, LH, 0, 0, UUI_SCROLLBAR_FLOATS);
    oki("a floating bar at rest is 3 px on the strip's far edge", extent(0, 40, 0, w, 0), (w - 3) * 1000 + w - 1);
    oki("...with no groove", extent(0, LH - 40, 0, w, 0), -1);
    bar(w, LH, 0, 255, UUI_SCROLLBAR_FLOATS);
    oki("...and grows into the same bar", extent(0, 40, 0, w, 0), edges);

    // A page as grey as the theme's outline: an app's own ground.
    uint32_t grey = UTHEME_OUTLINE & 0xFFFFFF;
    uui_scrollbar_draw_overlay(&g_look, 0, 0, w, LH, 100, 40, 60, grey, UTHEME_TEXT, 0, 0);
    int d = ugfx_luminance(mid(w, 40)) - ugfx_luminance(grey);
    oki("on a ground as grey as the outline it still shows", d > 25 || d < -25, 1);

    // The slot is the target: its first and last pixel take the handle, which
    // is drawn short of them.
    oki("the strip's very end takes the handle", uui_scrollbar_hit(0, 0, w, LH, 100, 40, 60, w - 1, 0, 0), UUI_SB_THUMB);
    int ty, th;
    uui_scrollbar_thumb_rect(0, LH, 100000, 10, 0, &ty, &th, w, 0);
    oki("a long list's handle is drawn no shorter than the least", th - 2 * in, UUI_SCROLLBAR_MIN_THUMB_H);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("sbar", "the shared scrollbar state");
    utest_check_detail(ugfx_char_h() > 0, "the font loaded, so the width is real", "char_h is 0");

    struct uui_sbar b;
    uui_sbar_init(&b);
    uui_sbar_place(&b, X, Y, H);
    uui_sbar_set(&b, TOTAL, VISIBLE, 0);
    int bx = X + b.w / 2;

    // --- the direction trap: from the START here, from the bottom below --
    int th;
    oki("at the start the thumb is at the TOP of the strip", thumb_y(&b, &th) <= Y + 2, 1);
    uui_sbar_set(&b, TOTAL, VISIBLE, TOTAL);
    oki("a top past the end clamps to the last page", b.top, TOTAL - VISIBLE);
    oki("...and the thumb is at the bottom", thumb_y(&b, &th) + th >= Y + H - 2, 1);
    uui_sbar_set(&b, TOTAL, VISIBLE, 0);

    // --- grab: the thumb does not jump to the cursor -------------------
    int ty = thumb_y(&b, &th);
    int grab_y = ty + th / 2;
    int r = uui_sbar_press(&b, bx, grab_y);
    oki("a press on the thumb is the bar's", (r & UUI_SBAR_TOOK) != 0, 1);
    oki("...and grabs it where it landed", b.grab, grab_y - ty);
    r = uui_sbar_motion(&b, bx, grab_y, 1);
    oki("a motion that has not moved scrolls nothing", b.top, 0);
    oki("...and says so", (r & UUI_SBAR_MOVED) != 0, 0);

    // --- the drag is absolute, clamps, and comes back without drift ----
    uui_sbar_motion(&b, bx, grab_y + H, 1);
    oki("dragged past the end: the last page", b.top, TOTAL - VISIBLE);
    uui_sbar_motion(&b, bx + 500, grab_y + 60, 1);
    int mid = b.top;
    utest_check_detail(mid > 0 && mid < TOTAL - VISIBLE, "a drag off the strip still tracks y",
                       "top did not land between the ends");
    uui_sbar_motion(&b, bx, grab_y, 1);
    oki("dragged back to where it began: the start again", b.top, 0);
    r = uui_sbar_release(&b);
    oki("a release lets go", b.grab, -1);
    oki("...and is the bar's", (r & UUI_SBAR_TOOK) != 0, 1);
    oki("a second release is nobody's", uui_sbar_release(&b), 0);

    // --- the trough pages, keeping a line ------------------------------
    ty = thumb_y(&b, &th);
    r = uui_sbar_press(&b, bx, ty + th + 10);
    oki("a press below the thumb pages down by a page less a line", b.top, VISIBLE - 1);
    oki("...and moved the view", (r & UUI_SBAR_MOVED) != 0, 1);
    oki("...and grabbed nothing", b.grab, -1);
    ty = thumb_y(&b, &th);
    uui_sbar_press(&b, bx, ty - 3);
    oki("a press above it pages back", b.top, 0);
    b.step = 4;
    ty = thumb_y(&b, &th);
    uui_sbar_press(&b, bx, ty + th + 10);
    oki("a widget's own line size sets the overlap", b.top, VISIBLE - 4);
    b.step = 1;
    uui_sbar_set(&b, TOTAL, VISIBLE, 0);

    // --- hover is the strip's, and only the strip's --------------------
    r = uui_sbar_motion(&b, X - 5, Y + 10, 0);
    oki("a motion beside the strip is not the bar's", r, 0);
    r = uui_sbar_motion(&b, bx, Y + 10, 0);
    oki("onto the strip: hovered", b.hover, 1);
    oki("...the bar's, and it redraws", r, UUI_SBAR_TOOK | UUI_SBAR_REDRAW);
    r = uui_sbar_motion(&b, X - 5, Y + 10, 0);
    oki("off again: not hovered, and it redraws", b.hover * 10 + r, UUI_SBAR_REDRAW);

    // --- nothing to scroll: nothing there -------------------------------
    uui_sbar_set(&b, VISIBLE, VISIBLE, 0);
    oki("content that fits shows no bar", uui_sbar_shown(&b), 0);
    oki("...and a press there is not the bar's", uui_sbar_press(&b, bx, Y + 10), 0);

    look();
    return uitest_end();
}
