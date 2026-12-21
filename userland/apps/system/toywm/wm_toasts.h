#ifndef WM_TOASTS_H
#define WM_TOASTS_H

#include <stdint.h>

// THE POP-UPS IN THE CORNER ARE THE DESKTOP SHELL'S TO DRAW
// (docs/design/deskshell-design.md, stage 3b), each on a surface of its own,
// as Plasma gives each notification its own window. What is up, its time,
// what a button does and every click stay crash_notice.c's; this places the
// surfaces and answers for their geometry.
//
// **A SURFACE IS PASSIVE**: a popup with no parent and no grab (wm.h's
// `shell` == WM_SHELL_TOAST), so the pointer and the keys go past it as they
// go past a tooltip, and it is never focused or raised by a press. The
// compositor hit-tests the cards itself, with the rects the shell sends
// before each frame (WIN_REQ_SHELL_TOAST), and the shell learns of a hover
// from the published view. Hidden at the bottom of windows[] while it shows
// no card; stacked over the menus (wm.c's layer_of()) while it does.
//
// Nothing shows before the shell's frame for a card; a card dropped from the
// store is hidden at once, without waiting for the shell.

struct win_shell_toast;

// From wm_client.c: the shell created a pop-up's surface (windows[idx]); it
// named the card the next frame of windows[idx] shows (`id` 0: none, hidden
// now) with its close box packed in b, c and its buttons; a frame of w x h
// presented (returns the window's index, which showing it changes).
void wm_toasts_adopt(int idx);
void wm_toasts_request(int idx, uint32_t id, int32_t b, int32_t c, const struct win_shell_toast *t);
int  wm_toasts_presented(int idx, int w, int h);

// Every surface put where its card goes in the corner, newest nearest the
// strip; one whose card is gone, or all while a tray card covers them,
// hidden. 1 when the oldest card does not fit on the screen.
int  wm_toasts_restack(void);

// Card `id` on the screen: its rect, and its close box (b 0) or button b
// (1-4) as {x, y, w, h}. 0 when it is not shown or has no such button.
int  wm_toasts_rect(uint32_t id, int *x, int *y, int *w, int *h);
int  wm_toasts_button(uint32_t id, int b, int r[4]);
// Every card shown, shadow and all; 0 when none is.
int  wm_toasts_union(int *x, int *y, int *w, int *h);

#endif
