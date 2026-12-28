#ifndef TOSH_H
#define TOSH_H

#ifdef __cplusplus
extern "C" {
#endif

// tosh -- the SaunaOS shell (t + OS + h), running in ring 3. See tosh.c
// for what that means and why it is not a front-end to the kernel's
// own shell.
//
// The NAME belongs to the shell language and behaviour, not to this
// file: the kernel-side command line (kernel/shell/shell.c) is the same shell
// by a different front end, the way `sh` names a language rather than
// one binary. It is not the TERMINAL -- `uterm` is the terminal
// emulator, and conflating the two is a distinction real systems keep.
// See docs/decisions.md for the name and the collisions it dodges.
//
// A LIBRARY, not a program, because its first caller is a GUI terminal
// that owns its own event loop and cannot sit blocked in a read() of
// its own. `tosh_run_line()` runs exactly one command line and returns;
// output goes to a caller-supplied sink rather than straight to stdout,
// so a terminal can put it in a window and a standalone shell can write
// it to fd 1, with no difference in the shell itself.

struct tosh_prog;    // a parsed command, and the memory it is in (tosh_internal.h)
struct tosh_node;
struct tosh_var;
struct tosh_fn;
struct tosh_local;

// An alias: `name` stands for `value` as the first word of a command.
struct tosh_alias {
    char *name, *value;
};

// Receives output as it is produced -- streamed, not accumulated, so a
// long-running program's output appears while it runs rather than all
// at once when it exits.
typedef void (*tosh_out_fn)(void *ctx, const char *text, int len);
// The one a program wants: `ctx` is a descriptor, as (void *)1L. With it a
// builtin knows that its output could not be written, and says so.
void tosh_fd_sink(void *ctx, const char *text, int len);

struct tosh {
    // No `cwd` here: the current directory belongs to the PROCESS and
    // lives in the kernel (SYS_CHDIR/SYS_GETCWD), so a path means the
    // same thing to this shell's builtins and to anything it spawns.
    // A copy here could only ever disagree with it.
    // **A CHILD INHERITS THIS SHELL'S fd 0, unconditionally.** There
    // used to be a `stdin_ok` flag and an empty-pipe fallback here,
    // because the GUI Terminal took keys as WINDOW EVENTS and its fd 0
    // was a console some other process owned -- a child left to inherit
    // that blocked forever on a keyboard it would never be given, and
    // the window hung. That is gone: the Terminal opens a pty and runs
    // /bin/tosh on the slave, so every shell using this library is on a
    // real terminal and its children should have it. See
    // docs/design/tty-design.md.
    tosh_out_fn out;
    void *ctx;
    // Where the shell's own ERRORS go: the front end's sink too, except
    // where a command's `2>` says otherwise, and in a subshell, whose
    // errors are its fd 2 -- `x=$(typo)` must not put "not found" in x.
    tosh_out_fn err;
    void *err_ctx;
    int last_status; // the last command's status: `$?`
    // NOT INTERACTIVE -- `-c`, a script, a pipe. Set by the front end
    // before the first line. Job control is off (what runs joins this
    // shell's group, and nothing moves the terminal), jobs are not
    // announced, and an error POSIX calls fatal ends the shell.
    int script;
    const char *name;   // `$0`, and what a script's error messages begin with
    // `exit [N]` was run: the FRONT END ends the session after this
    // line, with `exit_code`. The library cannot end it -- it is a loop
    // of the front end's, in the front end's process.
    int exit_requested;
    int exit_code;
    // The first line of `help`, or NULL: the PROGRAM's, since it knows
    // the build -- this library is in libbase.so, and a version compiled
    // in here would change the library on every commit.
    const char *banner;

    // --- the library's own, from here on ---
    int subst_status;   // the last `$( )` of the command being expanded, -1 for none
    int last_bg_pid;    // `$!`, 0 before any `&`

    // The command being run, whose tree a function defined in it shares.
    struct tosh_prog *prog;
    int line;           // of the command being run: $LINENO
    int tested;         // its status is being asked (`if`, `&&`, `!`): no `set -e`
    int depth;          // of nested commands, bounded: a function may call itself

    // WHY THE COMMANDS AROUND THIS ONE MUST NOT GO ON: `break`, `return`,
    // Ctrl-C (TOSH_U_*). Each loop, function and file takes its own.
    int unwind, unwind_n;
    int no_fatal;       // `command`: a special builtin's error ends nothing
    int tail;           // a child made for one command: it may become it
    int loops, fdepth, dots;   // how many of each this command is inside

    // The variables that are NOT in the environment, by name, and what
    // is known of the rest beyond their value ("tosh_vars.c").
    struct tosh_var *vars;
    int nvar, varcap;
    struct tosh_local *locals;
    struct tosh_fn *fns;
    char **params;      // $1...: allocated, NULL-terminated
    int nparam;
    int opt_at;         // getopts: how far into a group of letters it is

    unsigned opts;      // `set -e` and the rest, TOSH_O_*
    char *traps[32];    // `trap`: [0] EXIT, "" ignored, NULL none
    unsigned trap_sigs; // the signals it has changed
    int traps_parents;  // a subshell's, not set here: for `$(trap)` to list, none is run

    // WHAT EACH OF A COMMAND'S DESCRIPTORS 0..9 IS: a real descriptor of
    // this process, -1 closed. The shell's own are never moved: fd 0 is
    // the terminal a job is handed, whatever `< file` says.
    int io[10];
    int *own;           // the real ones opened for that
    int nown, owncap;
    int frames;         // redirections in force around this command

    // `alias`'s table, sorted by name, grown on demand.
    struct tosh_alias *aliases;
    int nalias, aliascap;
    // `$$`: the shell's pid, which a forked subshell keeps (POSIX).
    int shell_pid;
    // This process is a FORKED SUBSHELL -- `( list )`, `a && b &`, a
    // backgrounded builtin. Job control is off in one, as in bash: what
    // it runs joins its own group, it never moves the terminal, and it
    // keeps no job table. It ends when its list does; the front end
    // never sees it.
    int subshell;
    // Signals (bit N = signal N) the FRONT END ignores for this shell's
    // own sake -- SIGINT, interactively -- and so puts back to the
    // default in what it runs. A front end that ignores a signal MUST
    // name it here, or every job inherits the ignore (a spawn keeps
    // SIG_IGN, as exec does). 0 in a subshell.
    unsigned spawn_sigdefault;
};

void tosh_init(struct tosh *sh, tosh_out_fn out, void *ctx);

// **A FAILED LINE EXITS LIKE A SHELL, IN 0..255.** 127 is "no such
// command" and 126 "found but not runnable" in every Bourne descendant;
// 2 is a syntax error and 1 an ordinary shell error. They were a bare
// -1, which `tosh -c` handed to the kernel as its exit code -- and a
// negative one there is PROCESS_CRASHED, so a mistyped command reported
// the shell as having faulted.
#define TOSH_ST_ERROR      1
#define TOSH_ST_SYNTAX     2
#define TOSH_ST_NOEXEC   126
#define TOSH_ST_NOTFOUND 127

// Runs `line` -- any number of commands, over any number of lines -- and
// answers the status of the last. Each complete command is read whole,
// then run, before the next is read, as in every sh: a syntax error in it
// runs none of it, and an alias is there from the next line.
//
// Blocks for the duration of an external command -- which is fine, and
// is the point: this is a separate process, so the desktop keeps
// running while it waits.
int tosh_run_line(struct tosh *sh, const char *line);

// Does `text` end inside something -- a quote, an `if`, a `|`? A prompt
// then reads another line and asks again with both.
int tosh_needs_more(struct tosh *sh, const char *text);

// `$1` and on, copied. 0 out of memory.
int tosh_set_params(struct tosh *sh, char *const *v, int n);

// Sets one of `set`'s letters (`-e`: 'e'). 0: there is no such option.
int tosh_set_option(struct tosh *sh, char letter, int on);

// Runs the script `path`: its status, or 127/126 after saying why it
// could not be read.
int tosh_run_file(struct tosh *sh, const char *path);

// Commands from descriptor `fd`, a line at a time and never a byte past
// the one being run, so a program it starts reads what follows.
int tosh_run_fd(struct tosh *sh, int fd);

// THE FRONT END'S LAST CALL: runs `trap ... EXIT`, and answers what to
// exit with -- `status`, or what an `exit` said.
int tosh_finish(struct tosh *sh, int status);

// Reports every background job that has finished or stopped since the
// last time it was asked, then forgets the finished ones.
//
// **THE FRONT END CALLS THIS IMMEDIATELY BEFORE EVERY PROMPT.** Not
// from tosh_run_line(), because a bare Enter draws a prompt without
// running a line, and because output landing in the middle of a
// running command is exactly what this timing exists to avoid. Cheap
// when there are no jobs, which is the normal case.
void tosh_reap_jobs(struct tosh *sh);

// Runs `path` in this shell -- bash's `~/.bashrc`. 0, or -1 with errno
// when the file cannot be opened.
int tosh_source(struct tosh *sh, const char *path);

// For Tab completion: the builtins' names in order (NULL past the last),
// a variable's value (NULL: unset), and the name of every one that is set.
const char *tosh_builtin_name(int i);
const char *tosh_var_get(struct tosh *sh, const char *name);
void tosh_var_each(struct tosh *sh, void (*fn)(const char *name));

#ifdef __cplusplus
}
#endif

#endif
