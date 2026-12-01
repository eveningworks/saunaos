// The monitor ring end to end: a child's known sequence of calls arrives
// in order with its resolved paths, results and details, the monitor's own
// calls never appear, and a second monitor is refused while one runs.
// Needs root (SYS_PMON is an admin row); the suite runs as root.
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "rt/sys.h"
#include "syscall_abi.h"
#include "base/upmon.h"
#include "base/utest.h"

#define DIR "/tmp/pmon_test"

static int child(void) {
    sys_mkdir(DIR);
    sys_chdir(DIR);
    int fd = sys_open("a", SYS_O_WRITE | SYS_O_CREAT);   // relative: the ring names it absolute
    if (fd < 0) return 2;
    sys_write(fd, "hello", 5);
    sys_close(fd);
    struct sys_stat st;
    sys_stat(DIR "/missing", &st);
    sys_rename(DIR "/a", DIR "/b");
    sys_unlink(DIR "/b");
    return 7;
}

struct want { const char *op, *path, *result; };

static const struct want WANT[] = {
    { "Create folder", DIR, "SUCCESS" },
    { "Change folder", DIR, "SUCCESS" },
    { "Open",   DIR "/a", "SUCCESS" },
    { "Write",  DIR "/a", "SUCCESS" },
    { "Close",  DIR "/a", "SUCCESS" },
    { "Stat",   DIR "/missing", "NAME NOT FOUND" },
    { "Rename", DIR "/a -> " DIR "/b", "SUCCESS" },
    { "Delete", DIR "/b", "SUCCESS" },
    { "Exit",   "", "SUCCESS" },
};
#define NWANT (int)(sizeof WANT / sizeof WANT[0])

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "child")) return child();
    utest_begin("pmon_test", "the monitor ring records a process's calls in order", UTEST_VERDICT_FILE);

    struct upmon m;
    if (upmon_start(&m, 256, PMON_CLASS_ALL) < 0) {
        utest_checkf(0, "started the monitor (errno %d)", sys_errno());
        return utest_end();
    }
    struct upmon other;
    utest_check(upmon_start(&other, 16, PMON_CLASS_ALL) < 0, "a second monitor is refused while one runs");

    int pid = sys_spawn("/tests/pmon_test", "child", -1), status = -1;
    if (pid > 0) sys_waitpid(pid, &status);
    utest_checkf(status == 7, "the child ran its calls (exit %d)", status);

    int at = 0, mine = 0, write_bytes = -1, timed = 0;
    char op[40], path[512], res[40];
    const struct pmon_rec *r;
    while ((r = upmon_next(&m)) != 0) {
        if (r->tgid == sys_getpid()) mine++;
        if (r->tgid != pid || at >= NWANT) continue;
        upmon_op_name(r, op, sizeof op);
        upmon_path(r, path, sizeof path);
        upmon_result(r, res, sizeof res);
        const struct want *w = &WANT[at];
        if (strcmp(op, w->op) || strcmp(path, w->path) || strcmp(res, w->result)) continue;
        if (r->op == SYS_WRITE) write_bytes = (int)r->d[0];
        if (r->op == SYS_OPEN && r->dur_ns > 0) timed = 1;
        if (r->op == PMON_OP_EXIT) utest_checkf(r->d[0] == 7, "the exit carries the status (%lu)",
                                                (unsigned long)r->d[0]);
        at++;
    }
    utest_checkf(at == NWANT, "every expected event arrived in order (%d of %d; stuck at \"%s\")",
                 at, NWANT, at < NWANT ? WANT[at].op : "-");
    utest_checkf(write_bytes == 5, "the write carries its byte count (%d)", write_bytes);
    utest_check(timed, "the open carries a duration");
    utest_checkf(mine == 0, "the monitor's own calls are not recorded (%d were)", mine);
    utest_checkf(upmon_dropped(&m) == 0, "nothing was dropped (%lu)", (unsigned long)upmon_dropped(&m));
    upmon_stop(&m);
    utest_check(upmon_start(&other, 16, 0) == 0, "after the stop, another monitor may start");
    upmon_stop(&other);
    sys_unlink(DIR);
    return utest_end();
}
