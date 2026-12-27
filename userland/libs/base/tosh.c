// tosh -- the SaunaOS shell (t + OS + h), running in RING 3.
//
// The kernel has its own shell (apps/shell*.c) with dozens of builtins
// that reach straight into the filesystem, the drivers and the test
// harness. This is deliberately not that, and not a front-end to it
// either: it is an ordinary ring-3 program that does what a shell does
// using only syscalls -- the builtins that have to be builtins, and
// SYS_SPAWN for everything else.
//
// That is the whole point of the exercise. `run foo` in the kernel
// Terminal calls scheduler_spawn() because Terminal IS kernel code;
// here, `foo` is spawned by a process with no more privilege than the
// program it starts, and its output arrives through a pipe like any
// other data.
//
// Structured as a library rather than a program: `/bin/tosh` is a thin
// main() over it. It had a second caller -- the GUI Terminal linked it
// and fed it a line at a time -- until that window became a real
// terminal emulator running `/bin/tosh` on a pty, which is the shape
// this split was always heading for.
//
// **EVERY BUILTIN HAS TO BE ONE.** `cd` changes the SHELL's own
// directory and `export`/`alias` its variables and aliases, so a
// program could not do them; `jobs`/`fg`/`bg` need its job table; `pwd`
// and `help` have no `/bin` twin. Everything else is a program, and
// that is a rule rather than an inventory:
//
//   **A BUILTIN MUST NOT SHADOW A `/bin` PROGRAM THAT DOES MORE.**
//
// `ls` and `echo` were builtins here and both were strictly worse than
// the programs they hid: this `ls` took no flags at all -- `ls -l`
// answered "cannot read -l" -- and coloured nothing, while `/bin/ls`
// has ten flags and colours directories. `cat`'s builtin went first,
// for the same reason in a different disguise (it could not read fd 0,
// so `foo | cat` printed an error). Three instances of one mistake.
#include "base/tosh.h"
#include "base/tosh_internal.h"
#include "base/usetting.h"  // system.shell -- who interprets a bare script
#include "rt/sys.h"
#include <string.h>   // strcmp -- the script-shell fallback
#include <stdlib.h>   // strtol -- `exit N`
#include <unistd.h>   // getcwd(NULL, 0) -- `pwd`
#include <stdio.h>    // getline() -- tosh_source()
#include <errno.h>
#include <ksignal.h> // signal_name() -- one table, shared with the kernel
#include "base/tosh_jobs.h"
#include "base/upath.h"  // upath_find_program() -- shared with /bin/strace

static int slen(const char *s) { int n = 0; while (s && s[n]) n++; return n; }

static int seq(const char *a, const char *b) {
    int i = 0;
    while (a[i] && a[i] == b[i]) i++;
    return a[i] == '\0' && b[i] == '\0';
}

// THIS SHELL NO LONGER RESOLVES PATHS, AND THAT IS THE POINT.
//
// It used to hold its own `cwd` and join every relative path against it
// before calling, which meant a bare "docs" became "/docs" for any
// PROGRAM it spawned -- the shell resolved for its own builtins and had
// no way to resolve for anybody else's arguments. The cwd is the
// kernel's now (SYS_CHDIR/SYS_GETCWD, api/scheduler.h's struct
// sched_cwd), inherited across a spawn, so a path means the same thing
// to `cat` here and to /bin/stat over there. The private resolve() and
// up_one() this file carried are deleted rather than moved: kpath.c's
// k_path_resolve() is the one implementation, it handles ".." and "."
// which up_one() did not, and it now runs below the syscall where every
// caller reaches it.

void tosh_init(struct tosh *sh, tosh_out_fn out, void *ctx) {
    memset(sh, 0, sizeof *sh);
    sh->out = out;
    sh->ctx = ctx;
    sh->err = out;
    sh->err_ctx = ctx;
    sh->shell_pid = sys_getpid();
    sh->async_saved_in = -1;
}

void tosh_emit(struct tosh *sh, const char *s) {
    if (sh->out) sh->out(sh->ctx, s, slen(s));
}

void tosh_err(struct tosh *sh, const char *s) {
    if (sh->err) sh->err(sh->err_ctx, s, slen(s));
}

static void emit(struct tosh *sh, const char *s) { tosh_emit(sh, s); }
static void emit_err(struct tosh *sh, const char *s) { tosh_err(sh, s); }

static void emit_int(struct tosh *sh, int v) {
    char b[16];
    int i = 0;
    if (v < 0) { b[i++] = '-'; v = -v; }
    char d[12];
    int n = 0;
    if (v == 0) d[n++] = '0';
    while (v > 0) { d[n++] = (char)('0' + v % 10); v /= 10; }
    while (n > 0) b[i++] = d[--n];
    b[i] = '\0';
    emit(sh, b);
}

// --- builtins ---------------------------------------------------------

static int bi_cd(struct tosh *sh, const char *arg) {
    // One syscall. The checks this used to do by hand -- does it exist,
    // is it a directory -- are the kernel's now and come back as
    // distinct errno values, so `cd notes.txt` says "not a directory"
    // rather than the "no such directory" a listdir probe could only
    // guess at.
    if (sys_chdir((arg && arg[0]) ? arg : "/") < 0) {
        emit_err(sh, "cd: ");
        emit_err(sh, (arg && arg[0]) ? arg : "/");
        emit_err(sh, ": ");
        emit_err(sh, sys_strerror(sys_errno()));
        emit_err(sh, "\n");
        return TOSH_ST_ERROR;
    }
    return 0;
}

// --- redirection -------------------------------------------------------
//
// EACH COMMAND OF A PIPELINE HAS ITS OWN: `make 2>&1 | less` joins make's
// errors to its pipe and leaves less's alone. A command's `map[k]` says
// which of THIS SHELL's descriptors its fd k is: k itself for "the
// shell's own", a file prepare() opened, or its pipe. The pipe is there
// before any `<` or `>` is read, so they apply left to right, as in every
// Bourne shell: `2>&1 > f` sends the errors where the output WAS going.
//
// The shell's own fd 0 is never moved for this. It is the terminal a job
// is handed (SPAWN_FOREGROUND), and a job started while it was a file got
// no terminal, so Ctrl-C did not reach it.

#define MAP_PIPE_OUT (-2)   // the pipe to the next command, not made yet
#define MAP_PIPE_IN  (-3)   // ...and from the one before

// A sink that writes to a descriptor, for a BUILTIN's output: it prints
// through sh->out, which need not be fd 1 at all (a test's buffer).
static void fd_sink(void *ctx, const char *text, int len) {
    int fd = (int)(long)ctx;
    sys_write(fd, text, (unsigned long)len);
}

struct sinks { tosh_out_fn out, err; void *ctx, *err_ctx; };

// Points the shell's own output and errors where `map` does, for a
// builtin or for a message about a command that would not start.
static struct sinks sinks_push(struct tosh *sh, const int map[3]) {
    struct sinks sv = { sh->out, sh->err, sh->ctx, sh->err_ctx };
    if (map[1] == 2) { sh->out = sv.err; sh->ctx = sv.err_ctx; }
    else if (map[1] != 1) { sh->out = fd_sink; sh->ctx = (void *)(long)map[1]; }
    if (map[2] == 1) { sh->err = sv.out; sh->err_ctx = sv.ctx; }
    else if (map[2] != 2) { sh->err = fd_sink; sh->err_ctx = (void *)(long)map[2]; }
    return sv;
}

static void sinks_pop(struct tosh *sh, const struct sinks *sv) {
    sh->out = sv->out;
    sh->ctx = sv->ctx;
    sh->err = sv->err;
    sh->err_ctx = sv->err_ctx;
}

// In a forked child, for good. Copied first, then placed: `2>&1 >f` reads
// a descriptor another one is about to replace.
static void map_apply(const int map[3]) {
    int t[3];
    for (int k = 0; k < 3; k++) t[k] = map[k] == k ? -1 : sys_dup(map[k]);
    for (int k = 0; k < 3; k++) {
        if (t[k] < 0) continue;
        sys_dup2(t[k], k);
        sys_close(t[k]);
    }
}

// Runs `path` with `args`, streaming its output through a pipe into
// this shell's sink. THIS is the part that could not exist before
// SYS_SPAWN/SYS_PIPE: a ring-3 program starting another and reading
// what it prints.
// --- job control ------------------------------------------------------
//
// EVERY EXTERNAL COMMAND RUNS IN A GROUP OF ITS OWN, and that group goes
// in FRONT of the console while it runs. That is what makes Ctrl-C reach
// the job rather than the shell -- the kernel's INTR key signals the
// console's foreground group (kernel/tty.h) -- and it is why a PIPELINE
// dies as a unit: all its stages share the group, so one keystroke ends
// `cat big | grep x | less` instead of leaving two stages running with
// this shell still waiting on them.
//
// THE GUI TERMINAL RUNS THIS SAME CODE AND OWNS NO CONSOLE, so
// sys_tcsetpgrp() answers EPERM there and every call below is a no-op.
// Deliberately not guarded: the alternative is this library knowing
// which front end it is inside, and the kernel already knows the answer.
// Its Ctrl-C is a separate problem (docs/roadmap/roadmap.md).
//
// The window nobody can close: between the spawn returning and the
// tcsetpgrp below, a Ctrl-C signals the SHELL's group instead. POSIX has
// the same gap for the same reason and closes it no better; the shell
// ignoring SIGINT is what makes it harmless rather than fatal.
// A SUBSHELL NEVER MOVES THE TERMINAL: its jobs are in its own group,
// which its parent put in front (or did not) as one job.
static void job_foreground(struct tosh *sh, int pgid) {
    if (pgid > 0 && !sh->subshell) sys_tcsetpgrp(0, pgid);
}

// Put this shell's own group back in front, which is what tells the
// kernel there is no job running -- and so restores Ctrl-C's other
// meaning, abandoning the line being typed.
static void job_done(struct tosh *sh) {
    if (sh->subshell) return;
    int mine = sys_getpgid(0);
    if (mine > 0) sys_tcsetpgrp(0, mine);
}

