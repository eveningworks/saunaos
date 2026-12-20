#ifndef WM_DESKLETS_H
#define WM_DESKLETS_H

#include <stdint.h>

// DESKLETS: widgets on the desktop (docs/design/desklets-design.md). The
// HOST, /bin/wm/system/desklets, runs only while there is a desklet --
// spawned for a saved one or the first Add widget, let go when the last is
// gone -- and is restarted when it dies; its toplevels may become desklets
// (WIN_REQ_DESKLET) and nobody else's may.
//
// **A DESKLET IS A WINDOW** (wm.h's `desklet`), unlike the background
// client (wm_background.h): it takes clicks, keys and popups. So every
// walk of windows[] that lists windows FOR THE PERSON leaves it out --
// taskbar_lists_window() covers the strip, Alt+Tab and Show desktop; the
// rest check `desklet` where they act (the design doc has the list).

#define WM_DESKLETS_HOST "/bin/wm/system/desklets"

// Once per frame: starts the host when there is a desklet to show, or
// restarts one that died.
void wm_desklets_poll(void);
// WIN_REQ_DESKLET_IDLE: the host has none left, after `adds` adds.
void wm_desklets_idle(int from, int adds);
void wm_desklets_client_gone(int pid);

// Is `pid` the host this compositor spawned? Asked of the kernel once
// per pid, then remembered.
int wm_desklets_is_host(int pid);

// WIN_REQ_DESKLET for windows[idx], from its client: makes it a desklet
// the first time -- out of the focus, to the bottom of the activation
// order -- and places its CARD at (x, y), kept on the screen. Renumbers
// windows[].
struct win_desklet_card;
void wm_desklet_request(int idx, int x, int y, unsigned flags, const struct win_desklet_card *card);
// windows[idx], a desklet, has a new frame: a place owed to it is taken.
void wm_desklet_presented(int idx);

// The person dragged windows[idx] (WIN_REQ_MOVE_START): its host is told
// where it landed, WIN_EV_DIALOG_PLACED with its card's screen position.
void wm_desklet_moved(int idx);

// w's drag (wm_update_drag_resize()): the WINDOW position that puts its card
// where a pointer at (mx, my) holds it, snapped into line with the others
// unless Alt is held (base/usnap.h), all of the card on the screen.
struct window;
void wm_desklet_drag(const struct window *w, int mx, int my, int *x, int *y);

// The desktop's Add widget menu: WIN_EV_DESKLET_ADD to the host, OWED until
// one can be sent it -- the first add is what starts the host.
void wm_desklets_add(uint32_t type_hash, int x, int y);

// The installed types (/usr/share/desklets), for the desktop's Add widget
// menu: read on the worker when the filesystem moves, so the menu never
// waits on a disk. How many; `*out` valid until the next frame's poll.
struct udesklet_type;
int wm_desklets_types(const struct udesklet_type **out);

// EDIT MODE (abi/win_proto.h's WIN_EV_DESKLET_EDIT): the desklets move and
// show their strips only while it is on. Off at start. Setting it tells
// the host; the desktop's Edit widgets row, Esc and Add widget set it.
int wm_desklets_editing(void);
// Is there a desklet to edit?
int wm_desklets_any(void);
void wm_desklets_set_edit(int on);

// THE WHEEL OVER A DESKLET IS ITS, focused or not -- the rest of the
// desktop sends the wheel to the focused window, and a widget on the
// desktop is rarely that. 1 when a desklet under (mx, my) took it.
int wm_desklets_wheel(int mx, int my, int wheel);

// A press on the desktop: no desklet keeps the keyboard.
void wm_desklets_unfocus(void);

// The guide lines of a move or resize in progress: over the windows, under
// the taskbar (wm_render.c).
void wm_desklets_draw_lines(void);

// The screen changed size, or the taskbar's place: every desklet is brought
// back onto it.
void wm_desklets_layout_changed(void);

// For `gui desklets`: the host and each desklet, as one JSON object.
int wm_desklets_describe(char *out, int cap);

#endif // WM_DESKLETS_H
