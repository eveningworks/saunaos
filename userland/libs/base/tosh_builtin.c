// tosh's builtins that are about the SHELL -- its folder, variables,
// functions, jobs, options -- and the table of all of them, which the
// runner, `help` and Tab completion read.
//
// **EVERY BUILTIN HAS TO BE ONE, OR DO NO LESS THAN THE PROGRAM IT HIDES.**
// `cd` changes this process's folder, `read` its variables, `jobs` lists
// its table: no program could. `echo`, `true` and `false` are here because
// a script's loop runs them by the thousand, and do exactly what /bin's
// do. `ls` and `cat` were builtins once, and were worse than the programs:
// this `ls` took no flags and coloured nothing.
#include "base/tosh_internal.h"
#include "base/tosh_jobs.h"
#include "base/uappend.h"
#include "base/upath.h"
#include "rt/sys.h"
#include <errno.h>
#include <ksignal.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/times.h>
#include <unistd.h>

static int is(const char *a, const char *b) { return strcmp(a, b) == 0; }

// A number written whole: 0 when `s` is not one.
static int to_int(const char *s, int *out) {
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (end == s || *end || errno || v < -0x7fffffffL || v > 0x7fffffffL) return 0;
    *out = (int)v;
    return 1;
}

// A bad use of a special builtin: POSIX has it end a script.
static int misuse(struct tosh *sh) {
    tosh_fatal(sh, TOSH_ST_SYNTAX);
    return TOSH_ST_SYNTAX;
}

static int bi_true(struct tosh *sh, char **argv, int argc) {
    (void)sh; (void)argv; (void)argc;
    return 0;
}

static int bi_false(struct tosh *sh, char **argv, int argc) {
    (void)sh; (void)argv; (void)argc;
    return 1;
}

// --- where the shell is -------------------------------------------------------

static int bi_cd(struct tosh *sh, char **argv, int argc) {
    int i = 1, print = 0;
    // -L and -P: this kernel has no symbolic links for them to differ on.
    while (i < argc && (is(argv[i], "-L") || is(argv[i], "-P"))) i++;
    if (i < argc && is(argv[i], "--")) i++;
    const char *to = i < argc ? argv[i] : tosh_var_get(sh, "HOME");
    if (to && is(to, "-")) {
        to = tosh_var_get(sh, "OLDPWD");
        if (!to) return tosh_complain(sh, "cd", "there is no last folder yet");
        print = 1;
    }
    // `cd "$DIR" && rm -rf *` with DIR unset must not be a `cd /`.
    if (to && !*to && i < argc) return tosh_complain(sh, "cd", "the folder's name is empty");
    if (!to || !*to) to = "/";
    char *dir = strdup(to), *was = getcwd(0, 0);   // `to` may be OLDPWD's own
    int rc = 0;
    if (!dir || chdir(dir) != 0) {
        rc = tosh_complain(sh, "cd", to, ": ", strerror(errno));
    } else {
        char *now = getcwd(0, 0);
        if (was) tosh_var_set(sh, "OLDPWD", was, 0);
        if (now) tosh_var_set(sh, "PWD", now, 0);
        if (now && print) { tosh_emit(sh, now); tosh_emit(sh, "\n"); }
        free(now);
    }
    free(dir);
    free(was);
    return rc;
}

static int bi_pwd(struct tosh *sh, char **argv, int argc) {
    (void)argv; (void)argc;
    char *here = getcwd(0, 0);
    if (!here) return tosh_complain(sh, "pwd", strerror(errno));
    tosh_emit(sh, here);
    tosh_emit(sh, "\n");
    free(here);
    return 0;
}

// --- variables ------------------------------------------------------------------

static int bad_name(struct tosh *sh, const char *who, const char *name) {
    tosh_complain(sh, who, "`", name, "': not a valid name");
    if (sh->script) misuse(sh);
    return TOSH_ST_ERROR;
}

// `export`, `readonly` and `local`: NAME or NAME=value, each.
static int declare(struct tosh *sh, char **argv, int argc, unsigned flags, int local) {
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *eq = strchr(a, '=');
        int len = eq ? (int)(eq - a) : (int)strlen(a);
        if (!tosh_valid_name(a, len)) { rc = bad_name(sh, argv[0], a); continue; }
        char *name = tosh_dup_n(a, (size_t)len);
        int ok = name && (!local || tosh_local_save(sh, name)) &&
                 (!eq || tosh_var_set(sh, name, eq + 1, 0)) && tosh_var_mark(sh, name, flags);
        free(name);
        if (!ok) return misuse(sh);
    }
    return rc;
}

static int bi_export(struct tosh *sh, char **argv, int argc) {
    if (argc < 2 || is(argv[1], "-p")) { tosh_var_list(sh, "export ", TOSH_V_EXPORT); return 0; }
    return declare(sh, argv, argc, TOSH_V_EXPORT, 0);
}

static int bi_readonly(struct tosh *sh, char **argv, int argc) {
    if (argc < 2 || is(argv[1], "-p")) { tosh_var_list(sh, "readonly ", TOSH_V_READONLY); return 0; }
    return declare(sh, argv, argc, TOSH_V_READONLY, 0);
}

static int bi_local(struct tosh *sh, char **argv, int argc) {
    if (!sh->fdepth) return tosh_complain(sh, "local", "only a function has local variables");
    return declare(sh, argv, argc, 0, 1);
}