// Say so when a job was killed by a signal rather than exiting.
//
// SOMEBODY HAS TO PRINT THE `^C`, and it cannot be the line editor any
// more: with a job in the foreground the kernel SWALLOWS the INTR key
// (kernel/tty.h) rather than delivering the byte, so the editor never
// sees it and its KLINE_CANCEL never fires. Without this line a Ctrl-C
// looks like the program having finished normally -- which is exactly
// the ambiguity `^C` exists to remove. bash prints it for the same
// reason and from the same place: the shell, not the terminal.
//
// The exit code IS the report here: this kernel has one int rather than
// POSIX's packed wait status, so 128 + the signal is all there is to
// read (abi/signal_abi.h).
static void report_signal(struct tosh *sh, int code) {
    int sig = code - SIGNAL_EXIT_BASE;
    // SIGPIPE is the reader going away, not a failure -- bash is silent too.
    if (sig <= 0 || sig > SIGNAL_MAX || sig == SIGPIPE) return;
    emit(sh, sig == SIGINT ? "^C\n" : "\n");
    if (sig != SIGINT) {
        emit(sh, "killed by SIG");
        emit(sh, signal_name(sig));
        emit(sh, "\n");
    }
}

// A job just stopped. Put it in the table and say so, in the shape
// every Unix shell says it: `[1]+  Stopped  sleep 30`.
//
// PRINTED BY THE SHELL, for the same reason `^C` is: the kernel
// SWALLOWS the SUSP key when a job holds the terminal, so nothing else
// is in a position to notice. Without this line a Ctrl-Z looks exactly
// like the program having finished -- and unlike a Ctrl-C, the process
// is still there, holding memory, invisible.
static void job_stopped(struct tosh *sh, int pgid, const int *pids, int npid,
                        const char *label) {
    int id = tosh_jobs_add(pgid, pids, npid, label, 1);
    if (!id) {
        // SAID OUT LOUD rather than dropped. A job with no table entry
        // is one `fg` cannot name and `jobs` will not list, so the only
        // way back to it is `ps` and `kill -CONT` -- which the user
        // needs to be told, at the moment it happens.
        emit(sh, "\ntosh: out of memory for a job -- group ");
        emit_int(sh, pgid);
        emit(sh, " is stopped and untracked (kill -CONT -");
        emit_int(sh, pgid);
        emit(sh, ")\n");
        return;
    }
    emit(sh, "\n[");
    emit_int(sh, id);
    emit(sh, "]+  Stopped  ");
    emit(sh, label);
    emit(sh, "\n");
}

// Waits for a foreground job, hands the terminal back, and reports.
// Returns the child's status -- which may be a STOP, so a caller must
// not assume the job is over.
//
// ONE FUNCTION FOR THE SIMPLE COMMAND, THE PIPELINE AND `fg`, because
// all three end the same way and the ending is the part with the traps
// in it: put this shell's group back in front, then decide whether what
// came back was a death, a suspension or an ordinary exit.
static int job_wait(struct tosh *sh, int pgid, const int *pids, int npid,
                    const char *label) {
    int code = -1;
    // **A SUBSHELL WAITS THROUGH A STOP.** Ctrl-Z, and SIGTTIN for a
    // background read, stop its whole group, itself included, so it is
    // its PARENT that sees the job stop and `fg` that resumes all of it;
    // a subshell reporting the stop too would put the job in a table
    // nobody can reach. **AND IT REPORTS NO SIGNAL**: a status here is
    // one int, so a subshell exiting with its job's 139 reads to the
    // parent as a SIGSEGV of its own, which the parent then says.
    if (sh->subshell) {
        for (int i = 0; i < npid; i++) {
            if (pids[i] <= 0) continue;
            int c = -1;
            sys_waitpid(pids[i], &c);
            code = c;
        }
        return code;
    }
    for (int i = 0; i < npid; i++) {
        if (pids[i] <= 0) continue;
        int c = -1;
        sys_waitpid_untraced(pids[i], &c);
        code = c; // the job's status is its LAST stage's, as in sh
        // **THE WHOLE JOB IS SUSPENDED, so stop waiting on the rest.**
        // SUSP reaches the GROUP, so the moment one stage reports a
        // stop the others are stopped too, and waiting on them would
        // park this shell against processes nothing will resume.
        if (SIGNAL_IS_STOP(c)) break;
    }
    // AFTER every wait, not after the first: until the last stage is
    // reaped there is still a job in front of the console, and taking
    // the foreground back early would point a Ctrl-C at this shell
    // while its pipeline was still running.
    job_done(sh);
    if (SIGNAL_IS_STOP(code)) {
        job_stopped(sh, pgid, pids, npid, label);
        return code;
    }
    report_signal(sh, code);
    return code;
}

// Announce a job that has just been put in the background: `[1] 4`,
// the id and the pid, which is what every shell prints and what makes
// `kill` and `fg` both possible from what is on screen.
static void job_backgrounded(struct tosh *sh, int pgid, const int *pids,
                             int npid, const char *label) {
    sh->last_bg_pid = pids[npid - 1];   // `$!`
    // A subshell is not interactive: no table, no `[1] 4` (bash's too).
    if (sh->subshell) return;
    int id = tosh_jobs_add(pgid, pids, npid, label, 0);
    if (!id) {
        emit(sh, "tosh: out of memory for a job -- group ");
        emit_int(sh, pgid);
        emit(sh, " is running untracked\n");
        return;
    }
    sh->bg_announce = id;   // printed by announce_bg()
}

// `[1] 4` for the job just backgrounded, once the sink is the
// terminal's again -- `ls > f &` must not write it into f.
static void announce_bg(struct tosh *sh) {
    if (!sh->bg_announce) return;
    emit(sh, "[");
    emit_int(sh, sh->bg_announce);
    emit(sh, "] ");
    emit_int(sh, sh->last_bg_pid);  // the last stage, as every shell prints
    emit(sh, "\n");
    sh->bg_announce = 0;
}

// --- subshells ---------------------------------------------------------
//
// `( list )`, `a && b &` and a backgrounded builtin run in a FORKED copy
// of this shell, as POSIX has it: the copy already has the line, the
// aliases and the variables, and whatever it changes -- `cd`, `export`,
// `exit` -- goes with it when it exits.
//
// JOB CONTROL STAYS THE PARENT'S. With it on, the child leads (or joins)
// the job's group, and BOTH sides set the group and hand over the
// terminal, since neither knows which runs first -- fork's half of the
// race SPAWN_FOREGROUND closes for a spawn. Inside, sh->subshell turns
// job control off: its spawns join its group and job_*() leave the
// terminal alone, so one `fg` or Ctrl-Z moves all of it.

// THROUGH libc (fork, setpgid, _exit), not rt's sys_*: rt is linked
// into each program, and this library may only call what every program
// already exports (tools/build/lib_exe_symbols.txt).
static void sig_default(int sig) {
    struct k_sigaction a = { .handler = SIG_DFL };
    sys_sigaction(sig, &a, 0);
}

// 0 in the child, the child's pid in the parent, -1 after saying why.
// `pgid` is the job's group to join, 0 to lead a new one. `tty_fd` is
// the terminal to put that group in front of, -1 for none.
static int subshell_fork(struct tosh *sh, int pgid, int tty_fd) {
    int pid = fork();
    if (pid < 0) {
        emit_err(sh, "tosh: cannot start a subshell: ");
        emit_err(sh, sys_strerror(sys_errno()));
        emit_err(sh, "\n");
        return -1;
    }
    int jobctl = !sh->subshell;
    if (pid == 0) {
        if (jobctl) {
            setpgid(0, pgid > 0 ? pgid : PGID_SELF);
            if (tty_fd >= 0) sys_tcsetpgrp(tty_fd, sys_getpgid(0));
        }
        sh->subshell = 1;
        if (sh->async_saved_in >= 0) {   // the starter's fd 0, not this copy's
            sys_close(sh->async_saved_in);
            sh->async_saved_in = -1;
        }
        // What the interactive shell ignores or catches, a subshell
        // leaves at the default, so Ctrl-C ends it along with its job.
        // A signal ignored for any other reason stays ignored -- `&`
        // below a subshell is one.
        for (int s = 1; s < 32; s++)
            if (sh->spawn_sigdefault & (1u << s)) sig_default(s);
        sh->spawn_sigdefault = 0;
        sig_default(SIGCHLD);
        sig_default(SIGWINCH);
        tosh_jobs_clear();
        // ITS OUTPUT IS ITS fd 1: a front end's sink -- a capture buffer
        // -- lives in the parent's memory, not in this copy's.
        sh->out = fd_sink;
        sh->ctx = (void *)(long)1;
        sh->err = fd_sink;
        sh->err_ctx = (void *)(long)2;
        return 0;
    }
    if (jobctl) {
        setpgid(pid, pgid > 0 ? pgid : pid);
        if (tty_fd >= 0) sys_tcsetpgrp(tty_fd, pgid > 0 ? pgid : pid);
    }
    return pid;
}

// A subshell ends HERE, never back in the front end's loop (whose
// history and terminal are the parent's): `exit N`'s N, else its status.
__attribute__((noreturn))
static void subshell_exit(struct tosh *sh, int code) {
    if (sh->exit_requested) code = sh->exit_code;
    _exit(code < 0 ? TOSH_ST_ERROR : code & 0xff);
}

static int run_list(struct tosh *sh, int first, int last);

// **AN `&` WITH JOB CONTROL OFF** -- every `&` inside a subshell -- stays
// in the subshell's group, which may be in front of the terminal, so
// POSIX has it ignore SIGINT and read /dev/null, or Ctrl-C would end it
// with the foreground job and it would take the keys. Ignoring is
// enough: spawns and forks pass an ignored signal on. A `<` on the
// command still wins, applied after this. (SIGQUIT cannot be ignored
// here, abi/signal_abi.h.) `restore` keeps what to put back, for a shell
// that goes on running after it has spawned the job.
// The saved fd 0 is also sh->async_saved_in while the job is started,
// so a stage forked meanwhile closes its copy (subshell_fork()).
struct async_saved {
    int restore;
    struct k_sigaction intr;
    int in_fd;      // fd 0 before /dev/null, -1 if it was not replaced
    int close_in;   // fd 0 was closed before: close /dev/null again
};

