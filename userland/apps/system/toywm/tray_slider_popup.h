#ifndef TRAY_SLIDER_POPUP_H
#define TRAY_SLIDER_POPUP_H

// A TRAY ITEM OVER A SLIDER SETTING -- the volume's and the brightness's:
// its icon, the level it follows, and the wheel over it. Their cards are
// the desktop shell's (deskshell's slider_card.h, the same shape there).
//
// THE WRITE IS DEBOUNCED: a setting write validates, applies AND persists,
// so a wheel spun without the delay is a write per notch. The level is
// written TRAY_SLIDER_COMMIT_MS after the last notch; until then `level` is
// this item's own state.
//
// A setting the registry answers `unavailable` for (brightness with no
// backlight) writes nothing; the wheel is still consumed over the item,
// since the notch was aimed here.

#include <stdint.h>
#include "setting_abi.h"

#define TRAY_SLIDER_COMMIT_MS 250

struct tray_slider_popup {
    // Set by the owner before tray_slider_init().
    const char *setting;          // qualified: "system.volume"
    int step;                     // one wheel notch
    // Optional: after the level changed by any path (the wheel, a reload);
    // after a generation change re-read the setting.
    void (*on_level)(void);
    void (*on_reload)(void);

    int tray_id;
    int level, min, max;
    char unavailable[SETTING_ABI_DESC_MAX];
    int pending;                  // a write is owed
    int writing, written, refused; // the worker has it / it took / it was refused
    unsigned long long pending_at;
    uint32_t seen_generation;
};

// Registers the tray item and reads the setting once.
void tray_slider_init(struct tray_slider_popup *p, const char *icon);
// Once per frame: flushes a settled write, or re-reads the setting when
// something else changed one.
void tray_slider_poll(struct tray_slider_popup *p);
// A wheel notch over the tray item, 1 when consumed.
int  tray_slider_wheel(struct tray_slider_popup *p, int mx, int my, int notches);
void tray_slider_set_level(struct tray_slider_popup *p, int level, int commit_now);

#endif