static int bi_unset(struct tosh *sh, char **argv, int argc) {
    int rc = 0, functions = 0;
    for (int i = 1; i < argc; i++) {
        if (is(argv[i], "-v")) { functions = 0; continue; }
        if (is(argv[i], "-f")) { functions = 1; continue; }
        if (is(argv[i], "--")) continue;
        if (functions) { tosh_fn_unset(sh, argv[i]); continue; }   // POSIX: not set is no error
        if (!tosh_valid_name(argv[i], (int)strlen(argv[i]))) { rc = bad_name(sh, "unset", argv[i]); continue; }
        if (!tosh_var_unset(sh, argv[i])) return misuse(sh);
    }
    return rc;
}

static int bi_shift(struct tosh *sh, char **argv, int argc) {
    int n = 1;
    if (argc > 1 && (!to_int(argv[1], &n) || n < 0)) {
        tosh_complain(sh, "shift", argv[1], ": not a number");
        return misuse(sh);
    }
    if (n > sh->nparam) {
        tosh_complain(sh, "shift", "there are not that many");
        return misuse(sh);
    }
    if (!n) return 0;
    for (int i = 0; i < n; i++) free(sh->params[i]);
    memmove(sh->params, sh->params + n, (size_t)(sh->nparam - n + 1) * sizeof *sh->params);
    sh->nparam -= n;
    sh->opt_at = 0;
    return 0;
}

static const struct tosh_option *option_named(const char *name) {
    for (const struct tosh_option *o = tosh_options; o->letter; o++) if (is(o->name, name)) return o;
    return 0;
}

// `set -o`: what is on. `set +o`: the commands that would set it so.
static void list_options(struct tosh *sh, int on) {
    for (const struct tosh_option *o = tosh_options; o->letter; o++) {
        char b[64];
        struct k_text t;
        K_TEXT_OVER(&t, b);
        int set = (sh->opts & o->bit) != 0;
        if (on) k_append(&t, "%-12s %s\n", o->name, set ? "on" : "off");
        else k_append(&t, "set %co %s\n", set ? '-' : '+', o->name);
        tosh_emit(sh, b);
    }
}

static int bi_set(struct tosh *sh, char **argv, int argc) {
    if (argc < 2) { tosh_var_list(sh, "", 0); return 0; }
    int i = 1;
    for (; i < argc && (argv[i][0] == '-' || argv[i][0] == '+') && argv[i][1]; i++) {
        int on = argv[i][0] == '-';
        if (is(argv[i], "--")) { i++; break; }
        for (const char *c = argv[i] + 1; *c; c++) {
            char letter = *c;
            const char *what = c;
            if (letter == 'o') {
                if (i + 1 >= argc) { list_options(sh, on); return 0; }
                const struct tosh_option *o = option_named(what = argv[++i]);
                letter = o ? o->letter : 0;
            }
            if (letter && tosh_set_option(sh, letter, on)) continue;
            tosh_complain(sh, "set", what, ": no such option");
            return misuse(sh);
        }
    }
    // Only a list, or `--` with none, replaces $1 and on: `set -e` does not.
    if (i < argc || is(argv[i - 1], "--")) return tosh_set_params(sh, argv + i, argc - i) ? 0 : TOSH_ST_ERROR;
    return 0;
}

// --- aliases ----------------------------------------------------------------------

static void emit_alias(struct tosh *sh, const struct tosh_alias *a) {
    char *q = tosh_quote(a->value);
    tosh_emit(sh, "alias ");
    tosh_emit(sh, a->name);
    tosh_emit(sh, "=");
    tosh_emit(sh, q ? q : "''");
    tosh_emit(sh, "\n");
    free(q);
}

static int bi_alias(struct tosh *sh, char **argv, int argc) {
    int rc = 0;
    if (argc < 2) for (int i = 0; i < sh->nalias; i++) emit_alias(sh, &sh->aliases[i]);
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *eq = strchr(a, '=');
        int len = eq ? (int)(eq - a) : (int)strlen(a);
        if (!eq) {
            const char *v = tosh_alias_get(sh, a, len);
            struct tosh_alias one = { argv[i], (char *)v };
            if (v) emit_alias(sh, &one); else rc = tosh_complain(sh, "alias", a, ": not found");
        } else if (!len || strcspn(a, " \t\n'\"\\$/=|&;<>()`#") != (size_t)len) {
            // The reader must be able to see it whole, as a word.
            rc = tosh_complain(sh, "alias", "`", a, "': not a valid alias name");
        } else if (!tosh_alias_set(sh, a, len, eq + 1)) {
            rc = tosh_complain(sh, "alias", "out of memory");
        }
    }
    return rc;
}

static int bi_unalias(struct tosh *sh, char **argv, int argc) {
    if (argc < 2) {
        tosh_complain(sh, "unalias", "usage: unalias [-a] NAME...");
        return TOSH_ST_SYNTAX;
    }
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        if (is(argv[i], "-a")) tosh_alias_clear(sh);
        else if (!tosh_alias_unset(sh, argv[i])) rc = tosh_complain(sh, "unalias", argv[i], ": not found");
    }
    return rc;
}

// --- what runs next ----------------------------------------------------------------

static int bi_eval(struct tosh *sh, char **argv, int argc) {
    struct k_text t;
    uappend_grow(&t);
    for (int i = 1; i < argc; i++) k_append(&t, "%s%s", i > 1 ? " " : "", argv[i]);
    char *text = uappend_take(&t);
    if (!text) return tosh_complain(sh, "eval", "out of memory");
    int code = tosh_run_text(sh, text);
    free(text);
    return code;
}

