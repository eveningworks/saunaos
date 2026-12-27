#ifndef WM_SHELL_H
#define WM_SHELL_H

#include <stdint.h>

// THE DESKTOP SHELL, /bin/wm/system/deskshell: the Start menu in a process
// of its own (docs/design/deskshell-design.md), run from sign-in for as long
// as the desktop is, and started again when it dies.
//
// **START IS A POPUP WITH NO PARENT** (wm.h's `popup` and `shell`), so it
// has no chrome, takes the pointer, goes when a press lands outside it and
// is on top, as any client's menu is. Two things differ: it is HIDDEN
// (WIN_MINIMIZED) rather than destroyed, so opening it waits for a frame and
// not for a window; and the keyboard is its own from the moment it is asked
// for, so what is typed while it opens is typed into it.
//
// The compositor decides when it opens, where it goes and when it ends; the
// shell decides how big it is and draws it.

#define WM_SHELL_HOST "/bin/wm/system/deskshell"

// What a window of the shell's is (wm.h's `shell`): Start, the tray's
// cards (wm_cards.h), one of the pop-ups in the corner, the taskbar's or the
// desktop's icons'.
#define WM_SHELL_START 1
#define WM_SHELL_CARDS 2
#define WM_SHELL_TOAST 3   // a pop-up in the corner (wm_toasts.h)
#define WM_SHELL_BAR   4   // the strip's surface (wm_shellbar.h)
#define WM_SHELL_DESK  5   // the desktop's icons (wm_shelldesk.h)

// HOW LONG AN OPENING WAITS, in ticks: for an answer from the shell that has
// been told of it, and before that for a shell to be there to tell -- the last
// one's death, the wait before the next starts and its start are not the time
// it has to answer in. The person ends either sooner.
#define WM_SHELL_ANSWER_TICKS 500    // 5 s
#define WM_SHELL_THERE_TICKS  2000   // 20 s

// The shell's pid, 0 while it is not running; it is wanted now (started
// again at once, however often it has died); one of its surfaces hidden, at
// the bottom of windows[] (renumbers windows[]).
int  wm_shell_host_pid(void);
void wm_shell_want(void);
void wm_shell_hide(int idx);

// Once per frame: the shell started or restarted, an opening it has not
// heard of sent to it, and one it never answered given up.
void wm_shell_poll(void);
void wm_shell_client_gone(int pid);
int  wm_shell_is_host(int pid);

// Asked for now, or OWED until the shell is there to ask. Closes every other
// popup. Nothing shows before the shell's frame for this opening.
void wm_shell_start_open(void);
void wm_shell_start_close(void);
// Asked for or showing: what the Start button is lit by, and who has the keys.
int  wm_shell_start_up(void);
// windows[] index the keys go to while it is, its own menu first; -1 when not.
int  wm_shell_key_target(void);
// While it opens: Esc gives the opening up, and a key there is no surface to
// send to yet is kept and typed into it. 1 when the key was taken.
int  wm_shell_key(int key, uint8_t mods);
// A press while it opens gives it up and goes no further, as one outside it
// does once it shows. 1 when it did.
int  wm_shell_press(void);

// windows[idx], just created by the shell with WIN_DIALOG_SHELL, is Start's:
// hidden from the start. Renumbers windows[].
void wm_shell_adopt(int idx);
// WIN_REQ_SHELL_START: `what` is WIN_SHELL_*, `serial` the opening it answers,
// `g` the ground READY comes with.
struct win_shell_ground;
void wm_shell_request(int what, uint32_t serial, const struct win_shell_ground *g);
// WIN_REQ_SHELL_ROW, honoured only while Start shows; _ACT and _SETTINGS
// while Start or a card does.
struct win_shell_row;
void wm_shell_row(int what, const struct win_shell_row *row, int name);
void wm_shell_act(int what);
void wm_shell_settings(int what, const char *piece, int last);
// What it lists has changed, for it to read again or put right.
void wm_shell_apps_changed(void);
void wm_shell_pin_changed(const char *app_id, int pinned);

// Start's rect while it shows, 1; its content, drawn; is the point on it, or
// on a submenu of its (a press there is no press outside).
struct window;
int  wm_shell_start_rect(int *x, int *y, int *w, int *h);
void wm_shell_draw(const struct window *w);
int  wm_shell_over(int x, int y);
// windows[idx], Start's, has a frame of w x h: shown with it if it is the one
// waited for. Returns the window's index, which that changes.
int  wm_shell_presented(int idx, int w, int h);

// `gui shell`, as JSON.
int  wm_shell_describe(char *out, int cap);

#endif
