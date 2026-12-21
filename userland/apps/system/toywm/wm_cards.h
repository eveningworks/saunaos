#ifndef WM_CARDS_H
#define WM_CARDS_H

#include <stdint.h>

// THE TRAY'S CARDS ARE THE DESKTOP SHELL'S (docs/design/deskshell-design.md,
// stage 3): Quick Settings and the network, volume, brightness, battery,
// keyboard layout, remote desktop and drives cards are drawn by
// /bin/wm/system/deskshell in its second surface, and so are the tray's
// icons (step 5). When a card opens, where it goes and when it ends stay here.
//
// **THE SURFACE IS A POPUP WITH NO PARENT, hidden between openings** (wm.h's
// `shell` == WM_SHELL_CARDS), as Start's is, with the menus' glass
// (`popup_glass`): the compositor rounds it, shadows it and blurs what is
// under it. It is DOCKED -- the tray's end of the strip -- and docked again
// whenever the shell presents another size (a page of Quick Settings).
//
// Nothing shows before the shell's frame for the opening; a press outside,
// Esc, a second click on the icon or another popup ends it.

// Asked for, and on its way or up; which card (WIN_CARD_*), 0 for none --
// the one asked for, and the one it shows now (a page of Quick Settings).
int  wm_cards_up(void);
int  wm_cards_asked(void);
int  wm_cards_shows(void);
// Opens `card`, or owes it until the shell is there. Closes the other popups.
void wm_cards_open(int card, unsigned flags);
void wm_cards_close(void);
// Super+A: Quick Settings, or closed if it is what is up.
void wm_cards_toggle(int card);

// The overlay row's click (wm_overlay.c): a press on a card's item goes to
// the strip's surface whatever is up, a press outside an open card ends it.
// 1 when the press is taken.
int  wm_cards_click(int mx, int my);
// The shell's ask (WIN_SHELL_WIN_TRAY): a press on `card`'s item opens it, or
// closes it when it is the one up.
void wm_cards_tray(int card);
// The card under (mx, my) is on the screen: its window's own.
int  wm_cards_over(int mx, int my);
int  wm_cards_rect(int *x, int *y, int *w, int *h);

// From wm_client.c: the shell created its cards' surface (windows[idx]);
// WIN_REQ_SHELL_CARD; a frame of w x h presented, shown if it answers the
// opening (returns the window's index, which that changes); a client went.
void wm_cards_adopt(int idx);
void wm_cards_request(int what, uint32_t serial, int card);
int  wm_cards_presented(int idx, int w, int h);
void wm_cards_client_gone(int pid);
// windows[] index of the cards' surface while it shows, for the keys; -1 not.
int  wm_cards_key_target(void);

// Once per frame: an owed opening sent, one never answered given up.
void wm_cards_poll(void);
// The on-screen keyboard went up or down: its tile says so.
void wm_cards_osk_changed(int on);

// The card's name (`quick`, `volume`...) and its number; 0 for none.
const char *wm_cards_name(int card);
int  wm_cards_by_name(const char *name);
// `gui <card> --json`'s open: that card is on the screen.
int  wm_cards_open_as(int card);
// `gui shell`'s half, as JSON members (no braces).
int  wm_cards_describe(char *out, int cap);

#endif