static struct async_saved async_nojc_begin(struct tosh *sh, int restore) {
    struct async_saved sv = { .restore = restore, .in_fd = -1 };
    struct k_sigaction ign = { .handler = SIG_IGN };
    sys_sigaction(SIGINT, &ign, restore ? &sv.intr : 0);
    int nul = sys_open("/dev/null", 0);
    if (nul == 0) {
        sv.close_in = 1;
    } else if (nul > 0) {
        if (restore) sh->async_saved_in = sv.in_fd = sys_dup(0);
        sys_dup2(nul, 0);
        sys_close(nul);
    }
    return sv;
}

static void async_nojc_end(struct tosh *sh, struct async_saved *sv) {
    if (!sv->restore) return;
    sys_sigaction(SIGINT, &sv->intr, 0);
    if (sv->in_fd >= 0) { sys_dup2(sv->in_fd, 0); sys_close(sv->in_fd); }
    else if (sv->close_in) sys_close(0);
    sh->async_saved_in = -1;
}

// Defined below, beside the other command-resolution helpers; declared
// here because run_external() is above them and both spawn sites use
// the same one (see spawn_or_script()).
static int uaccess_ok(const char *path);
static const char *tosh_script_shell(char *buf, size_t cap);
static int spawn_or_script(const char *path, const char *const *argv, int argc,
                           struct sys_spawn_opts *o);

// WHY THE SPAWN FAILED, IN WORDS SOMEBODY CAN ACT ON. Both sites below
// printed "cannot execute" for every failure, and the comment on one of
// them even claimed "it is there; it would not start" -- which is wrong
// for the commonest case. A word containing a `/` skips the PATH search
// (that is what a path MEANS), so it never reaches the "not found" the
// search would have printed: `./typo` reported a broken program rather
// than a missing one, and the two have opposite fixes. dash and bash
// both distinguish them for that reason.
// `err` is sys_errno(), READ AT THE CALL SITE: sys_spawn_opts() returns
// -1 and puts the reason in errno, so negating the return value gives
// EPERM for everything -- which is what the first version of this
// printed for a missing file.
// Returns the STATUS to exit with, because the two answers have
// different ones in every Bourne descendant: 127 for a command that is
// not there, 126 for one that is and will not run (tosh.h). A script
// testing $? cares about the difference for the same reason a person
// does.
static int report_spawn_failure(struct tosh *sh, const char *what,
                                const char *path, int err) {
    emit_err(sh, what);
    // A DIRECTORY EXISTS, SO "not found" WOULD BE A LIE. The kernel
    // answers ENOENT for one because there is no program there, which
    // is true and unhelpful; bash says "Is a directory" and so does
    // this. Asked only on the failure path, so the ordinary case pays
    // nothing for it.
    struct sys_stat dst;
    if (path && sys_stat(path, &dst) == 0 && dst.is_dir) {
        emit_err(sh, ": is a directory\n");
        return TOSH_ST_NOEXEC;
    }
    if (err == ENOENT) {
        emit_err(sh, ": not found\n");
        return TOSH_ST_NOTFOUND;
    }
    // The errno, not a guess: "cannot execute" alone cost an afternoon
    // once already when the real answer was in a number nobody printed.
    emit_err(sh, ": cannot execute -- ");
    emit_err(sh, sys_strerror(err));
    emit_err(sh, "\n");
    return TOSH_ST_NOEXEC;
}

// Spawns `path` with its fds 0..2 where `map` says: its pid, or -1 with
// the errno in `*err`. The spawn takes fd 0 and fd 2 by number; fd 1 it
// takes only as a pipe or a socket, so for a file this shell's own fd 1
// is moved around the call, which the child inherits.
static int start_program(struct tosh *sh, const char *path, const char **argv, int argc,
                         const int map[3], int pgid, unsigned flags, int *err) {
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = (char *const *)argv; // the VECTOR, so a quoted word stays one
    o.env = environ;
    o.pgid = pgid;
    o.flags = flags;
    o.sigdefault = sh->spawn_sigdefault;
    int saved = -1;
    if (map[1] != 1) { saved = sys_dup(1); sys_dup2(map[1], 1); }
    // `2>&1 >f`: the errors go to fd 1 as it was, which is now `saved`.
    if (map[0] != 0) o.stdin_fd  = map[0] == 1 && saved >= 0 ? saved : map[0];
    if (map[2] != 2) o.stderr_fd = map[2] == 1 && saved >= 0 ? saved : map[2];
    int pid = spawn_or_script(path, argv, argc, &o);
    *err = sys_errno();
    if (saved >= 0) { sys_dup2(saved, 1); sys_close(saved); }
    return pid;
}

static int run_external(struct tosh *sh, const char *path, const char **argv, int argc,
                        const int map[3], const char *label, int background) {
    // **THE CHILD INHERITS THIS SHELL'S fd 1, ALWAYS.** It used to be
    // captured through a pipe and re-emitted through `sh->out`, because
    // the GUI Terminal hosted this library, drew into a window and had
    // no descriptor to hand over -- a child left on the shell's own fd 1
    // would have printed to the PHYSICAL CONSOLE. That caller is gone:
    // the Terminal runs `/bin/tosh` on a pty now, so this shell's fd 1
    // IS a terminal and the child should have it.
    //
    // **AND CAPTURING WAS NOT MERELY WASTEFUL, IT WAS WRONG.** A pipe is
    // not a terminal, so `isatty(1)` was FALSE in every program this
    // shell ran -- which turned `ls`'s `--color=auto` off and left a
    // listing in a Terminal window uncoloured, with nothing to say why.
    // Reported from a screenshot. Anything else deciding "am I
    // interactive?" would have been wrong the same way.
    //
    // What it also removes: copying every byte of a program's output
    // through this process, and a read loop that would have lost output
    // from a child outliving it.
    //
    // PGID_NEW: the child leads a group of its own, so Ctrl-C can be
    // pointed at it without also naming this shell.
    // A FOREGROUND job's terminal handoff rides ON the spawn
    // (SPAWN_FOREGROUND): a tcsetpgrp after it has a race the child
    // can win -- its first read beat the call by a whole timeslice
    // once spawns got slower, and the job stopped on its own SIGTTIN
    // looking exactly like a broken program. See abi/syscall_abi.h.
    int err = 0;
    int pid = start_program(sh, path, argv, argc, map,
                            sh->subshell ? 0 : PGID_NEW,   // a subshell's job is its group
                            background || sh->subshell ? 0 : SPAWN_FOREGROUND, &err);
    if (pid < 0) {
        struct sinks sv = sinks_push(sh, map);
        int code = report_spawn_failure(sh, argv[0], path, err);
        sinks_pop(sh, &sv);
        return code;
    }
    int pgid = sys_getpgid(pid);

    // **A BACKGROUND JOB IS NOT GIVEN THE TERMINAL, AND THAT IS THE
    // WHOLE OF IT.** No job_foreground(), so Ctrl-C keeps pointing at
    // this shell and a read from the job hits SIGTTIN instead of
    // competing with the prompt for keystrokes. No wait either -- the
    // job is reaped at the next prompt by tosh_reap_jobs().
    if (background) {
        job_backgrounded(sh, pgid, &pid, 1, label);
        return 0;
    }

    return job_wait(sh, pgid, &pid, 1, label);
}

// PATH lookup moved to userland/libs/base/upath.c when `/bin/strace` became
// its second real caller -- it has to find the same program this shell
// would, and a second hand-rolled copy of the search would be a place
// for the two to disagree. The three answers (found / not found / could
// not complete) are upath.h's, and the reason the third exists is the
// one this shell paid for.

// --- the job-control builtins -----------------------------------------
//
// **THESE HAVE TO BE BUILTINS, and that is the test this file's own
// rule sets.** `cd` is a builtin because it changes the SHELL's
// directory; these are builtins because the job table is the shell's
// and there is nothing for a program to read. A `/bin/fg` would be a
// separate process, with no view of this one's table, unable to take
// the terminal on its parent's behalf -- so there is nothing here for a
// program to do more of. POSIX makes them special builtins for the same
// reason.

static void jobs_line(void *ctx, const struct tosh_job *job, char marker) {
    struct tosh *sh = (struct tosh *)ctx;
    emit(sh, "[");
    emit_int(sh, job->id);
    emit(sh, "]");
    char m[2] = { marker, '\0' };
    emit(sh, m);
    emit(sh, "  ");
    emit(sh, job->stopped ? "Stopped  " : "Running  ");
    emit(sh, job->cmd);
    emit(sh, "\n");
}

static void bi_jobs(struct tosh *sh) {
    // SILENT WHEN THERE ARE NONE, as every shell is: `jobs` in a fresh
    // shell printing "no jobs" would make it useless in a pipeline and
    // noisy in a prompt.
    tosh_jobs_each(jobs_line, sh);
}

// `fg [n]` -- put a job back in the foreground and wait for it again.
//
// THE ORDER IS THE WHOLE THING, and getting it wrong is a lost
// keystroke or a shell that waits forever:
//   1. hand the terminal over FIRST, so the job owns it before it runs
//      a single instruction and cannot miss a Ctrl-C typed immediately;
//   2. THEN SIGCONT the group, all of it, because a pipeline suspends
//      as a unit and resuming one stage leaves the others parked;
//   3. wait, exactly as the original command line did -- which is why
//      job_wait() is one function rather than three copies.
static int bi_fg(struct tosh *sh, const char *args) {
    int id = 0;
    if (args) {
        // `%1` as well as `1`: the `%` is what a job spec looks like in
        // every shell, and accepting only the bare number would make
        // copying an id straight out of `jobs` output wrong.
        const char *p = args;
        while (*p == ' ') p++;
        if (*p == '%') p++;
        for (; *p >= '0' && *p <= '9'; p++) id = id * 10 + (*p - '0');
    }

    struct tosh_job *job = tosh_jobs_get(id);
    if (!job) {
        emit_err(sh, "fg: no such job\n");
        sh->last_status = TOSH_ST_ERROR;
        return TOSH_ST_ERROR;
    }

    // Copied out before anything can invalidate the entry -- removing
    // it frees both, and job_wait() may add a job of its own.
    int pgid = job->pgid, jid = job->id, npid = job->npid;
    int *pids = malloc((size_t)(npid > 0 ? npid : 1) * sizeof *pids);
    char *label = strdup(job->cmd);
    if (!pids || !label) {
        free(pids);
        free(label);
        emit_err(sh, "fg: out of memory\n");
        return TOSH_ST_ERROR;
    }
    for (int i = 0; i < npid; i++) pids[i] = job->pid[i];

    // WHAT IS BEING RESUMED, printed first. A resumed job produces no
    // output of its own to say it is back, and `fg` in a shell with
    // several jobs is exactly where a person needs confirming.
    emit(sh, label);
    emit(sh, "\n");

    tosh_jobs_remove(jid);
    job_foreground(sh, pgid);
    sys_kill(-pgid, SIGCONT);

    int code = job_wait(sh, pgid, pids, npid, label);
    free(pids);
    free(label);
    return code;
}

