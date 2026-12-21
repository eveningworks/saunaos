#ifndef WM_WINVIEW_H
#define WM_WINVIEW_H

#include <stdint.h>

// THE WINDOW LIST PUBLISHED FOR THE DESKTOP SHELL'S TASKBAR
// (docs/design/deskshell-design.md, stage 4; base/uwinview.h), and what the
// shell asks of a window (WIN_REQ_SHELL_WIN). The windows, and which of them
// the strip lists (taskbar_lists_window()), stay toywm's.
//
// MARKED, THEN WRITTEN ONCE A FRAME: whatever changes a row says so with
// wm_winview_dirty() -- the strip's damage does, so every change the strip
// shows does -- and wm_winview_frame() rebuilds the rows, rewriting the
// object and telling the shell only when they differ from what it holds.
//
// ONE OBJECT PER SHELL, as the notification history's: a shell gone is shut
// out by a new object, since its grant would let in whatever process gets
// its pid next; and the new shell is always told.

struct win_shell_rect;

void wm_winview_dirty(void);
// Once a frame, before it is drawn: the view written if it changed, and the
// shell told -- again each frame until its inbox takes it.
void wm_winview_frame(void);
// From wm_client.c: the shell's WIN_REQ_SHELL_WIN, `seq` the window's open_seq.
void wm_winview_request(int what, uint32_t seq, int first, const struct win_shell_rect *r);
// `gui shell`'s "win" object: the view's generation, serial and rows, and the
// buttons' rects the shell sent.
int  wm_winview_describe(char *out, int cap);

#endif
