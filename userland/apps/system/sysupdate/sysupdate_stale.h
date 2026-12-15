#ifndef SYSUPDATE_STALE_H
#define SYSUPDATE_STALE_H

// System Update's "Restart needed" tab: the programs still running a file
// an update replaced (base/ustale.h), one row each with its own button --
// the S2 mockup, 2026-12-15. sysupdate.c owns the tab strip and the main
// button; this file owns the rows and what their buttons do.

#include "ui/uapp.h"
#include "ui/uui_actionlist.h"

extern struct uui_actionlist g_stale_list;

// Rows from the process table as it is now. Their count.
int stale_refresh(struct uapp *a);
int stale_count(void);
// A button in the list was released (on_widget for its id).
void stale_fired(struct uapp *a);
// The main button's Restart all: the whole session when a service is
// stale, the desktop when it is, else every app.
void stale_restart_all(struct uapp *a);
// Each tick: an app asked to close that has, is started again. 1 while
// one is still closing (keep ticking), -1 when one was started again (the
// rows changed: read them again), else 0.
int stale_tick(struct uapp *a);

#endif
