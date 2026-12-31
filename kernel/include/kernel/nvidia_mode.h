#ifndef KERNEL_NVIDIA_MODE_H
#define KERNEL_NVIDIA_MODE_H

#include <stdint.h>
#include "edid.h"

// Setting a mode on an NVIDIA GM20x (drivers/display/nvidia_mode.c), for
// its display driver. nv_attach() has succeeded before any of these.

// Is the screen showing w x h of the framebuffer's start, `pitch` bytes a
// line, on the one output this was written for? Reads alone.
int nvidia_mode_scans(uint32_t w, uint32_t h, uint32_t pitch);
// Once the monitor has been asked: the mode on screen is its first timing,
// so there is a mode to come back to. 0: no mode is ever set.
int nvidia_mode_adopt(uint32_t pitch);
// The timing for a size the monitor and the link hold: at `hz`, or (0) the
// monitor's own for its first size and the fastest up to 75 Hz for any other.
int nvidia_mode_find(uint32_t w, uint32_t h, uint32_t hz, struct edid_timing *out);
// Sets that timing, the monitor asked for its limits anew first. `pitch` is
// a multiple of 256. On 0 the old mode was kept, or sent again. Takes most
// of a second; one change at a time (a sleeping lock).
int nvidia_mode_set(uint32_t w, uint32_t h, uint32_t hz, uint32_t pitch);
uint32_t nvidia_mode_refresh_mhz(void);   // of the mode on screen; 0 before adopt

// `config set kernel.nvidia_mode`: "same" sets the mode on screen again;
// "plan" and "plan400" log what that and 640x400 would send, and send
// nothing. 1, or 0 with the reason in the log.
int nvidia_mode_run(const char *what);

// The pure halves, for the KTESTs.
void nvidia_mode_pll(uint32_t khz, uint32_t *p, uint32_t *n, uint32_t *m, uint32_t *f);
uint32_t nvidia_mode_watermark(uint32_t khz, uint32_t link_kbps, uint32_t lanes);
uint32_t nvidia_mode_hash(uint32_t handle);
uint32_t nvidia_mode_storage(uint32_t pitch);
int nvidia_mode_pick(uint32_t w, uint32_t h, uint32_t hz, const struct display_edid *e, uint32_t link_kbps,
                     uint32_t lanes, struct edid_timing *out);
// Is `t` inside the limits the monitor gave? 0 when it gave none.
int nvidia_mode_allowed(const struct edid_timing *t, const struct display_edid *e);

#endif
