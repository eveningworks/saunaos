// The shared look: a slider's thumb is a disc with an accent core, a latched toolbar button's
// corners a button's, a selected cell the soft fill, a picture's corners cut -- each read as PIXELS, at a place
// the square or solid one would colour differently -- and a playlist whose row was chosen before it
// had a size shows that row.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include "uitest.h"
#include "ui/uui_grid.h"
#include "ui/uui_medialist.h"
#include "ui/uui_menubar.h"
#include "ui/uui_primitives.h"
#include "ui/uui_scale.h"
#include "ui/uui_slider.h"
#include "ui/uui_toolbar.h"
#include "ui/utheme.h"

#define SW 400
#define SH 200
static uint32_t g_px[SW * SH];
static struct ugfx_surface g_s = { .pixels = g_px, .w = SW, .h = SH };

static void ground(uint32_t c) { for (int i = 0; i < SW * SH; i++) g_px[i] = c; }
static uint32_t at(int x, int y) { return g_px[y * SW + x]; }
static void is(const char *name, uint32_t got, uint32_t want) {
    char d[64];
    snprintf(d, sizeof d, "got %06x, want %06x", (unsigned)got & 0xffffff, (unsigned)want & 0xffffff);
    utest_check_detail(got == want, name, d);
}

static unsigned latched(int code) { return code == 1 ? UUI_MI_CHECKED : 0; }
static void no_cell(struct ugfx_surface *s, void *ctx, int i, int x, int y, int w, int h, int st) {
    (void)s; (void)ctx; (void)i; (void)x; (void)y; (void)w; (void)h; (void)st;
}
static void row_text(void *ctx, int row, char *t, int tc, char *d, int dc, char *r, int rc) {
    (void)ctx; (void)d; (void)dc; (void)r; (void)rc;
    snprintf(t, (size_t)tc, "row %d", row);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("roundlook", "round thumbs and latches, one selection, cut corners");
    const uint32_t BG = ugfx_rgb(10, 200, 30);   // no theme colour

    // uui_scale, at half way: the thumb's box is `h` square, centred.
    struct uui_scale sc;
    uui_scale_init(&sc, 0, 100, 50);
    uui_scale_set_geometry(&sc, 20, 20, 200, 0);
    int h = sc.h, cx = 20 + 100, cy = 20 + h / 2, l = cx - h / 2, t = cy - h / 2;
    ground(BG);
    uui_scale_ops.draw(&g_s, &sc);
    is("a scale's thumb has an accent core", at(cx, cy - h / 5), UTHEME_ACCENT);
    is("...inside a light ring", at(cx, t + 2), UTHEME_WHITE);
    is("...and its box's corner is the ground's", at(l, t), BG);
    is("...the far corner too", at(l + h - 1, t + h - 1), BG);

    static const char *const OPTS[] = { "One", "Two", "Three" };
    struct uui_slider sl;
    uui_slider_init(&sl, OPTS, 3);
    sl.selected = 1;
    uui_slider_set_geometry(&sl, 20, 20, 200, 60);
    ground(BG);
    uui_slider_ops.draw(&g_s, &sl);
    is("a slider's thumb has the same core", at(120, 20 + 7 - 3), UTHEME_ACCENT);
    is("...and a round edge", at(120 - 7, 20), BG);

    static const struct uui_toolbar_item TB[] = { { 0, "One", 1, "Latched", 0, 0, 0 },
                                                  { 0, "Two", 2, "Resting", 0, 0, 0 } };
    struct uui_toolbar tb;
    uui_toolbar_init(&tb, TB, 2);
    tb.accent_latch = 1;
    tb.item_flags = latched;
    uui_toolbar_ops.set_geometry(&tb, 0, 0, SW, uui_toolbar_height(&tb));
    ground(BG);
    uui_toolbar_ops.draw(&g_s, &tb);
    int x, y, w, bh;
    uui_toolbar_item_rect(&tb, 0, &x, &y, &w, &bh);
    is("a latched button is filled in the accent", at(x + w / 2, y + 1), UTHEME_ACCENT);
    is("...its corner is the bar's", at(x + 1, y), at(SW - 4, y));
    is("...and no rounder than a button's: past the Controls radius the edge is filled",
       at(x + 1 + uui_control_radius(0), y), UTHEME_ACCENT);

    struct uui_grid g;
    uui_grid_init(&g, 60, 60);
    uui_grid_set(&g, 4, no_cell, 0);
    uui_grid_ops.set_geometry(&g, 0, 0, SW, SH);
    uui_grid_select(&g, 0);
    ground(BG);
    uui_grid_ops.draw(&g_s, &g);
    is("a selected cell is the soft fill", at(30, 30), UTHEME_SELECTION);
    uint32_t edge = at(30, 2);
    uui_grid_ops.set_focused(&g, 1);
    uui_grid_ops.draw(&g_s, &g);
    is("...its edge the full accent with the keyboard on it", at(30, 2), UTHEME_ACCENT);
    utest_check(edge != UTHEME_ACCENT && edge != UTHEME_SELECTION, "...and a quieter one without");

    static uint32_t pic[40 * 30];
    for (int i = 0; i < 40 * 30; i++) pic[i] = ugfx_rgb(i % 40, i / 40, 99);
    ground(BG);
    uui_blit_round_rect(&g_s, 50, 60, 40, 30, 8, pic, 40);
    int bad = 0;
    for (int py = 0; py < 30; py++)
        for (int qx = 0; qx < 40; qx++)
            if ((qx >= 8 && qx < 32) || (py >= 8 && py < 22)) bad += at(50 + qx, 60 + py) != pic[py * 40 + qx];
    utest_check(bad == 0, "a rounded picture is the picture, away from its corners");
    utest_check(at(50, 60) == BG && at(89, 60) == BG && at(50, 89) == BG && at(89, 89) == BG,
                "...and the four corners are the ground's");

    struct uui_medialist m;
    uui_medialist_init(&m);
    uui_medialist_set(&m, 40, row_text, 0, 0);
    uui_medialist_select(&m, 20);   // as a file opened from a folder is, before the first layout
    uui_medialist_ops.set_geometry(&m, 0, 0, SW, SH);
    int rh = uui_medialist_row_h(), top = 20 * rh - m.scroll;
    char d[48];
    snprintf(d, sizeof d, "row at %d of %d", top, SH);
    utest_check_detail(top >= 0 && top + rh <= SH, "a row chosen before the list had a size is in view", d);
    return utest_end();
}
