#ifndef DESKSHELL_TRAY_H
#define DESKSHELL_TRAY_H

// THE TRAY, THE CLOCK AND THE SHOW-DESKTOP STRIP (docs/design/deskshell-design.md,
// "The tray (step 5)"), at the strip's far end, on the strip's surface (bar.c).
// Moved from toywm's wm_tray.c and its items' *_popup.c whole, the pixels
// included. WHAT EACH ICON SHOWS IS WORKED OUT HERE, from the facts the cards
// read (Windows' explorer and Plasma's plasmashell compute their own system
// icons the same way): the battery's glyph and ink, the network's state and its
// connecting frames, the speaker, the sun, the drives, the remote accent, the
// layout's code, the clock with its unread or Do not disturb mark.
//
// WHAT A PRESS ON ONE DOES IS THE COMPOSITOR'S (WIN_SHELL_WIN_TRAY): a card's
// item opens or closes its card (toywm's wm_cards.c keeps when a card is up),
// the keyboard's toggles it, the strip shows the desktop. And toywm anchors
// things to the items -- the cards, the on-screen keyboard, the layout
// switcher -- so their rects are sent whenever the layout moves one
// (WIN_SHELL_WIN_TRAY_RECTS).
//
// EVERYTHING HERE IS IN THE BAND'S COORDINATES, as taskbar.h's is: x and w of
// an item are ALONG the strip, laid out right to left from the strip's far end.

#include <stdint.h>
#include "ui/ugfx.h"

// The first read of every fact; the facts again, after a setting or a news
// changed one (1 when the strip looks different).
void tray_start(void);
int  tray_refresh(void);
// A setting's news, before tray_refresh(): Quick Settings' grouping
// (`desktop.tray.quick`) and the clock's seconds read again.
void tray_setting_changed(void);
// WIN_SHELL_NEWS_NOTIFY: the history read again for the clock's mark.
int  tray_notify_changed(void);

// Where the tray starts ALONG the strip: the end of the buttons' room.
int  tray_left(void);

// After the buttons, into the strip's pass (bar.c draws twice over glass).
void tray_draw(struct ugfx_surface *s);

// The pointer, in the band (-1, -1 off it). Each returns 1 when the tray's look
// changed. A press on an item, the clock or the show-desktop strip is asked of
// the compositor at once, and lights the item while held; tray_press() returns
// 1 when the press was the tray's at all (anywhere past its start).
int  tray_motion(int x, int y, unsigned buttons);
int  tray_press(int x, int y);
int  tray_release(void);
// A wheel notch over the speaker or the sun steps the level (debounced, the
// card's own write); 1 when it was taken.
int  tray_wheel(int x, int y, int notches);

// The next tick it wants (ms; the facts and the clock each second, the
// network's frames while it connects), and the tick: 1 when it looks different.
int  tray_next_ms(void);
int  tray_tick(void);

// The rects toywm keeps, sent when they differ from the last set (after a frame).
void tray_send_rects(void);

// `diag start taskbar`'s tray members, in SCREEN coordinates (the band at
// bx, by): `tray_x`, `tray_pressed`, `show_desktop`, `tray` (each item's key,
// name and rect as sent), `clock` and `items` (what each icon shows). No braces.
int  tray_report(char *out, int cap, int bx, int by);
// What `diag start cards NAME` adds of the icons' own (report_cards.c): the
// battery's glyph and ink, the clock's mark (0 none, 1 unread, 2 Do not disturb).
const char *tray_battery_icon(void);
uint32_t tray_battery_ink(void);
int  tray_mark(void);

#endif
