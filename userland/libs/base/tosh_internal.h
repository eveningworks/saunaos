#ifndef TOSH_INTERNAL_H
#define TOSH_INTERNAL_H

// What tosh's files share; none of it is an API. A command goes through
// them roughly in this order:
//
//   tosh_parse.c    text -> a tree, aliases replaced as it is read
//   tosh.c          the front door: text to run, messages, signals
//   tosh_eval.c     walks the tree
//   tosh_proc.c     processes: programs, subshells, pipelines, jobs
//   tosh_io.c       descriptors: redirections, a builtin's output
//   tosh_expand.c   a word -> arguments, just before its command runs
//   tosh_arith.c    $(( ))
//   tosh_vars.c     variables, $1..., functions, aliases
//   tosh_builtin.c  the builtins that are about the shell
//   tosh_script.c   test, printf, read, getopts

#include "base/tosh.h"
#include "signal_abi.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// --- the tree ---------------------------------------------------------------

// A span of a word's text that the reader has already understood: what
// is inside a `$( )` or a backquote, parsed, and where a `${ }` or a
// `$(( ))` ends.
struct tosh_span {
    int at, end;               // text[at] is the `$` or the backquote
    int cmd;                   // a command's output: `list` (NULL: empty)
    struct tosh_node *list;
    struct tosh_span *next;    // in order of `at`
};

// A word AS TYPED -- quotes, `$` and `*` still in it.
struct tosh_word {
    char *text;
    int len;
    int plain;                 // it expands to itself: no quote, `$`, `*` or `~`
    struct tosh_span *spans;
};

enum { R_IN, R_OUT, R_CLOBBER, R_APPEND, R_RDWR, R_DUP, R_HERE };

struct tosh_redir {
    int kind, fd;
    struct tosh_word *word;    // the file; for R_HERE its text
    int literal;               // R_HERE with a quoted delimiter: expand nothing
    struct tosh_redir *next;
};

enum {
    N_SIMPLE,     // words: `nassign` of NAME=value, then the command's
    N_PIPE,       // a, a->next, ...
    N_AND, N_OR,  // a, b
    N_NOT,        // a
    N_SEQ,        // a, a->next, ...
    N_BG,         // a &
    N_SUBSHELL,   // ( a )
    N_GROUP,      // { a }
    N_IF,         // a: the condition, b, c: else (or NULL)
    N_WHILE, N_UNTIL,   // a: the condition, b
    N_FOR,        // words[0] the name, the rest its list (`has_in`), a
    N_CASE,       // words[0], a: the first N_ITEM
    N_ITEM,       // words: the patterns, a, next
    N_FUNC,       // words[0] the name, a
};

struct tosh_node {
    int kind, line;
    struct tosh_node *a, *b, *c, *next;
    struct tosh_word **words;
    int nword, nassign, has_in;
    struct tosh_redir *redirs;
};

// One command's tree, freed whole. A function keeps the one it was
// defined in, and a running function its own, so `refs`.
struct tosh_prog {
    int refs;
    struct tosh_node *list;
    struct tosh_chunk *chunks;
};

// Where commands are read from: a string (`fd` -1), or a descriptor, a
// line at a time and only when the command being read needs another.
struct tosh_reader {
    const char *p;             // what is next: in the string, or in `buf`
    int line;                  // its line number
    int fd;
    char *buf;                 // the descriptor's lines, of this command
    size_t len, cap;
};

// Reads ONE complete command: to the end of its line, or as many lines as
// it takes. 1, 0 at the end, -1 after saying why.
int  tosh_parse(struct tosh *sh, struct tosh_reader *r, struct tosh_prog **out);
void tosh_prog_unref(struct tosh_prog *p);

// A command as text, for `jobs` and `type`; allocated, NULL out of memory.
char *tosh_node_text(const struct tosh_node *n, int background);

int tosh_valid_name(const char *s, int len);
// The length of NAME when `s` is `NAME=...` with NAME valid, else 0.
int tosh_assign_len(const char *s);

// --- expansion ----------------------------------------------------------------

// A growable, NULL-terminated vector of allocated strings.
struct tosh_argv {
    char **v;
    int n, cap;
};
int  tosh_argv_push(struct tosh_argv *a, char *s);   // takes `s`; 0 out of memory
void tosh_argv_free(struct tosh_argv *a);

// Expands a word: `~`, `$...`, then quote removal. FIELDS also splits an
// unquoted expansion at IFS and globs each field, so a word may give any
// number of arguments; the others give one. ASSIGN: a `~` counts after
// a `:` too. PATTERN keeps what was quoted escaped, for fnmatch(). HERE:
// quotes are text. Appends to `out`; -1 after saying why.
enum { TOSH_X_FIELDS, TOSH_X_ONE, TOSH_X_ASSIGN, TOSH_X_PATTERN, TOSH_X_HERE };
int tosh_expand(struct tosh *sh, const struct tosh_word *w, int mode, struct tosh_argv *out);
// ...the word from `from` on, as one string; NULL after saying why.
char *tosh_expand_one(struct tosh *sh, const struct tosh_word *w, int from, int mode);

