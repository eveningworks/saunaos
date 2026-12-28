// tosh's processes: starting a program or a copy of the shell, pipelines,
// `$( )`, and job control -- waiting for them, Ctrl-C and Ctrl-Z.
#include "base/tosh_internal.h"
#include "base/tosh_jobs.h"
#include "base/ugrow.h"
#include "base/upath.h"
#include "kappend.h"
#include "rt/sys.h"
#include <errno.h>
#include <fcntl.h>
#include <ksignal.h>  // signal_name() -- one table, shared with the kernel
#include <paths.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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
//
// The window nobody can close: between the spawn returning and the
// tcsetpgrp below, a Ctrl-C signals the SHELL's group instead. POSIX has
// the same gap for the same reason and closes it no better; the shell
// ignoring SIGINT is what makes it harmless rather than fatal.
// A SUBSHELL NEVER MOVES THE TERMINAL: its jobs are in its own group,
// which its parent put in front (or did not) as one job.
void tosh_job_foreground(struct tosh *sh, int pgid) {
    if (pgid > 0 && tosh_jobctl(sh)) sys_tcsetpgrp(0, pgid);
}

// Put this shell's own group back in front, which is what tells the
// kernel there is no job running -- and so restores Ctrl-C's other
// meaning, abandoning the line being typed.
static void job_done(struct tosh *sh) {
    if (!tosh_jobctl(sh)) return;
    int mine = getpgid(0);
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
    if (sh->script) {      // its output is somebody's data
        if (sig != SIGINT) tosh_say(sh, "killed by SIG", signal_name(sig));
        return;
    }
    tosh_notice(sh, sig == SIGINT ? "^C\n" : "\n");
    if (sig != SIGINT) {
        tosh_notice(sh, "killed by SIG");
        tosh_notice(sh, signal_name(sig));
        tosh_notice(sh, "\n");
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
        tosh_notice(sh, "\ntosh: out of memory for a job -- group ");
        tosh_notice_int(sh, pgid);
        tosh_notice(sh, " is stopped and untracked (kill -CONT -");
        tosh_notice_int(sh, pgid);
        tosh_notice(sh, ")\n");
        return;
    }
    tosh_notice(sh, "\n[");
    tosh_notice_int(sh, id);
    tosh_notice(sh, "]+  Stopped  ");
    tosh_notice(sh, label);
    tosh_notice(sh, "\n");
}

// Waits for a foreground job, hands the terminal back, and reports.
// Returns the child's status -- which may be a STOP, so a caller must
// not assume the job is over.
//
// ONE FUNCTION FOR THE SIMPLE COMMAND, THE PIPELINE AND `fg`, because
// all three end the same way and the ending is the part with the traps
// in it: put this shell's group back in front, then decide whether what
// came back was a death, a suspension or an ordinary exit.
int tosh_job_wait_fg(struct tosh *sh, int pgid, const int *pids, int npid,
                     const char *label) {
    int code = -1;
    // **A SUBSHELL WAITS THROUGH A STOP.** Ctrl-Z, and SIGTTIN for a
    // background read, stop its whole group, itself included, so it is
    // its PARENT that sees the job stop and `fg` that resumes all of it;
    // a subshell reporting the stop too would put the job in a table
    // nobody can reach. **AND IT REPORTS NO SIGNAL**: a status here is
    // one int, so a subshell exiting with its job's 139 reads to the
    // parent as a SIGSEGV of its own, which the parent then says. A
    // script waits the same way, and does say.
    if (!tosh_jobctl(sh)) {
        for (int i = 0; i < npid; i++) {
            if (pids[i] <= 0) continue;
            int c = -1;
            sys_waitpid(pids[i], &c);
            code = c;
        }
        if (!sh->subshell) report_signal(sh, code);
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
        // Out of any loop with it, as in bash: the next turn of `while
        // true; do sleep 1; done` would only start another.
        if (sh->loops && !sh->unwind) { sh->unwind = TOSH_U_BREAK; sh->unwind_n = sh->loops; }
        return code;
    }
    report_signal(sh, code);
    // **Ctrl-C ENDS THE WHOLE LINE**, not just the job it hit, as in bash:
    // `sleep 9; rm x` interrupted must not go on to rm.
    if (code == TOSH_INTERRUPTED) { sh->unwind = TOSH_U_LINE; sh->last_status = code; }
    return code;
}

