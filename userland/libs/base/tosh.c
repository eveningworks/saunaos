// tosh -- the SaunaOS shell (t + OS + h), running in RING 3.
//
// The kernel has its own shell (kernel/shell/) with dozens of builtins
// that reach straight into the filesystem, the drivers and the test
// harness. This is deliberately not that, and not a front-end to it
// either: it is an ordinary ring-3 program that does what a shell does
// using only syscalls.
//
// Structured as a library rather than a program: `/bin/tosh` is a thin
// main() over it, and a test runs it a line at a time. THIS FILE IS THE
// FRONT DOOR -- a shell's start and end, its messages, signals, and text
// to be run. tosh_internal.h says what the others do.
#include "base/tosh_internal.h"
#include "base/uappend.h"
#include "knum.h"
#include <errno.h>
#include <fcntl.h>
#include <paths.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// --- a shell ----------------------------------------------------------------

// One write for the whole message, so two processes' lines do not mix.
int tosh_say_(struct tosh *sh, const char *who, ...) {
    struct k_text t;
    va_list ap;
    uappend_grow(&t);
    if (sh->script && sh->name) k_append(&t, "%s: line %d: ", sh->name, sh->line);
    else if (!who) k_append(&t, "tosh: ");
    if (who) k_append(&t, "%s: ", who);
    va_start(ap, who);
    for (const char *s; (s = va_arg(ap, const char *)) != 0;) k_append(&t, "%s", s);
    va_end(ap);
    k_append(&t, "\n");
    char *m = uappend_take(&t);
    if (m) tosh_put(sh, 2, m, strlen(m));
    free(m);
    return TOSH_ST_ERROR;
}

void tosh_fatal(struct tosh *sh, int status) {
    sh->last_status = status;
    if (sh->no_fatal) return;
    if (sh->script || sh->subshell) {
        sh->exit_requested = 1;
        sh->exit_code = status;
    } else {
        sh->unwind = TOSH_U_LINE;
    }
}

const struct tosh_option tosh_options[] = {
    { 'a', "allexport", TOSH_O_ALLEXPORT }, { 'C', "noclobber", TOSH_O_NOCLOBBER },
    { 'e', "errexit", TOSH_O_ERREXIT },     { 'f', "noglob", TOSH_O_NOGLOB },
    { 'n', "noexec", TOSH_O_NOEXEC },       { 'u', "nounset", TOSH_O_NOUNSET },
    { 'v', "verbose", TOSH_O_VERBOSE },     { 'x', "xtrace", TOSH_O_XTRACE },
    { 0, 0, 0 },
};

int tosh_set_option(struct tosh *sh, char letter, int on) {
    for (const struct tosh_option *o = tosh_options; o->letter; o++) {
        if (o->letter != letter) continue;
        // `set -n` at a prompt would leave no way to turn it off (POSIX).
        if (o->bit == TOSH_O_NOEXEC && !sh->script) return 1;
        sh->opts = on ? sh->opts | o->bit : sh->opts & ~o->bit;
        return 1;
    }
    return 0;
}

void tosh_init(struct tosh *sh, tosh_out_fn out, void *ctx) {
    memset(sh, 0, sizeof *sh);
    sh->out = out;
    sh->ctx = ctx;
    sh->err = out;
    sh->err_ctx = ctx;
    sh->shell_pid = getpid();
    // 0 to 2 are taken as open: a front end with a sink of its own may
    // have no fd 1 at all. The rest are there when whoever started this
    // left them, as `exec 3>log; ./script` does.
    for (int k = 0; k < 10; k++)
        sh->io[k] = k < 3 || fcntl(k, F_GETFD) >= 0 ? k : -1;
    // What POSIX has every shell start with. IFS never comes from outside.
    char *here = getcwd(0, 0), ppid[24];
    k_itoa(getppid(), ppid, sizeof ppid);
    tosh_var_unset(sh, "IFS");
    tosh_var_set(sh, "IFS", " \t\n", 0);
    if (!getenv("PATH")) tosh_var_set(sh, "PATH", _PATH_DEFPATH, 0);
    tosh_var_set(sh, "OPTIND", "1", 0);
    tosh_var_set(sh, "PPID", ppid, 0);
    if (here) tosh_var_set(sh, "PWD", here, 0);
    free(here);
}

// --- signals ---------------------------------------------------------------
//
// The handler sets a flag and nothing else (async-signal-safety); what it
// means is seen to between two commands. A foreground program is waited
// for to its end first, as POSIX has it.

static volatile sig_atomic_t g_got[32], g_any;

static void on_signal(int sig) { g_got[sig & 31] = 1; g_any = 1; }

// `how`: 0 the default, 1 ignored, 2 caught.
void tosh_signal(int sig, int how) {
    struct sigaction a;
    memset(&a, 0, sizeof a);
    a.sa_handler = how == 2 ? on_signal : how ? SIG_IGN : SIG_DFL;
    sigaction(sig, &a, 0);   // no SA_RESTART: `read` and `wait` are to end
}

int tosh_poll(struct tosh *sh) {
    int seen = 0;
    while (g_any && !tosh_stopping(sh)) {
        g_any = 0;
        for (int s = 1; s < 32 && !tosh_stopping(sh); s++) {
            if (!g_got[s]) continue;
            g_got[s] = 0;
            seen = s;
            if (tosh_trap(sh, s)) {
                int status = sh->last_status, tested = sh->tested;
                char *text = strdup(sh->traps[s]);   // it may set itself again
                sh->tested = 1;
                if (text) tosh_run_text(sh, text);
                sh->tested = tested;
                free(text);
                if (!tosh_stopping(sh)) sh->last_status = status;
            } else if (s == SIGINT && !sh->script) {
                // Ctrl-C with no program running: `while :; do :; done`.
                tosh_notice(sh, "^C\n");
                sh->unwind = TOSH_U_LINE;
                sh->last_status = TOSH_INTERRUPTED;
            }
        }
        for (int s = 1; s < 32; s++) if (g_got[s]) g_any = 1;
    }
    return seen;
}

