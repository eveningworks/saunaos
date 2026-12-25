// base/udisplaysize.h: the quarter step a screen is offered, pinned on the
// laptop it was calibrated on and on the ends of its range, so a retuned
// factor shows up here as a number; and what a stored size means.
#include "base/udisplaysize.h"
#include "uitest.h"

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("scalerec", "udisplaysize");
    utest_check(udisplaysize_for(1920, 294, 165) == 125, "a 13.3\" 1920x1080 panel: 125%");
    utest_check(udisplaysize_for(1920, 527, 296) == 100, "a 24\" 1920x1080 monitor: 100%");
    utest_check(udisplaysize_for(3840, 597, 336) == 125, "a 27\" 4K monitor: 125%");
    utest_check(udisplaysize_for(3840, 344, 194) == 200, "a 15.6\" 4K panel: the 200% cap");
    utest_check(udisplaysize_for(1280, 325, 183) == 100, "a small screen never under 100%");
    utest_check(udisplaysize_for(2560, 0, 0) == 0 && udisplaysize_for(0, 300, 169) == 0, "a screen that does not say: nothing recommended");
    utest_check(!udisplaysize_for(1920, 160, 90) && !udisplaysize_for(1920, 16, 9) && !udisplaysize_for(1920, 160, 100),
                "nor for one that gives its shape as its size, as televisions do");
    utest_check(udisplaysize_for(1280, 160, 95) == 150, "...while a real 160 mm wide panel counts");
    utest_check(udisplaysize_text_pct("125") == 125 && udisplaysize_text_pct("") == 100 && udisplaysize_text_pct("900") == 100,
                "a text size is a percentage on top, 100 when it is none");
    utest_check(udisplaysize_px(16, 125, 100) == 20 && udisplaysize_px(14, 125, 125) == 21 && udisplaysize_px(14, 100, 100) == 14,
                "...and text is its base times both");
    utest_check(udisplaysize_pct("auto", 125) == 125, "auto is the recommended size");
    utest_check(udisplaysize_pct("auto", 0) == 100, "...100% on a screen that does not say");
    utest_check(udisplaysize_pct("150", 125) == 150, "a size a person picked stays theirs");
    utest_check(udisplaysize_pct("900", 125) == 100 && udisplaysize_pct("", 125) == 100, "anything else is 100%");
    return utest_end();
}
