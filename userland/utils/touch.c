// touch -- set a file's modification time, creating it empty if it does
// not exist.
//
// Creating is open() with O_CREAT, so the creation rules stay in one
// place. The time is utimensat()'s; a disc or a network share cannot be
// told one and says so (ENOTSUP). There is no -a or -m: a file here has
// one time to set, not two (st_atim is st_mtim).
#include "base/cmd.h"
#include "base/uargs.h"
#include "base/uwhen.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int o_no_create;
static const char *o_date, *o_ref;

static const struct uargs_opt OPTS[] = {
    { "no-create", 'c', 0, "do not create a file that does not exist", &o_no_create, 0, 0 },
    { "date", 'd', "STRING", "STRING's moment, not now: " UWHEN_FORMS, 0, &o_date, 0 },
    { "reference", 'r', "FILE", "FILE's time, not now", 0, &o_ref, 0 },
    { 0, 0, 0, 0, 0, 0, 0 },
};

static const struct uargs_prog PROG = {
    .name = "touch",
    .usage = "[OPTION]... FILE...",
    .summary = "Set each FILE's modification time to now, creating it empty if it does not exist.",
    .opts = OPTS,
};

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (a.argc < 1) return uargs_error(&PROG, "missing file operand");
    if (o_date && o_ref) return uargs_error(&PROG, "give -d or -r, not both");

    struct timespec when[2] = { { 0, UTIME_OMIT }, { 0, UTIME_NOW } };
    if (o_date) {
        clock_gettime(CLOCK_REALTIME, &when[1]);
        if (!uwhen_parse(o_date, 0, &when[1])) {
            fprintf(stderr, "touch: invalid date '%s'\n", o_date);
            return 1;
        }
    } else if (o_ref) {
        struct stat st;
        if (stat(o_ref, &st) < 0) {
            cmd_fail("touch", o_ref);
            return 1;
        }
        when[1] = st.st_mtim;
    }

    int failed = 0;
    for (int i = 0; i < a.argc; i++) {
        const char *path = a.argv[i];
        int made = 0;
        if (access(path, F_OK) != 0 && errno == ENOENT) {
            if (o_no_create) continue;
            int fd = open(path, O_WRONLY | O_CREAT, 0666);
            if (fd < 0) {
                cmd_fail("touch", path);
                failed = 1;
                continue;
            }
            close(fd);
            made = 1;
        }
        if (made && !o_date && !o_ref) continue;   // new, so it is already now's
        if (utimensat(AT_FDCWD, path, when, 0) != 0) {
            cmd_fail("touch", path);
            failed = 1;
        }
    }
    return failed;
}
