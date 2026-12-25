#ifndef DESKSHELL_INTERNAL_H
#define DESKSHELL_INTERNAL_H
// What deskshell.c gives the menu: its window, and the way to ask the
// compositor for what only it does.
#include "ui/uapp.h"
#include "ui/ugfx.h"

struct gui_app;

struct uapp *shell_app(void);
struct uapp_window *shell_window(void);      // Start's: what a popup opened off a timer hangs on
struct ugfx_surface *shell_surface(void);   // during a draw
void shell_redraw(void);
void shell_refit(void);                      // Start is another size now, and still up
void shell_close(void);                      // Start is done with
void shell_rearm(void);                      // the next tick anything waits for, asked again
// The pointer rests on this app's row (NULL: on none): its name or its
// description as a tooltip. Sent when it changes, so it may be said each time.
void shell_tip(const struct gui_app *a, int name, int x, int y, int w, int h);

// `diag start menu`: the menu as it is laid out, in the window's coordinates.
struct diag_msg;
int report_answer(const struct diag_msg *ask, char *out, int cap);
#endif
