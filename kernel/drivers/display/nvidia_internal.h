#ifndef NVIDIA_INTERNAL_H
#define NVIDIA_INTERNAL_H

#include <stdint.h>
#include "edid.h"

// Shared by nvidia_readout.c and nvidia_mode.c. nv_attach() first: the
// register calls dereference what it maps.
int nv_attach(void);
uint32_t nv_rd(uint32_t off);
void nv_wr(uint32_t off, uint32_t v);
// The monitor nvidia_readout_monitor() last heard from, or NULL.
const struct display_edid *nv_monitor(void);

#endif
