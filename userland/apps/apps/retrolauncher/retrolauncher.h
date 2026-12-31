// retrolauncher.h -- what the Retro Launcher launcher's two windows share: the
// program list (apps/apps/retrolauncher/retrolauncher.c) and a program's calls (calls.c).
#ifndef RETROLAUNCHER_H
#define RETROLAUNCHER_H

#include <stddef.h>

#define W16_BIN "/bin/w16"

// Everything `w16 --check PATH` printed, NUL-terminated, however long:
// free() it. NULL when w16 could not be run. The program is hostile
// input and only w16, in its sandbox, ever reads it; this reads w16.
char *retro_check(const char *path);

// The answers w16 gave before, kept in the person's cache folder (check.c) so a start lists every
// program it knows at once and asks w16 only of new or changed files. Only the main window loads
// them; until then retro_cache_peek() answers NULL and retro_check_kept() keeps nothing.
void retro_cache_load(const char *drive_c);   // the default drive C: (w16prefs.h), part of the key
// The kept answer, or NULL; free(). *current: still w16's answer for the file as it is now -- else
// only the best guess until w16 is asked again.
char *retro_cache_peek(const char *path, int *current);
char *retro_check_kept(const char *path);    // retro_check(), the answer kept
// Several programs asked of one w16 (`w16 --check FILE...`, a forked child a file): answers[i] for
// paths[i], its answer NULL when w16 gave none (not started, or its check never finished). Touches nothing kept, so a worker thread calls it; the
// main thread then takes each answer with retro_keep(), which keeps it as retro_check_kept() does.
// A path holding a newline is asked alone: the answers' lines could not name it.
struct retro_answer { const char *path; char *answer; long long size, sec, nsec; int steady; };
void retro_check_many(const char *const *paths, int n, struct retro_answer *answers);
char *retro_keep(struct retro_answer *a);
void retro_cache_save(void);                 // the answers looked up since the load; the rest go

// Everything `w16 --fonts` printed: Windows 3.11's own fonts on drive C:,
// with a sample of each face. Same contract; fonts are hostile input too.
char *retro_fonts(void);
char *retro_sounds(void);   // `w16 --sounds`: each event, what it plays, whether found

// The Options' card of what `w16 --fonts` found (fonts.c): a row per face
// -- its name, its file and sizes, a sample drawn in it -- for Options >
// Display beside the Fonts choice. retro_fontcard_load() asks w16 again.
struct retro_fontcard;
struct uui_widget_ops;
extern struct retro_fontcard g_retro_fontcard;
extern const struct uui_widget_ops retro_fontcard_ops;
void retro_fontcard_load(struct retro_fontcard *c);

// Options > Sound's table (sounds.c): a row per event `w16 --sounds`
// found, what it plays under `mode` (W16_SOUNDS_*), and a Play cell.
// retro_sounds_load() asks w16 again; retro_sounds_mode() follows the
// choice before it is saved.
struct uui_table;
extern struct uui_table g_retro_sounds;
void retro_sounds_init(void);
void retro_sounds_load(int mode);
void retro_sounds_mode(int mode);
void retro_sounds_play(int row);

// About, Why? and What? on a call (why.c): what w16_call_doc() says of it
// in a uui_docdialog, titled by `name` -- "partly there" for a stand-in,
// "not there yet" for a missing call. `module` is w16's ("USER"); `kind`
// the KIND column's, or NULL.
enum { RETRO_CALL_WORKS, RETRO_CALL_PARTLY, RETRO_CALL_MISSING };
struct uapp;
// `path` run in w16: RETRO_RUN_PLAIN, or with a trace to its own .trace file, or with missing calls answered 0 (w16's
// --trace and --skip-missing) -- this once, whatever its settings say. The pid, or below 0.
enum { RETRO_RUN_PLAIN, RETRO_RUN_TRACE, RETRO_RUN_SKIP };
int retro_run(const char *path, int how);
void retro_why_open(struct uapp *a, const char *module, unsigned ordinal, const char *name, const char *kind,
                    int status);

// What a program's setting is for, in a few plain sentences: its ? on the page (help.c). NULL for a
// caption it does not know.
const char *retro_setting_help(const char *caption);

// DOS programs (dos.c). A .COM, .BAT or .BAS is DOS by its name alone; an .EXE only once `w16 --check`
// has said so. Its tile's icon by kind: dosprompt, dosbasic or dosbatch.
int retro_dos_by_name(const char *path);
int retro_is_program(const char *name);      // .exe, .com, .bat or .bas
const char *retro_dos_icon(const char *path);
// Its last run's `used ...` lines (the word "used " taken off) in words: `video` the modes it set and
// the mouse ("VGA 320x200, 256 colours \xb7 the mouse"), `more` its sound and memory -- and the tile's
// short form, "VGA \xb7 Sound Blaster".
void retro_dos_used(char *const *lines, int n, char *video, size_t vcap, char *more, size_t mcap);
void retro_dos_summary(char *const *lines, int n, char *out, size_t cap);