// `bg [n]` -- resume a suspended job WITHOUT giving it the terminal.
//
// The difference from `fg` is one missing line, and it is the whole
// difference: no job_foreground(), so the shell keeps the terminal and
// gets its prompt straight back. The job stays in the table, now marked
// running, because it is still this shell's to report on when it ends.
//
// **AND IF IT READS THE TERMINAL IT WILL STOP AGAIN**, by SIGTTIN, which
// is exactly right and is why `&` was safe to add at all. That shows up
// at the next prompt as `[1]+ Stopped`, and `fg` is how it gets served.
static int bi_bg(struct tosh *sh, const char *args) {
    int id = 0;
    if (args) {
        const char *p = args;
        while (*p == ' ') p++;
        if (*p == '%') p++;
        for (; *p >= '0' && *p <= '9'; p++) id = id * 10 + (*p - '0');
    }

    struct tosh_job *job = tosh_jobs_get(id);
    if (!job) {
        emit_err(sh, "bg: no such job\n");
        sh->last_status = TOSH_ST_ERROR;
        return TOSH_ST_ERROR;
    }
    if (!job->stopped) {
        emit_err(sh, "bg: job is already running\n");
        return 0;
    }

    job->stopped = 0;
    sys_kill(-job->pgid, SIGCONT);

    emit(sh, "[");
    emit_int(sh, job->id);
    emit(sh, "]+ ");
    emit(sh, job->cmd);
    emit(sh, " &\n");
    return 0;
}

// Everything a background job did while nobody was looking, reported
// once, just before the next prompt.
//
// **CALLED BY THE FRONT END, JUST BEFORE IT DRAWS A PROMPT**, and
// nowhere else. That is what every shell does and it is not merely
// convention: a job that exits mid-command would otherwise interleave
// `[1]+ Done` into the output of whatever is running, and one that
// exits while the user is halfway through typing would land in the
// middle of the line. A prompt is the one moment the screen is the
// shell's -- and the front end is the only thing that knows when one is
// about to happen, which is why this is not called from
// tosh_run_line(): a bare Enter draws a prompt and runs no line at all.
//
// It ASKS AFTER EACH KNOWN PID rather than scanning: this is a job
// table, not a process table, and `ps` is the program that scans.
void tosh_reap_jobs(struct tosh *sh) {
    for (int id = 1; id <= tosh_jobs_cap(); id++) {
        struct tosh_job *job = tosh_jobs_get(id);
        if (!job || job->id != id) continue;
        if (job->stopped) continue;   // nothing to hear from a stopped job

        // EVERY STAGE IS ASKED AFTER, so an earlier one that has
        // finished is reaped rather than left a zombie -- but only the
        // LAST one decides whether the job is over, because its status
        // is the job's.
        int code = 0, done = 0, stopped = 0;
        for (int i = 0; i < job->npid; i++) {
            int c = 0;
            int r = sys_waitpid_check(job->pid[i], &c);
            if (r != job->pid[i]) continue;
            if (SIGNAL_IS_STOP(c)) { stopped = 1; break; }
            if (i == job->npid - 1) { code = c; done = 1; }
        }
        if (!stopped && !done) continue;  // still running

        if (stopped) {
            // A BACKGROUND JOB THAT STOPPED ITSELF, which in practice
            // means it tried to read the terminal and SIGTTIN caught it.
            // Reported rather than left silently parked -- a job that
            // stopped for input and said nothing is indistinguishable
            // from one that hung.
            job->stopped = 1;
            emit(sh, "[");
            emit_int(sh, id);
            emit(sh, "]+  Stopped  ");
            emit(sh, job->cmd);
            emit(sh, "\n");
            continue;
        }

        emit(sh, "[");
        emit_int(sh, id);
        // bash's words: `Done`, `Exit N` for a job that failed, the
        // signal's name for one that was killed.
        int sig = code - SIGNAL_EXIT_BASE;
        if (sig > 0 && sig <= SIGNAL_MAX) {
            emit(sh, "]+  Killed by SIG");
            emit(sh, signal_name(sig));
            emit(sh, "  ");
        } else if (code != 0) {
            emit(sh, "]+  Exit ");
            emit_int(sh, code);
            emit(sh, "  ");
        } else {
            emit(sh, "]+  Done  ");
        }
        emit(sh, job->cmd);
        emit(sh, "\n");
        tosh_jobs_remove(id);
    }
}

// Spawns `path`, and if it is not a program HANDS IT TO A SHELL.
//
// **POSIX, not a nicety.** execve() answers ENOEXEC for a file with
// neither a `#!` nor an ELF header, and every shell responds by
// interpreting it -- which is why `./script.sh` runs everywhere without
// a shebang. This shell cannot interpret anything (no control flow), so
// it hands the file to the configured one. Only when the file EXISTS,
// so a typo still reports "not found" rather than starting a shell on
// nothing.
//
// ONE function because there are two spawn sites -- run_external() for
// a simple command and run_pipeline() for a stage -- and a fallback in
// only one of them is what shipped first: `/hw.sh` worked in a pipeline
// and not on its own.
static int spawn_or_script(const char *path, const char *const *argv, int argc,
                           struct sys_spawn_opts *o) {
    int pid = sys_spawn_opts(path, o);
    // ENOEXEC ALONE is "not a program": a binary there was no memory for is
    // not handed to a shell to read as text.
    if (pid > 0 || sys_errno() != ENOEXEC || !uaccess_ok(path)) return pid;

    const char **sh_argv = malloc((size_t)(argc + 2) * sizeof *sh_argv);
    if (!sh_argv) return -1;
    char shbuf[128];
    sh_argv[0] = tosh_script_shell(shbuf, sizeof shbuf);
    sh_argv[1] = path;
    int n = 2;
    for (int k = 1; k < argc; k++) sh_argv[n++] = argv[k];
    sh_argv[n] = 0;

    char *const *saved = o->argv;
    o->argv = (char *const *)sh_argv;
    pid = sys_spawn_opts(sh_argv[0], o);
    o->argv = saved;
    free(sh_argv);
    return pid;
}

// Does this path name a file this shell could hand to an interpreter?
// Existence only: the kernel decides whether it is executable, and
// asking twice would be a second answer to drift from the first.
//
// **EXCEPT A DIRECTORY, WHICH IS NEVER A SCRIPT.** `./bin` used to
// reach the interpreter, which opened it, failed, and reported
// `cannot open ./bin: No such file` -- a message about the wrong thing
// entirely, from a program the user never mentioned. Refusing here
// lets the spawn's own errno be the answer.
static int uaccess_ok(const char *path) {
    struct sys_stat st;
    return path && path[0] && sys_stat(path, &st) == 0 && !st.is_dir;
}

// WHICH SHELL interprets a file that is not a program -- `system.shell`,
// the same setting a terminal starts. Falls back to /bin/dash rather
// than to this shell, which has no control flow to interpret one with.
static const char *tosh_script_shell(char *buf, size_t cap) {
    if (usetting_get("system.shell", buf, cap) && buf[0] &&
        strcmp(buf, "/bin/tosh") != 0)
        return buf;
    return "/bin/dash";
}

// The command word of a stage, for deciding builtin vs external.
static int stage_is_builtin(const char *w) {
    static const char *const B[] = {
        "cd", "pwd", "help", "jobs", "fg", "bg", "exit",
        "export", "unset", "alias", "unalias", 0
    };
    if (!w) return 0;
    for (int i = 0; B[i]; i++) if (seq(w, B[i])) return 1;
    return 0;
}

// --- variables and aliases ----------------------------------------------
//
// **THE SHELL'S VARIABLES ARE ITS ENVIRONMENT.** `NAME=value` and
// `export NAME=value` both set it, and every program started afterwards
// inherits it: there is no unexported kind. POSIX keeps the two apart
// so a script's scratch variables stay out of its children; tosh runs
// no scripts (`system.shell` does), so the second table would only be a
// way for `X=1; env` to surprise someone. `$NAME` reads getenv().

// `v` in single quotes, a `'` inside as `'\''` -- what `export` and
// `alias` print, so their output can be typed back in.
static char *sh_quote(const char *v) {
    size_t n = 3;
    for (const char *p = v; *p; p++) n += *p == '\'' ? 4 : 1;
    char *q = malloc(n);
    if (!q) return 0;
    char *o = q;
    *o++ = '\'';
    for (const char *p = v; *p; p++) {
        if (*p == '\'') { memcpy(o, "'\\''", 4); o += 4; }
        else *o++ = *p;
    }
    *o++ = '\'';
    *o = '\0';
    return q;
}

static void emit_quoted(struct tosh *sh, const char *v) {
    char *q = sh_quote(v);
    emit(sh, q ? q : "''");
    free(q);
}

