#ifndef DESKSHELL_BAR_H
#define DESKSHELL_BAR_H

#include "ui/uapp.h"

// THE STRIP'S SURFACE (docs/design/deskshell-design.md, "The taskbar (stage
// 4)"): made at start, placed and sized by toywm on the strip's band
// (WIN_EV_SHELL_BAR), which paints the ground under it and keeps the tray's end
// (WIN_EV_SHELL_STRIP says where it starts). It takes the pointer and never
// the focus. The buttons, the pins and the Start button on it are
// taskbar_layout.c's and taskbar_draw.c's; this is the surface, the pointer
// over it, the press and the drag, and what is asked of toywm for them.

void bar_start(struct uapp *a);
// WIN_EV_SHELL_BAR, WIN_EV_SHELL_STRIP, WIN_EV_SHELL_NTH and the pins' news;
// 1 when the event was one of them.
int  bar_event(const struct win_event *ev);
// The window list was read again (winlist.h), or the applications were.
void bar_list_changed(void);
void bar_setting_changed(void);
// Start's menu is up (1) or not: its button is lit.
void bar_start_lit(int on);
// The next frame a flash or a busy sweep wants (ms, -1 none), and the tick.
int  bar_next_ms(void);
void bar_tick(void);

// `diag start bar`: its size, edge and place, what it was told, and the last
// pointer event it heard. `diag start taskbar`: the strip as laid out --
// Start, the buttons, the pins, the overflow button, the hover, a drag, the
// numbers -- in SCREEN coordinates, under the keys `gui taskbar --json` used
// to carry (DebugConsole.taskbar() adds toywm's half).
int  bar_report(char *out, int cap);
int  bar_taskbar_report(char *out, int cap);

#endif
