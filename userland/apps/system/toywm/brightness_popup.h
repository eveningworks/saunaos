#ifndef BRIGHTNESS_POPUP_H
#define BRIGHTNESS_POPUP_H

// The taskbar's sun: shown where there is a backlight to move (`auto`), and
// the wheel over it steps `system.brightness`. The CARD is the desktop
// shell's (wm_cards.h).

#include <stdint.h>

void brightness_tray_init(void);
void brightness_poll_config(void);   // per frame: the debounced write, a change elsewhere
int  brightness_handle_wheel(int mx, int my, int notches);
int  brightness_tray_hidden(void);
int  brightness_tray_id(void);
int  brightness_level(void);
const char *brightness_unavailable_text(void);   // "" when it can be set

#endif