static int str_cmp(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static char *dup_n(const char *s, size_t n) {
    char *d = malloc(n + 1);
    if (!d) return 0;
    memcpy(d, s, n);
    d[n] = '\0';
    return d;
}

static int bi_export(struct tosh *sh, const char **argv, int argc) {
    int i = 1;
    if (i < argc && seq(argv[i], "-p")) i++;
    if (i >= argc) {
        // dash's listing, sorted: `export NAME='value'`.
        int n = 0;
        while (environ && environ[n]) n++;
        const char **v = malloc((size_t)(n ? n : 1) * sizeof *v);
        if (!v) { emit_err(sh, "export: out of memory\n"); return TOSH_ST_ERROR; }
        for (int k = 0; k < n; k++) v[k] = environ[k];
        qsort(v, (size_t)n, sizeof *v, str_cmp);
        for (int k = 0; k < n; k++) {
            const char *eq = strchr(v[k], '=');
            if (!eq) continue;
            char *name = dup_n(v[k], (size_t)(eq - v[k]));
            if (!name) continue;
            emit(sh, "export ");
            emit(sh, name);
            emit(sh, "=");
            emit_quoted(sh, eq + 1);
            emit(sh, "\n");
            free(name);
        }
        free(v);
        return 0;
    }
    int rc = 0;
    for (; i < argc; i++) {
        const char *a = argv[i];
        const char *eq = strchr(a, '=');
        int nlen = eq ? (int)(eq - a) : slen(a);
        if (!tosh_valid_name(a, nlen)) {
            emit_err(sh, "export: `");
            emit_err(sh, a);
            emit_err(sh, "': not a valid name\n");
            rc = TOSH_ST_ERROR;
            continue;
        }
        if (!eq) continue;   // set or not, it is already exported
        char *name = dup_n(a, (size_t)nlen);
        if (!name || setenv(name, eq + 1, 1) != 0) {
            emit_err(sh, "export: out of memory\n");
            rc = TOSH_ST_ERROR;
        }
        free(name);
    }
    return rc;
}

static int bi_unset(struct tosh *sh, const char **argv, int argc) {
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        if (seq(argv[i], "-v")) continue;
        if (seq(argv[i], "-f")) {
            emit_err(sh, "unset: tosh has no functions\n");
            rc = TOSH_ST_ERROR;
            continue;
        }
        if (!tosh_valid_name(argv[i], slen(argv[i]))) {
            emit_err(sh, "unset: `");
            emit_err(sh, argv[i]);
            emit_err(sh, "': not a valid name\n");
            rc = TOSH_ST_ERROR;
            continue;
        }
        unsetenv(argv[i]);   // an unset name is not an error (POSIX)
    }
    return rc;
}

// An alias name: no blank, quote, `$`, `/`, `=` or operator in it, so
// the lexer can see it whole as a word.
static int alias_name_ok(const char *s, int len) {
    if (len <= 0) return 0;
    for (int i = 0; i < len; i++)
        if (strchr(" \t\n'\"\\$/=|&;<>()`#", s[i])) return 0;
    return 1;
}

static void emit_alias(struct tosh *sh, const struct tosh_alias *a) {
    emit(sh, "alias ");
    emit(sh, a->name);
    emit(sh, "=");
    emit_quoted(sh, a->value);
    emit(sh, "\n");
}

static int bi_alias(struct tosh *sh, const char **argv, int argc) {
    if (argc < 2) {
        for (int i = 0; i < sh->nalias; i++) emit_alias(sh, &sh->aliases[i]);
        return 0;
    }
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *eq = strchr(a, '=');
        if (eq) {
            if (!alias_name_ok(a, (int)(eq - a))) {
                emit_err(sh, "alias: `");
                emit_err(sh, a);
                emit_err(sh, "': not a valid alias name\n");
                rc = TOSH_ST_ERROR;
            } else if (!tosh_alias_set(sh, a, (int)(eq - a), eq + 1)) {
                emit_err(sh, "alias: out of memory\n");
                rc = TOSH_ST_ERROR;
            }
            continue;
        }
        int found = 0;
        for (int k = 0; k < sh->nalias; k++)
            if (seq(sh->aliases[k].name, a)) { emit_alias(sh, &sh->aliases[k]); found = 1; }
        if (!found) {
            emit_err(sh, "alias: ");
            emit_err(sh, a);
            emit_err(sh, ": not found\n");
            rc = TOSH_ST_ERROR;
        }
    }
    return rc;
}

static int bi_unalias(struct tosh *sh, const char **argv, int argc) {
    if (argc < 2) {
        emit_err(sh, "unalias: usage: unalias [-a] NAME...\n");
        return TOSH_ST_SYNTAX;
    }
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        if (seq(argv[i], "-a")) { tosh_alias_clear(sh); continue; }
        if (!tosh_alias_unset(sh, argv[i])) {
            emit_err(sh, "unalias: ");
            emit_err(sh, argv[i]);
            emit_err(sh, ": not found\n");
            rc = TOSH_ST_ERROR;
        }
    }
    return rc;
}

// `NAME=value cmd`: set for `cmd` only, and put back after it -- this
// shell spawns rather than forks, so the child's environment is this
// process's for the length of the spawn.
struct env_saved {
    char *name;
    char *old;   // NULL: it was unset
};

static struct env_saved *env_push(struct tosh *sh, const struct tosh_argv *assign) {
    if (!assign->n) return 0;
    struct env_saved *sv = calloc((size_t)assign->n, sizeof *sv);
    if (!sv) { emit_err(sh, "tosh: out of memory\n"); return 0; }
    for (int i = 0; i < assign->n; i++) {
        const char *a = assign->v[i];
        const char *eq = strchr(a, '=');
        sv[i].name = dup_n(a, (size_t)(eq - a));
        if (!sv[i].name) continue;
        const char *old = getenv(sv[i].name);
        sv[i].old = old ? dup_n(old, strlen(old)) : 0;
        setenv(sv[i].name, eq + 1, 1);
    }
    return sv;
}

// In reverse, so `A=1 A=2 cmd` ends where it began.
static void env_pop(struct env_saved *sv, int n) {
    if (!sv) return;
    for (int i = n - 1; i >= 0; i--) {
        if (!sv[i].name) continue;
        if (sv[i].old) setenv(sv[i].name, sv[i].old, 1);
        else unsetenv(sv[i].name);
        free(sv[i].name);
        free(sv[i].old);
    }
    free(sv);
}

// A builtin, in this process. Its output is sh->out and sh->err.
static int run_builtin(struct tosh *sh, const char **argv, int argc) {
    const char *cmd = argv[0];
    const char *arg1 = argc > 1 ? argv[1] : 0;

    if (seq(cmd, "exit")) {
        // POSIX's: N, else the last command's status. A word that is not
        // a number ends nothing -- the session staying up is the safe
        // reading of a typo.
        int code = sh->last_status;
        if (arg1) {
            char *end = 0;
            long v = strtol(arg1, &end, 10);
            if (end == arg1 || *end) {
                emit_err(sh, "exit: ");
                emit_err(sh, arg1);
                emit_err(sh, ": not a number\n");
                return TOSH_ST_ERROR;
            }
            code = (int)v;
        }
        sh->exit_requested = 1;
        sh->exit_code = code & 0xff;   // a status is a byte
        return 0;
    }
    if (seq(cmd, "cd"))      return bi_cd(sh, arg1);
    if (seq(cmd, "jobs"))    { bi_jobs(sh); return 0; }
    if (seq(cmd, "fg"))      return bi_fg(sh, arg1);
    if (seq(cmd, "bg"))      return bi_bg(sh, arg1);
    if (seq(cmd, "export"))  return bi_export(sh, argv, argc);
    if (seq(cmd, "unset"))   return bi_unset(sh, argv, argc);
    if (seq(cmd, "alias"))   return bi_alias(sh, argv, argc);
    if (seq(cmd, "unalias")) return bi_unalias(sh, argv, argc);
    if (seq(cmd, "pwd"))  {
        char *here = getcwd(0, 0);
        if (!here) {
            emit_err(sh, "pwd: ");
            emit_err(sh, sys_strerror(sys_errno()));
            emit_err(sh, "\n");
            return 1;
        }
        emit(sh, here);
        emit(sh, "\n");
        free(here);
        return 0;
    }
    if (seq(cmd, "help")) {
        // bash's `help` in this repo's --help shape (base/uargs.h):
        // sections, two columns, and where the full manual is.
        emit(sh, sh->banner ? sh->banner : "tosh -- the SaunaOS shell");
        emit(sh, "\n\n"
                 "Built-in commands:\n"
                 "  cd [DIR]        change the directory (/ when DIR is left out)\n"
                 "  pwd             print the working directory\n"
                 "  jobs            list background and stopped jobs\n"
                 "  fg [N]          bring job N to the foreground (the latest by default)\n"
                 "  bg [N]          resume stopped job N in the background\n"
                 "  export [N=V]    set a variable for this shell and what it starts; list them\n"
                 "  unset NAME      remove a variable\n"
                 "  alias [N=V]     make N stand for V as a command; list them\n"
                 "  unalias NAME    remove an alias (-a: all of them)\n"
                 "  help            show this text\n"
                 "  exit [N]        end the session, with status N (the last one's by default)\n"
                 "\n"
                 "Command lines:\n"
                 "  a | b           send a's output to b\n"
                 "  a ; b           run a, then b\n"
                 "  a && b          run b if a succeeded; a || b if it failed\n"
                 "  cmd &           run in the background; a && b & runs both there\n"
                 "  (a; b)          run in a subshell: cd and variables there stay there\n"
                 "  cmd > file      write the output to file; >> appends\n"
                 "  cmd 2> file     write the errors to file; 2>&1 sends them with the output\n"
                 "  cmd < file      read the input from file\n"
                 "  *.c  ?  [ab]    file names that match (left as typed when none do)\n"
                 "  $NAME ${NAME}   a variable; $? the last status, $$ this shell, $! the last & job\n"
                 "  $(cmd)          what cmd prints\n"
                 "  ~               your home folder\n"
                 "  \"a b\" 'a b'     one argument with a space in it; \\ escapes one character\n"
                 "  # text          a comment, to the end of the line\n"
                 "\n"
                 "Keys:\n"
                 "  Tab     complete             Ctrl-R  search history\n"
                 "  Ctrl-C  interrupt            Ctrl-Z  suspend\n"
                 "  Ctrl-D  end the session\n"
                 "\n"
                 "Lines in ~/.toshrc run when an interactive tosh starts.\n"
                 "Any other name runs a program from /bin, /usr/bin or /tests.\n"
                 "A command's full manual: doc NAME\n");
        return 0;
    }
    return 0;   // stage_is_builtin()'s list and this function are one set
}

// Says why `cmd` was not found on PATH; `err` is the search's errno.
static int report_not_found(struct tosh *sh, const char *cmd, const int map[3],
                            int found, int err) {
    struct sinks sv = sinks_push(sh, map);
    emit_err(sh, cmd);
    if (found < 0) {
        // The search was abandoned, so "not found" would be a claim
        // about the filesystem this shell is in no position to make.
        emit_err(sh, ": cannot search PATH: ");
        emit_err(sh, sys_strerror(err));
        emit_err(sh, "\n");
    } else {
        emit_err(sh, ": not found\n");
    }
    sinks_pop(sh, &sv);
    return TOSH_ST_NOTFOUND;
}

