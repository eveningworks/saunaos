#ifndef WM_DRIVES_POPUP_H
#define WM_DRIVES_POPUP_H

// The taskbar's USB drives item: shown while a stick or a disc image is in,
// a notice when one can be pulled out or was pulled out unejected, and the
// card opened by itself when a stick plugged in while the desktop runs is
// mounted -- Windows' AutoPlay answers an arrival, not a mount. The CARD,
// its rows and their Eject, is the desktop shell's (wm_cards.h).

void drives_tray_init(void);
void drives_poll(void);        // once a second
void drives_frame(void);       // per frame: the list the worker read
int  drives_tray_hidden(void);
int  drives_tray_id(void);
int  drives_disk_count(void);  // sticks, not volumes
unsigned drives_self_opens(void);   // times it opened itself since the desktop started

#endif // WM_DRIVES_POPUP_H