static int bi_exec(struct tosh *sh, char **argv, int argc) {
    if (argc < 2) return 0;         // only its redirections, which stay
    int code = tosh_exec(sh, argv + 1, argc - 1);
    if (!tosh_jobctl(sh)) tosh_fatal(sh, code);     // a prompt survives a typo
    return code;
}

// `. FILE`: a name with no `/` is looked for in PATH, then here (bash's
// second place; POSIX has only the first).
static int bi_source(struct tosh *sh, char **argv, int argc) {
    if (argc < 2) {
        tosh_complain(sh, argv[0], "usage: ", argv[0], " FILE");
        return misuse(sh);
    }
    const char *path = tosh_var_get(sh, "PATH");
    char *found = 0;
    for (const char *p = path; !strchr(argv[1], '/') && p && *p && !found;) {
        size_t n = strcspn(p, ":");
        char *dir = tosh_dup_n(p, n);
        found = dir ? upath_join(*dir ? dir : ".", argv[1]) : 0;
        struct stat st;
        if (found && (stat(found, &st) != 0 || !S_ISREG(st.st_mode))) { free(found); found = 0; }
        free(dir);
        p += n + (p[n] == ':');
    }
    int code = 0;
    if (tosh_run_path(sh, found ? found : argv[1], &code) < 0) {
        tosh_complain(sh, argv[0], argv[1], ": ", errno == ENOEXEC ? "not a script" : strerror(errno));
        code = misuse(sh);
    }
    free(found);
    return code;
}

static int bi_exit(struct tosh *sh, char **argv, int argc) {
    int code = sh->last_status;
    // A word that is not a number ends no session at a prompt -- staying is
    // the safe reading of a typo.
    if (argc > 1 && !to_int(argv[1], &code)) {
        tosh_complain(sh, "exit", argv[1], ": not a number");
        return sh->script ? misuse(sh) : TOSH_ST_ERROR;
    }
    sh->exit_requested = 1;
    sh->exit_code = code & 0xff;   // a status is a byte
    return sh->exit_code;
}

static int bi_return(struct tosh *sh, char **argv, int argc) {
    int code = sh->last_status;
    if (argc > 1 && !to_int(argv[1], &code)) {
        tosh_complain(sh, "return", argv[1], ": not a number");
        return misuse(sh);
    }
    if (!sh->fdepth && !sh->dots) return tosh_complain(sh, "return", "only a function or a script returns");
    sh->unwind = TOSH_U_RETURN;
    sh->unwind_n = code & 0xff;
    return sh->unwind_n;
}

static int leave_loops(struct tosh *sh, char **argv, int argc, int how) {
    int n = 1;
    if (argc > 1 && (!to_int(argv[1], &n) || n < 1)) {
        tosh_complain(sh, argv[0], argv[1], ": not a number of loops");
        return misuse(sh);
    }
    if (!sh->loops) return 0;
    sh->unwind = how;
    sh->unwind_n = n < sh->loops ? n : sh->loops;
    return 0;
}

static int bi_break(struct tosh *sh, char **argv, int argc) { return leave_loops(sh, argv, argc, TOSH_U_BREAK); }
static int bi_continue(struct tosh *sh, char **argv, int argc) { return leave_loops(sh, argv, argc, TOSH_U_CONTINUE); }

// --- traps ------------------------------------------------------------------------

// The signal a `trap` operand names: 0 for EXIT, -1 for none.
static int trap_number(const char *s) {
    if (is(s, "0") || is(s, "EXIT")) return 0;
    int sig = signal_from_name(s);
    return sig > 0 && sig < 32 ? sig : -1;
}

static void trap_set(struct tosh *sh, int sig, const char *action) {
    // POSIX: what was ignored when a script started cannot be trapped in it
    // -- `nohup`'s SIGHUP must stay ignored.
    if (sig && sh->script && !(sh->trap_sigs & (1u << sig))) {
        struct sigaction was;
        if (sigaction(sig, 0, &was) == 0 && was.sa_handler == SIG_IGN) return;
    }
    if (sh->traps_parents) {          // the first of a subshell's own: the others go
        for (int s = 0; s < 32; s++)
            if (sh->traps[s] && !tosh_trap(sh, s)) { free(sh->traps[s]); sh->traps[s] = 0; }
        sh->traps_parents = 0;
    }
    free(sh->traps[sig]);
    sh->traps[sig] = action ? strdup(action) : 0;
    if (!sig) return;
    sh->trap_sigs |= 1u << sig;
    // Without a trap the shell's own Ctrl-C rule is back (tosh_run_line()).
    int own = !action && (sh->spawn_sigdefault & (1u << sig));
    tosh_signal(sig, !action ? (own ? 2 : 0) : *action ? 2 : 1);
}

void tosh_traps_forked(struct tosh *sh) {
    for (int s = 1; s < 32; s++) if (sh->traps[s] && *sh->traps[s]) tosh_signal(s, 0);
    sh->traps_parents = 1;
}

