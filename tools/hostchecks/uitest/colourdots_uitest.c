// uui_colourdots -- named colours as round dots, one chosen -- through the real router: a click on
// a dot or its name chooses it; a press dragged off to another cancels; the gap between two is
// nobody's; the chosen dot is ringed in the accent and its colour drawn inside, an unchosen one has
// no ring; the arrows move the choice and stop at the ends; disabled, a click chooses nothing.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include "uitest.h"
#include "ui/uui_colourdots.h"
#include "ui/utheme.h"
#include "keyboard.h"

#define DOTS_ID 5

static const char *const NAMES[] = { "Amber", "Accent", "Red" };
static const uint32_t RGB[] = { 0xE8B45A, 0x3D6FB0, 0xEC7B70 };

static void oki(const char *name, int got, int want) {
    char d[64];
    snprintf(d, sizeof d, "got %d, want %d", got, want);
    utest_check_detail(got == want, name, d);
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("colourdots", "named colours as round dots");
    struct uui_colourdots cd;
    uui_colourdots_init(&cd, NAMES, RGB, 3, 0);
    struct uui_item items[] = {
        { .ops = &uui_colourdots_ops, .widget = &cd, .id = DOTS_ID, .name = "dots" },
    };
    struct uitest_win win;
    uitest_window(&win, items, 1, 0, 600, 200);
    uui_colourdots_ops.set_geometry(&cd, 20, 30, 0, 0);   // no layout: placed by hand
    uitest_frame(&win);

    int nw = 0, nh = 0;
    uui_colourdots_natural_size(&cd, &nw, &nh);
    utest_check_detail(nw > 0 && nh >= ugfx_char_h() && cd.w == nw && cd.h == nh,
                       "its size is its own, a line of text and its ring tall", "");

    // Where each choice is: the walk to the first x that answers it.
    int at[3] = { -1, -1, -1 }, gap = -1;
    for (int x = cd.x; x < cd.x + cd.w; x++) {
        int i = uui_colourdots_at(&cd, x, cd.y + cd.h / 2);
        if (i >= 0 && at[i] < 0) at[i] = x;
        if (i < 0 && at[0] >= 0 && at[1] < 0 && gap < 0) gap = x;
    }
    utest_check_detail(at[0] >= 0 && at[1] > at[0] && at[2] > at[1], "three choices, left to right", "");
    utest_check_detail(gap > at[0], "...with a gap between the first two that is nobody's", "");

    int cy = cd.y + cd.h / 2;
    oki("a click on Red's dot is the widget's", uitest_click_at(&win, at[2] + 4, cy), DOTS_ID);
    oki("...and chooses Red", cd.selected, 2);
    // The name, not the dot: past the ring on Accent.
    oki("a click on Accent's NAME chooses it too", (uitest_click_at(&win, at[1] + nh + ugfx_char_w(), cy), cd.selected), 1);
    oki("a click in the gap chooses nothing", (uitest_click_at(&win, gap + 1, cy), cd.selected), 1);

    uitest_press_at(&win, at[0] + 4, cy);
    uitest_motion_at(&win, at[2] + 4, cy, 1);
    uitest_release_at(&win, at[2] + 4, cy);
    oki("a press on Amber dragged off to Red and released chooses neither", cd.selected, 1);

    // Drawn: the chosen one ringed in the accent, its colour inside; another unringed.
    uitest_frame(&win);
    int ring = ugfx_px(2), dot_c = nh / 2;
    uint32_t ring_px = uitest_pixel_at(&win, at[1] + dot_c, cd.y + ring / 2);
    uint32_t in_px = uitest_pixel_at(&win, at[1] + dot_c, cy);
    uint32_t other_ring = uitest_pixel_at(&win, at[2] + dot_c, cd.y + ring / 2);
    char d[96];
    snprintf(d, sizeof d, "ring %06x accent %06x", (unsigned)(ring_px & 0xFFFFFF), (unsigned)(UTHEME_ACCENT & 0xFFFFFF));
    utest_check_detail((ring_px & 0xFFFFFF) == (UTHEME_ACCENT & 0xFFFFFF), "the chosen dot is ringed in the accent", d);
    snprintf(d, sizeof d, "centre %06x", (unsigned)(in_px & 0xFFFFFF));
    utest_check_detail((in_px & 0xFFFFFF) == RGB[1], "...with its colour inside", d);
    snprintf(d, sizeof d, "Red's ring row %06x", (unsigned)(other_ring & 0xFFFFFF));
    utest_check_detail((other_ring & 0xFFFFFF) != (UTHEME_ACCENT & 0xFFFFFF), "an unchosen dot has no ring", d);

    uui_colourdots_ops.set_focused(&cd, 1);
    uui_colourdots_ops.key(&cd, KEY_ARROW_RIGHT, 0);
    oki("Right moves the choice on", cd.selected, 2);
    uui_colourdots_ops.key(&cd, KEY_ARROW_RIGHT, 0);
    oki("...and stops at the last", cd.selected, 2);
    uui_colourdots_ops.key(&cd, KEY_HOME, 0);
    oki("Home goes to the first", cd.selected, 0);

    cd.disabled = 1;
    uitest_click_at(&win, at[2] + 4, cy);
    oki("disabled, a click chooses nothing", cd.selected, 0);
    oki("...and it takes no focus", uui_colourdots_ops.accepts_focus(&cd), 0);

    uitest_window_free(&win);
    return uitest_end();
}
