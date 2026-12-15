#ifndef TOYWM_WM_SHOWDESK_H
#define TOYWM_WM_SHOWDESK_H
// SHOW DESKTOP: Super+D and the strip past the clock (wm_tray.h). Every
// window on the taskbar minimized; the same gesture again, with nothing
// shown in between, brings those back. See wm_showdesk.c.
void wm_show_desktop_toggle(void);
// The desktop is showing by this gesture: its windows are still down.
int wm_show_desktop_active(void);
#endif
