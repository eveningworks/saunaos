#ifndef KERNEL_NVIDIA_MODE_H
#define KERNEL_NVIDIA_MODE_H

#include <stdint.h>
#include "edid.h"

// Setting a mode on an NVIDIA GM20x (drivers/display/nvidia_mode.c),
// `config set kernel.nvidia_mode`. "plan" and "plan400" log what "same"
// (the mode on screen, set again) and "640x400" would send, and send
// nothing. 1, or 0 with the reason in the log. After a real one, failed or
// not, only a restart brings the firmware's picture back.
int nvidia_mode_run(const char *what);

// The pure halves, for the KTESTs.
void nvidia_mode_pll(uint32_t khz, uint32_t *p, uint32_t *n, uint32_t *m, uint32_t *f);
uint32_t nvidia_mode_watermark(uint32_t khz, uint32_t link_kbps, uint32_t lanes);
uint32_t nvidia_mode_hash(uint32_t handle);
// Is `t` inside the limits the monitor gave? 0 when it gave none.
int nvidia_mode_allowed(const struct edid_timing *t, const struct display_edid *e);

#endif