// The value of an arithmetic expression, already expanded. 0 after saying why.
int tosh_arith(struct tosh *sh, const char *s, intmax_t *out);

// Runs `list` in a subshell and answers what it printed: allocated,
// `*len` bytes. Its status, or -1 after saying why not.
int tosh_capture(struct tosh *sh, const struct tosh_node *list, char **out, size_t *len);

// --- variables --------------------------------------------------------------

enum { TOSH_V_EXPORT = 1, TOSH_V_READONLY = 2 };

unsigned    tosh_var_flags(struct tosh *sh, const char *name);
// 0 after saying why: read-only, or out of memory. `flags` are added.
int  tosh_var_set(struct tosh *sh, const char *name, const char *value, unsigned flags);
int  tosh_var_mark(struct tosh *sh, const char *name, unsigned flags);
int  tosh_var_unset(struct tosh *sh, const char *name);
// `NAME=value`, split at the `=`.
int  tosh_var_assign(struct tosh *sh, const char *assign, unsigned flags);
// Every variable that has one of `flags` (0: every one that is set), sorted.
void tosh_var_list(struct tosh *sh, const char *prefix, unsigned flags);

// `local`: what a name was, put back by tosh_locals_pop() down to `mark`.
int  tosh_local_save(struct tosh *sh, const char *name);
struct tosh_local *tosh_locals_mark(struct tosh *sh);
void tosh_locals_pop(struct tosh *sh, struct tosh_local *mark);

struct tosh_fn {
    char *name;
    const struct tosh_node *body;
    struct tosh_prog *prog;
    struct tosh_fn *next;
};
struct tosh_fn *tosh_fn_get(struct tosh *sh, const char *name);
int  tosh_fn_set(struct tosh *sh, const char *name, const struct tosh_node *body);
int  tosh_fn_unset(struct tosh *sh, const char *name);

const char *tosh_alias_get(const struct tosh *sh, const char *name, int len);
int  tosh_alias_set(struct tosh *sh, const char *name, int nlen, const char *value);
int  tosh_alias_unset(struct tosh *sh, const char *name);
void tosh_alias_clear(struct tosh *sh);

char *tosh_dup_n(const char *s, size_t n);
char *tosh_quote(const char *v);   // in single quotes, to be typed back in

// --- running ------------------------------------------------------------------

enum { TOSH_U_NONE, TOSH_U_BREAK, TOSH_U_CONTINUE, TOSH_U_RETURN, TOSH_U_LINE };

enum {
    TOSH_O_ERREXIT = 1, TOSH_O_NOUNSET = 2, TOSH_O_XTRACE = 4, TOSH_O_NOGLOB = 8,
    TOSH_O_NOEXEC = 16, TOSH_O_VERBOSE = 32, TOSH_O_ALLEXPORT = 64, TOSH_O_NOCLOBBER = 128,
};
struct tosh_option { char letter; const char *name; unsigned bit; };
extern const struct tosh_option tosh_options[];   // ends at letter 0

static inline int tosh_stopping(const struct tosh *sh) {
    return sh->exit_requested || sh->unwind;
}
static inline int tosh_jobctl(const struct tosh *sh) {
    return !sh->script && !sh->subshell;
}

// The trap in force for `sig` (0: EXIT), "" when it is ignored, or NULL.
static inline const char *tosh_trap(const struct tosh *sh, int sig) {
    const char *t = sh->traps[sig];
    return t && (!sh->traps_parents || (sig && !*t)) ? t : 0;
}

// **A JOB KILLED BY SIGINT, OR ONE THAT EXITED 130 ITSELF** -- this
// kernel reports both as one int (abi/signal_abi.h), so the shell cannot
// tell them apart; bash can (WIFSIGNALED) and goes on after the second.
// report_signal()'s `^C` has the same ambiguity.
#define TOSH_INTERRUPTED (SIGNAL_EXIT_BASE + SIGINT)

// Text to the running command's descriptor `k` (tosh_io.c): the front
// end's sink -- a test's buffer -- where nothing has redirected it.
// 0, or -1 with errno when it could not be written.
int  tosh_put(struct tosh *sh, int k, const char *s, size_t n);
void tosh_emit(struct tosh *sh, const char *s);     // ...to its fd 1
void tosh_emit_int(struct tosh *sh, int v);
// What the SHELL says to the person at the prompt -- `^C`, `[1] 4` --
// which goes to the terminal, wherever the command's output does.
void tosh_notice(struct tosh *sh, const char *s);
void tosh_notice_int(struct tosh *sh, int v);

