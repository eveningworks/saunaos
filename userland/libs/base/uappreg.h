#ifndef ULIB_UAPPREG_H
#define ULIB_UAPPREG_H

#include <stdint.h> // gui_apps_dir_fingerprint()

#ifdef __cplusplus
extern "C" {
#endif

// THE APPLICATION REGISTRY: every .desktop entry in /usr/wm/applications
// at once, sorted into the Start menu's folders, with the surfaces each
// appears on and its tasks -- what a desktop shell is built from. To read
// ONE entry, or find the one that runs a program, base/uappentry.h.
//
// ONE REGISTRY PER PROCESS, its pointers good until the next install.

// The word its log lines start with, "wm" unless set: tests read toywm's.
void gui_apps_log_as(const char *who);

// ONE APPLICATION ENTRY, from a `.desktop` file in /usr/wm/applications/
// (uappreg.c). Every entry is a LAUNCHER: opening it spawns `exec_path`,
// and the program builds its own window over the windowing protocol
// (abi/win_proto.h, wm_client.c). The WM runs no app code in-process.
// One of an entry's TASKS -- a `[Desktop Action <id>]` whose Exec= takes
// no file (no %f), what its taskbar button's menu lists ("New window").
// An action that takes %f is a verb on a FILE (the File Manager's Open
// menu, base/uopen.h) and never one of these.
struct gui_app_task {
    const char *name, *exec;
    const char *icon;   // the action's Icon= name, "" for none
};

struct gui_app {
    const char *name; // shown in the Start menu and the title bar

    // The entry's Icon= key, read TWO ways.
    //
    // `icon_name` is a name in /usr/share/icons -- "notepad" for
    // notepad.qoi -- which is freedesktop's rule (an Icon= is a name
    // looked up in a theme, not a path) and the same rule a font face
    // and a cursor theme already follow here.
    //
    // `icon` is the single-character fallback drawn in a tile when there
    // is no such file. A one-character Icon= means the glyph and nothing
    // else; a longer one is a name, with the first character still
    // standing in if the file is missing. That is what lets an entry
    // predate its artwork -- and Crash Test ships with no icon file on
    // purpose, so the fallback path is exercised on every boot rather
    // than merely written.
    const char *icon_name;   // "" when the entry gave a bare character
    char icon;

    // Which app_id a WINDOW of this entry reports, so the taskbar can
    // find the icon for a window it did not launch. Defaults to the
    // basename of Exec's program, which is right for every app here but
    // one -- Shapes runs /bin/wm/demos/shapes and calls itself "gfxdemo".
    //
    // This is freedesktop's StartupWMClass, which exists for exactly
    // this mismatch: the window's own identity and the launcher's file
    // name are two different things, and only the entry can say they
    // are the same app.
    const char *app_id;

    // WHAT A WINDOW OF THIS ENTRY IS KEYED ON (wm_app_key()): Exec's
    // program path, plus ":<AppId>" when the entry names one other than
    // that path's file name. Two programs can never share it, whatever
    // they declare.
    const char *key;

    // 1 to remember this window's position and size across launches
    // (wm_geometry.h), which is the DEFAULT -- `RememberGeometry=false`
    // in the `.desktop` entry is how an app opts out. Default-on
    // because the alternative is every app having to ask for behaviour
    // people expect from all of them; the opt-out exists for a window
    // whose size is not the user's to choose, or one that should always
    // open where the app puts it.
    int remember_geometry;

    // The entry's Exec= line: a command line, not a path
    // (uopen_exec_argv() splits it). Opening the entry always SPAWNS it --
    // the WM never focuses an existing window instead: whether a second
    // copy may run is the program's decision, as on a real system.
    const char *exec_path;

    // GUI_SHOW_* bits: which surfaces this entry appears on, from its
    // ShowIn= key. Always non-zero for a registered entry -- an entry
    // that appears nowhere is NoDisplay=1 and never reaches the
    // registry at all.
    unsigned show_in;

    // The `Category=` key verbatim, which is the FOLDER the Start menu
    // files this entry under. Never NULL -- an entry that named none
    // gets the default. Points into this file's storage like `name`,
    // so a sort that swaps two entries re-points both.
    const char *category;

    // `Comment=`, freedesktop's one-line description of what the app
    // IS -- shown under the Start menu's list for whichever row the
    // pointer or the keyboard is on. "" when the entry names none,
    // never NULL, so a caller draws an empty strip rather than
    // branching. Same storage rule as `name` and `category`.
    const char *comment;

    // `Handles=`, the extensions the app opens (".jpg .png"), "" for
    // none -- what a file dropped on the app's desktop launcher is asked
    // against (base/uopen.h's rule). Carried by pointer, like exec_path.
    const char *handles;

    // The entry's tasks, in Actions= order. Same storage rule as `name`.
    const struct gui_app_task *tasks;
    int task_count;
};

// The registry, BUILT AT STARTUP from /usr/wm/applications/ -- see
// uappreg.c's top comment and data/wm/applications/README.md. Adding an
// app to the desktop is dropping a file there.
//
// NO CAP, on the count or on any string: the array and each entry's
// strings are allocated to fit at every load, and a reload builds a new
// array and frees the old -- so a pointer into it lives only until the
// next gui_apps_load(), which wm.c holds off while a window keeps one.
extern struct gui_app *gui_app_registry;
extern int gui_app_registry_count;

// --- which SURFACE an entry appears on --------------------------------
//
// The desktop icons and the Start menu are built from ONE directory
// (/usr/wm/applications), and an entry appears on both unless its ShowIn=
// key says otherwise. A second directory was the obvious alternative and
// is rejected: an app wanted in both places would need its file
// duplicated, and the two copies drift -- a renamed app or a changed
// Exec= silently updates one surface only. freedesktop.org answered the
// same question with a key (OnlyShowIn/NotShowIn) for the same reason.
//
// NoDisplay=1 still means NEITHER, and is not the same statement as
// ShowIn: "this is not a launchable thing" versus "this is, but only
// over there".
#define GUI_SHOW_DESKTOP   0x1
#define GUI_SHOW_STARTMENU 0x2
#define GUI_SHOW_ALL       (GUI_SHOW_DESKTOP | GUI_SHOW_STARTMENU)

// How many entries appear on `surface`, and the n'th of them.
//
// **Use these for anything positional.** The Start menu's rows are
// indexed by position, so drawing from a filtered list while hit-testing
// against the unfiltered registry lands every click on the wrong app --
// the exact drift this repo's "one geometry helper shared by draw and
// hit-test" rule exists to stop (see start_menu_geometry()). Routing
// both through one accessor makes that disagreement unrepresentable.
//
// gui_app_visible_at() returns NULL for an out-of-range index rather
// than clamping, so a stale index is a visible no-op instead of a
// launch of whatever happens to be last.
// ONE PARSED .desktop FILE, as either surface reads it: the application
// database builds its registry from these, and the desktop reads a
// launcher dropped in /home/user/Desktop the same way (desktop.c).
// Every string points into `mem`, ONE allocation sized to the file's
// values, so nothing is cut short; free it with gui_app_entry_free().
struct gui_app_entry {
    const char *name;
    const char *exec;
    const char *icon;              // "" when Icon= was a bare character
    char glyph;                    // that character, else 0
    const char *app_id;
    const char *key;               // wm_app_key() of exec and app_id
    const char *category;
    const char *comment;
    const char *handles;
    unsigned show_in;
    int remember_geometry;
    struct gui_app_task *tasks;   // heap, its strings in `mem`
    int task_count;
    char *mem;
};
// Reads `path` into *e, which then owns its strings. 0 when the file is
// missing, has no Name= or Exec=, says NoDisplay=1, or still names the
// retired builtin: form -- and *e is then empty, with nothing to free.
int gui_app_read_entry(const char *path, struct gui_app_entry *e);
void gui_app_entry_free(struct gui_app_entry *e);

int gui_app_visible_count(unsigned surface);
struct gui_app *gui_app_visible_at(unsigned surface, int n);

// --- CATEGORIES: the Start menu's folders -----------------------------
//
// The categories PRESENT among the entries a surface shows, in display
// order -- not a fixed list, so a folder exists exactly when something
// is in it and an empty one is unrepresentable. Derived per call rather
// than cached: gui_apps_load() can rewrite the registry between any two
// calls, and eleven entries make a scan cheaper than a cache that can
// go stale.
//
// Apps are addressed by category KEY rather than by category index, so
// a caller holding a selection across a reload cannot silently point at
// a different folder than the one it named.
int gui_app_cat_count(unsigned surface);
const char *gui_app_cat_key(unsigned surface, int n);     // "utility"
const char *gui_app_cat_label(unsigned surface, int n);   // "Utilities"
int gui_app_cat_size(unsigned surface, const char *key);
struct gui_app *gui_app_cat_at(unsigned surface, const char *key, int n);

// The entry with this AppId on `surface`, or NULL. The id is the
// `.desktop` entry's own stable handle, which is what anything
// PERSISTED must key on -- a name can be edited and a position moves
// on every reload (see start_store.h).
struct gui_app *gui_app_by_id(unsigned surface, const char *app_id);
// An AppId as a number (FNV-1a, 32 bits), for a message with no room for the
// id itself, and the entry it names -- on any surface.
uint32_t gui_app_hash(const char *app_id);
struct gui_app *gui_app_by_hash(uint32_t hash);

// THE KEY A WINDOW'S REMEMBERED STATE AND ITS ENTRY ARE MATCHED BY: the
// program's PATH (QUERY_PROCPATH for a window, Exec for an entry), plus
// ":<id>" when the declared id is not just the path's file name -- the
// app of a host running several (w16's programs, Shapes' "gfxdemo").
// A declared id alone was a string two programs could both choose
// (three declared "wallpaper"); a path cannot collide. With no path, the
// id alone, as before. Windows' default AppUserModelID is the same idea.
// Returns the key's whole length, as snprintf does, so a caller can size
// for it; wm.h's WM_APP_KEY_MAX fits any a window can have.
int wm_app_key(const char *path, const char *id, char *out, int cap);

// The display label for a key, for a caller that already holds one.
// An UNKNOWN key is its own label: a typo shows up as an oddly-named
// folder rather than as an app nobody can find.
const char *gui_app_cat_label_for(const char *key);

// Does this entry appear on `surface`? For a consumer that must keep
// registry indexing for its own reasons -- desktop.c's icon positions
// are registry-indexed and persisted by NAME, so it skips in place
// rather than re-indexing.
int gui_app_shows_in(const struct gui_app *app, unsigned surface);

// Scans the desktop-entry directory and fills the registry. Called once
// as the desktop starts, before anything draws a menu; a later reload
// goes through the worker (wm_apps_worker.h).
void gui_apps_load(void);

// A registry BUILT BUT NOT INSTALLED -- the reload's two halves, so the
// disk half can run off the WM's thread. gui_apps_build() touches no
// shared state and may run on any thread; gui_apps_install() swaps the
// set in and must run on the WM's, where every reader of the registry is.
struct gui_apps_set {
    struct gui_app_entry *entries;
    struct gui_app *apps;
    int count;
    int view_gpl;      // the GPL switch it was built with
    int hid;           // entries hidden by it
};
// 0, or -1 when memory ran out (logged; *s is then empty).
int gui_apps_build(struct gui_apps_set *s);
// Takes ownership of *s and empties it; the old registry is freed.
void gui_apps_install(struct gui_apps_set *s);
// Moves each time a registry is installed: a caller that keeps a
// `struct gui_app *` keys it on this, since an install frees the old ones.
uint32_t gui_apps_generation(void);
void gui_apps_set_free(struct gui_apps_set *s);
// The GPL switch moved since the last gui_apps_load(): reload, whatever
// the directory says.
int gui_apps_view_stale(void);

// "Could anything in the entry directory have changed?" -- one directory
// listing, no file reads, so it is cheap enough to ask on every
// filesystem change. Equal values mean nothing worth reloading; see
// uappreg.c for the one edit it cannot see (a size-preserving one).
uint64_t gui_apps_dir_fingerprint(void);

#ifdef __cplusplus
}
#endif

#endif
