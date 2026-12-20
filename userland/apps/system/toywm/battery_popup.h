#ifndef WM_BATTERY_POPUP_H
#define WM_BATTERY_POPUP_H

// The taskbar's battery: its icon, in tenths and amber or red when low, the
// low notice, and whether it shows at all (`desktop.tray.battery`). The CARD
// is the desktop shell's (wm_cards.h), read from base/upower.h as this is.

void battery_tray_init(void);
void battery_poll(void);              // once a second
int  battery_tray_id(void);
int  battery_tray_hidden(void);
void battery_summary(char *out, unsigned cap);
const char *battery_icon(void);       // the icon now

struct battery_debug {
    int batteries, percent, charging, discharging, plugged;
    long long seconds;
    int warned;                       // the low notice went up this discharge
    unsigned ink;                     // the icon's own ink; 0 the panel's
};
void battery_debug(struct battery_debug *d);

#endif // WM_BATTERY_POPUP_H
