#ifndef UOPEN_H
#define UOPEN_H

#include "base/ulaunch.h"

#ifdef __cplusplus
extern "C" {
#endif

// uopen -- which program opens this file?
//
// FREEDESKTOP'S SPLIT, WITHOUT THE DAEMON. Two layers, asked in order:
//
//   1. ~/.config/mimeapps.conf -- the USER's choice per extension:
//      `.jpg=imgview`, where the value names a DESKTOP ENTRY (the
//      filename stem under /usr/wm/applications), or a literal /path as the
//      escape hatch, or `-` for "cleared". mimeapps.list's
//      [Default Applications] role. `/bin/open -s` edits it.
//   2. `Handles=` on the .desktop entries -- what each app DECLARES,
//      shipped with the app (mimeinfo.cache's role, scanned live:
//      at this scale a directory read IS the cache).
//
// Resolution is IN-PROCESS. Linux and KDE run no daemon for this
// either; macOS's LaunchServices is the outlier, and a service here
// would need query IPC this OS does not have, to answer what a
// directory scan answers. See docs/decisions.md.
//
// Extensions match WHOLE and case-insensitively, INCLUDING the dot
// (".md" never claims ".mdx").

#define UOPEN_CONF "mimeapps.conf"

// FREEDESKTOP'S SECTION NAMES, READ BUT NOT WRITTEN. Both files are
// read from their section first and then from the top level, so a
// mimeapps.list or a .desktop copied off a Linux box -- where the
// header is mandatory -- resolves here unchanged.
//
// `open -s` still WRITES the flat form. The alternative is a machine
// whose existing flat file gains a sectioned duplicate of every key it
// already holds, correct to read and untidy forever; a migration is not
// worth it for a file the user can also edit by hand.
#define UOPEN_CONF_SECTION  "Default Applications"
#define UOPEN_ENTRY_SECTION "Desktop Entry"

// Does a space/comma-separated extension list contain `ext`? Matched
// WHOLE and case-insensitively, so ".md" never matches ".mdx" -- the
// thing a substring search gets wrong. `ext` includes the dot.
//
// Exported because it is the rule `Handles=` is written in, and a
// second caller now needs it (a file chooser's "Text files" row). A
// copy would be a second answer to "is this extension in this list".
int uopen_ext_matches(const char *list, const char *ext);

// The program that opens `path`, allocated (the caller frees it), or
// NULL when nothing claims the extension (or there is none). An override
// naming an entry that no longer exists falls through to the
// declarations rather than failing -- a stale choice must not make a
// type unopenable.
char *uopen_resolve(const char *path);

// --- the decision a double-click makes -----------------------------------
//
// ONE ANSWER to "what happens when this is opened", which the File
// Manager, the desktop (through /bin/open) and `open` all act on, so the
// three cannot drift: a program or script is RUN (base/ulaunch.h) -- an
// app at once, the rest by the user's policy, asking when there is none
// or it cannot run as it is; a folder opens in the File Manager; anything
// else opens with the app its extension resolves to. Only the ACTING
// differs per caller: one with a window shows the card itself.

enum uopen_how {
    UOPEN_NOTHING = 0,  // nothing opens it
    UOPEN_WITH,         // `exec` opens it
    UOPEN_RUN,          // run it: `act` is an ULAUNCH_* act
    UOPEN_ASK,          // a program or script to ask about (uui_runask)
    UOPEN_FOLDER,       // a directory: the File Manager
};

struct uopen_decision {
    int how;                   // enum uopen_how
    int act;                   // UOPEN_RUN's ULAUNCH_* act
    char *exec;                // UOPEN_WITH's program, heap: uopen_decision_free()
    struct ulaunch_info info;  // UOPEN_RUN / UOPEN_ASK: what it is
};

// Fills `d` and returns d->how. Reads the file's first bytes.
int uopen_decide(const char *path, struct uopen_decision *d);
void uopen_decision_free(struct uopen_decision *d);

// The argv that carries `d` out for `path`, into `argv` (5 slots); an ASK
// becomes /bin/wm/system/runask's. 0 for UOPEN_NOTHING.
int uopen_decision_argv(const char *path, const struct uopen_decision *d, char **argv);

// --- what the opening app offers besides opening ----------------------------
//
// freedesktop's DESKTOP ACTIONS: an entry's `Actions=calls;show` names
// `[Desktop Action calls]` sections, each a Name= and an Exec= whose `%f`
// is the file -- the File Manager lists them under Open, as Dolphin and
// Nautilus do. And `X-Details=` (an X- key, freedesktop's room for one
// of a desktop's own) names a command whose lines, "Label<TAB>value",
// the File Manager's details show for the file: the app that understands
// the file reads it, in its own sandbox, and the File Manager parses none.

struct uopen_action { char *name, *exec; };

// The actions of the app that opens `path`; how many, `*out` allocated.
// Only those whose Exec= takes the file: one without `%f` is a TASK of
// the app's ("New window"), its taskbar button's (toywm's gui_apps.h).
int  uopen_actions(const char *path, struct uopen_action **out);
void uopen_actions_free(struct uopen_action *a, int n);
// Spawns one for `path`, not waited for; the pid, or negative.
int  uopen_action_run(const struct uopen_action *a, const char *path);
// An Exec= line -- an entry's or an action's -- as an argv: its words,
// with `path` where `%f` is (ONE argument, spaces and all), or last when
// the line has no `%f`; a NULL path adds nothing. No quoting: an entry's
// lines name programs and flags, not paths. NULL when empty or out of
// memory; otherwise free() the argv and `*words`.
char **uopen_exec_argv(const char *line, const char *path, char **words);
// The opening app's X-Details answer for `path`, allocated; NULL for none.
// WAITS for the command, so a caller asks once per file shown.
char *uopen_details(const char *path);

// Resolve and spawn, NOT waited for -- an opener that waited would
// freeze its caller for as long as the editor stays open. A DIRECTORY
// opens in the File Manager. A PROGRAM OR SCRIPT runs instead, by
// base/ulaunch.h's policy -- asking through /bin/wm/system/runask unless
// the user chose. Returns the pid, or a negative value.
int uopen_spawn(const char *path);

// The program a web address opens in. An app with a uapp opens a URL with
// ui/uapp.h's uapp_open_url(), which reaps what it started.
#define UOPEN_BROWSER "/bin/wm/apps/browser"

// Is it an address the Web Browser opens: http: or https:, either case.
int uopen_is_web_url(const char *url);

// Opens a URL, xdg-open's job: http: and https: in the Web Browser, file:
// as uopen_spawn() opens the file it names. NOT waited for, and NOT reaped
// -- a caller with a uapp spawns UOPEN_BROWSER through uapp_spawn()
// instead. The pid, or negative for any other scheme or a failed spawn.
int uopen_url(const char *url);

// --- choosing what opens a type (Properties' "Opens with") ---------------

// Each app's three strings are one allocation, `entry` its start.
struct uopen_app {
    char *entry;   // the desktop entry's stem: "imgview"
    char *name;    // its Name=: "Image Viewer"
    char *exec;
};

// The apps whose Handles= claims `path`'s extension, in entry order, then
// every other app that opens files of some kind (any Handles=), plus
// whatever opens it now when that is none of them, in an array sized to
// them (`*out`, released with uopen_apps_free()). `*current` is the index
// of the one that opens it now, -1 for none. Returns the count (0 with
// `*out` NULL for none, or out of memory).
int uopen_apps_for(const char *path, struct uopen_app **out, int *current);
void uopen_apps_free(struct uopen_app *apps, int n);

// Make `entry` open every file with `path`'s extension -- the override
// `open -s` writes. 0, or -1 when the path has no extension or the file
// cannot be written.
int uopen_set_default(const char *path, const char *entry);

#ifdef __cplusplus
}
#endif

#endif