static int bi_trap(struct tosh *sh, char **argv, int argc) {
    int i = 1;
    if (i >= argc) {
        for (int s = 0; s < 32; s++) {
            char *q = sh->traps[s] ? tosh_quote(sh->traps[s]) : 0;
            if (!q) continue;
            tosh_emit(sh, "trap -- ");
            tosh_emit(sh, q);
            tosh_emit(sh, " ");
            tosh_emit(sh, s ? signal_name(s) : "EXIT");
            tosh_emit(sh, "\n");
            free(q);
        }
        return 0;
    }
    // `trap 2` alone resets it, as `trap - 2` does (POSIX).
    const char *action = 0;
    if (argc - i > 1 && !(argv[i][0] >= '0' && argv[i][0] <= '9')) {
        action = is(argv[i], "-") ? 0 : argv[i];
        i++;
    }
    int rc = 0;
    for (; i < argc; i++) {
        int sig = trap_number(argv[i]);
        if (sig < 0) rc = tosh_complain(sh, "trap", argv[i], ": no such signal");
        else trap_set(sh, sig, action);
    }
    return rc;
}

// --- jobs -------------------------------------------------------------------------------

// `%2`, `2`, `%%`, `%+`: a job, the current one for none of them.
static struct tosh_job *job_named(const char *s) {
    if (!s) return tosh_jobs_get(0);
    if (*s == '%') s++;
    if (!*s || is(s, "%") || is(s, "+")) return tosh_jobs_get(0);
    int id;
    return to_int(s, &id) && id > 0 ? tosh_jobs_get(id) : 0;
}

struct job_print { struct tosh *sh; int pids; };

static void jobs_line(void *ctx, const struct tosh_job *job, char marker) {
    const struct job_print *p = ctx;
    char b[64];
    struct k_text t;
    K_TEXT_OVER(&t, b);
    if (p->pids) {
        k_append(&t, "%d\n", job->pid[0]);
        tosh_emit(p->sh, b);
        return;
    }
    k_append(&t, "[%d]%c  %s", job->id, marker, job->done ? "Done     " : job->stopped ? "Stopped  " : "Running  ");
    tosh_emit(p->sh, b);
    tosh_emit(p->sh, job->cmd);
    tosh_emit(p->sh, "\n");
}

// SILENT WHEN THERE ARE NONE, as every shell is: "no jobs" would be noise
// in a pipeline.
static int bi_jobs(struct tosh *sh, char **argv, int argc) {
    struct job_print p = { sh, argc > 1 && is(argv[1], "-p") };
    tosh_jobs_poll();
    tosh_jobs_each(jobs_line, &p);
    for (int id = 1; id <= tosh_jobs_cap() && !p.pids; id++) {     // said, so done with
        struct tosh_job *job = tosh_jobs_get(id);
        if (job && job->done) tosh_jobs_remove(id);
    }
    return 0;
}

static struct tosh_job *job_to_move(struct tosh *sh, char **argv, int argc) {
    if (!tosh_jobctl(sh)) { tosh_complain(sh, argv[0], "no job control in a script"); return 0; }
    struct tosh_job *job = job_named(argc > 1 ? argv[1] : 0);
    if (!job) tosh_complain(sh, argv[0], "no such job");
    return job;
}

// `fg [n]` -- put a job back in the foreground and wait for it again.
//
// THE ORDER IS THE WHOLE THING, and getting it wrong is a lost
// keystroke or a shell that waits forever:
//   1. hand the terminal over FIRST, so the job owns it before it runs
//      a single instruction and cannot miss a Ctrl-C typed immediately;
//   2. THEN SIGCONT the group, all of it, because a pipeline suspends
//      as a unit and resuming one stage leaves the others parked;
//   3. wait, exactly as the original command line did.
static int bi_fg(struct tosh *sh, char **argv, int argc) {
    struct tosh_job *job = job_to_move(sh, argv, argc);
    if (!job) return TOSH_ST_ERROR;
    // Taken out of the entry: waiting may add a job of its own.
    int pgid = job->pgid, npid = job->npid;
    int *pids = malloc((size_t)(npid > 0 ? npid : 1) * sizeof *pids);
    char *label = strdup(job->cmd);
    int code = TOSH_ST_ERROR;
    if (pids && label) {
        for (int i = 0; i < npid; i++) pids[i] = job->pid[i];
        tosh_emit(sh, label);       // which one is back, when there are several
        tosh_emit(sh, "\n");
        tosh_jobs_remove(job->id);
        tosh_job_foreground(sh, pgid);
        kill(-pgid, SIGCONT);
        code = tosh_job_wait_fg(sh, pgid, pids, npid, label);
    } else {
        tosh_complain(sh, "fg", "out of memory");
    }
    free(pids);
    free(label);
    return code;
}

// `bg [n]` -- resume a stopped job WITHOUT giving it the terminal: if it
// reads that, SIGTTIN stops it again, and the next prompt says so.
static int bi_bg(struct tosh *sh, char **argv, int argc) {
    struct tosh_job *job = job_to_move(sh, argv, argc);
    if (!job) return TOSH_ST_ERROR;
    if (!job->stopped) { tosh_complain(sh, "bg", "job is already running"); return 0; }
    job->stopped = 0;
    kill(-job->pgid, SIGCONT);
    tosh_emit(sh, "[");
    tosh_emit_int(sh, job->id);
    tosh_emit(sh, "]+ ");
    tosh_emit(sh, job->cmd);
    tosh_emit(sh, " &\n");
    return 0;
}

