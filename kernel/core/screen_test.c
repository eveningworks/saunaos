// KTESTs for the runtime mode change. The change itself is driven by
// tools/tests/gui/modeset_test.py through the real setting under a live desktop
// (a QMP screendump's own size is the oracle); these cover the contract
// the drivers keep for it.
#include "screen.h"
#include "display.h"
#include "gfx.h"
#include "win_surface.h" // win_surface_holder() -- skip under a compositor
#include "ktest.h"

KTEST("screen", "the current mode is in the list, and the list is empty only without MODESET") {
    int n = display_mode_count();
    if (!display_has(DISPLAY_CAP_MODESET)) {
        KTEST_ASSERT_EQ(n, 0);
        KTEST_ASSERT_EQ(screen_mode_listed((uint32_t)gfx_width(), (uint32_t)gfx_height()), 0);
        return;
    }
    KTEST_ASSERT(n > 0);
    KTEST_ASSERT(screen_mode_listed((uint32_t)gfx_width(), (uint32_t)gfx_height()));
    KTEST_ASSERT_EQ(screen_mode_listed(7, 7), 0);
}

KTEST("screen", "setting the current mode is a no-op that succeeds, and an unlisted one is refused") {
    int w = gfx_width(), h = gfx_height();
    KTEST_ASSERT_EQ(screen_set_mode((uint32_t)w, (uint32_t)h), 1);
    KTEST_ASSERT_EQ(screen_set_mode(7, 7), 0);
    KTEST_ASSERT_EQ(gfx_width(), w);
    KTEST_ASSERT_EQ(gfx_height(), h);
}

static int crt_rates(int i) {
    static const int R[] = { 85, 75, 72, 60 };
    return i >= 0 && i < 4 ? R[i] : 0;
}
static int no_rates(int i) { (void)i; return 0; }

KTEST("screen", "a refresh is named as its rate is listed, 72.81 Hz as 72") {
    KTEST_ASSERT_EQ(display_rate_name(72809, crt_rates), 72);
    KTEST_ASSERT_EQ(display_rate_name(59940, crt_rates), 60);
    KTEST_ASSERT_EQ(display_rate_name(85061, crt_rates), 85);
    KTEST_ASSERT_EQ(display_rate_name(70069, crt_rates), 70);   // none near: rounded
    KTEST_ASSERT_EQ(display_rate_name(59940, no_rates), 60);
    KTEST_ASSERT_EQ(display_rate_name(0, no_rates), 0);
}

KTEST("screen", "a borrowed mode gives the screen's own back, once, and a mode set for good keeps none") {
    uint32_t w = (uint32_t)gfx_width(), h = (uint32_t)gfx_height();
    if (win_surface_holder()) KTEST_SKIP("a compositor holds the screen");
    KTEST_ASSERT_EQ(screen_return(), 1);                 // nothing borrowed
    if (!display_has(DISPLAY_CAP_MODESET) || !screen_mode_listed(800, 600) || w == 800) KTEST_SKIP("no second mode here");
    KTEST_ASSERT_EQ(screen_borrow(1, 1, 0), 0);          // a program's word is not enough
    KTEST_ASSERT_EQ(screen_borrow(60000, 60000, 0), 0);
    KTEST_ASSERT_EQ(screen_borrow(641, 400, 70), 0);
    KTEST_ASSERT_EQ(screen_borrow(800, 600, 0), 1);
    KTEST_ASSERT_EQ(gfx_width(), 800);
    uint32_t ow, oh;
    screen_own_size(&ow, &oh);
    KTEST_ASSERT(ow == w && oh == h);
    KTEST_ASSERT_EQ(screen_borrow(640, 480, 0), 1);      // changed while borrowed: the first is what is owed
    KTEST_ASSERT_EQ(screen_return(), 1);
    KTEST_ASSERT_EQ((uint32_t)gfx_width(), w);
    KTEST_ASSERT_EQ((uint32_t)gfx_height(), h);
    KTEST_ASSERT_EQ(screen_borrow(800, 600, 0), 1);
    KTEST_ASSERT_EQ(screen_set_mode(800, 600), 1);       // the borrowed size, asked for: it stays
    KTEST_ASSERT_EQ(screen_return(), 1);
    KTEST_ASSERT_EQ(gfx_width(), 800);
    KTEST_ASSERT_EQ(screen_set_mode(w, h), 1);
    KTEST_ASSERT_EQ((uint32_t)gfx_width(), w);
}
