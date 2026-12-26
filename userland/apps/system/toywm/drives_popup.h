#ifndef WM_DRIVES_POPUP_H
#define WM_DRIVES_POPUP_H

// THE USB DRIVES: a notice when one can be pulled out or was pulled out
// unejected, and the card opened by itself when a stick plugged in while the
// desktop runs is mounted -- Windows' AutoPlay answers an arrival, not a
// mount. The tray's item (shown while a stick or a disc image is in) and the
// CARD, its rows and their Eject, are the desktop shell's (wm_cards.h).

void drives_init(void);
void drives_poll(void);        // once a second
void drives_frame(void);       // per frame: the list the worker read
int  drives_tray_hidden(void); // the shell drew no item for it (wm_tray.h)
int  drives_disk_count(void);  // sticks, not volumes
unsigned drives_self_opens(void);   // times it opened itself since the desktop started
int drives_mounted_count(void);     // stick volumes this list has seen mounted

#endif // WM_DRIVES_POPUP_H
