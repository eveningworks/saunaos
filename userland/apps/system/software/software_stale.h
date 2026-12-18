#ifndef SOFTWARE_STALE_H
#define SOFTWARE_STALE_H

// The Updates page's "Still running the old version" section: the
// programs still running a file an update replaced (base/ustale.h), one
// row each with its own button. software_updates.c owns the section and
// the card's main button; this file owns the rows and what they do.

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