// One simple command: a builtin in this process, or a program spawned
// with `argv`, its fds where `map` says.
static int run_simple(struct tosh *sh, const char **argv, int argc, const int map[3],
                      const char *label, int background) {
    if (argc == 0) return 0;
    if (stage_is_builtin(argv[0])) {
        // **A BACKGROUNDED BUILTIN RUNS IN A SUBSHELL**, so `cd /tmp &`
        // changes nothing here -- POSIX, and every shell's answer.
        if (background) {
            int pid = subshell_fork(sh, 0, -1);
            if (pid < 0) return TOSH_ST_ERROR;
            if (pid == 0) {
                map_apply(map);
                subshell_exit(sh, run_builtin(sh, argv, argc));
            }
            job_backgrounded(sh, pid, &pid, 1, label);
            return 0;
        }
        struct sinks sv = sinks_push(sh, map);
        int code = run_builtin(sh, argv, argc);
        sinks_pop(sh, &sv);
        return code;
    }

    char *path;
    int found = upath_find_program(argv[0], &path);
    if (found <= 0) return report_not_found(sh, argv[0], map, found, sys_errno());

    // A failure prints nothing of its own: the program said what went
    // wrong, and the status waits in `$?` (bash's and dash's shape).
    int rc = run_external(sh, path, argv, argc, map, label, background);
    free(path);
    return rc;
}

// --- pipelines ---------------------------------------------------------
//
// `a | b | c`. Each stage but the last writes into a pipe the next
// stage reads, plumbed as any redirection is: through the stage's map.
// The child needs no cooperation, which is the whole reason no fork()
// is required.
//
// TWO THINGS THAT WOULD DEADLOCK IF DONE THE OBVIOUS WAY.
//
// The parent must CLOSE every pipe end once the stage holding it has
// been spawned. A pipe reports EOF when its last writer goes, and the
// shell counts as a writer -- so a forgotten close leaves the reading
// stage waiting forever for a producer that has already exited.
//
// And a BUILTIN stage runs inside this shell, synchronously. Since a
// full pipe BLOCKS its writer (api/pipe.h), a builtin producing more
// than 4 KiB before its reader exists would block the shell against a
// stage it has not spawned yet -- a deadlock with itself. So builtins
// are spawned-last: every external stage is running and draining
// before any builtin writes a byte.

// One stage: its words expanded, and the pipe ends run_pipeline() gives it.
struct tosh_stage {
    struct tosh_argv argv;     // the command and its arguments
    struct tosh_argv assign;   // the `NAME=value` words before the command
    int in_fd, out_fd;         // its pipe ends, -1 for none
    int map[3];                // its fds 0..2 ("redirection", above)
    int pid;                   // -1 = a builtin, run in pass 2
    int sub_first, sub_last;   // `( list )`: its tokens; -1 = not one
};

// Gives up this shell's copies of a stage's pipe ends and files.
static void stage_close(struct tosh_stage *s) {
    for (int k = 0; k < 3; k++) {
        int fd = s->map[k];
        if (fd <= 2) continue;
        for (int j = k; j < 3; j++) if (s->map[j] == fd) s->map[j] = j;
        if (fd != s->in_fd && fd != s->out_fd) sys_close(fd);
    }
    if (s->in_fd  >= 0) sys_close(s->in_fd);
    if (s->out_fd >= 0) sys_close(s->out_fd);
    s->in_fd = s->out_fd = -1;
}

// Points a stage's fd at `to`, closing the file it replaces unless
// another of its fds is a copy of it: `> a > b` creates both.
static void stage_point(struct tosh_stage *s, int fd, int to) {
    int old = s->map[fd];
    s->map[fd] = to;
    if (old > 2 && s->map[0] != old && s->map[1] != old && s->map[2] != old) sys_close(old);
}

static int run_pipeline(struct tosh *sh, struct tosh_stage *st, int n,
                        const char *label, int background) {
    // Stage i's output goes to a fresh pipe, whose read end becomes
    // stage i+1's input. THE FIRST STAGE HAS NO UPSTREAM, so it inherits
    // this shell's fd 0 -- the terminal this shell is reading -- and
    // THE LAST STAGE KEEPS THIS SHELL'S fd 1, which is a terminal;
    // capturing it through a pipe made `isatty(1)` false
    // for the last stage of every pipeline.
    int prev_read = -1;
    for (int i = 0; i < n; i++) {
        st[i].in_fd = prev_read;
        prev_read = -1;
        if (i < n - 1) {
            int fds[2];
            if (sys_pipe(fds) != 0) {
                emit_err(sh, "tosh: out of pipes\n");
                return TOSH_ST_ERROR;   // stages_free() closes what there is
            }
            st[i].out_fd = fds[1];
            prev_read = fds[0];
        }
        for (int k = 0; k < 3; k++) {
            if (st[i].map[k] == MAP_PIPE_IN)  st[i].map[k] = st[i].in_fd;
            if (st[i].map[k] == MAP_PIPE_OUT) st[i].map[k] = st[i].out_fd;
        }
    }

    // ONE GROUP FOR THE WHOLE PIPELINE -- the first external stage
    // leads it (PGID_NEW), every later stage joins. That is what makes
    // one Ctrl-C end `cat big | grep x | less` rather than only its last
    // stage. See job_foreground() above.
    int job_pgid = 0;
    // THE LAST STAGE'S STATUS IS THE PIPELINE'S, as in every Bourne
    // shell -- so one that never ran (not found, refused, a builtin)
    // answers its own, never 0 from a stage before it.
    int last_code = 0;

    // Pass 1: the external stages, in order -- and the FORKED ones, a
    // `( list )` and, behind `&`, a builtin, which must not change this
    // shell. A forked stage is plumbed as a program is.
    for (int i = 0; i < n; i++) {
        const char **argv = (const char **)st[i].argv.v;
        int argc = st[i].argv.n;
        int sub = st[i].sub_first >= 0;
        if (sub || (background && argc && stage_is_builtin(argv[0]))) {
            int pid = subshell_fork(sh, job_pgid, background || job_pgid > 0 ? -1 : 0);
            if (pid == 0) {
                map_apply(st[i].map);
                // EVERY OTHER PIPE END GOES: a copy held here is a writer
                // that would keep a later stage from ever seeing EOF.
                for (int k = 0; k < n; k++) stage_close(&st[k]);
                if (sub) subshell_exit(sh, run_list(sh, st[i].sub_first, st[i].sub_last));
                env_push(sh, &st[i].assign);
                subshell_exit(sh, run_builtin(sh, argv, argc));
            }
            // 0, never -1, on a failed fork: pass 2 must not run it here.
            st[i].pid = pid > 0 ? pid : 0;
            if (pid < 0 && i == n - 1) last_code = TOSH_ST_ERROR;
            if (pid > 0 && job_pgid <= 0) job_pgid = sh->subshell ? sys_getpgid(0) : pid;
            continue;
        }
        if (argc == 0 || stage_is_builtin(argv[0])) continue;

        // The stage's own `NAME=value` first, so `PATH=... cmd | x`
        // looks cmd up on that PATH, as a simple command does.
        struct env_saved *sv = env_push(sh, &st[i].assign);
        char *path;
        int found = upath_find_program(argv[0], &path);
        if (found <= 0) {
            int err = sys_errno();
            env_pop(sv, st[i].assign.n);
            int why = report_not_found(sh, argv[0], st[i].map, found, err);
            if (i == n - 1) last_code = why;
            continue; // its stage simply produces nothing
        }

        // The FIRST stage leads the group and -- unless backgrounded --
        // takes the terminal atomically with its creation
        // (SPAWN_FOREGROUND); the rest join a group already in front.
        // In a subshell every stage joins ITS group, which its parent
        // has already put in front or behind.
        int spawn_err = 0;
        st[i].pid = start_program(sh, path, argv, argc, st[i].map,
                                  sh->subshell ? 0 : job_pgid > 0 ? job_pgid : PGID_NEW,
                                  job_pgid > 0 || background || sh->subshell ? 0 : SPAWN_FOREGROUND,
                                  &spawn_err);
        env_pop(sv, st[i].assign.n);

        // **AND A FAILURE IS REPORTED.** This was silent: a spawn that
        // could not happen produced no message at all and left the job
        // with a status nothing had earned, which is how a script that
        // would not run looked like the shell ignoring the command.
        if (st[i].pid <= 0) {
            struct sinks bad = sinks_push(sh, st[i].map);
            int why = report_spawn_failure(sh, argv[0], path, spawn_err);
            sinks_pop(sh, &bad);
            if (i == n - 1) last_code = why;
        }

        // PGID_NEW names the group after the leader, which may already
        // have exited -- and getpgid() of a zombie answers nothing.
        if (st[i].pid > 0 && job_pgid <= 0)
            job_pgid = sh->subshell ? sys_getpgid(0) : st[i].pid;

        free(path);
    }

    // Every pipe end this shell still holds must go NOW, before anything
    // is waited for: each spawned stage has its own copy, and a stage
    // reading a pipe this shell still writes would never see EOF. The
    // ONE exception is a builtin's own, which this shell is about to
    // write through in pass 2 and closes right after -- all but the read
    // end, which no builtin reads and whose writer would block on it.
    for (int i = 0; i < n; i++) {
        int builtin_stage = st[i].pid == -1 && st[i].argv.n &&
                            stage_is_builtin(st[i].argv.v[0]);
        if (!builtin_stage) { stage_close(&st[i]); continue; }
        if (st[i].in_fd >= 0) {
            for (int k = 0; k < 3; k++) if (st[i].map[k] == st[i].in_fd) st[i].map[k] = k;
            sys_close(st[i].in_fd);
            st[i].in_fd = -1;
        }
    }

    // Pass 2: the builtins, LAST -- see the deadlock note above.
    for (int i = 0; i < n; i++) {
        const char **argv = (const char **)st[i].argv.v;
        int argc = st[i].argv.n;
        if (argc == 0 || !stage_is_builtin(argv[0]) || st[i].pid != -1) continue;

        struct env_saved *sv = env_push(sh, &st[i].assign);
        int code = run_simple(sh, argv, argc, st[i].map, label, 0);
        env_pop(sv, st[i].assign.n);
        if (i == n - 1) last_code = code;
        // NOW, so the next stage sees EOF: this shell was the last
        // writer of that pipe.
        stage_close(&st[i]);
    }
    // `exit | cat` ends nothing: in bash every stage of a pipeline is a
    // subshell, and leaving the session from the middle of one would be
    // a surprise that shell never springs.
    if (n > 1) sh->exit_requested = 0;

    // THE SPAWNED STAGES, in pipeline order. A stage that failed to
    // start has no pid and is skipped -- it produced nothing and there
    // is nothing to wait for.
    int *pids = malloc((size_t)n * sizeof *pids);
    if (!pids) {
        // Every stage still has to be waited for, or they stay zombies.
        for (int i = 0; i < n; i++) if (st[i].pid > 0) { int c; sys_waitpid(st[i].pid, &c); }
        job_done(sh);
        emit_err(sh, "tosh: out of memory\n");
        return TOSH_ST_ERROR;
    }
    int npid = 0;
    for (int i = 0; i < n; i++)
        if (st[i].pid > 0) pids[npid++] = st[i].pid;
    if (!npid) { free(pids); job_done(sh); return last_code; }

    if (background) {
        job_backgrounded(sh, job_pgid, pids, npid, label);
        free(pids);
        return 0;
    }

    // One function for the simple command, the pipeline and `fg`,
    // because all three end the same way -- see job_wait().
    int code = job_wait(sh, job_pgid, pids, npid, label);
    free(pids);
    return st[n - 1].pid > 0 ? code : last_code;
}

