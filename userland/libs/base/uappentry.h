#ifndef ULIB_UAPPENTRY_H
#define ULIB_UAPPENTRY_H

#ifdef __cplusplus
extern "C" {
#endif

// The desktop's application entries -- /usr/wm/applications/*.desktop --
// read one, walk them, or find the one that launches a given program.
//
// freedesktop's Desktop Entry format, read with uconf: `Name=`, `Exec=`,
// `Icon=`, `Category=` and `Comment=`, from `[Desktop Entry]` first and then the top
// level (uopen.h, UOPEN_ENTRY_SECTION), so a .desktop copied off Linux
// reads unchanged. `exec` is Exec='s FIRST WORD -- the program path, which
// is what a process's exec path is compared with; any arguments are cut.

#define UAPPENTRY_DIR "/usr/wm/applications"

// The six strings are ONE allocation at the entry's own sizes: an entry
// read or found is the caller's to uappentry_free(); one handed to a
// walk's `fn` is the walk's, freed when `fn` returns. A copy by value
// SHARES it.
struct uappentry {
    char *stem;       // the file name without ".desktop": what mimeapps.conf names
    char *name;       // Name=, else the stem
    char *exec;       // Exec='s first word; never empty in a returned entry
    char *icon;       // Icon=, or ""
    char *category;   // Category=, or ""
    char *comment;    // Comment=, or "": the one line an About window says
    int background;   // Background=1: the desktop's own helper, not an app
    int args;         // Exec= goes on after the program: one of the apps it can be
    int hidden;       // NoDisplay=1: in no menu
};
void uappentry_free(struct uappentry *e);
// A copy with its own allocation, for a walk's `fn` that keeps one.
// 1, or 0 out of memory (`dst` then empty).
int uappentry_copy(struct uappentry *dst, const struct uappentry *src);

// One entry file. 1 when it parsed and names a program, else 0 -- an
// entry with no Exec= launches nothing, so it is not an application.
int uappentry_read(const char *path, struct uappentry *out);

// Every application entry, in directory order. Stops early when `fn`
// returns nonzero; returns how many entries `fn` saw. AN ENTRY THE GPL
// SWITCH HIDES IS LEFT OUT (base/ucomponent.h, software.show_gpl), as the
// Start menu leaves it out; the lookups below still find it, since a
// program that runs is named whatever the switch says.
int uappentry_each(int (*fn)(const struct uappentry *e, void *ctx), void *ctx);
// Every entry, the switch IGNORED: for naming a program that is running
// (Task Manager), which is named whatever the switch says.
int uappentry_each_all(int (*fn)(const struct uappentry *e, void *ctx), void *ctx);

// The entry whose Exec= program is `exec`. 1 and `out` filled, else 0.
int uappentry_find_exec(const char *exec, struct uappentry *out);

#ifdef __cplusplus
}
#endif

#endif