// Waits for one job and forgets it. 0 when a signal the shell catches
// ended the wait, else 1 and its status.
static int wait_job(struct tosh_job *job, int *status) {
    while (!job->done) {
        int code = 0, last = job->pid[job->npid - 1];
        // SYS_WAITPID itself: sys_waitpid() goes back to sleep on a signal,
        // and a `trap` must run now (POSIX).
        int64_t r = sys_call(SYS_WAITPID, (uint64_t)last, (uint64_t)(uintptr_t)&code, 0);
        if (r == -EINTR) return 0;
        if (r == SYS_RETRY) continue;
        job->done = 1;
        job->status = r == last ? code : TOSH_ST_NOTFOUND;
    }
    *status = job->status < 0 ? TOSH_ST_ERROR : job->status;     // negative: the kernel's "crashed"
    for (int i = 0; i < job->npid - 1; i++) { int c; sys_waitpid(job->pid[i], &c); }
    tosh_jobs_remove(job->id);
    return 1;
}

static int bi_wait(struct tosh *sh, char **argv, int argc) {
    int code = 0;
    for (int i = 1; i < argc || (argc == 1 && tosh_jobs_any()); i++) {
        struct tosh_job *job = 0;
        int pid;
        if (argc == 1) {        // all of them, whose statuses nobody asked for
            for (int id = 1; !job && id <= tosh_jobs_cap(); id++) {
                job = tosh_jobs_get(id);
                if (job && job->stopped) job = 0;     // it would never end
            }
            if (!job) return 0;
        } else {
            job = argv[i][0] == '%' ? job_named(argv[i]) : to_int(argv[i], &pid) ? tosh_jobs_by_pid(pid) : 0;
        }
        if (!job) { code = TOSH_ST_NOTFOUND; continue; }
        int c;
        while (!wait_job(job, &c)) {
            int sig = tosh_poll(sh);
            if (sig) return tosh_stopping(sh) ? sh->last_status : SIGNAL_EXIT_BASE + sig;
        }
        code = argc == 1 ? 0 : c;
    }
    return code;
}

// What process `pid` runs, "" when there is none. The table is by slot,
// not by pid.
static void name_of(int pid, char *out, size_t cap) {
    struct proc_info info;
    out[0] = '\0';
    for (int i = 0; sys_proc_info(i, &info) == 0; i++)
        if (info.pid == pid) { strlcpy(out, info.name, cap); return; }
}

// `kill -l`: every signal's name; `kill -l 130`: the one a status means.
static int list_signals(struct tosh *sh, char **argv, int argc) {
    if (argc) {
        int n;
        if (!to_int(argv[0], &n) || !(n = n > SIGNAL_EXIT_BASE ? n - SIGNAL_EXIT_BASE : n) || n > SIGNAL_MAX)
            return tosh_complain(sh, "kill", argv[0], ": no such signal");
        tosh_emit(sh, signal_name(n));
        tosh_emit(sh, "\n");
        return 0;
    }
    for (int s = 1; s <= SIGNAL_MAX; s++) {
        if (signal_from_name(signal_name(s)) != s) continue;   // a number with no name
        tosh_emit(sh, signal_name(s));
        tosh_emit(sh, "\n");
    }
    return 0;
}

// `kill [-s SIG | -SIG] PID|-PGID|%JOB...`. **INSIDE THE SHELL, though
// there is a /bin/kill**: only the shell knows `%1`, and `kill -TERM 0`
// signals the shell's whole group, where a program would be one of those
// it ends. At a prompt it says what was signalled, as the program does; a
// script's output is its own.
static int bi_kill(struct tosh *sh, char **argv, int argc) {
    int sig = SIGTERM, i = 1, rc = 0;
    if (i < argc && is(argv[i], "-l")) return list_signals(sh, argv + 2, argc - 2);
    if (i < argc && argv[i][0] == '-' && argv[i][1] && !is(argv[i], "--")) {
        const char *name = argv[i++] + 1;
        if (is(name, "s") && i < argc) name = argv[i++];
        sig = is(name, "0") ? 0 : signal_from_name(name);     // 0 only asks
        if (!sig && !is(name, "0")) return tosh_complain(sh, "kill", name, ": no such signal (kill -l lists them)");
    }
    if (i < argc && is(argv[i], "--")) i++;
    if (i >= argc) {
        tosh_complain(sh, "kill", "usage: kill [-SIGNAL] PID|-GROUP|%JOB...");
        return TOSH_ST_SYNTAX;
    }
    for (; i < argc; i++) {
        int pid = 0;
        if (argv[i][0] == '%') {
            struct tosh_job *job = job_named(argv[i]);
            if (!job) { rc = tosh_complain(sh, "kill", argv[i], ": no such job"); continue; }
            // In a script the job is in the shell's own group.
            pid = tosh_jobctl(sh) ? -job->pgid : job->pid[job->npid - 1];
        } else if (!to_int(argv[i], &pid)) {
            rc = tosh_complain(sh, "kill", argv[i], ": not a pid");
            continue;
        }
        char name[PROC_NAME_MAX] = "";
        if (pid > 0) name_of(pid, name, sizeof name);
        if (kill(pid, sig) != 0) { rc = tosh_complain(sh, "kill", argv[i], ": ", strerror(errno)); continue; }
        if (!tosh_jobctl(sh) || !sig) continue;
        char b[PROC_NAME_MAX + 64];
        struct k_text t;
        K_TEXT_OVER(&t, b);
        k_append(&t, "sent SIG%s to %s %d%s%s\n", signal_name(sig), pid > 0 ? "pid" : "group",
                 pid > 0 ? pid : -pid, name[0] ? " -- " : "", name);
        tosh_emit(sh, b);
    }
    return rc;
}

