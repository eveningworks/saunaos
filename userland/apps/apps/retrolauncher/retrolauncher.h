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
void retro_why_open(struct uapp *a, const char *module, unsigned ordinal, const char *name, const char *kind,
                    int status);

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

// The window listing what `path` imports: `retrolauncher --calls PATH`.
int retro_calls_main(const char *path);

#endif
