#ifndef DESKSHELL_WINLIST_H
#define DESKSHELL_WINLIST_H

#include "base/uwinview.h"

struct win_event;

// THE WINDOW LIST THE TASKBAR WILL DRAW (docs/design/deskshell-design.md,
// stage 4): toywm's published view (base/uwinview.h), read again on each
// WIN_SHELL_NEWS_WINDOWS. A new shell holds none until the first NEWS, which
// toywm owes every shell: the object is made for its pid, and the name's
// generation comes only with the NEWS.

// WIN_SHELL_NEWS_WINDOWS; 1 when the event was its.
int winlist_event(const struct win_event *ev);
const struct win_view_list *winlist(void);
// A click's answer drawn before toywm gives it (bar.c): the window in front
// is minimized, any other comes forward. The next NEWS puts the truth back.
void winlist_predict_click(uint32_t seq);
// A drop on the strip, taken into this copy until toywm's next list says the
// same: the buttons starting with `starters` in this order (a group's every
// row with `grouped`), then every other row.
void winlist_order(const uint32_t *starters, const uint8_t *grouped, int n);

// `diag start windows`: the list as last read, as JSON. `diag start win OP
// SEQ`, a test's lever: asks WIN_REQ_SHELL_WIN's OP (click, activate,
// minimize, close, close_app) of window SEQ; `diag start win rects` sends a
// made-up rect for each row, the n-th at x = 100 n, 100 x 40.
int winlist_report(char *out, int cap);
int winlist_lever(const char *args, char *out, int cap);

#endif
