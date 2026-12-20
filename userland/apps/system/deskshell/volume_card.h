#ifndef VOLUME_CARD_H
#define VOLUME_CARD_H

// The volume card: a level slider, a mute toggle, a slider per app that is
// playing and the list of outputs. It reads and writes the two registered
// settings, `system.volume` and `system.audio_device` -- the device rows ARE
// the latter's choice list, so a card plugged in after boot appears here
// with nothing in this file knowing what a sound card is. The slider row,
// the debounced write and the card's verbs are slider_card.c's.

#include <stdint.h>

// Whether the popup is open -- read by wm_render.c and wm_input.c.
extern int volume_open;

// Opens it, closing every other dismissable overlay (wm_overlay.h);
// closes it with no action.
void volume_open_now(void);

void volume_close(void);

// Reads the settings once, at the shell's start.
void volume_card_init(void);

// Re-reads the settings if anything on the filesystem changed, and
// flushes a debounced level change once the pointer has settled. Called
// once per frame from wm.c, like calendar_poll_config().
void volume_poll_config(void);

// Draws the panel, using the live cursor for hover. A no-op when closed.
void volume_draw(int mx, int my);

// A left click at (mx, my). Returns 1 when wm_input.c should stop
// there. A dismissing click on the TASKBAR falls through, so the Start
// button acts on the same click that closed the popup -- the rule
// calendar_handle_click() already follows.
int volume_handle_click(int mx, int my);

// The overlay registry's hover and damage ops -- see wm_overlay.h,
// which carries the reason a popup that does NOT provide them has an
// invisible hover rather than merely a slow one.
int volume_hover_at(int mx, int my);
void volume_damage(void);
// Where it is, for wm_overlay.h's automatic damage. 0 when it has
// no rect to report.
int volume_rect(int *x, int *y, int *w, int *h);

// Live press tracking, every tick, so the slider can be DRAGGED --
// the same shape confirm_dialog_update_press() uses and for the same
// reason: a control that only sees the button-down edge cannot follow
// the pointer. Returns 1 when the level changed (i.e. redraw).
void volume_update_press(int mx, int my, uint8_t buttons);

// A wheel notch at (mx, my). Consumed -- and the volume stepped by
// VOLUME_STEP -- only when the pointer is over the tray item or over
// the open panel, which is where KDE, GNOME and Windows all take it.
// Returns 1 when consumed, so wm.c can fall through to the focused
// window otherwise.
int volume_handle_wheel(int mx, int my, int notches);

// The panel's live geometry, for the debug console (`gui volume`) and
// therefore for tests -- the SAME numbers drawing and hit-testing use.
// Valid whether or not the popup is open.

struct volume_geom {
    int x, y, w, h;                  // the panel
    int mute_x, mute_y, mute_w, mute_h;
    int slider_x, slider_y, slider_w, slider_h;
    int list_x, list_y, row_h;       // the device list; rows start at list_y
    int rows;                        // how many device rows, "auto" included
    // The per-application sliders, between the master row and the
    // device list. `apps` is 0 when nothing is playing, and the whole
    // section -- heading and all -- is absent then rather than an empty
    // box: a mixer with no streams has nothing to say.
    int app_x, app_y, app_row_h;
    int apps;
    int app_slider_x, app_slider_w;  // the track inside a row
    int level;                       // 0..100, what the slider draws
    int muted;                       // 1 while the level is held at 0
    int selected_row;                // which row carries the tick
    int tray_x, tray_y, tray_w, tray_h;   // the item that opens this
    // The card's sections and footer (wm_flyout.h).
    int app_rule_y, app_cap_y, list_rule_y, list_cap_y;
    int foot_y, foot_h, btn_y, btn_h;
    int muteall_x, muteall_w;        // "Mute all" / "Unmute"
    int gear_x, gear_w;              // opens Settings on the sound page
};
void volume_geometry(struct volume_geom *out);

// One device row's value and label, for the debug console. `index` 0 is
// always "auto". Returns 0 past the last row.
int volume_row(int index, char *value, uint32_t value_size,
               char *label, uint32_t label_size);

// One per-application row, for the debug console and its tests: the
// name soundd is mixing it under and the gain being applied. Returns 0
// past the last one.
int volume_app_row(int index, char *app, uint32_t app_size, int *gain);

struct tray_slider_popup;
// Quick Settings' slider (wm_quick.h): this flyout's level, tray item and write.
struct tray_slider_popup *volume_slider(void);
const char *volume_icon(void);   // the speaker at the level now

#endif
