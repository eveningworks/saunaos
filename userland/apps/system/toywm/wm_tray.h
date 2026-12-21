#ifndef WM_TRAY_H
#define WM_TRAY_H

#include <stdint.h>

// THE TRAY IS THE DESKTOP SHELL'S (docs/design/deskshell-design.md, "The tray
// (step 5)"): its icons, the clock and the show-desktop strip are worked out,
// laid out, drawn and hit by deskshell's tray.c on the strip's surface. What
// stays here is toywm's half: what a press on one does (WIN_SHELL_WIN_TRAY --
// a card opened or closed, the on-screen keyboard, show desktop), and WHERE
// EACH ONE IS, as the shell last laid it out (WIN_SHELL_WIN_TRAY_RECTS): the
// cards, the on-screen keyboard and the layout switcher anchor to an item,
// and `gui` reports it. Kept in the band's coordinates, so a slide moves them.
//
// With no shell there is no tray (picked: empty ground), and no rect: a
// caller falls back (tray_fallback_rect()).
struct win_shell_rect;

// What toywm compares an item's visibility setting against
// (`desktop.tray.usb` and its neighbours), for what it still decides itself:
// a stick's card opening on its own only where its item shows.
#define TRAY_SHOW_AUTO   "auto"
#define TRAY_SHOW_ALWAYS "always"
#define TRAY_SHOW_NEVER  "never"
int tray_want_shown(const char *key, int hardware_present);
// `desktop.tray.quick`: the four items are one button, Quick Settings' (Super+A).
int tray_quick_grouped(void);

// From the shell alone (wm_shellbar.c): a rect of the set being sent, `key` a
// WIN_TRAY_* and `c` WIN_RECT_FIRST on the first; a press on an item.
void wm_tray_rect(uint32_t key, int c, const struct win_shell_rect *r);
void wm_tray_press(uint32_t key);
// The shell went, or a new one came: no tray until it says.
void wm_tray_forget(void);

// An item's box on the SCREEN (WIN_TRAY_*; a card's by WIN_CARD_*): 0 when the
// shell drew it not at all -- hidden, or no shell. One folded into Quick
// Settings' button has the button's.
int tray_key_rect(int key, int *x, int *y, int *w, int *h);
int tray_clock_rect(int *x, int *y, int *w, int *h);
int tray_showdesk_rect(int *x, int *y, int *w, int *h);
// The card whose item is at (mx, my), 0 for none.
int tray_card_at(int mx, int my);
// Where the tray starts ALONG the strip, on the screen; the band's end with none.
int tray_left(void);
// Where a tray popup anchors when its item cannot be found: a small slice near
// the strip's far end. Never a guessed screen corner.
void tray_fallback_rect(int *x, int *y, int *w, int *h);

// `gui shell`'s "tray": each rect kept, [key, x, y, w, h] in the band, as JSON.
int wm_tray_describe(char *out, int cap);

#endif
