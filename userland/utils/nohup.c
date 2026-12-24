// nohup -- run a command that the terminal's closing does not end.
//
// SIGHUP ignored across the exec (an ignored signal stays ignored), and
// the terminal itself let go of, as coreutils does: input from /dev/null,
// output appended to nohup.out -- a write to a closed terminal fails.
#include "base/uargs.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const struct uargs_prog PROG = {
    .name = "nohup",
    .usage = "COMMAND [ARGUMENT]...",
    .summary = "Run COMMAND so that it goes on when the terminal it was started from is closed.",
    .notes = "Output that would go to the terminal is appended to nohup.out here, or in the home\n"
             "folder when that cannot be written. Add & to have the prompt back at once.\n"
             "Exit status: COMMAND's; 125 when nohup failed, 126 when COMMAND cannot run, 127\n"
             "when it is not found.\n"
             "  nohup make all &    nohup wget http://host/big.iso > get.log &",
    .first_operand_ends_options = 1,
};

// Under umask 0177: the kernel makes a file 0755 by the umask and does not hear
// open()'s 0600, and what a command prints is its owner's business.
static int out_file(char *name, size_t cap) {
    snprintf(name, cap, "nohup.out");
    int fd = open(name, O_WRONLY | O_CREAT | O_APPEND, 0600);
    const char *home = getenv("HOME");
    if (fd >= 0 || !home || !*home) return fd;
    int e = errno;
    snprintf(name, cap, "%s/nohup.out", home);
    fd = open(name, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0) errno = e;
    return fd;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status == UARGS_USAGE ? 125 : a.status;
    if (!a.argc) { uargs_error(&PROG, "no command given"); return 125; }
    int in = isatty(0), out = isatty(1), err = isatty(2);
    if (in) {
        int fd = open("/dev/null", O_RDONLY);
        if (fd < 0 || dup2(fd, 0) < 0) { fprintf(stderr, "nohup: /dev/null: %s\n", strerror(errno)); return 125; }
        if (fd > 2) close(fd);
    }
    if (out) {
        static char name[PATH_MAX];
        mode_t was = umask(0177);
        int fd = out_file(name, sizeof name);
        umask(was);
        if (fd < 0) { fprintf(stderr, "nohup: nohup.out: %s\n", strerror(errno)); return 125; }
        fprintf(stderr, "nohup: appending output to '%s'\n", name);
        if (dup2(fd, 1) < 0) { fprintf(stderr, "nohup: %s\n", strerror(errno)); return 125; }
        if (fd > 2) close(fd);
    }
    signal(SIGHUP, SIG_IGN);
    // The terminal's stderr LAST, and kept aside: a command that cannot run
    // is said to the person, not to the file.
    int say = -1;
    if (err) {
        say = dup(2);
        if (say >= 0) fcntl(say, F_SETFD, FD_CLOEXEC);
        if (dup2(1, 2) < 0) { fprintf(stderr, "nohup: %s\n", strerror(errno)); return 125; }
    }
    a.argv[a.argc] = 0;   // uargs leaves what stood after the operands (env.c)
    execvp(a.argv[0], a.argv);
    int e = errno;
    if (say >= 0) dup2(say, 2);
    fprintf(stderr, "nohup: %s: %s\n", a.argv[0], strerror(e));
    return e == ENOENT ? 127 : 126;
}