// Announce a job that has just been put in the background: `[1] 4`,
// the id and the pid, which is what every shell prints and what makes
// `kill` and `fg` both possible from what is on screen. A script and a
// subshell keep the job -- `wait` wants its status -- and say nothing.
static void job_backgrounded(struct tosh *sh, int pgid, const int *pids,
                             int npid, const char *label) {
    sh->last_bg_pid = pids[npid - 1];   // `$!`, the last stage
    if (!tosh_jobctl(sh)) tosh_jobs_poll();   // no prompt will reap them
    tosh_jobs_forget(pids[npid - 1]);
    int id = tosh_jobs_add(pgid, pids, npid, label, 0);
    char b[64];
    struct k_text t;
    K_TEXT_OVER(&t, b);
    if (!id) k_append(&t, "tosh: out of memory for a job -- %d is running untracked\n", pids[npid - 1]);
    else k_append(&t, "[%d] %d\n", id, pids[npid - 1]);
    if (!id || tosh_jobctl(sh)) tosh_notice(sh, b);
}

// --- subshells ---------------------------------------------------------
//
// `( list )`, `$( )`, `a && b &` and a pipeline's builtins, functions and
// loops run in a FORKED copy of this shell, as POSIX has it: the copy
// already has the tree, the functions and the variables, and whatever it
// changes -- `cd`, `export`, `exit` -- goes with it when it exits.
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

// 0 in the child, the child's pid in the parent, -1 after saying why.
// `pgid` is the job's group to join, 0 to lead a new one. `tty_fd` is
// the terminal to put that group in front of, -1 for none. The caller
// gives the child its descriptors (tosh_io_apply()).
static int subshell_fork(struct tosh *sh, int pgid, int tty_fd, int keep_jobs) {
    int pid = fork();
    if (pid < 0) {
        tosh_say(sh, "cannot start a subshell: ", strerror(errno));
        return -1;
    }
    int jobctl = tosh_jobctl(sh);
    if (pid == 0) {
        if (jobctl) {
            setpgid(0, pgid > 0 ? pgid : PGID_SELF);
            if (tty_fd >= 0) sys_tcsetpgrp(tty_fd, getpgid(0));
        }
        sh->subshell = 1;
        // What the interactive shell ignores or catches, a subshell
        // leaves at the default, so Ctrl-C ends it along with its job.
        // A signal ignored for any other reason stays ignored -- `&`
        // below a subshell is one.
        for (int s = 1; s < 32; s++)
            if (sh->spawn_sigdefault & (1u << s)) signal(s, SIG_DFL);
        sh->spawn_sigdefault = 0;
        if (jobctl) {
            signal(SIGCHLD, SIG_DFL);
            signal(SIGWINCH, SIG_DFL);
        }
        tosh_traps_forked(sh);
        if (!keep_jobs) tosh_jobs_clear();
        // ITS OUTPUT IS ITS fd 1: a front end's sink -- a capture buffer
        // -- lives in the parent's memory, not in this copy's.
        sh->out = tosh_fd_sink;
        sh->ctx = (void *)(long)1;
        sh->err = tosh_fd_sink;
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
    code = tosh_finish(sh, code);
    _exit(code < 0 ? TOSH_ST_ERROR : code & 0xff);
}

// --- starting a program ------------------------------------------------------

// WHY IT DID NOT START, IN WORDS SOMEBODY CAN ACT ON, and the STATUS to
// exit with: 127 for a command that is not there, 126 for one that is
// and will not run, as in every Bourne descendant. A word containing a
// `/` skips the PATH search, so `./typo` is found missing only here.
static int start_failed(struct tosh *sh, const char *what, const char *path, int err) {
    // A DIRECTORY EXISTS, SO "not found" WOULD BE A LIE: the kernel
    // answers ENOENT for one because there is no program there.
    struct stat st;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        tosh_complain(sh, what, "is a directory");
        return TOSH_ST_NOEXEC;
    }
    if (err == ENOENT) {
        tosh_complain(sh, what, "not found");
        return TOSH_ST_NOTFOUND;
    }
    tosh_complain(sh, what, "cannot execute -- ", strerror(err));
    return TOSH_ST_NOEXEC;
}

