#ifndef ULIB_UCLOCKFACE_H
#define ULIB_UCLOCKFACE_H

// AN ANALOG CLOCK'S FACE, painted at any size: the dial, its ticks or
// numerals and the hands. Three styles; the Clock desklet draws them all
// (userland/desklets/clock.c). It keeps no state and reads no clock: the
// caller gives the time, and the ground under it is the caller's.
#include <stdint.h>
#include "ui/ugfx.h"

#ifdef __cplusplus
extern "C" {
#endif

enum uclockface_style {
    UCLOCKFACE_MINIMAL,    // ticks alone, rounded hands, no dial
    UCLOCKFACE_NUMERALS,   // 1 to 12 in a ring, tapered hands
    UCLOCKFACE_STATION,    // a white dial and bar hands, its own colours on any ground
};

struct uclockface {
    int style;              // enum uclockface_style
    int hour, minute;       // 0..23, 0..59
    int second;             // 0..59; -1 draws no second hand
    uint32_t ink, muted;    // the hands and big ticks, the small ticks (not Station's)
    uint32_t second_ink;    // the second hand (not Station's)
    uint32_t dial;          // Numerals' dial, laid at `dial_alpha` (0 for none)
    uint8_t dial_alpha;
};

// The face in the `size` pixel square at (x, y). Small Numerals faces keep
// only 12, 3, 6 and 9, and the smallest only the ticks.
void uclockface_draw(struct ugfx_surface *s, int x, int y, int size, const struct uclockface *f);

#ifdef __cplusplus
}
#endif

#endif // ULIB_UCLOCKFACE_H