// --- what a name is -----------------------------------------------------------------------

static const char *const KEYWORDS[] = {
    "!", "{", "}", "case", "do", "done", "elif", "else", "esac", "fi", "for", "if", "in",
    "then", "until", "while", 0
};

// `command -v` answers what to type, `type` and `command -V` a sentence.
static int describe(struct tosh *sh, const char *who, const char *name, int brief) {
    const char *alias = tosh_alias_get(sh, name, (int)strlen(name)), *what = 0;
    const struct tosh_builtin *b = tosh_builtin_get(name);
    char *path = 0;
    for (int i = 0; KEYWORDS[i]; i++) if (is(name, KEYWORDS[i])) what = " is a shell keyword";
    if (alias) {
        struct tosh_alias one = { (char *)name, (char *)alias };
        if (brief) { emit_alias(sh, &one); return 0; }
        tosh_emit(sh, name);
        tosh_emit(sh, " is an alias for ");
        tosh_emit(sh, alias);
        tosh_emit(sh, "\n");
        return 0;
    }
    if (what) { }
    else if (tosh_fn_get(sh, name)) what = " is a shell function";
    else if (b) what = b->flags & TOSH_B_SPECIAL ? " is a special shell builtin" : " is a shell builtin";
    else if (tosh_find_program(sh, name, &path) <= 0 || access(path, F_OK) != 0) {
        free(path);
        if (!brief) tosh_complain(sh, who, name, ": not found");
        return TOSH_ST_NOTFOUND;
    }
    if (!brief || !path) tosh_emit(sh, name);
    if (!brief) tosh_emit(sh, path ? " is " : what);
    if (path) tosh_emit(sh, path);
    tosh_emit(sh, "\n");
    free(path);
    return 0;
}

static int bi_type(struct tosh *sh, char **argv, int argc) {
    int rc = 0;
    for (int i = 1; i < argc; i++) { int c = describe(sh, "type", argv[i], 0); if (c) rc = c; }
    return rc;
}

// Only `command -v` and `-V` come here; the runner takes `command NAME`.
static int bi_command(struct tosh *sh, char **argv, int argc) {
    if (argc < 2) return 0;
    int brief = is(argv[1], "-v"), rc = 0;
    if (!brief && !is(argv[1], "-V")) {
        tosh_complain(sh, "command", argv[1], ": no such option");
        return TOSH_ST_SYNTAX;
    }
    for (int i = is(argv[argc > 2 ? 2 : 1], "--") ? 3 : 2; i < argc; i++) { int c = describe(sh, "command", argv[i], brief); if (c) rc = c; }
    return rc;
}

// Nothing is remembered here for `hash -r` to forget, so it only looks.
static int bi_hash(struct tosh *sh, char **argv, int argc) {
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        char *path = 0;
        if (argv[i][0] == '-' || tosh_builtin_get(argv[i]) || tosh_fn_get(sh, argv[i])) continue;
        if (tosh_find_program(sh, argv[i], &path) <= 0) rc = tosh_complain(sh, "hash", argv[i], ": not found");
        free(path);
    }
    return rc;
}

// --- the process ---------------------------------------------------------------------------

// `u=rwx,g+w,o-x` on `mask`, the bits a file does NOT get: 0 when it is
// not one. No `who` is everyone.
static int symbolic_mask(const char *s, unsigned *mask) {
    do {
        unsigned who = 0, bits = 0;
        for (; *s && strchr("ugoa", *s); s++)
            who |= *s == 'u' ? 0700 : *s == 'g' ? 070 : *s == 'o' ? 07 : 0777;
        if (!who) who = 0777;
        char op = *s;
        if (!op || !strchr("+-=", op)) return 0;
        for (s++; *s && strchr("rwx", *s); s++) bits |= *s == 'r' ? 0444 : *s == 'w' ? 0222 : 0111;
        bits &= who;
        if (op == '=') *mask = (*mask & ~who) | (who & ~bits);
        else if (op == '+') *mask &= ~bits;
        else *mask |= bits;
    } while (*s == ',' && *++s);
    return !*s;
}

static int bi_umask(struct tosh *sh, char **argv, int argc) {
    int symbols = argc > 1 && is(argv[1], "-S");
    const char *to = argc > 1 + symbols ? argv[1 + symbols] : 0;
    unsigned mask = umask(022);
    umask((mode_t)mask);
    if (to) {
        char *end;
        unsigned long v = strtoul(to, &end, 8);
        if (*to >= '0' && *to <= '7' && !*end && v <= 0777) mask = (unsigned)v;
        else if (!symbolic_mask(to, &mask))
            return tosh_complain(sh, "umask", to, ": expected a mask, as in 022 or u=rwx,g=rx,o=");
        umask((mode_t)mask);
        return 0;
    }
    char b[32];
    struct k_text t;
    K_TEXT_OVER(&t, b);
    for (int i = 0; i < 3; i++) {
        unsigned not = mask >> (6 - 3 * i) & 7;
        if (symbols) k_append(&t, "%s%c=%s%s%s", i ? "," : "", "ugo"[i], not & 4 ? "" : "r", not & 2 ? "" : "w", not & 1 ? "" : "x");
        else k_append(&t, "%s%d", i ? "" : "0", (int)not);
    }
    tosh_emit(sh, b);
    tosh_emit(sh, "\n");
    return 0;
}

