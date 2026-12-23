#ifndef DESKSHELL_DESK_H
#define DESKSHELL_DESK_H

#include "ui/uapp.h"

// THE DESKTOP'S ICONS (docs/design/deskshell-design.md, "The desktop's icons
// (stage 5)"): the Desktop folder in the file view's desktop mode
// (ui/uui_fileview_desk.h), on a see-through surface the size of the work
// area, which toywm places and blends over its wallpaper. Every icon is an
// entry of that folder; a `.desktop` file there is a LAUNCHER, shown by its
// Name= and Icon=, and opened as the application it names.
//
// Its files: desk.c the surface and what is heard on it, desk_items.c the
// folder and the settings, desk_thumbs.c, desk_verbs.c what is done to files,
// desk_menu.c, desk_bin.c the Recycle Bin's limits, desk_work.c the worker
// they share; desk_internal.h between them.

void desk_start(void);
// 1 when the event was its own.
int  desk_event(struct uapp *a, const struct win_event *ev);
void desk_apps_changed(void);             // the applications were read again
void desk_setting_changed(void);          // the font, or the scale
// An answer to a notification: 1 when it was the desktop's.
int  desk_notified(uint32_t id, int action);
// ms until it has something to do by itself, -1 for nothing; and the tick.
int  desk_next_ms(void);
void desk_tick(void);
// `diag start desk`: what it was told and has heard, what its frames painted,
// its menu and its question; `diag start icons N`: the icons from the Nth on,
// each one's box on the SCREEN, and `next`, where to go on from (-1: no more).
int  desk_report(char *out, int cap);
int  desk_icons_report(int from, char *out, int cap);

#endif
