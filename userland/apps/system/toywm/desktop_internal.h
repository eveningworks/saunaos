#ifndef DESKTOP_INTERNAL_H
#define DESKTOP_INTERNAL_H

// Private to the desktop's two files (desktop.c and desktop_wallpaper.c), the
// way wm_internal.h is to the WM's. Not for anything else in toywm, which uses
// desktop.h.

// The background settings, read again: a changed picture, mode or colour
// starts a decode on the worker (the first call is the initial load).
void desktop_wall_reload(void);
// A finished decode installed, once a frame.
void desktop_wall_poll(void);

#endif
