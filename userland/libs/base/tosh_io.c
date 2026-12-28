// tosh's descriptors: what a command reads and writes, `<` and `>`, and
// how a builtin's output finds its way.
//
// EACH COMMAND HAS A MAP: sh->io[k] says which of THIS PROCESS'S
// descriptors the running command's fd k is, so `make 2>&1 | less` joins
// make's errors to its pipe and leaves less's alone. `<` and `>` apply
// left to right, as in every Bourne shell: `2>&1 > f` sends the errors
// where the output WAS going.
//
// **THE SHELL'S OWN fd 0 IS NEVER MOVED.** It is the terminal a job is
// handed (SPAWN_FOREGROUND), and a job started while it was a file got no
// terminal, so Ctrl-C did not reach it. dash moves its descriptors and
// keeps a spare one on the terminal; a map needs neither.
#include "base/tosh_internal.h"
#include "base/uappend.h"
#include "base/ugrow.h"
#include "pipe.h"     // PIPE_BUF_SIZE: what an empty pipe takes without waiting
#include "rt/sys.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// --- output -----------------------------------------------------------------

static int write_all(int fd, const char *text, size_t len) {
    while (len > 0) {
        ssize_t n = write(fd, text, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        text += n;
        len -= (size_t)n;
    }
    return 0;
}

void tosh_fd_sink(void *ctx, const char *text, int len) { write_all((int)(long)ctx, text, (size_t)len); }

int tosh_put(struct tosh *sh, int k, const char *s, size_t n) {
    int fd = sh->io[k];
    if (fd < 0) { errno = EBADF; return -1; }
    if (!n) return 0;
    if (fd == 1 || fd == 2) {
        tosh_out_fn sink = fd == 1 ? sh->out : sh->err;
        void *ctx = fd == 1 ? sh->ctx : sh->err_ctx;
        if (sink != tosh_fd_sink) { if (sink) sink(ctx, s, (int)n); return 0; }
        fd = (int)(long)ctx;
    }
    return write_all(fd, s, n);
}

void tosh_emit(struct tosh *sh, const char *s) { tosh_put(sh, 1, s, strlen(s)); }

void tosh_emit_int(struct tosh *sh, int v) {
    char b[16];
    struct k_text t;
    K_TEXT_OVER(&t, b);
    k_append(&t, "%d", v);
    tosh_emit(sh, b);
}

// What the SHELL says to the person at the prompt -- `^C`, `[1] 4` --
// which goes to the terminal, wherever the command's output does.
void tosh_notice(struct tosh *sh, const char *s) {
    if (sh->out) sh->out(sh->ctx, s, (int)strlen(s));
}

void tosh_notice_int(struct tosh *sh, int v) {
    char b[16];
    struct k_text t;
    K_TEXT_OVER(&t, b);
    k_append(&t, "%d", v);
    tosh_notice(sh, b);
}

// --- the map ------------------------------------------------------------------

static int is_own(const struct tosh *sh, int fd) {
    for (int i = 0; i < sh->nown; i++) if (sh->own[i] == fd) return 1;
    return 0;
}

// Notes that `fd` was opened here, for a command. **A FORKED CHILD CLOSES
// EVERY ONE IT DOES NOT USE** (tosh_io_apply()), or a pipe end it holds would
// keep a reader from ever seeing the end. A program started by a spawn
// gets 0, 1 and 2 alone.
int tosh_own(struct tosh *sh, int fd) {
    if (fd < 0) return fd;
    if (!UGROW(sh->own, sh->owncap, sh->nown + 1)) { close(fd); errno = ENOMEM; return -1; }
    sh->own[sh->nown++] = fd;
    return fd;
}

void tosh_own_close(struct tosh *sh, int fd) {
    for (int i = 0; i < sh->nown; i++) {
        if (sh->own[i] != fd) continue;
        sh->own[i] = sh->own[--sh->nown];
        close(fd);
        return;
    }
}

// In a process of its own, for good: makes its descriptors 0..9 what `io`
// says. All are copied out of the way first, then placed, since `2>&1 >f`
// reads one that another is about to replace.
void tosh_io_apply(struct tosh *sh, const int io[10]) {
    int t[10], want[10];
    for (int k = 0; k < 10; k++) {
        want[k] = io[k];
        t[k] = io[k] < 0 || (io[k] == k && !is_own(sh, k)) ? -1 : fcntl(io[k], F_DUPFD, 10);
    }
    for (int i = 0; i < sh->nown; i++) close(sh->own[i]);
    sh->nown = 0;
    for (int k = 0; k < 10; k++) {
        if (t[k] >= 0) { dup2(t[k], k); close(t[k]); }
        else if (want[k] < 0) close(k);
        sh->io[k] = want[k] < 0 ? -1 : k;
    }
}

void tosh_redirs_undo(struct tosh *sh, struct tosh_redirs *r) {
    if (!r->moved) return;
    for (int k = 0; k < 10; k++) if (r->moved & (1u << k)) sh->io[k] = r->old[k];
    for (int i = 0; i < r->nfds; i++) tosh_own_close(sh, r->fds[i]);
    // Its reader has gone, so a writer with more to say gets SIGPIPE.
    for (int i = 0; i < r->nwriters; i++) { int c; sys_waitpid(r->writers[i], &c); }
    free(r->fds);
    free(r->writers);
}

// `exec > f`: they stay. What a descriptor was is closed when nothing
// else can be using it.
void tosh_redirs_keep(struct tosh *sh, struct tosh_redirs *r) {
    for (int k = 0; k < 10 && !sh->frames; k++) {
        if (!(r->moved & (1u << k)) || !is_own(sh, r->old[k])) continue;
        int used = 0;
        for (int j = 0; j < 10; j++) if (sh->io[j] == r->old[k]) used = 1;
        if (!used) tosh_own_close(sh, r->old[k]);
    }
    free(r->fds);
    free(r->writers);
    // A script's own descriptors move with them, or `exec > log` in one
    // would hold the pipe it was started on open. A prompt's fd 0 stays.
    if (!sh->frames && !tosh_jobctl(sh)) tosh_io_apply(sh, sh->io);
}

static void redir_set(struct tosh *sh, struct tosh_redirs *r, int fd, int to) {
    if (!(r->moved & (1u << fd))) { r->moved |= 1u << fd; r->old[fd] = sh->io[fd]; }
    sh->io[fd] = to;
}

// A here-document's text as something to read: a pipe holding all of it,
// or, past what a pipe holds, one a child writes.
static int here_open(struct tosh *sh, struct tosh_redirs *r, const char *text) {
    int fds[2];
    if (pipe(fds) != 0) return -1;
    size_t n = strlen(text);
    if (n <= PIPE_BUF_SIZE) {
        tosh_fd_sink((void *)(long)fds[1], text, (int)n);
    } else {
        int pid = UGROW(r->writers, r->wcap, r->nwriters + 1) ? fork() : -1;
        if (pid < 0) { close(fds[0]); close(fds[1]); return -1; }
        if (pid == 0) {
            signal(SIGPIPE, SIG_DFL);
            signal(SIGINT, SIG_DFL);
            close(fds[0]);
            for (int i = 0; i < sh->nown; i++) close(sh->own[i]);
            tosh_fd_sink((void *)(long)fds[1], text, (int)n);
            _exit(0);
        }
        r->writers[r->nwriters++] = pid;
    }
    close(fds[1]);
    return fds[0];
}

int tosh_dev_fd(const char *path) {
    static const char *const STD[] = { "/dev/stdin", "/dev/stdout", "/dev/stderr" };
    for (int k = 0; k < 3; k++) if (strcmp(path, STD[k]) == 0) return k;
    if (strncmp(path, "/dev/fd/", 8) == 0 && path[8] >= '0' && path[8] <= '9' && !path[9]) return path[8] - '0';
    return -1;
}

static int redir_file(struct tosh *sh, const struct tosh_redir *d, const char *path) {
    int flags = O_RDONLY;
    struct stat st;
    switch (d->kind) {
    case R_OUT:
        // `set -C`: only a file that is there and is a plain one is refused.
        if ((sh->opts & TOSH_O_NOCLOBBER) && stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
            tosh_say(sh, "cannot write ", path, ": it exists (set -C; `>|` writes anyway)");
            return -1;
        }
        // fallthrough
    case R_CLOBBER: flags = O_WRONLY | O_CREAT | O_TRUNC; break;
    case R_APPEND:  flags = O_WRONLY | O_CREAT | O_APPEND; break;
    case R_RDWR:    flags = O_RDWR | O_CREAT; break;
    }
    int fd = open(path, flags, 0666);
    if (fd < 0)
        tosh_say(sh, d->kind == R_IN ? "cannot read " : "cannot write ", path, ": ",
                 strerror(errno));
    return fd;
}

// Applies a command's redirections, LEFT TO RIGHT, which is observable:
// `cat < missing > out` must not create `out`. 0 after saying why not,
// with nothing changed; -1 when an expansion failed.
int tosh_redirs_apply(struct tosh *sh, const struct tosh_redir *d, struct tosh_redirs *r) {
    memset(r, 0, sizeof *r);
    for (; d; d = d->next) {
        int mode = d->kind == R_HERE ? TOSH_X_HERE : TOSH_X_ONE;
        char *s = d->kind == R_HERE && d->literal ? strdup(d->word->text)
                                                  : tosh_expand_one(sh, d->word, 0, mode);
        int fd = -1, from = -1;
        if (!s) { tosh_redirs_undo(sh, r); return -1; }
        if (d->kind != R_HERE) from = tosh_dev_fd(s);
        if (d->kind == R_DUP || from >= 0) {
            if (s[0] >= '0' && s[0] <= '9' && !s[1]) from = s[0] - '0';
            if (strcmp(s, "-") == 0) {
                redir_set(sh, r, d->fd, -1);
            } else if (from < 0 || sh->io[from] < 0) {
                tosh_say(sh, s, from < 0 ? ": expected 0 to 9, or -, after `>&`" : ": is not open");
                free(s);
                tosh_redirs_undo(sh, r);
                return 0;
            } else {
                redir_set(sh, r, d->fd, sh->io[from]);
            }
            free(s);
            continue;
        }
        if (d->kind != R_HERE) {
            fd = redir_file(sh, d, s);
        } else if ((fd = here_open(sh, r, s)) < 0) {
            tosh_say(sh, "a here-document: ", strerror(errno));
        }
        free(s);
        if (fd >= 0) fd = tosh_own(sh, fd);
        if (fd >= 0 && !UGROW(r->fds, r->cap, r->nfds + 1)) { tosh_own_close(sh, fd); fd = -1; }
        if (fd < 0) { tosh_redirs_undo(sh, r); return 0; }
        r->fds[r->nfds++] = fd;
        redir_set(sh, r, d->fd, fd);
    }
    return 1;
}

