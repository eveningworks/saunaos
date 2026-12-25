// uui_slider with every stop named: each name under its own stop and inside
// the widget, the note under the stop it is about, and a name's click the
// stop it names. One that names only the current stop is as it was.
#include <stdio.h>
#include <string.h>
#include "uitest.h"
#include "ui/utheme.h"
#include "ui/uui_slider.h"

#define W 520
#define H 90
#define BG 0xFEFEFEu
static uint32_t g_px[W * H];
static struct ugfx_surface g_s = { .pixels = g_px, .w = W, .h = H };
static const char *const PCT[] = { "100%", "125%", "150%", "175%", "200%" };

// The inked columns of rows y0..y1, between x0 and x1: 0 when there are none.
static int ink(int x0, int x1, int y0, int y1, int *lo, int *hi) {
    *lo = x1; *hi = -1;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            if ((g_px[y * W + x] & 0xFFFFFF) != BG) { if (x < *lo) *lo = x; if (x > *hi) *hi = x; }
    return *hi >= *lo;
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("slider", "uui_slider's names");
    struct uui_slider s;
    uui_slider_init(&s, PCT, 5);
    int w0, h0, w, h;
    uui_slider_natural_size(&s, &w0, &h0);
    s.name_all = 1;
    s.mark = "Recommended";
    s.mark_at = 1;
    uui_slider_natural_size(&s, &w, &h);
    utest_checkf(w >= 5 * ugfx_text_width("100%") && w < 420 && h == h0 + ugfx_char_h(), "naming every stop asks for the room (%d x %d)", w, h);

    int x = 20, y = 10, ok = 1, inside = 1, clicks = 1, lo, hi, prev = -1, apart = 1;
    for (int wide = w; wide <= 480; wide += 480 - w) {
        uui_slider_set_geometry(&s, x, y, wide, h);
        for (int sel = 0; sel < 5; sel++) {
            s.selected = sel;
            for (int i = 0; i < W * H; i++) g_px[i] = BG;
            uui_slider_draw(&g_s, &s);
            int ty = y + h - 2 * ugfx_char_h();
            prev = -1;
            for (int i = 0; i < 5; i++) {
                int mid = -1;                                          // the stop's own x, from a press there
                for (int cx = x; cx < x + wide; cx++) if (uui_slider_stop_at(&s, cx) == i) { mid = cx; break; }
                int end = mid;
                while (end + 1 < x + wide && uui_slider_stop_at(&s, end + 1) == i) end++;
                // Past the widget's own edges too: that is where a name would leave it.
                if (!ink(i ? mid : 0, i < 4 ? end + 1 : W, ty, ty + ugfx_char_h(), &lo, &hi)) { ok = 0; continue; }
                inside &= lo >= x && hi < x + wide;
                apart &= prev < 0 || lo > prev + 4;
                prev = hi;
                clicks &= uui_slider_press(&s, (lo + hi) / 2, ty + 4) && s.selected == i;
                uui_slider_drag_end(&s);
                s.selected = sel;
            }
        }
        if (wide == 480) break;
    }
    utest_check(ok, "every stop has its name under it");
    utest_check(inside && apart, "...inside the widget, and clear of the next");
    utest_check(clicks, "...and a click on a name picks that stop");
    int my = y + h - ugfx_char_h();
    int found = ink(0, W, my + 1, y + h, &lo, &hi), stop_lo = 0, stop_hi = 0;
    for (int cx = x; cx < x + 480; cx++) if (uui_slider_stop_at(&s, cx) == 1) { if (!stop_lo) stop_lo = cx; stop_hi = cx; }
    utest_checkf(found && lo >= stop_lo - 8 && hi <= stop_hi + 8 && (lo + hi) / 2 > stop_lo && (lo + hi) / 2 < stop_hi,
                 "the note stands under the stop it is about (%d..%d, the stop %d..%d)", lo, hi, stop_lo, stop_hi);
    s.mark_at = 0;
    for (int i = 0; i < W * H; i++) g_px[i] = BG;
    uui_slider_draw(&g_s, &s);
    utest_check(ink(0, W, my + 1, y + h, &lo, &hi) && lo >= x, "...at the first stop, not past the widget's edge");
    s.selected = 1;
    utest_check(uui_slider_wheel(&s, -1) && s.selected == 2, "the wheel moves a slider");
    s.no_wheel = 1;
    utest_check(!uui_slider_wheel(&s, -1) && s.selected == 2, "...and leaves one alone that gives it to the page");
    s.mark = 0;
    int w2, h2;
    uui_slider_natural_size(&s, &w2, &h2);
    utest_check(h2 == h0, "no note, no row for one");
    return utest_end();
}