// --- one pipeline, from its tokens -----------------------------------------

static void stages_free(struct tosh_stage *st, int n) {
    if (!st) return;
    for (int i = 0; i < n; i++) {
        stage_close(&st[i]);
        tosh_argv_free(&st[i].argv);
        tosh_argv_free(&st[i].assign);
    }
    free(st);
}

// `NAME=value` with the value expanded as one string -- an assignment
// is never split or globbed (POSIX), `export`'s arguments included.
static int expand_assign(struct tosh *sh, const char *raw, int nlen,
                         struct tosh_argv *out) {
    struct tosh_argv v = { 0 };
    if (tosh_expand(sh, raw + nlen + 1, TOSH_X_ONE, &v) < 0) return -1;
    size_t vl = strlen(v.v[0]);
    char *a = malloc((size_t)nlen + 1 + vl + 1);
    if (!a) { tosh_argv_free(&v); emit_err(sh, "tosh: out of memory\n"); return -1; }
    memcpy(a, raw, (size_t)nlen + 1);
    memcpy(a + nlen + 1, v.v[0], vl + 1);
    tosh_argv_free(&v);
    if (!tosh_argv_push(out, a)) { emit_err(sh, "tosh: out of memory\n"); return -1; }
    return 0;
}

// Expands tokens [first, last) into stages and opens their redirections,
// LEFT TO RIGHT, which is observable: `cat < missing > out` must not
// create `out` for a command that never runs. Returns the stage count or
// -1 after saying why.
// The token after the one at `i`, stepping over a whole `( ... )` --
// so every scan for an operator below sees only its own level.
// tosh_check_syntax() has made sure each `(` is closed.
static int next_tok(const struct tosh *sh, int i) {
    if (sh->toks[i].kind != T_LPAREN) return i + 1;
    int depth = 0;
    for (; i < sh->ntok; i++) {
        if (sh->toks[i].kind == T_LPAREN) depth++;
        else if (sh->toks[i].kind == T_RPAREN && --depth == 0) return i + 1;
    }
    return i;
}

// The first `a` or `b` in [i, last) outside any group, else `last`.
static int find_op(const struct tosh *sh, int i, int last, int a, int b) {
    for (; i < last; i = next_tok(sh, i))
        if (sh->toks[i].kind == a || sh->toks[i].kind == b) return i;
    return last;
}

static int prepare(struct tosh *sh, int first, int last, struct tosh_stage **out) {
    int n = 1;
    for (int i = first; i < last; i = next_tok(sh, i)) if (sh->toks[i].kind == T_PIPE) n++;
    struct tosh_stage *st = calloc((size_t)n, sizeof *st);
    if (!st) { emit_err(sh, "tosh: out of memory\n"); return -1; }
    for (int k = 0; k < n; k++) {
        st[k].in_fd = st[k].out_fd = st[k].pid = -1;
        st[k].sub_first = st[k].sub_last = -1;
        st[k].map[0] = k > 0 ? MAP_PIPE_IN : 0;
        st[k].map[1] = k < n - 1 ? MAP_PIPE_OUT : 1;
        st[k].map[2] = 2;
    }

    int k = 0;
    for (int i = first; i < last; i++) {
        struct tosh_tok *t = &sh->toks[i];
        if (t->kind == T_PIPE) { k++; continue; }
        if (t->kind == T_LPAREN) {
            // Its words are expanded when the subshell runs them, not now.
            st[k].sub_first = i + 1;
            i = next_tok(sh, i) - 1;      // at the `)`
            st[k].sub_last = i;
            continue;
        }
        if (t->kind == T_DUP) {   // its word is a digit, 0..2 (tosh_check_syntax)
            stage_point(&st[k], t->fd, st[k].map[sh->toks[++i].raw[0] - '0']);
            continue;
        }
        if (tosh_is_redir(t->kind)) {
            // The file is ONE word, expanded but never split or globbed.
            struct tosh_argv f = { 0 };
            sh->subst_via = sh->toks[++i].via;
            if (tosh_expand(sh, sh->toks[i].raw, TOSH_X_ONE, &f) < 0) goto fail;
            const char *path = f.v[0];
            int fd;
            if (t->kind == T_IN) {
                fd = sys_open(path, 0);
                if (fd < 0) { emit_err(sh, "tosh: cannot read "); emit_err(sh, path); emit_err(sh, "\n"); }
            } else {
                // `>` truncates and writes from the start; `>>` appends.
                // Both flags are REQUIRED to say so: a write used to append
                // unconditionally, and SYS_LSEEK gave the fd's position a
                // meaning for writes that made that silence wrong.
                fd = sys_open(path, SYS_O_WRITE | SYS_O_CREAT |
                                    (t->kind == T_OUT ? SYS_O_TRUNC : SYS_O_APPEND));
                if (fd < 0) { emit_err(sh, "tosh: cannot write "); emit_err(sh, path); emit_err(sh, "\n"); }
            }
            tosh_argv_free(&f);
            if (fd < 0) goto fail;
            stage_point(&st[k], t->fd, fd);
            continue;
        }
        sh->subst_via = t->via;
        int al = tosh_assign_len(t->raw);
        struct tosh_stage *s = &st[k];
        int rc;
        if (al && s->argv.n == 0)
            rc = expand_assign(sh, t->raw, al, &s->assign);
        else if (al && seq(s->argv.v[0], "export"))
            rc = expand_assign(sh, t->raw, al, &s->argv);
        else
            rc = tosh_expand(sh, t->raw, TOSH_X_FIELDS, &s->argv);
        if (rc < 0) goto fail;
    }
    *out = st;
    return n;
fail:
    stages_free(st, n);
    return -1;
}

// Runs tokens [first, last) as one pipeline and answers its status --
// a shell status, 0..255.
static int run_tokens(struct tosh *sh, int first, int last, const char *label,
                      int background) {
    struct tosh_stage *st = 0;
    sh->subst_status = -1;
    int nst = prepare(sh, first, last, &st);
    // Nothing runs -- `cat < missing` must not execute `cat` against the
    // console -- and whatever was opened is closed.
    if (nst < 0) return sh->subst_status == TOSH_INTERRUPTED ? TOSH_INTERRUPTED : TOSH_ST_SYNTAX;

    int code = 0;
    if (nst > 1 || st[0].sub_first >= 0) {
        code = run_pipeline(sh, st, nst, label, background);
    } else if (st[0].argv.n == 0) {
        // Only assignments (and redirections): they stay set, and the
        // status is the last `$( )`'s, so `x=$(cmd) || ...` works.
        if (sh->subst_status > 0) code = sh->subst_status;
        for (int i = 0; i < st[0].assign.n; i++) {
            char *a = st[0].assign.v[i];
            char *eq = strchr(a, '=');
            *eq = '\0';
            if (setenv(a, eq + 1, 1) != 0) { emit_err(sh, "tosh: out of memory\n"); code = TOSH_ST_ERROR; }
            *eq = '=';
        }
    } else {
        struct env_saved *sv = env_push(sh, &st[0].assign);
        code = run_simple(sh, (const char **)st[0].argv.v, st[0].argv.n, st[0].map,
                          label, background);
        env_pop(sv, st[0].assign.n);
    }

    announce_bg(sh);
    stages_free(st, nst);
    // A job the user stopped is 128 + its signal, bash's 148 for Ctrl-Z
    // -- the waitpid code above 255 is this kernel's, not a status.
    if (SIGNAL_IS_STOP(code)) code = 128 + (code - SIGNAL_STOP_BASE);
    else if (code < 0) code = TOSH_ST_ERROR;   // a wait that failed is no status
    return code;
}

// --- the list: `;`, `&`, `&&`, `||` ------------------------------------------

static const char *tok_text(const struct tosh_tok *t) {
    switch (t->kind) {
    case T_WORD:   return t->raw;
    case T_PIPE:   return "|";
    case T_IN:     return "<";
    case T_OUT:    return t->fd == 2 ? "2>" : ">";
    case T_APPEND: return t->fd == 2 ? "2>>" : ">>";
    case T_DUP:    return t->fd == 2 ? "2>&" : t->fd ? ">&" : "<&";
    case T_AMP:    return "&";
    case T_SEMI:   return ";";
    case T_AND:    return "&&";
    case T_LPAREN: return "(";
    case T_RPAREN: return ")";
    default:       return "||";
    }
}

