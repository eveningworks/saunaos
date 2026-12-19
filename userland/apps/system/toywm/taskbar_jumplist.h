#ifndef TASKBAR_JUMPLIST_H
#define TASKBAR_JUMPLIST_H

// A TASKBAR BUTTON'S JUMP LIST -- its right-click menu, KDE Plasma's
// task manager shape (picked 2026-12-16, docs/decisions.md): the app's
// TASKS (its entry's file-less desktop actions, gui_apps.h), its RECENT
// FILES (the newest five it opened, wm_recent.h), Pin, then for a window
// its controls under More and Close. A pin with no window offers the app
// itself in place of the window's rows. A COLLAPSED button's -- a group's
// -- ends in "Close all N windows" instead, and its windows stay the left
// click's list, as on Windows' combined button (picked 2026-12-16).
//
// PINNED FILES head the files under their own caption, all of them, in
// the order they were pinned; a pinned file is not listed again under
// Recent (Windows' Pinned section; base/urecent.h keeps the pin). A file
// row's button pins or unpins it and Delete removes or unpins it, both
// reopening the list in place. A file's own right-click opens Open /
// Open file location / Pin to (Unpin from) this list / Remove from this
// list in place of the list, as Windows' jump list does.

struct gui_app;

// windows[idx]'s button, or idx -1 for a pin with no window.
void taskbar_jumplist_open(const struct gui_app *app, int idx, int mx, int my);
// A collapsed button's, windows[first] the group's frontmost.
void taskbar_jumplist_open_group(const struct gui_app *app, int first, int mx, int my);
// The open context menu is a jump list for a window or a group.
int taskbar_jumplist_showing(void);

#endif