// ONE ENTRY PER GAME (mains.c): which of a folder's programs is the game. `dir` the folder, `name` the name
// given it ("" for none); the index of the main one, or -1: separate programs, each an entry.
struct rmain_file { const char *file; long long size; int ran, own; };   // run before; has settings somebody chose
int rmain_pick(const char *dir, const char *name, const struct rmain_file *f, int n);
int rmain_like(const char *file, const char *dir, const char *name);   // how much it is called like them: 0 not, 5 the same
int rmain_helper(const char *file);          // a setup, a sound configuration, a DOS extender: never the game

// ADD A GAME (addgame.c): a folder, a .zip or a CD image made an entry, asked about in a window of its own.
enum radd_kind { RADD_NONE, RADD_FOLDER, RADD_ZIP, RADD_IMAGE };
enum radd_kind radd_kind_of(const char *path);
struct radd_result {
    enum radd_kind kind;
    const char *path;                        // the folder its programs are in, or the image
    const char *name, *main;                 // what it is called; the program it starts, NULL for an image
    int cat, run;                            // into radd_open()'s `cats`; "Add and run"
};
typedef const char *(*radd_done_fn)(const struct radd_result *r);   // what went wrong, or NULL; the strings live until then
struct uapp;
// Asks about `path`; what is wrong with it, or NULL. `cats` lives as long as the window; `cat` is offered. `check` says
// what is wrong with a name. `done` hears Add alone, after a .zip is unpacked.
const char *radd_open(struct uapp *a, const char *path, const char *const *cats, int ncat, int cat,
                      const char *(*check)(void *ctx, const char *name), radd_done_fn done);
int radd_is_open(void);
int radd_tick(void);                         // from the app's tick: a .zip's progress, and its end

// THE CATEGORIES (cats.c): `folderN_cat` is a path, "Games/Shooters"; a category exists while a folder is in
// or under it, or as an empty one kept in the launcher's state. The table is every category in order of first
// appearance (folder order, then the empty ones), each after its parent; an index is good until rcat_build()
// answers 1. A path holds no '|' or '#' (the state file's) and no empty segment (rcat_norm()).
#define LAUNCHER_CONF "retrolauncher.conf"   // the launcher's own state: view, sort, closed and empty categories
// A path as a setting's value may hold it, '#', '|' and '%' written as a URL writes them: allocated. And back, in place.
char *rconf_path(const char *v);
void rconf_plain(char *v);
// A setting of such values between '|' (conf.c): `mains`, `favourites`.
struct rconf_list { char **s; int n; };
void rconf_list_load(const char *key, struct rconf_list *l);
int  rconf_list_add(struct rconf_list *l, const char *s);
void rconf_list_drop(struct rconf_list *l, int i);
void rconf_list_save(const char *key, const struct rconf_list *l);   // empty: the setting goes
struct w16_folder;
struct uui_menu_item;
int rcat_build(const struct w16_folder *f, int n);   // the table again: 1 when it changed (old indices gone)
int rcat_count(void);
const char *rcat_path(int i);                // "" out of range
int rcat_parent(int i);                      // -1 at the top
int rcat_vacant(int i);                      // no folder in or under it
int rcat_find(const char *path, size_t len); // an index, or -1
int rcat_under(const char *path, const char *cat);   // `path` is `cat` or below it ("" is under nothing)
const char *rcat_leaf(const char *path);     // the last segment: the name shown
size_t rcat_parent_len(const char *path);    // its parent's path's length, 0 at the top
void rcat_norm(char *path);                  // "/a//b/" -> "a/b", in place
void rcat_load(void);                        // the closed and empty ones from the launcher's state
int rcat_closed(int kind, const char *path); // 0 and 1 a category; a folder of programs: 2 closed, 3 open
void rcat_set_closed(int kind, const char *path, int closed);   // kept
int rcat_add_empty(const char *path);        // 1 when added and kept; 0 if it exists already
// `from` and everything under it renamed to `to` -- the folders' cats, the empty and the closed ones
// (kept); the table is not rebuilt.
void rcat_move(struct w16_folder *f, int n, const char *from, const char *to);
// Every category as a menu tree between `head` and `tail` (copied), each one's item code0 + its index; a
// line under `head` is left out with no category. Labels point into the table: build again when it changes.
struct rcat_menu { struct uui_menu_item *items, *pool; int count; };
void rcat_menu_build(struct rcat_menu *m, int code0, const struct uui_menu_item *head, int nhead,
                     const struct uui_menu_item *tail, int ntail);

// A DRIVE'S DISC IMAGE (discs.c). Where `image` is mounted, into `out`; 0 when it is not yet -- and asked for,
// the first time.
int rdisc_root(const char *image, char *out, size_t cap);
int rdisc_tick(void);                        // from the app's tick: 1 when one has been mounted since
void rdisc_end(void);                        // the window has closed: the images mounted here are ejected

// The window listing what `path` imports: `retrolauncher --calls PATH`.
int retro_calls_main(const char *path);

#endif
