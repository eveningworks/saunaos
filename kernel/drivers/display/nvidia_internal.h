#ifndef NVIDIA_INTERNAL_H
#define NVIDIA_INTERNAL_H

#include <stdint.h>
#include "edid.h"

// Shared by nvidia_readout.c, nvidia_mode.c and nvidia_display.c. nv_attach() first: the
// register calls dereference what it maps.
int nv_attach(void);
int nv_is_vram_start(uint64_t addr);
uint32_t nv_rd(uint32_t off);
void nv_wr(uint32_t off, uint32_t v);
// THE MONITOR ON OUR SCREEN, among those nvidia_readout_monitor() heard:
// the one `is_ours` says yes to. 0 when none is, or two are.
int nv_monitor_choose(int (*is_ours)(const struct display_edid *));
// What it last said, or NULL before it is chosen; nv_monitor_ask() asks it
// anew, 0 when it does not answer (what it said before is kept).
const struct display_edid *nv_monitor(void);
int nv_monitor_ask(void);
int nv_monitor_raw(uint8_t *out, int cap);   // its EDID's base block; the bytes given
// Held over anything that writes the card: a change of mode sleeps nowhere
// but is preemptible for most of a second.
void nv_lock(void);
void nv_unlock(void);

#endif
