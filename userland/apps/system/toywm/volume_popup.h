#ifndef VOLUME_POPUP_H
#define VOLUME_POPUP_H

// The taskbar's speaker: its icon follows `system.volume`, and the wheel over
// it steps the level. The CARD -- the slider, mute, the per-app rows and the
// outputs -- is the desktop shell's (wm_cards.h). The level, its debounced
// write and the wheel are tray_slider_popup.c's.

#include <stdint.h>

void volume_tray_init(void);     // once, after tray_init() so the clock keeps slot 0
void volume_tray_update(void);   // once a second: the icon follows the level
void volume_poll_config(void);   // per frame: the debounced write, a level set elsewhere
// A wheel notch over the item: VOLUME_STEP a notch, 1 when consumed.
int  volume_handle_wheel(int mx, int my, int notches);
int  volume_tray_id(void);
int  volume_level(void);

#endif