// An error, on fd 2: "tosh: ", or a script's name and line, then the
// strings and a newline.
#define tosh_say(sh, ...) tosh_say_((sh), 0, __VA_ARGS__, (const char *)0)
// ...builtin or command `who`'s. Answers TOSH_ST_ERROR, for a `return`.
#define tosh_complain(sh, who, ...) tosh_say_((sh), (who), __VA_ARGS__, (const char *)0)
int  tosh_say_(struct tosh *sh, const char *who, ...) __attribute__((sentinel));
// An error POSIX has end a script -- and, at a prompt, the line.
void tosh_fatal(struct tosh *sh, int status);

// --- descriptors (tosh_io.c) ---
// The redirections of one command: what they replaced, to put back.
struct tosh_redirs {
    int old[10];
    unsigned moved;     // bit k: old[k] is to be put back
    int *fds;           // what was opened, in order
    int nfds, cap;
    int *writers;       // children feeding a long here-document
    int nwriters, wcap;
};
// Applies `d`, left to right, to sh->io. 1; 0 after saying why not, with
// nothing changed; -1 when an expansion failed.
int  tosh_redirs_apply(struct tosh *sh, const struct tosh_redir *d, struct tosh_redirs *r);
void tosh_redirs_undo(struct tosh *sh, struct tosh_redirs *r);
void tosh_redirs_keep(struct tosh *sh, struct tosh_redirs *r);   // `exec > f`
// `/dev/stdin`, `/dev/fd/3`: which of the COMMAND'S descriptors it names,
// -1 for any other path. Opened as a file it would be this process's.
int  tosh_dev_fd(const char *path);
// Notes a descriptor opened for a command, so a forked child can close it.
int  tosh_own(struct tosh *sh, int fd);
void tosh_own_close(struct tosh *sh, int fd);
// In a process of its own, for good: its descriptors 0..9 become what `io` says.
void tosh_io_apply(struct tosh *sh, const int io[10]);

// --- processes (tosh_proc.c) ---
// Runs `first`, and with `chained` the nodes after it, as one job whose
// text is `whole`'s: a pipeline, a `( list )`, anything behind `&`.
int  tosh_run_pipeline(struct tosh *sh, const struct tosh_node *first, int chained,
                       const struct tosh_node *whole, int background, int tested);
int  tosh_run_external(struct tosh *sh, const struct tosh_node *n, struct tosh_argv *av);
// Becomes the program `path`. Returns only on failure: the status.
int  tosh_become(struct tosh *sh, const char *path, char **argv, int argc);

// --- the walk (tosh_eval.c) ---
int  tosh_eval(struct tosh *sh, const struct tosh_node *n, int tested);
// Expands a `NAME=value` word and sets it; `temp`: tosh_locals_pop() puts
// back what it was.
int  tosh_assign_word(struct tosh *sh, const struct tosh_word *w, unsigned flags, int temp);
int  tosh_run_text(struct tosh *sh, const char *text);
// 1 after running `path` in this shell, its status in `*status`; -1, errno.
int  tosh_run_path(struct tosh *sh, const char *path, int *status);
void tosh_signal(int sig, int how);   // 0 the default, 1 ignored, 2 caught, for tosh_poll()
// Runs the traps whose signals have come, and notices a Ctrl-C. The last
// signal it saw to, or 0.
int  tosh_poll(struct tosh *sh);
// PATH's program `name`: upath_find_program()'s answers, and $PATH's folders first.
int  tosh_find_program(struct tosh *sh, const char *name, char **out);
// `exec CMD`: returns only on failure, the status to exit with.
int  tosh_exec(struct tosh *sh, char **argv, int argc);
int  tosh_job_wait_fg(struct tosh *sh, int pgid, const int *pids, int npid, const char *label);
void tosh_job_foreground(struct tosh *sh, int pgid);

// --- the builtins -------------------------------------------------------------

enum {
    TOSH_B_SPECIAL = 1,   // POSIX's: its `NAME=value` stays, and misuse is fatal
    TOSH_B_KEEPS = 2,     // its `NAME=value` stays
    TOSH_B_RAW = 4,       // a first `--` is its own business; the others never see one
    TOSH_B_SCRIPT = 8,    // a script's rather than a person's: `help` only names it
};
struct tosh_builtin {
    const char *name;
    int (*fn)(struct tosh *sh, char **argv, int argc);
    int flags;
    const char *args, *does;    // what `help` says of it
};
const struct tosh_builtin *tosh_builtin_get(const char *name);
extern const struct tosh_builtin tosh_builtins[];   // sorted, ends at name NULL
void tosh_traps_forked(struct tosh *sh);            // a subshell keeps only the ignored ones

int tosh_bi_test(struct tosh *sh, char **argv, int argc);
int tosh_bi_printf(struct tosh *sh, char **argv, int argc);
int tosh_bi_read(struct tosh *sh, char **argv, int argc);
int tosh_bi_getopts(struct tosh *sh, char **argv, int argc);
int tosh_bi_ulimit(struct tosh *sh, char **argv, int argc);
int tosh_bi_echo(struct tosh *sh, char **argv, int argc);

#ifdef __cplusplus
}
#endif

#endif