// THE WHOLE LINE IS CHECKED BEFORE ANY OF IT RUNS, as bash parses before
// it executes: `echo a; | b` must not print `a` first. -1 after saying
// why.
static int syntax_near(struct tosh *sh, const struct tosh_tok *t) {
    emit_err(sh, "tosh: syntax error near `");
    emit_err(sh, tok_text(t));
    emit_err(sh, "`\n");
    return -1;
}

int tosh_check_syntax(struct tosh *sh) {
    int have_cmd = 0;      // the current command has a word, redirection or group
    int closed = 0;        // ...and it was a `( )`, so only a redirection may follow
    int depth = 0;
    const struct tosh_tok *last_op = 0;
    for (int i = 0; i < sh->ntok; i++) {
        const struct tosh_tok *t = &sh->toks[i];
        if (t->kind == T_WORD) {
            if (closed) return syntax_near(sh, t);   // `(a) b`
            have_cmd = 1;
            continue;
        }
        if (tosh_is_redir(t->kind)) {
            if (i + 1 >= sh->ntok || sh->toks[i + 1].kind != T_WORD) {
                emit_err(sh, "tosh: expected a filename after the redirect\n");
                return -1;
            }
            i++;
            const char *w = sh->toks[i].raw;
            if (t->kind == T_DUP && (w[0] < '0' || w[0] > '2' || w[1])) {
                emit_err(sh, "tosh: expected 0, 1 or 2 after `>&`, as in 2>&1\n");
                return -1;
            }
            have_cmd = 1;
            continue;
        }
        if (t->kind == T_LPAREN) {
            if (have_cmd) return syntax_near(sh, t);  // `echo (a)`
            depth++;
            last_op = t;
            continue;
        }
        if (t->kind == T_RPAREN) {
            // `( )`, `(a |)` and a stray `)` are errors; `(a;)` and
            // `(a &)` are not -- the list may end in its terminator.
            int after_list = last_op && !have_cmd &&
                             (last_op->kind == T_SEMI || last_op->kind == T_AMP);
            if (!depth || (!have_cmd && !after_list)) return syntax_near(sh, t);
            depth--;
            have_cmd = closed = 1;
            last_op = 0;
            continue;
        }
        if (!have_cmd) return syntax_near(sh, t);
        have_cmd = closed = 0;
        last_op = t;
    }
    if (depth) {
        emit_err(sh, "tosh: the line ends inside `(`\n");
        return -1;
    }
    if (!have_cmd && last_op &&
        (last_op->kind == T_PIPE || last_op->kind == T_AND || last_op->kind == T_OR)) {
        emit_err(sh, "tosh: the line ends after `");
        emit_err(sh, tok_text(last_op));
        emit_err(sh, "`\n");
        return -1;
    }
    return 0;
}

// What `jobs` lists a job as: its tokens as typed, then `&` if it is one.
static char *make_label(const struct tosh *sh, int first, int last, int background) {
    size_t n = 3;
    for (int i = first; i < last; i++) n += strlen(tok_text(&sh->toks[i])) + 1;
    char *l = malloc(n);
    if (!l) return 0;
    size_t o = 0;
    for (int i = first; i < last; i++) {
        const char *w = tok_text(&sh->toks[i]);
        if (o && sh->toks[i - 1].kind != T_DUP) l[o++] = ' ';
        memcpy(l + o, w, strlen(w));
        o += strlen(w);
    }
    if (background) { memcpy(l + o, " &", 2); o += 2; }
    l[o] = '\0';
    return l;
}

// One `a && b || c`, tokens [first, last). Each pipeline sets `$?`, and
// the next runs or not on it -- left to right, so `false && x || y`
// runs y.
static int run_and_or(struct tosh *sh, int first, int last, int background) {
    int code = sh->last_status;
    int op = 0;   // the operator before this pipeline, 0 for the first
    int start = first;
    while (start < last) {
        int end = start;
        end = find_op(sh, start, last, T_AND, T_OR);
        int run = op == 0 || (op == T_AND && code == 0) || (op == T_OR && code != 0);
        if (run) {
            char *label = make_label(sh, start, end, background);
            code = run_tokens(sh, start, end, label ? label : "", background);
            free(label);
            sh->last_status = code;
            // **Ctrl-C ENDS THE WHOLE LINE**, not just the job it hit, as
            // in bash: `sleep 9; rm x` interrupted must not go on to rm.
            if (code == TOSH_INTERRUPTED || sh->exit_requested) return code;
        }
        if (end >= last) break;
        op = sh->toks[end].kind;
        start = end + 1;
    }
    return code;
}

// `a && b &`: the whole and-or list in ONE background subshell -- POSIX,
// and the only reading in which `&` means what it says. One job, so
// `fg` and Ctrl-Z move all of it.
//
// So is a command with a `$( )` in it: `echo $(sleep 9) &` must give the
// prompt back, and expanding is this shell's work.
static int run_background_list(struct tosh *sh, int first, int last) {
    int async_nojc = sh->subshell;
    int pid = subshell_fork(sh, 0, -1);
    if (pid < 0) return TOSH_ST_ERROR;
    if (pid == 0) {
        if (async_nojc) async_nojc_begin(sh, 0);
        subshell_exit(sh, run_and_or(sh, first, last, 0));
    }
    char *label = make_label(sh, first, last, 1);
    job_backgrounded(sh, pid, &pid, 1, label ? label : "");
    announce_bg(sh);
    free(label);
    return 0;
}

// `a | b &` INSIDE A SUBSHELL is spawned from the subshell itself, as bash
// does, so `$!` is the last stage and not a tosh waiting on it. Only an
// and-or list still needs a forked copy (run_background_list). Its status
// is 0, POSIX's for an asynchronous list, even when a stage was not found.
static int run_async_nojc(struct tosh *sh, int first, int last) {
    struct async_saved sv = async_nojc_begin(sh, 1);
    int code = run_and_or(sh, first, last, 1);
    async_nojc_end(sh, &sv);
    if (code == TOSH_INTERRUPTED) return code;
    sh->last_status = 0;
    return 0;
}

// Has [first, last) a `$( )` to run? One in single quotes counts too: the
// answer only picks who does the expanding.
static int has_subst(const struct tosh *sh, int first, int last) {
    for (int i = first; i < last; i++)
        if (sh->toks[i].raw && strstr(sh->toks[i].raw, "$(")) return 1;
    return 0;
}

// Tokens [first, last) as a list: and-or lists joined by `;` and `&`.
// The whole line, or what a subshell runs.
static int run_list(struct tosh *sh, int first, int last) {
    // EVERY LINE SETS `$?`, a builtin's too, as POSIX has it -- an empty
    // one leaves it alone.
    int code = sh->last_status;
    int i = first;
    while (i < last && !sh->exit_requested) {
        int end = find_op(sh, i, last, T_SEMI, T_AMP);
        int background = end < last && sh->toks[end].kind == T_AMP;
        if (end > i) {
            if (background && (find_op(sh, i, end, T_AND, T_OR) < end || has_subst(sh, i, end))) {
                code = run_background_list(sh, i, end);
                sh->last_status = code;
            } else if (background && sh->subshell) {
                code = run_async_nojc(sh, i, end);
            } else {
                code = run_and_or(sh, i, end, background);
            }
        }
        if (code == TOSH_INTERRUPTED) break;
        i = end + 1;
    }
    return code;
}

// In a subshell: forgets the aliases a word's `via` lists.
static void alias_drop(struct tosh *sh, const char *via) {
    for (const char *e; via && (e = strchr(via, ' ')); via = e + 1) {
        char *name = dup_n(via, (size_t)(e - via));
        if (name) tosh_alias_unset(sh, name);
        free(name);
    }
}

// A FORK, like `( list )`: the line may `cd` or `exit` and this shell
// must not. It is a job of its own while it runs, in front of the
// terminal, or Ctrl-C would reach nobody -- and it ignores Ctrl-Z, since
// a stopped one would leave this shell reading its pipe with no prompt.
int tosh_capture(struct tosh *sh, const char *line, char **out, size_t *len) {
    int fds[2];
    *out = 0;
    *len = 0;
    if (sys_pipe(fds) != 0) { emit_err(sh, "tosh: out of pipes\n"); return -1; }
    int job = !sh->subshell;
    int pid = subshell_fork(sh, 0, 0);
    if (pid < 0) { sys_close(fds[0]); sys_close(fds[1]); return -1; }
    if (pid == 0) {
        sys_dup2(fds[1], 1);
        sys_close(fds[0]);
        sys_close(fds[1]);
        struct k_sigaction ign = { .handler = SIG_IGN };
        if (job) sys_sigaction(SIGTSTP, &ign, 0);
        alias_drop(sh, sh->subst_via);
        subshell_exit(sh, tosh_run_line(sh, line));
    }
    sys_close(fds[1]);
    size_t cap = 0;
    int oom = 0;
    for (;;) {
        if (*len == cap) {
            char *b = realloc(*out, cap ? cap * 2 : 4096);
            if (!b) { oom = 1; break; }
            *out = b;
            cap = cap ? cap * 2 : 4096;
        }
        ssize_t n = read(fds[0], *out + *len, cap - *len);
        if (n < 0 && errno == EINTR) continue;   // SIGCHLD, at an interactive shell
        if (n <= 0) break;
        *len += (size_t)n;
    }
    sys_close(fds[0]);
    int code = -1;
    sys_waitpid(pid, &code);
    job_done(sh);
    if (job) report_signal(sh, code);
    if (oom) {
        emit_err(sh, "tosh: out of memory\n");
        free(*out);
        *out = 0;
        return -1;
    }
    return code < 0 ? TOSH_ST_ERROR : code;
}

int tosh_run_line(struct tosh *sh, const char *line) {
    if (tosh_lex(sh, line) < 0 || tosh_check_syntax(sh) < 0) {
        tosh_toks_free(sh);
        sh->last_status = TOSH_ST_SYNTAX;
        return TOSH_ST_SYNTAX;
    }
    int code = run_list(sh, 0, sh->ntok);
    tosh_toks_free(sh);
    return code;
}

int tosh_source(struct tosh *sh, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char *line = 0;
    size_t cap = 0;
    ssize_t n;
    while (!sh->exit_requested && (n = getline(&line, &cap, f)) >= 0) {
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (n) tosh_run_line(sh, line);
    }
    free(line);
    fclose(f);
    return 0;
}