// Is `path` a file for a shell to read, now that it is no program?
//
// **POSIX, not a nicety.** execve() answers ENOEXEC for a file with
// neither a `#!` nor an ELF header, and every shell responds by
// interpreting it -- itself, bash and dash alike -- which is why
// `./script.sh` runs everywhere without a shebang. ENOEXEC ALONE: a
// binary there was no memory for is not to be read as text.
static int is_script(const char *path, int err) {
    struct stat st;
    return err == ENOEXEC && stat(path, &st) == 0 && !S_ISDIR(st.st_mode);
}

static char **script_argv(const char *path, char **argv, int argc) {
    char **v = malloc((size_t)(argc + 2) * sizeof *v);
    if (!v) return 0;
    v[0] = "/bin/tosh";
    v[1] = (char *)path;
    for (int i = 1; i <= argc; i++) v[i + 1] = argv[i];   // its NULL too
    return v;
}

// Becomes `path`. Returns only on failure: the status, after saying why.
int tosh_become(struct tosh *sh, const char *path, char **argv, int argc) {
    tosh_io_apply(sh, sh->io);
    for (int s = 1; s < 32; s++)
        if (sh->spawn_sigdefault & (1u << s)) signal(s, SIG_DFL);
    execve(path, argv, environ);
    int err = errno;
    char **v = is_script(path, err) ? script_argv(path, argv, argc) : 0;
    if (v) { execve(v[0], v, environ); free(v); }
    return start_failed(sh, argv[0], path, err);
}

int tosh_exec(struct tosh *sh, char **argv, int argc) {
    char *path;
    int found = tosh_find_program(sh, argv[0], &path);
    if (found <= 0) {
        tosh_complain(sh, argv[0], found < 0 ? strerror(errno) : "not found");
        return TOSH_ST_NOTFOUND;
    }
    // Asked before anything is moved: at a prompt a typo must leave the
    // shell as it was.
    struct stat st;
    int err = stat(path, &st) != 0 || S_ISDIR(st.st_mode) ? ENOENT : access(path, X_OK) != 0 ? EACCES : 0;
    if (err) {
        int why = start_failed(sh, argv[0], path, err);
        free(path);
        return why;
    }
    int code = tosh_become(sh, path, argv, argc);
    free(path);
    sh->exit_requested = 1;       // its descriptors have moved: there is no going back
    sh->exit_code = code;
    return code;
}

// Can a spawn give the child what sh->io says? It carries descriptors 0,
// 1 and 2 and no others, and has no way to say "closed".
static int io_spawns(const struct tosh *sh) {
    for (int k = 0; k < 3; k++) if (sh->io[k] < 0) return 0;
    for (int k = 3; k < 10; k++) if (sh->io[k] >= 0) return 0;
    return 1;
}

