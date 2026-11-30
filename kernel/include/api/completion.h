#ifndef COMPLETION_H
#define COMPLETION_H

// Tab-completion candidate generation -- the ENGINE, shared by both
// shells and compiled twice (kernel/lib/completion.c, built into the
// kernel image and into libbase, the same way klineedit.c, ansi.c and
// heap_core.c are).
//
// It knows nothing about keyboards, cursors, or how to draw a list: it
// takes a line plus a cursor position and answers "what could the word
// under the cursor become?". The two shells insert and display the
// result in completely different ways -- the kernel shell writes through
// vga_*, `/bin/tosh` writes ANSI to fd 1 -- and neither of those belongs
// in here.
//
// **IT ALSO KNOWS NOTHING ABOUT A FILESYSTEM.** Everything it needs from
// the world arrives through `struct completion_env`, which is what lets
// one source serve ring 0 (fs_list(), the shell's PATH, the app
// registry) and ring 3 (sys_listdir(), the PATH environment variable)
// without a second copy of the prefix arithmetic. This file is
// freestanding and must stay that way: a kernel header here silently
// takes completion away from ring 3, the same trap kfmt.h carries.
//
// Behaviour is zsh's default rather than bash's: one Tab extends the
// word as far as every candidate agrees (`insert` below), and if more
// than one candidate remains the caller lists them. **There is no state
// between calls** -- no "second Tab does something different", no menu
// cycling -- which is what keeps this a pure function and both callers
// honest.

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The folder a path word names is resolved into this many bytes:
// FS_PATH_MAX, stated rather than included because this header must stay
// freestanding. Nothing else here has a size: candidates and their count
// are allocated to fit, through the env's `alloc`.
#define COMPLETION_PATH_MAX 4096

// **A RESULT OWNS HEAP MEMORY.** It starts zeroed (a static, or `= {0}`)
// and every completion_run_env() into it first releases what the last
// one left, so a caller reusing one static result never leaks; one that
// is done with it calls completion_result_free().
struct completion_result {
    // Candidates whose prefix matched the word under the cursor, sorted.
    // `truncated` is 1 when memory ran out and some were dropped (a
    // caller listing them says so rather than implying the list is
    // complete).
    int count;
    int truncated;
    char **candidates;   // `count` strings
    int cap;             // entries candidates[] has room for

    // What the caller should insert at the cursor: the part of the
    // common prefix that isn't typed yet. Empty, never NULL after a run,
    // when there's nothing to add (no candidates, or the word is already
    // the common prefix -- the case where the caller should list instead).
    char *insert;

    // 1 when exactly one candidate matched and it's now complete, so the
    // caller should also append a space. Never set for a directory
    // candidate -- those end in '/' and the user is probably continuing
    // the path.
    int add_space;
};

// Opaque to an env's argument completer, which only ever adds to it.
struct completion_collector;

// Adds one candidate. Filtered against the word under the cursor and
// deduplicated, so a completer may offer freely.
void completion_add(struct completion_collector *c, const char *name);

// What a command's arguments are.
enum completion_domain {
    COMPLETION_PATHS = 0, // fall through to path completion (the default)
    COMPLETION_DIRS,      // paths, but directories only -- `cd`
    COMPLETION_FILLED,    // the completer filled the collector itself
    COMPLETION_NONE,      // free text; offer nothing
};

// Everything the engine needs from the ring it is running in. A field
// documented as optional may be NULL.
struct completion_env {
    // Builtin command names offered in first position, NULL-terminated.
    const char *const *commands;          // optional

    // Further first-word names that are not files -- ring 0's console
    // app registry. Optional; both must be set or neither.
    int (*extra_count)(void);
    const char *(*extra_name)(int index);

    // The directories a bare name is searched in. Optional.
    int (*path_count)(void);
    const char *(*path_dir)(int index);

    // The filesystem. Both REQUIRED: this is the whole reason the env
    // exists, since ring 0 has fs_list() and ring 3 has sys_listdir().
    int (*is_dir)(const char *path);
    void (*list_dir)(const char *path,
                      void (*cb)(const char *name, uint32_t size, int is_dir));

    // Resolves a possibly-relative path against the shell's own current
    // directory. `in` is NULL for "the current directory itself".
    // REQUIRED. Returns 1 on success.
    int (*resolve)(const char *in, char *out, int cap);

    // What `cmd`'s argument number `arg_index` (1-based) should offer.
    // Optional; absent means every argument is a path.
    enum completion_domain (*arg_domain)(struct completion_collector *c,
                                          const char *cmd, int arg_index);

    // The shell's variables, for a word that names one: `$HOME/Do` and
    // `~/Do` list the folder they expand to (what is typed stays, as in
    // bash and zsh), and `$HO` completes to `$HOME`. Optional, read only
    // with shell_syntax; absent, `~` and `$` are plain characters.
    // `getvar` answers NULL for an unset name; `list_vars` hands over
    // every name, NUL-terminated, one at a time.
    const char *(*getvar)(const char *name);
    void (*list_vars)(void (*cb)(const char *name));

    // The ring's heap -- kmalloc/kfree, malloc/free -- since this file
    // may name neither. Both REQUIRED.
    void *(*alloc)(uint32_t bytes);
    void (*release)(void *p);

    // 1: the line is POSIX shell syntax (tosh, dash) -- words end at an
    // unquoted blank or `;&|()<>`, quotes and `\` are read through, and
    // what is inserted is quoted to match, so `My Documents` arrives as
    // `My\ Documents/`. 0: words split at spaces and nothing is quoted --
    // the rescue shell, which has no quoting to escape with.
    int shell_syntax;
};

// Fills *out for the word under `cursor` in `line` (`cursor` is a byte
// index into `line`; completing a word mid-line works, which is what
// klineedit's cursor motion needs). Returns the number of candidates,
// which is also out->count.
//
// What gets completed depends on where the cursor is:
//   - first word -> env->commands, then env->extra_*, then every
//     executable in env->path_*
//   - a later word -> whatever env->arg_domain says, defaulting to
//     filesystem paths resolved against the shell's current directory
//   - with shell_syntax, a word after `<`/`>` -> paths, and a word after
//     any other operator is a first word again
//   - with getvar/list_vars, a `$NAME` the cursor is still in -> the
//     variables' names, wherever the word is; `~` and a `$NAME` before
//     the word's last `/` expand to find the folder to list
// Candidates are always the names UNQUOTED; only `insert` is quoted.
int completion_run_env(const struct completion_env *env, const char *line,
                        int cursor, struct completion_result *out);

// Releases what a run left in *r through `env`, leaving it empty and
// reusable.
void completion_result_free(const struct completion_env *env, struct completion_result *r);

#ifdef __cplusplus
}
#endif

#endif
