#ifndef KERNEL_NVIDIA_DISPLAY_H
#define KERNEL_NVIDIA_DISPLAY_H

// The display driver for an NVIDIA GM20x (the GTX 900 cards) whose firmware
// lit the one output nvidia_mode.c knows. Register it before vesafb, which
// takes the same picture, with no modes, whenever this declines.
void nvidia_display_register(void);
// Does it drive the screen, and can it change the mode?
int nvidia_display_modes(void);

#endif