// Starts `path` with the descriptors sh->io says: its pid, or 0 with the
// status in `*code` after saying why. `pgid`: the job's group so far, 0
// for its first process, which takes the terminal unless `background`.
//
// A SPAWN, where one can do it: SPAWN_FOREGROUND hands the terminal over
// with the child's creation, so its first read cannot beat the hand-over
// and stop it on SIGTTIN (abi/syscall_abi.h).
static int start_program(struct tosh *sh, const char *path, char **argv, int argc,
                         int pgid, int background, int *code) {
    int jc = tosh_jobctl(sh);
    if (!io_spawns(sh)) {
        int pid = subshell_fork(sh, pgid, background || pgid > 0 ? -1 : 0, 0);
        if (pid == 0) _exit(tosh_become(sh, path, argv, argc));
        if (pid < 0) *code = TOSH_ST_ERROR;
        return pid > 0 ? pid : 0;
    }
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv; // the VECTOR, so a quoted word stays one
    o.env = environ;
    o.pgid = !jc ? 0 : pgid > 0 ? pgid : PGID_NEW;
    o.flags = !jc || background || pgid > 0 ? 0 : SPAWN_FOREGROUND;
    o.sigdefault = sh->spawn_sigdefault;
    // The spawn takes fd 0 and fd 2 by number; fd 1 it takes only as a
    // pipe or a socket, so this process's own is moved around the call.
    const int *io = sh->io;
    int saved = -1;
    if (io[1] != 1) { saved = dup(1); dup2(io[1], 1); }
    // `2>&1 >f`: the errors go to fd 1 as it was, which is now `saved`.
    if (io[0] != 0) o.stdin_fd  = io[0] == 1 && saved >= 0 ? saved : io[0];
    if (io[2] != 2) o.stderr_fd = io[2] == 1 && saved >= 0 ? saved : io[2];
    int pid = sys_spawn_opts(path, &o), err = errno;
    char **v = pid <= 0 && is_script(path, err) ? script_argv(path, argv, argc) : 0;
    if (v) {
        o.argv = v;
        pid = sys_spawn_opts(v[0], &o);
        err = errno;
        free(v);
    }
    if (saved >= 0) { dup2(saved, 1); close(saved); }
    if (pid > 0) return pid;
    *code = start_failed(sh, argv[0], path, err);
    return 0;
}

// $PATH's folders first, then the ones every program here is looked for
// in (upath.h) -- so a script's PATH works, and none can lose /bin.
int tosh_find_program(struct tosh *sh, const char *name, char **out) {
    const char *path = tosh_var_get(sh, "PATH");
    *out = 0;
    if (path && !strchr(name, '/') && *name && strcmp(path, _PATH_DEFPATH) != 0) {
        for (const char *p = path, *e; ; p = e + 1) {
            e = p + strcspn(p, ":");
            char *dir = tosh_dup_n(p, (size_t)(e - p));
            char *full = dir ? upath_join(*dir ? dir : ".", name) : 0;
            free(dir);
            if (!full) return -1;
            struct stat st;
            if (stat(full, &st) == 0 && S_ISREG(st.st_mode) && access(full, X_OK) == 0) {
                *out = full;
                return 1;
            }
            free(full);
            if (!*e) break;
        }
    }
    return upath_find_program(name, out);
}

