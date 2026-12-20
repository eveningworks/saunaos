#ifndef WM_QUICK_H
#define WM_QUICK_H

// QUICK SETTINGS' BUTTON on the tray: network, volume, brightness and
// battery as one group (wm_tray.h's tray_register_group()), the layout and
// on-screen keyboard folded in silently -- Windows 11's cluster. The CARD it
// opens is the desktop shell's (wm_cards.h); `desktop.tray.quick` off gives
// each member its own icon and card again.

void wm_quick_init(void);   // after every member's tray item exists
void wm_quick_poll(void);   // per frame: `desktop.tray.quick` groups or ungroups
int  wm_quick_tray_id(void);   // the group's item, -1 while it is ungrouped
int  wm_quick_grouped(void);

#endif // WM_QUICK_H
