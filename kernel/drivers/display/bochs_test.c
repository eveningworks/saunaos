// KTESTs for the Bochs DISPI driver's flip -- the adapter every default
// boot has. What the compositor makes of it is modeset_test.py's.
#include "display.h"
#include "string.h"
#include "win_surface.h" // win_surface_holder() -- skip under a compositor
#include "ktest.h"

KTEST("bochs", "three scanouts, each on pages of its own, and a flip keeps the last one busy") {
    const struct display_driver *d = display_active();
    if (!d || k_strcmp(d->name, "bochs") != 0) KTEST_SKIP("no Bochs adapter on this machine");
    if (win_surface_holder()) KTEST_SKIP("a compositor holds the screen");
    if (!display_has(DISPLAY_CAP_FLIP)) KTEST_SKIP("three buffers of this mode do not fit its memory");
    KTEST_ASSERT_EQ(display_scanout_count(), 3);
    struct display_surface s[3];
    for (int b = 0; b < 3; b++) {
        display_scanout_at(b, &s[b]);
        KTEST_ASSERT_EQ(s[b].addr % 4096, 0u);
        KTEST_ASSERT_EQ(s[b].pitch, s[0].pitch);
        // Whole pages are mapped, so the last row's page is this buffer's too.
        uint64_t size = ((uint64_t)s[b].pitch * s[b].height + 4095) / 4096 * 4096;
        if (b) KTEST_ASSERT(s[b].addr >= s[b - 1].addr + size);
        // Keep the picture: the other two hold whatever was there.
        if (b) k_memcpy((void *)(uintptr_t)s[b].addr, (void *)(uintptr_t)s[0].addr, (unsigned)(s[0].pitch * s[0].height));
    }
    KTEST_ASSERT_EQ(display_flip(1), 1);
    KTEST_ASSERT_EQ(display_scanout_live(), 0);   // may still be read: not to be drawn into
    KTEST_ASSERT_EQ(display_flip(2), 1);
    KTEST_ASSERT_EQ(display_scanout_live(), 1);
    KTEST_ASSERT_EQ(display_flip(3), 0);          // out of range
    KTEST_ASSERT_EQ(display_flip(0), 1);
    KTEST_ASSERT_EQ(display_scanout_live(), 2);
}
