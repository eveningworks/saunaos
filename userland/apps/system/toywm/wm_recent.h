#ifndef WM_RECENT_H
#define WM_RECENT_H

// THE RECENT-FILES LIST, HELD FOR THE JUMP LISTS (taskbar_jumplist.h):
// base/urecent.h's file, read on the worker whenever its folder's watch
// fires (WM_TOPIC_RECENT) and kept here, so a right-click on a taskbar
// button reads memory -- urecent_list() stats every path it returns, and
// a frame waits on no disk. Windows' jump lists read the same kind of
// per-app record (SHAddToRecentDocs).

// Each frame: takes a finished read, or starts one when the list moved.
void wm_recent_poll(void);

// The newest files `app` (a desktop entry's Name=, which is what urecent
// records) opened that existed at the last read: at most `cap`, newest
// first. The pointers live until the next wm_recent_poll() or
// wm_recent_forget() -- copy one to keep it.
int wm_recent_of(const char *app, const char **paths, int cap);
// The files `app` pinned to its jump list, in the order they were pinned;
// the pointers live as wm_recent_of()'s do.
int wm_recent_pinned_of(const char *app, const char **paths, int cap);

// Read the list again even if its file has not changed: a file listed
// may have been deleted since. Asked when the pointer reaches a taskbar
// button, ahead of the right-click that would show it.
void wm_recent_refresh(void);

// Off the list at once here, and in the file on the worker (a pin stays).
void wm_recent_forget(const char *path);
// Pin `path` to `app`'s jump list, or unpin it: here at once, in the file
// on the worker.
void wm_recent_pin(const char *path, const char *app, int on);
// Records that `app` opened `path` now, on the worker.
void wm_recent_add(const char *path, const char *app);

#endif
