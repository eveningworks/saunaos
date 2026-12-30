#ifndef KERNEL_NVIDIA_READOUT_H
#define KERNEL_NVIDIA_READOUT_H

#include <stdint.h>

// What an NVIDIA GM20x's firmware left on the screen, logged on demand
// (drivers/display/nvidia_readout.c) -- `config set kernel.nvidia_read`.

// Is there an NVIDIA display card at all?
int nvidia_readout_present(void);
// Logs the heads, outputs and DisplayPort channels; reads alone. 1, or 0
// when the card is not one these registers are known for.
int nvidia_readout_state(void);
// Asks each connected DisplayPort channel for its DPCD and EDID, and logs
// them. 1 when a monitor answered.
int nvidia_readout_monitor(void);
// Saves the video BIOS image and logs the registers a mode change uses. The
// image is NVIDIA's: for the machine's owner to look at, never to publish.
#define NVIDIA_VBIOS_PATH "/var/tmp/nvidia-vbios.rom"
int nvidia_readout_bios(void);
// Does this NV_PMC_BOOT_0 value name a GM200, GM204 or GM206?
int nvidia_readout_is_gm20x(uint32_t boot0);
// Does this AUX status register say a display is plugged in?
int nvidia_readout_aux_sink(uint32_t status);

#endif
