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

// One lexed token: a WORD as typed -- quotes, `$` and `*` still in it,
// expanded only when its command runs -- or an operator (`raw` NULL).
// Sized to the line: no word or token count is capped. See tosh_lex.c.
struct tosh_tok {
    char *raw;
    unsigned char kind;
    signed char fd;   // a redirection's descriptor, 0..2: the 2 in `2>`
    char *via;        // a word with a `$( )` from an alias's value: the aliases
                      // it came through, each followed by a space; else NULL
};

// An alias: `name` stands for `value` as the first word of a command.
struct tosh_alias {
    char *name, *value;
};

// Receives output as it is produced -- streamed, not accumulated, so a
// long-running program's output appears while it runs rather than all
// at once when it exits.
typedef void (*tosh_out_fn)(void *ctx, const char *text, int len);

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
    int last_status; // the last line's status: `$?`
    // `exit [N]` was run: the FRONT END ends the session after this
    // line, with `exit_code`. The library cannot end it -- it is a loop
    // of the front end's, in the front end's process.
    int exit_requested;
    int exit_code;
    // The first line of `help`, or NULL: the PROGRAM's, since it knows
    // the build -- this library is in libbase.so, and a version compiled
    // in here would change the library on every commit.
    const char *banner;

    // The last `$( )` of the pipeline being expanded: its status, which
    // is `x=$(cmd)`'s, or -1 for none.
    int subst_status;
    const char *subst_via;   // the `via` of the word being expanded

    int last_bg_pid; // `$!`, 0 before any `&`

    // The line being run, allocated to fit and freed when it ends. One
    // line runs at a time (a builtin never runs another), so nothing
    // here needs to be re-entrant.
    struct tosh_tok *toks;
    int ntok, tokcap;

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
    // fd 0 as it was before a subshell's `&` pointed it at /dev/null,
    // while that job is being started; -1 otherwise.
    int async_saved_in;
    // A job job_backgrounded() added and has yet to announce: `[1] 4`
    // waits until the line's `>` is undone, or it would go in the file.
    int bg_announce;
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

// Runs one command line -- a list of pipelines joined by `;`, `&`, `&&`
// and `||`, each expanded just before it runs. Builtins are handled
// in-process; anything else is looked up on PATH and SPAWNED. Returns
// the status of the last pipeline that ran.
//
// Blocks for the duration of an external command -- which is fine, and
// is the point: this is a separate process, so the desktop keeps
// running while it waits.
int tosh_run_line(struct tosh *sh, const char *line);

// Reports every background job that has finished or stopped since the
// last time it was asked, then forgets the finished ones.
//
// **THE FRONT END CALLS THIS IMMEDIATELY BEFORE EVERY PROMPT.** Not
// from tosh_run_line(), because a bare Enter draws a prompt without
// running a line, and because output landing in the middle of a
// running command is exactly what this timing exists to avoid. Cheap
// when there are no jobs, which is the normal case.
void tosh_reap_jobs(struct tosh *sh);

// Runs every line of `path` -- bash's `~/.bashrc` -- stopping early if
// one runs `exit`. 0, or -1 with errno when the file cannot be opened.
int tosh_source(struct tosh *sh, const char *path);

#ifdef __cplusplus
}
#endif

#endif