static int bi_times(struct tosh *sh, char **argv, int argc) {
    (void)argv; (void)argc;
    struct tms t;
    if (times(&t) == (clock_t)-1) return tosh_complain(sh, "times", strerror(errno));
    long hz = sysconf(_SC_CLK_TCK);
    const clock_t v[4] = { t.tms_utime, t.tms_stime, t.tms_cutime, t.tms_cstime };
    for (int i = 0; i < 4 && hz > 0; i++) {
        char b[64];
        struct k_text k;
        K_TEXT_OVER(&k, b);
        long s = (long)v[i] / hz, frac = (long)v[i] % hz * 1000 / hz;
        k_append(&k, "%ldm%ld.%03lds%s", s / 60, s % 60, frac, i % 2 ? "\n" : " ");
        tosh_emit(sh, b);
    }
    return 0;
}

// --- help ---------------------------------------------------------------------------------------

static const char HELP_LINES[] =
    "\n"
    "Command lines:\n"
    "  a | b           send a's output to b\n"
    "  a ; b           run a, then b\n"
    "  a && b          run b if a succeeded; a || b if it failed\n"
    "  cmd &           run in the background; a && b & runs both there\n"
    "  (a; b)          run in a subshell: cd and variables there stay there\n"
    "  cmd > file      write the output to file; >> appends\n"
    "  cmd 2> file     write the errors to file; 2>&1 sends them with the output\n"
    "  cmd < file      read the input from file; <<END reads the lines up to END\n"
    "  *.c  ?  [ab]    file names that match (left as typed when none do)\n"
    "  \"a b\" 'a b'     one argument with a space in it; \\ escapes one character\n"
    "  ~               your home folder\n"
    "  # text          a comment, to the end of the line\n"
    "\n"
    "Variables:\n"
    "  X=1             set one; export X passes it to the programs you start\n"
    "  $X ${X}         its value; ${X:-text} when it may not be set\n"
    "  ${X%.c} ${X#a}  without what matches at the end, or at the start\n"
    "  $?  $$  $!      the last status, this shell, the last & job\n"
    "  $(cmd)          what cmd prints; $((1 + 2)) arithmetic\n"
    "\n"
    "Scripts:\n"
    "  if a; then b; elif c; then d; else e; fi\n"
    "  for x in 1 2; do a; done          while a; do b; done\n"
    "  case $x in *.c) a ;; *) b ;; esac\n"
    "  name() { a; }   a function; $1, $2... are its arguments, $@ all of them\n"
    "  tosh FILE       run a script; . FILE runs it in this shell\n"
    "\n"
    "Keys:\n"
    "  Tab     complete             Ctrl-R  search history\n"
    "  Ctrl-C  interrupt            Ctrl-Z  suspend\n"
    "  Ctrl-D  end the session\n"
    "\n"
    "Lines in ~/.toshrc run when an interactive tosh starts.\n"
    "Any other name runs a program from /bin, /usr/bin or /tests.\n"
    "A command's full manual: doc NAME. Scripts: doc tosh\n";

static void help_row(struct tosh *sh, const struct tosh_builtin *b) {
    char usage[64], row[192];
    struct k_text t;
    K_TEXT_OVER(&t, usage);
    k_append(&t, "%s %s", b->name, b->args);
    K_TEXT_OVER(&t, row);
    k_append(&t, "  %-20s  %s\n", usage, b->does);
    tosh_emit(sh, row);
}

// Every builtin by its line, but those for scripts by name; `help NAME`
// gives the line of any.
static int bi_help(struct tosh *sh, char **argv, int argc) {
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        const struct tosh_builtin *b = tosh_builtin_get(argv[i]);
        if (b && b->does) help_row(sh, b);
        else rc = tosh_complain(sh, "help", argv[i], ": not a builtin -- try: doc ", argv[i]);
    }
    if (argc > 1) return rc;
    tosh_emit(sh, sh->banner ? sh->banner : "tosh -- the SaunaOS shell");
    tosh_emit(sh, "\n\nBuilt-in commands:\n");
    for (const struct tosh_builtin *b = tosh_builtins; b->name; b++)
        if (b->does && !(b->flags & TOSH_B_SCRIPT)) help_row(sh, b);
    tosh_emit(sh, "\nFor scripts (help NAME says what one does):\n ");
    size_t column = 1;
    for (const struct tosh_builtin *b = tosh_builtins; b->name; b++) {
        if (!(b->flags & TOSH_B_SCRIPT)) continue;
        size_t n = strlen(b->name) + 1;
        if (column + n > 76) { tosh_emit(sh, "\n "); column = 1; }
        tosh_emit(sh, " ");
        tosh_emit(sh, b->name);
        column += n;
    }
    tosh_emit(sh, "\n");
    tosh_emit(sh, HELP_LINES);
    return 0;
}

// --- the table ------------------------------------------------------------------------------------

