#ifndef DESKSHELL_DESK_H
#define DESKSHELL_DESK_H

#include "ui/uapp.h"

// THE DESKTOP'S ICONS (docs/design/deskshell-design.md, "The desktop's icons
// (stage 5)"): the Desktop folder in the file view's desktop mode
// (ui/uui_fileview_desk.h), on a see-through surface the size of the work
// area, which toywm places and blends over the wallpaper. Made when toywm says
// how big (WIN_EV_SHELL_DESK) and let go when it says it is not wanted, which
// is what it says until the icons have moved here (`gui shell desk on`).
//
// NOT THE DESKTOP YET: the folder's files where the view puts them, selected,
// carried and dropped on. Opening one, its menu, the kept places, the
// launchers' names and what a drop does are the move's (stage 5, step 5).

// 1 when the event was its own.
int  desk_event(struct uapp *a, const struct win_event *ev);
// ms until it tries again for a surface it could not have, -1 for none wanted;
// and the tick.
int  desk_next_ms(void);
void desk_tick(void);
// `diag start desk`: what it was told and has heard, what its frames painted,
// and each icon's box on the SCREEN.
int  desk_report(char *out, int cap);

#endif
