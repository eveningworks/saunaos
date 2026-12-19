#ifndef ULIB_URECENT_H
#define ULIB_URECENT_H

#ifdef __cplusplus
extern "C" {
#endif

// RECENT FILES: what was opened lately, by any app, and in which --
// freedesktop's recently-used.xbel and Windows' Recent Items, as one
// plain-text list in the person's state folder, ~/.local/state/recent
// (root's: /var/lib/recent). Written where files are OPENED for
// a person rather than by each app: base/uopen.h's spawn (a double click,
// `open`) and the shared file dialog (Windows records in its shell and
// its common dialog for the same reason), plus Notepad's own Recent menu.
//
// One line per file, `<epoch> <app>\t<path>`, oldest first; opening a
// file again moves it to the end rather than adding a second line, and
// past URECENT_MAX the oldest go. Read whole and rewritten through a
// temporary file and a rename, under a lock file (urecent.c says why).
//
// PINNED (a jump list's Pinned section, Windows' shape, which keeps both
// in one per-app file): `<epoch>p<pinned-epoch> <app>\t<path>`. A pinned
// line is never aged out, and forgetting it -- Remove, Clear list --
// takes only its HISTORY: the epoch becomes 0 and the pin stays. An
// epoch of 0 is no history at all, so the lists below never show it; a
// file pinned in one app and opened by another has a line for each. A
// pinned file deleted from a folder that is still there is unpinned at
// the next add or pin (its row is never shown, so nothing could unpin it).

#define URECENT_MAX  100
#define URECENT_APP  48

struct urecent_item {
    long long when;              // seconds since the epoch, UTC
    char app[URECENT_APP];       // "Image Viewer"
    char *path;                  // heap: urecent_list_free()
    long long pinned;            // when it was pinned, or 0
};

// Record that `app` opened `path` (absolute) just now. 0, or -errno.
int urecent_add(const char *path, const char *app);

// The list, NEWEST FIRST, at most `cap`; files that no longer exist are
// left out (and kept in the file -- an unplugged disk comes back).
int urecent_list(struct urecent_item *out, int cap);
// The same, only the files `app` opened -- the jump list's and an app's
// own Recent menu's question (Windows' per-app jump list). Filtered
// BEFORE the cap, so a busy other app does not crowd `app` out of it.
int urecent_list_of(const char *app, struct urecent_item *out, int cap);
// The files `app` pinned (NULL: every app's), in the order they were
// pinned; files that no longer exist are left out, as above.
int urecent_pinned_of(const char *app, struct urecent_item *out, int cap);
// Pin `path` in `app`'s list (`on`), or unpin it -- an unpinned line with
// no history goes. 0, or -errno.
int urecent_pin(const char *path, const char *app, int on);
// Frees the paths of `n` items urecent_list() filled (not the array).
void urecent_list_free(struct urecent_item *items, int n);
// 1 when the list holds a file that exists.
int urecent_any(void);

// Take `path` off the list / empty it -- a pin stays (see PINNED). 0, or -errno.
int urecent_forget(const char *path);
int urecent_clear(void);
// Take every file `app` opened off the list (its Recent menu's Clear
// list); the others' stay, and so do its pins. 0, or -errno.
int urecent_forget_app(const char *app);
// The folder the list lives in (the person's state folder, root's
// /var/lib) -- what a view of it watches, since a rewrite renames into it.
const char *urecent_dir(void);
// The list's own file in it -- what a cache of it stats before reading,
// as a read takes the lock file beside it and so moves the folder.
const char *urecent_file(void);

// The name a person knows `exec` by -- its desktop entry's Name=, else
// the program's file name. For a caller that has only the program.
void urecent_app_of_exec(const char *exec, char *out, int cap);

#ifdef __cplusplus
}
#endif

#endif
