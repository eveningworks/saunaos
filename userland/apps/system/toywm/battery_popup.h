#ifndef WM_BATTERY_POPUP_H
#define WM_BATTERY_POPUP_H

// THE BATTERY LOW NOTICE, once each time the charge falls through
// UPOWER_WARN_PCT on battery, and `gui battery`'s facts. The tray's icon --
// in tenths, amber or red when low, shown or not by `desktop.tray.battery` --
// and the card are the desktop shell's (deskshell's tray.c, battery_card.c),
// read from base/upower.h as this is.

void battery_init(void);
void battery_poll(void);              // once a second: a generation compared
int  battery_tray_hidden(void);       // the shell drew no item for it (wm_tray.h)
void battery_summary(char *out, unsigned cap);

struct battery_debug {
    int batteries, percent, charging, discharging, plugged;
    long long seconds;
    int warned;                       // the low notice went up this discharge
};
void battery_debug(struct battery_debug *d);

#endif // WM_BATTERY_POPUP_H
