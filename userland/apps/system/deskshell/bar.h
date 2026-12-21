#ifndef DESKSHELL_BAR_H
#define DESKSHELL_BAR_H

#include "ui/uapp.h"

// THE STRIP'S SURFACE (docs/design/deskshell-design.md, "The taskbar (stage
// 4)"): made at start, placed and sized by toywm on the strip's band
// (WIN_EV_SHELL_BAR), which paints the ground under it. It takes the pointer
// and never the focus. Drawn only while toywm hands the strip over (`gui shell
// bar on`, a test lever in this step), and then as a PLAIN placeholder: a flat
// button per window the list holds, its title, lit under the pointer, the
// focused one marked; a click asks for that window's CLICK. The icons, the
// pins, Start and the tray come with the steps that move them.

void bar_start(struct uapp *a);
// WIN_EV_SHELL_BAR; 1 when the event was its.
int  bar_event(const struct win_event *ev);
// The window list was read again (winlist.h).
void bar_list_changed(void);
void bar_setting_changed(void);

// `diag start bar`: its size, edge and place, the last pointer event it
// heard, and the buttons it drew, in SCREEN coordinates (its place added).
int  bar_report(char *out, int cap);

#endif
