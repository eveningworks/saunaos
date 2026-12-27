// ucapture.c -- run a program and take its standard output (ucapture.h).
#include "base/ucapture.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>
#include "rt/sys.h"

extern char **environ;

// `bin` started with its standard output down a pipe: its pid, *out the pipe's other end; or below 0.
static int start(const char *bin, char *const argv[], int *out) {
    int fds[2];
    if (sys_pipe(fds) < 0) return -1;
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.env = environ;   // NULL is an EMPTY environment: no XDG folders, no person's settings
    o.argv = (char **)argv;
    o.stdout_fd = fds[1];
    o.stderr_fd = SPAWN_FD_LOG;
    int pid = sys_spawn_opts(bin, &o);
    sys_close(fds[1]);
    if (pid < 0) sys_close(fds[0]);
    *out = fds[0];
    return pid;
}

char *ucapture(const char *bin, char *const argv[]) {
    int fd, pid = start(bin, argv, &fd);
    if (pid < 0) return 0;
    char *out = 0;
    size_t n = 0, cap = 0;
    for (;;) {
        if (cap - n < 4096) {
            char *g = realloc(out, cap = cap ? cap * 2 : 16384);
            if (!g) { free(out); out = 0; break; }
            out = g;
        }
        int got = sys_read(fd, out + n, (int)(cap - n - 1));
        if (got <= 0) break;
        n += (size_t)got;
    }
    sys_close(fd);
    sys_waitpid(pid, 0);
    if (out) out[n] = 0;
    return out;
}

int ucapture_lines(const char *bin, char *const argv[], volatile int *pid,
                   void (*line)(void *ctx, char *line), void *ctx) {
    int fd, id = start(bin, argv, &fd);
    if (id < 0) return -1;
    if (pid) __atomic_store_n(pid, id, __ATOMIC_RELEASE);
    char *b = 0;
    size_t n = 0, cap = 0;
    for (;;) {
        if (cap - n < 1024) {
            char *g = realloc(b, cap = cap ? cap * 2 : 4096);
            if (!g) break;                       // the pipe closed under it ends the program
            b = g;
        }
        ssize_t got = read(fd, b + n, cap - n - 1);
        if (got < 0 && errno == EINTR) continue;
        if (got <= 0) break;
        b[n += (size_t)got] = 0;
        char *at = b;
        for (char *end; (end = strchr(at, '\n')); at = end + 1) { *end = 0; line(ctx, at); }
        n -= (size_t)(at - b);
        memmove(b, at, n + 1);
    }
    if (n) line(ctx, b);
    free(b);
    close(fd);
    // Before it is waited for: until then its number is nobody else's.
    if (pid) __atomic_store_n(pid, 0, __ATOMIC_RELEASE);
    int st = 0;
    while (waitpid(id, &st, 0) < 0) if (errno != EINTR) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}
