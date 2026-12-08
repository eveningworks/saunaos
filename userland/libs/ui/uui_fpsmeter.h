#ifndef UUI_FPSMETER_H
#define UUI_FPSMETER_H

// A FRAME-RATE READOUT over a program's own picture: the pictures it showed in the last second, a
// line the caller words ("speed 100%"), the slowest frame of that second, and the last seconds as a
// line -- MSI Afterburner's / RivaTuner's on-screen display, in a dark glass pill. Not a widget and
// takes no input, like ui/uui_toast.h: the program paints it last, in a corner it picks.
//
// **THE PROGRAM SAYS WHEN A PICTURE IS SHOWN** (uui_fpsmeter_frame()) -- a frame the program drew,
// not a repaint of the window -- and the meter keeps the time. A picture that never comes still has
// to read 0, so uui_fpsmeter_tick() moves the second on and says when the reading changed: a meter
// that is switched on wakes its window twice a second, and one that is off costs nothing.

#include <stdint.h>
#include "ui/ugfx.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UUI_FPS_SLOT_MS 500    // a sample of the graph: half a second's pictures
#define UUI_FPS_SLOTS 40       // the graph's length: 20 s, the display's choice

struct uui_fpsmeter {
    uint64_t slot_ns;          // when the current half second began; 0 before the first call
    uint32_t in_slot;          // pictures shown in it
    uint32_t prev_slot;        // ...and in the half second before
    uint64_t last_ns;          // the last picture, 0 none yet
    uint64_t slow_ns, slow_prev_ns;   // the slowest gap in this half second, and the one before
    uint16_t fps;              // the reading: pictures in the last two half seconds
    uint32_t slow_us;          // the slowest frame of those two half seconds
    uint16_t samples[UUI_FPS_SLOTS];  // pictures a second, one per half second, oldest first
    int count;                 // how many of them are filled
    char caption[48];          // the caller's line under the figure, "" none
};

void uui_fpsmeter_init(struct uui_fpsmeter *m);
// A picture the program showed, at `now_ns` (the monotonic clock).
void uui_fpsmeter_frame(struct uui_fpsmeter *m, uint64_t now_ns);
// Time passing: half seconds that ended are counted, empty ones as 0. 1 when what is drawn changed.
int uui_fpsmeter_tick(struct uui_fpsmeter *m, uint64_t now_ns);
// When the next half second ends, for the caller's wake: never more than UUI_FPS_SLOT_MS away.
int uui_fpsmeter_next_ms(const struct uui_fpsmeter *m, uint64_t now_ns);
void uui_fpsmeter_set_caption(struct uui_fpsmeter *m, const char *text);
// Its size from the font: the figure's line, the caption's, the graph two lines high.
void uui_fpsmeter_size(const struct uui_fpsmeter *m, int *w, int *h);
// Drawn with its top-left at (x, y), over what is already there.
void uui_fpsmeter_draw(struct ugfx_surface *s, const struct uui_fpsmeter *m, int x, int y);

#ifdef __cplusplus
}
#endif

#endif
