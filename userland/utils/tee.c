// tee -- standard input to standard output AND to files.
//
// read() and write(), not stdio: what arrives goes on at once, so
// `make | tee build.log` shows the build as it runs. A file that fails
// is reported and dropped; the others, and standard output, go on.
#include "base/uargs.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int o_append, o_ignore_int;

static const struct uargs_opt OPTS[] = {
    { "append", 'a', 0, "add to the FILEs rather than replacing them", &o_append, 0, 0 },
    { "ignore-interrupts", 'i', 0, "ignore Ctrl-C (SIGINT)", &o_ignore_int, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "tee",
    .usage = "[OPTION]... [FILE]...",
    .summary = "Copy standard input to standard output and to each FILE.",
    .opts = OPTS,
    .notes = "  make 2>&1 | tee build.log    dmesg | tee -a boot.txt | grep usb",
};

static int write_all(int fd, const char *b, size_t n) {
    while (n) {
        ssize_t w = write(fd, b, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        b += w;
        n -= (size_t)w;
    }
    return 0;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (o_ignore_int) signal(SIGINT, SIG_IGN);

    int n = a.argc, failed = 0;
    int *fds = malloc((size_t)(n + 1) * sizeof *fds);
    if (!fds) { perror("tee"); return 1; }
    fds[0] = 1;
    for (int i = 0; i < n; i++) {
        fds[i + 1] = open(a.argv[i], O_WRONLY | O_CREAT | (o_append ? O_APPEND : O_TRUNC), 0644);
        if (fds[i + 1] < 0) {
            fprintf(stderr, "tee: %s: %s\n", a.argv[i], strerror(errno));
            failed = 1;
        }
    }

    static char buf[65536];
    for (;;) {
        ssize_t r = read(0, buf, sizeof buf);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) {
            perror("tee: standard input");
            failed = 1;
            break;
        }
        if (r == 0) break;
        for (int i = 0; i <= n; i++) {
            if (fds[i] < 0 || !write_all(fds[i], buf, (size_t)r)) continue;
            fprintf(stderr, "tee: %s: %s\n", i ? a.argv[i - 1] : "standard output", strerror(errno));
            if (i) close(fds[i]);
            fds[i] = -1;
            failed = 1;
        }
    }
    for (int i = 1; i <= n; i++)
        if (fds[i] >= 0 && close(fds[i]) < 0) {
            fprintf(stderr, "tee: %s: %s\n", a.argv[i - 1], strerror(errno));
            failed = 1;
        }
    free(fds);
    return failed;
}
