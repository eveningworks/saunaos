#ifndef WM_KEEP_H
#define WM_KEEP_H

#include <stdint.h>

// APPS OUTLIVE THE DESKTOP: where each window is, left in its own app's
// ring (base/uwmchan.h's struct wmchan_keep) for the toywm that starts
// after this one, and read back as the app opens its windows again.
//
// KWin with Qt 6 is the shape: the client reconnects and makes its windows
// anew. Windows needs none of it -- the kernel holds the window list there
// -- and this kernel knows of no window on purpose (win_role.h).

struct window;

// Leaves every window's place, if it changed. Before a frame is drawn, so
// a crash while drawing has already left what it was drawing.
void wm_keep_sync(void);

// The window is closed: a later one in its slot is a new window.
void wm_keep_forget(int pid, uint32_t id);

// `win` (client_pid and client_win set, not in windows[] yet) was open on
// the last desktop: takes its place, content size `w` x `h`, and returns
// 1. 0 for a window that is new.
int wm_keep_restore(struct window *win, int w, int h);

// ...and once it is the last of windows[]: down to its place in the stack.
// Returns its index.
int wm_keep_restack(int idx);

// `pid` is a program this desktop starts itself: not to come back.
void wm_keep_never(int pid);

// This desktop is leaving: every app told whether another follows.
void wm_keep_leaving(int restart);

// Will `pid`'s windows come back by themselves? 0 for a program whose
// toolkit cannot (an old library), which has to be asked to close.
int wm_keep_returns(int pid);

#endif // WM_KEEP_H
