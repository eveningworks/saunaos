#ifndef WM_SHELLDESK_H
#define WM_SHELLDESK_H

#include <stdint.h>

// THE DESKTOP'S ICONS ARE THE SHELL'S (docs/design/deskshell-design.md, "The
// desktop's icons (stage 5)"): one see-through surface the size of the work
// area (WIN_DIALOG_SHELL_DESK), laid out and drawn by deskshell, blended here
// over the wallpaper and under every window and desklet. This file is toywm's
// half: the surface's place, where it has ink, and the pointer, the keys and a
// file drag routed to it.
//
// **IT IS NEVER IN THE STACK**, as the strip's surface is not (wm_shellbar.h):
// at the bottom of windows[], WIN_MINIMIZED, so every walk of the windows
// passes it. It is asked where the walks end, on the bare desktop.
//
// **IT HAS THE KEYS WHILE NO WINDOW HAS THE FOCUS**, and is told so with the
// WIN_EV_FOCUS a window gets.
//
// **WITH NO SHELL THERE ARE NO ICONS**: the wallpaper stands, and a press or a
// key on it does nothing.

// windows[] index of the surface, placed, when it has a frame of the work
// area's size to show; -1 for none. Is it what the pointer is over -- the bare
// desktop, inside the work area?
int  wm_shelldesk_target(void);
int  wm_shelldesk_at(int mx, int my);
// Is this window of `pid`'s the surface?
int  wm_shelldesk_is(int pid, uint32_t window);

// A press (`bit`, a WIN_MOUSE_BTN_*) no window took, and a key with no window
// to go to. EITHER IS THE PERSON AT THE DESKTOP, so what the shell starts from
// it may take the focus from whichever window has it (wm_attention.c), as what
// toywm itself launches may.
void wm_shelldesk_press(int mx, int my, unsigned bit);
void wm_shelldesk_key(int key, unsigned mods);
// windows[] index of the desktop's open menu, -1 for none: it has the keys
// whichever window has the focus.
int  wm_shelldesk_menu(void);
// Start's "Add to desktop": the shell writes the launcher.
void wm_shelldesk_add_launcher(const char *app_id);

// From wm_client.c: windows[idx], just created with WIN_DIALOG_SHELL_DESK, is
// the desktop's (renumbers windows[]); a frame of w x h presented; and, once
// its pixels are the ones shown, what of them changed (NULL: all).
struct window;
struct win_damage;
void wm_shelldesk_adopt(int idx);
int  wm_shelldesk_presented(int idx, int w, int h);
void wm_shelldesk_ink(const struct window *w, const struct win_damage *dmg);

// Once a frame: the work area, the keys, what the watches of the desktop's
// folders saw and how the desklets stand, told to the shell when they change.
void wm_shelldesk_poll(void);
// Over the wallpaper just painted, inside the scene's clip: the inked parts.
// ONCE PER PAINT OF WHAT IS UNDER IT, or a soft edge is blended twice.
void wm_shelldesk_draw(void);
void wm_shelldesk_client_gone(int pid);

// `gui shell`'s "desk".
int  wm_shelldesk_describe(char *out, int cap);

#endif