// Sorted by name. `does` NULL: help leaves it out, as another's twin.
const struct tosh_builtin tosh_builtins[] = {
    { ".",         bi_source,        TOSH_B_SPECIAL, "FILE", "run a script in this shell" },
    { ":",         bi_true,          TOSH_B_SPECIAL | TOSH_B_RAW, "", 0 },
    { "[",         tosh_bi_test,     TOSH_B_RAW, "... ]", 0 },
    { "alias",     bi_alias,         0, "[N=V]", "make N stand for V as a command; list them" },
    { "bg",        bi_bg,            0, "[N]", "resume stopped job N in the background" },
    { "break",     bi_break,         TOSH_B_SPECIAL | TOSH_B_SCRIPT, "[N]", "leave a loop, or N of them" },
    { "cd",        bi_cd,            0, "[DIR]", "change the folder: home when left out, - the last one" },
    { "command",   bi_command,       TOSH_B_SCRIPT, "[-v] NAME", "run NAME, not a function; -v says what it is" },
    { "continue",  bi_continue,      TOSH_B_SPECIAL | TOSH_B_SCRIPT, "[N]", "go on to a loop's next turn" },
    { "echo",      tosh_bi_echo,     TOSH_B_RAW, "[-ne] TEXT", "print TEXT; -n without a new line, -e reads \\n and \\t" },
    { "eval",      bi_eval,          TOSH_B_SPECIAL | TOSH_B_SCRIPT, "TEXT", "run TEXT as commands" },
    { "exec",      bi_exec,          TOSH_B_SPECIAL | TOSH_B_SCRIPT, "[CMD]", "become CMD; exec > FILE redirects this shell" },
    { "exit",      bi_exit,          TOSH_B_SPECIAL, "[N]", "end the shell, with status N (the last one's by default)" },
    { "export",    bi_export,        TOSH_B_SPECIAL, "[N=V]", "pass a variable to the programs started here; list them" },
    { "false",     bi_false,         TOSH_B_SCRIPT, "", "fail: status 1" },
    { "fg",        bi_fg,            0, "[N]", "bring job N to the foreground (the latest by default)" },
    { "getopts",   tosh_bi_getopts,  TOSH_B_SCRIPT, "OPTS NAME", "read a script's next -x option into NAME" },
    { "hash",      bi_hash,          TOSH_B_SCRIPT, "[NAME]", "say if NAME is no program" },
    { "help",      bi_help,          0, "[NAME]", "show this text, or what NAME does" },
    { "jobs",      bi_jobs,          0, "[-p]", "list background and stopped jobs" },
    { "kill",      bi_kill,          TOSH_B_RAW, "[-SIG] PID|%N", "send a signal: end process PID, or job N" },
    { "local",     bi_local,         TOSH_B_KEEPS | TOSH_B_SCRIPT, "N[=V]", "a variable of this function's own" },
    { "printf",    tosh_bi_printf,   TOSH_B_SCRIPT, "FORMAT ...", "print by a format: %s %d %x %5.2f \\n" },
    { "pwd",       bi_pwd,           0, "", "print the working folder" },
    { "read",      tosh_bi_read,     TOSH_B_SCRIPT, "[-r] NAME...", "read a line into variables" },
    { "readonly",  bi_readonly,      TOSH_B_SPECIAL | TOSH_B_SCRIPT, "N[=V]", "a variable that cannot change" },
    { "return",    bi_return,        TOSH_B_SPECIAL | TOSH_B_SCRIPT, "[N]", "leave a function, with status N" },
    { "set",       bi_set,           TOSH_B_SPECIAL | TOSH_B_RAW | TOSH_B_SCRIPT, "[-eux] [ARG]", "options for scripts, and $1 $2...; list every variable" },
    { "shift",     bi_shift,         TOSH_B_SPECIAL | TOSH_B_SCRIPT, "[N]", "drop $1, or the first N" },
    { "source",    bi_source,        TOSH_B_SPECIAL, "FILE", 0 },
    { "test",      tosh_bi_test,     TOSH_B_RAW | TOSH_B_SCRIPT, "... or [ ... ]", "ask: -f FILE, -d DIR, A = B, N -lt M" },
    { "times",     bi_times,         TOSH_B_SPECIAL | TOSH_B_SCRIPT, "", "the processor time used here" },
    { "trap",      bi_trap,          TOSH_B_SPECIAL | TOSH_B_SCRIPT, "CMD SIG...", "run CMD when a signal comes, or at EXIT" },
    { "true",      bi_true,          TOSH_B_SCRIPT, "", "succeed: status 0" },
    { "type",      bi_type,          TOSH_B_SCRIPT, "NAME...", "say what a name is" },
    { "ulimit",    tosh_bi_ulimit,   TOSH_B_SCRIPT, "[-a] [-d N]", "show or set the limits of what is started here" },
    { "umask",     bi_umask,         TOSH_B_SCRIPT, "[-S] [MASK]", "the permissions new files do not get" },
    { "unalias",   bi_unalias,       0, "NAME", "remove an alias (-a: all of them)" },
    { "unset",     bi_unset,         TOSH_B_SPECIAL, "[-f] NAME", "remove a variable, or a function" },
    { "wait",      bi_wait,          TOSH_B_SCRIPT, "[PID]", "wait for background jobs" },
    { 0, 0, 0, 0, 0 },
};

const struct tosh_builtin *tosh_builtin_get(const char *name) {
    int lo = 0, hi = (int)(sizeof tosh_builtins / sizeof tosh_builtins[0]) - 1;
    while (lo < hi) {
        int mid = (lo + hi) / 2, c = strcmp(tosh_builtins[mid].name, name);
        if (c == 0) return &tosh_builtins[mid];
        if (c < 0) lo = mid + 1; else hi = mid;
    }
    return 0;
}

const char *tosh_builtin_name(int i) {
    return i >= 0 && i < (int)(sizeof tosh_builtins / sizeof tosh_builtins[0]) ? tosh_builtins[i].name : 0;
}