// PATH's answer, or 0 with the status after saying why there is none.
static char *find_or_say(struct tosh *sh, const char *name, int *code) {
    char *path;
    int found = tosh_find_program(sh, name, &path);
    if (found > 0) return path;
    // An abandoned search is no claim about what is there.
    if (found < 0) tosh_complain(sh, name, "cannot search PATH: ", strerror(errno));
    else tosh_complain(sh, name, "not found");
    *code = TOSH_ST_NOTFOUND;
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
void tosh_reap_jobs(struct tosh *sh) {
    for (int id = 1; id <= tosh_jobs_cap(); id++) {
        struct tosh_job *job = tosh_jobs_get(id);
        if (!job || job->id != id || job->stopped) continue;
        tosh_job_check(job);
        if (!job->stopped && !job->done) continue;   // still running
        char b[48];
        struct k_text t;
        K_TEXT_OVER(&t, b);
        // bash's words: `Done`, `Exit N` for a job that failed, the
        // signal's name for one that was killed. A BACKGROUND JOB THAT
        // STOPPED ITSELF tried to read the terminal and SIGTTIN caught it;
        // said, or it is indistinguishable from one that hung.
        int sig = job->status - SIGNAL_EXIT_BASE;
        if (job->stopped) k_append(&t, "[%d]+  Stopped  ", id);
        else if (sig > 0 && sig <= SIGNAL_MAX) k_append(&t, "[%d]+  Killed by SIG%s  ", id, signal_name(sig));
        else if (job->status) k_append(&t, "[%d]+  Exit %d  ", id, job->status);
        else k_append(&t, "[%d]+  Done  ", id);
        tosh_notice(sh, b);
        tosh_notice(sh, job->cmd);
        tosh_notice(sh, "\n");
        if (job->done) tosh_jobs_remove(id);
    }
}

// One program in the foreground, found on PATH: its status.
int tosh_run_external(struct tosh *sh, const struct tosh_node *n, struct tosh_argv *av) {
    int code = TOSH_ST_ERROR;
    char *path = find_or_say(sh, av->v[0], &code);
    if (!path) return code;
    // Forked for this one command: become it, so `$!` is the program and
    // not a shell waiting on it.
    if (sh->tail && !tosh_trap(sh, 0)) _exit(tosh_become(sh, path, av->v, av->n));
    int pid = start_program(sh, path, av->v, av->n, 0, 0, &code);
    free(path);
    if (!pid) return code;
    char *label = tosh_node_text(n, 0);
    code = tosh_job_wait_fg(sh, pid, &pid, 1, label ? label : "");
    free(label);
    return code;
}

// --- pipelines ---------------------------------------------------------
//
// `a | b | c`, and everything else that runs beside this shell: `( list )`
// is a pipeline of one, `x &` one nobody waits for. Each stage's pipe
// ends are put in sh->io while it is started, then its own redirections
// go on top.
//
// **THE PARENT CLOSES EVERY PIPE END ONCE THE STAGE HOLDING IT IS
// STARTED.** A pipe ends when its last writer goes, and the shell counts
// as one -- a forgotten close leaves the reader waiting for ever.
//
// A stage that is a program is SPAWNED, from here; any other is a fork --
// a builtin too, so `cd / | cat` changes nothing, and a `$( )` in a
// stage's words runs beside the others and not before them.

// A stage this process can expand and spawn without its being noticed: a
// program, with nothing in its words but plain variables.
static int spawns(struct tosh *sh, const struct tosh_node *n, struct tosh_argv *av) {
    if (n->kind != N_SIMPLE || n->nword == n->nassign) return 0;
    for (int i = 0; i < n->nword; i++) if (n->words[i]->spans) return 0;
    for (const struct tosh_redir *r = n->redirs; r; r = r->next)
        if (r->kind == R_HERE || r->word->spans) return 0;
    int magic = strpbrk(n->words[n->nassign]->text, "$*?[~") != 0;
    if (!magic) {      // asked before expanding, which may print an error
        char *name = tosh_expand_one(sh, n->words[n->nassign], 0, TOSH_X_ONE);
        int ours = !name || tosh_fn_get(sh, name) || tosh_builtin_get(name);
        free(name);
        if (ours) return 0;
    }
    if (magic || (sh->opts & (TOSH_O_NOUNSET | TOSH_O_XTRACE))) return 0;
    for (int i = n->nassign; i < n->nword; i++)
        if (tosh_expand(sh, n->words[i], TOSH_X_FIELDS, av) < 0) return 0;
    return av->n > 0;
}

// A stage in the child forked for it, which nothing comes back to.
//
// **ITS REDIRECTIONS ARE MADE REAL**, not only noted in the map: in
// `x=$( (sleep 9) >/dev/null & )` this child's own fd 1 is the pipe the
// parent reads, and kept open it holds the `$( )` up for the nine seconds.
static int run_here(struct tosh *sh, const struct tosh_node *n, int tested) {
    if (n->kind == N_SIMPLE) {
        sh->tail = 1;
        return tosh_eval(sh, n, tested);
    }
    struct tosh_redirs r;
    if (n->redirs && tosh_redirs_apply(sh, n->redirs, &r) <= 0) return TOSH_ST_SYNTAX;
    if (n->redirs) tosh_io_apply(sh, sh->io);
    if (n->kind == N_SUBSHELL) return tosh_eval(sh, n->a, tested);
    struct tosh_node bare = *n;
    bare.redirs = 0;
    return tosh_eval(sh, &bare, tested);
}

// `jobs | cat`, `$(jobs -p)`: the copy is to list its parent's -- which
// asks after them first, since the copy cannot.
static int lists_jobs(const struct tosh_node *n) {
    if (n->kind != N_SIMPLE || !n->nword || strcmp(n->words[0]->text, "jobs") != 0) return 0;
    tosh_jobs_poll();
    return 1;
}

// Starts one stage: its pid, or 0 with its status in `*code`.
static int start_stage(struct tosh *sh, const struct tosh_node *n, int pgid,
                       int background, int tested, int *code) {
    int quiet = background && !tosh_jobctl(sh);
    struct tosh_argv av = { 0 };
    int pid = 0;
    if (spawns(sh, n, &av)) {
        struct tosh_redirs r;
        struct tosh_local *mark = tosh_locals_mark(sh);
        *code = TOSH_ST_SYNTAX;
        if (tosh_redirs_apply(sh, n->redirs, &r) > 0) {
            int ok = 1;
            // Its own NAME=value first, so `PATH=... cmd` looks there.
            for (int i = 0; i < n->nassign && ok; i++)
                ok = tosh_assign_word(sh, n->words[i], TOSH_V_EXPORT, 1);
            char *path = ok ? find_or_say(sh, av.v[0], code) : 0;
            if (path) pid = start_program(sh, path, av.v, av.n, pgid, background, code);
            free(path);
            tosh_locals_pop(sh, mark);
            tosh_redirs_undo(sh, &r);
        }
        tosh_argv_free(&av);
        return pid;
    }
    tosh_argv_free(&av);
    pid = subshell_fork(sh, pgid, background || pgid > 0 ? -1 : 0, lists_jobs(n));
    if (pid == 0) {
        if (quiet) tosh_signal(SIGINT, 1);     // a trap on it went back to the default
        tosh_io_apply(sh, sh->io);
        sh->frames = 0;
        subshell_exit(sh, run_here(sh, n, tested));
    }
    if (pid < 0) *code = TOSH_ST_ERROR;
    return pid > 0 ? pid : 0;
}

// Runs `first` and, for a pipeline, the nodes after it.
int tosh_run_pipeline(struct tosh *sh, const struct tosh_node *first, int chained,
                        const struct tosh_node *whole, int background, int tested) {
    int n = 1, jc = tosh_jobctl(sh);
    if (chained) for (const struct tosh_node *s = first; s->next; s = s->next) n++;
    int *pids = malloc((size_t)n * sizeof *pids);
    char *label = tosh_node_text(whole, background);
    if (!pids || !label) {
        free(pids);
        free(label);
        tosh_say(sh, "out of memory");
        return TOSH_ST_ERROR;
    }
    // **AN `&` WITH JOB CONTROL OFF** stays in this shell's group, which
    // may be in front of the terminal, so POSIX has it ignore SIGINT and
    // read /dev/null, or Ctrl-C would end it with the foreground job and
    // it would take the keys. Ignoring is enough: spawns and forks pass an
    // ignored signal on. A `<` on the command still wins, applied after.
    int quiet = background && !jc, null = -1;
    struct sigaction intr, ign;
    if (quiet) {
        memset(&ign, 0, sizeof ign);
        ign.sa_handler = SIG_IGN;
        sigaction(SIGINT, &ign, &intr);
        null = tosh_own(sh, open("/dev/null", O_RDONLY));
    }

    // ONE GROUP FOR THE WHOLE PIPELINE -- the first process leads it,
    // every later one joins. That is what makes one Ctrl-C end `cat big |
    // grep x | less` rather than only its last stage.
    int pgid = 0, npid = 0, prev = -1, code = 0;
    const struct tosh_node *s = first;
    for (int i = 0; i < n; i++, s = s->next) {
        int fds[2] = { -1, -1 }, in = sh->io[0], out = sh->io[1];
        if (i < n - 1) {
            if (pipe(fds) != 0) {
                tosh_say(sh, "out of pipes");
                code = TOSH_ST_ERROR;
                break;
            }
            tosh_own(sh, fds[0]);
            tosh_own(sh, fds[1]);
            sh->io[1] = fds[1];
        }
        if (prev >= 0) sh->io[0] = prev;
        else if (null >= 0) sh->io[0] = null;
        code = 0;
        int pid = start_stage(sh, s, pgid, background, tested, &code);
        sh->io[0] = in;
        sh->io[1] = out;
        tosh_own_close(sh, prev);
        tosh_own_close(sh, fds[1]);
        prev = fds[0];
        if (pid > 0) {
            pids[npid++] = pid;
            code = -1;           // its status is to come
            if (!pgid && jc) pgid = pid;
        }
    }
    tosh_own_close(sh, prev);
    if (quiet) {
        tosh_own_close(sh, null);
        sigaction(SIGINT, &intr, 0);
    }

    if (background) {
        if (npid) job_backgrounded(sh, jc ? pgid : getpgid(0), pids, npid, label);
        code = 0;                // POSIX's for an asynchronous list
    } else if (npid) {
        // THE LAST STAGE'S STATUS IS THE PIPELINE'S -- so one that never
        // started answers its own, never one from a stage before it.
        int c = tosh_job_wait_fg(sh, pgid, pids, npid, label);
        if (code < 0 || sh->unwind == TOSH_U_LINE) code = c;
    }
    free(pids);
    free(label);
    return code;
}

// A FORK, like `( list )`: the line may `cd` or `exit` and this shell
// must not. It is a job of its own while it runs, in front of the
// terminal, or Ctrl-C would reach nobody -- and it ignores Ctrl-Z, since
// a stopped one would leave this shell reading its pipe with no prompt.
int tosh_capture(struct tosh *sh, const struct tosh_node *list, char **out, size_t *len) {
    int fds[2];
    *out = 0;
    *len = 0;
    if (pipe(fds) != 0) { tosh_say(sh, "out of pipes"); return -1; }
    tosh_own(sh, fds[0]);
    tosh_own(sh, fds[1]);
    int job = tosh_jobctl(sh);
    int pid = subshell_fork(sh, 0, 0, lists_jobs(list));
    if (pid == 0) {
        int io[10];
        memcpy(io, sh->io, sizeof io);
        io[1] = fds[1];
        tosh_io_apply(sh, io);
        sh->frames = 0;
        if (job) signal(SIGTSTP, SIG_IGN);
        sh->tail = list->kind == N_SIMPLE;
        subshell_exit(sh, tosh_eval(sh, list, 0));
    }
    tosh_own_close(sh, fds[1]);
    size_t cap = 0;
    int oom = 0;
    while (pid > 0) {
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
    tosh_own_close(sh, fds[0]);
    if (pid < 0) return -1;
    int code = -1;
    sys_waitpid(pid, &code);
    job_done(sh);
    if (job) report_signal(sh, code);
    if (job && code == TOSH_INTERRUPTED) {
        sh->unwind = TOSH_U_LINE;
        sh->last_status = code;
    }
    if (oom) {
        tosh_say(sh, "out of memory");
        free(*out);
        *out = 0;
        return -1;
    }
    return code < 0 ? TOSH_ST_ERROR : code;
}