int tosh_finish(struct tosh *sh, int status) {
    if (sh->exit_requested) status = sh->exit_code;
    if (!tosh_trap(sh, 0)) return status;
    char *text = sh->traps[0];
    sh->traps[0] = 0;
    sh->exit_requested = 0;
    sh->unwind = TOSH_U_NONE;
    sh->last_status = status;
    if (*text) tosh_run_text(sh, text);
    free(text);
    return sh->exit_requested ? sh->exit_code : status;
}

// --- text ---------------------------------------------------------------------------

// Reads and runs, a command at a time, to the end. The status of the last
// one, 0 when there was none.
static int run_from(struct tosh *sh, struct tosh_reader *r) {
    int tested = sh->tested, soft = sh->no_fatal, ran = 0;
    while (!tosh_stopping(sh)) {
        struct tosh_prog *prog = 0, *outer = sh->prog;
        const char *from = r->p;
        int got = tosh_parse(sh, r, &prog);
        if (r->fd >= 0) from = r->buf;
        if ((sh->opts & TOSH_O_VERBOSE) && from) tosh_put(sh, 2, from, (size_t)(r->p - from));
        ran |= got != 0;
        if (got < 0) tosh_fatal(sh, TOSH_ST_SYNTAX);
        if (got <= 0) break;
        sh->prog = prog;
        sh->no_fatal = 0;           // `command .` forgives the `.`, not what the file does
        tosh_eval(sh, prog->list, tested);
        sh->no_fatal = soft;
        sh->prog = outer;
        tosh_prog_unref(prog);
    }
    return ran || tosh_stopping(sh) ? sh->last_status : 0;
}

// `eval`'s, `.`'s and a trap's text, in this shell. Its lines are its own.
int tosh_run_text(struct tosh *sh, const char *text) {
    struct tosh_reader r = { .p = text, .line = 1, .fd = -1 };
    int was = sh->line, code = run_from(sh, &r);
    sh->line = was;
    return code;
}

int tosh_run_line(struct tosh *sh, const char *line) {
    // At a prompt Ctrl-C is a byte the editor reads. While a line runs it
    // must reach a loop that starts no program, so it is caught here --
    // unless the front end does not ignore it, or a trap has it.
    int watch = !sh->script && (sh->spawn_sigdefault & (1u << SIGINT)) && !tosh_trap(sh, SIGINT);
    if (watch) tosh_signal(SIGINT, 2);
    struct tosh_reader r = { .p = line, .line = 1, .fd = -1 };
    run_from(sh, &r);
    tosh_poll(sh);
    if (watch && !tosh_trap(sh, SIGINT)) tosh_signal(SIGINT, 1);
    if (!sh->script) sh->unwind = TOSH_U_NONE;
    return sh->last_status;
}

// A script's text whole: allocated, 0 with errno. A `\r` before a newline
// goes, for a file edited elsewhere.
static char *read_file(const char *path, size_t *len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    char *b = 0;
    size_t n = 0, cap = 0;
    ssize_t got = 0;
    do {
        n += (size_t)got;
        if (n + 1 >= cap) {
            char *g = realloc(b, cap ? cap * 2 : 4096);
            if (!g) { free(b); close(fd); errno = ENOMEM; return 0; }
            b = g;
            cap = cap ? cap * 2 : 4096;
        }
        do got = read(fd, b + n, cap - n - 1); while (got < 0 && errno == EINTR);
    } while (got > 0);
    int err = errno;
    close(fd);
    if (got < 0) { free(b); errno = err; return 0; }
    size_t o = 0;
    for (size_t i = 0; i < n; i++) if (b[i] != '\r' || i + 1 >= n || b[i + 1] != '\n') b[o++] = b[i];
    b[o] = '\0';
    *len = o;
    return b;
}

int tosh_run_path(struct tosh *sh, const char *path, int *status) {
    size_t n;
    char *text = read_file(path, &n);
    if (!text) return -1;
    if (memchr(text, 0, n)) { free(text); errno = ENOEXEC; return -1; }
    sh->dots++;
    *status = tosh_run_text(sh, text);
    sh->dots--;
    if (sh->unwind == TOSH_U_RETURN) { sh->unwind = TOSH_U_NONE; *status = sh->unwind_n; }
    free(text);
    return 1;
}

int tosh_source(struct tosh *sh, const char *path) {
    int status;
    if (tosh_run_path(sh, path, &status) < 0) return -1;
    if (!sh->script) sh->unwind = TOSH_U_NONE;
    return 0;
}

int tosh_run_file(struct tosh *sh, const char *path) {
    int status = 0;
    if (tosh_run_path(sh, path, &status) > 0) return status;
    int err = errno;
    tosh_complain(sh, path, err == ENOEXEC ? "not a script -- it has binary data in it" : strerror(err));
    return err == ENOENT ? TOSH_ST_NOTFOUND : TOSH_ST_NOEXEC;
}

int tosh_run_fd(struct tosh *sh, int fd) {
    struct tosh_reader r = { .line = 1, .fd = fd };
    int code = run_from(sh, &r);
    free(r.buf);
    return code;
}
