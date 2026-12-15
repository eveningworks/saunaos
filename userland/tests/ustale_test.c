// base/ustale.h: a program renamed over while it runs is reported, one
// that is not is not -- the question System Update's "Restart needed" tab
// asks. A copy of /bin/sleep runs from /var/tmp, and an update's way of
// replacing it (a new file renamed over the path) is done to it.
#include "base/utest.h"
#include "base/ustale.h"
#include "rt/sys.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PROG "/var/tmp/ustale_sleep"
#define NEXT PROG ".new"

static int copy(const char *from, const char *to) {
    int in = open(from, O_RDONLY);
    if (in < 0) return 0;
    int out = open(to, O_WRONLY | O_CREAT | O_TRUNC);
    if (out < 0) { close(in); return 0; }
    static char buf[4096];
    ssize_t n;
    int ok = 1;
    while ((n = read(in, buf, sizeof buf)) > 0)
        if (write(out, buf, (size_t)n) != n) { ok = 0; break; }
    close(in);
    close(out);
    return ok && n == 0;
}

static int listed(int pid) {
    struct ustale *list = 0;
    int cap = 0, n = ustale_list(&list, &cap), found = 0;
    for (int i = 0; i < n; i++)
        if (list[i].pid == pid && !strcmp(list[i].path, PROG)) found = 1;
    free(list);
    return found;
}

int main(void) {
    utest_begin("ustale_test", "a program replaced while it runs is reported stale", 0);
    if (!copy("/bin/sleep", PROG)) return utest_skip("cannot copy /bin/sleep to " PROG);
    int pid = sys_spawn(PROG, "30", -1);
    utest_check(pid > 0, "the copy starts");
    if (pid > 0) {
        utest_check(!ustale_pid(pid), "a program nobody replaced is current");
        utest_check(!listed(pid), "...and is not in the list");
        int moved = copy("/bin/sleep", NEXT) && rename(NEXT, PROG) == 0;
        utest_check(moved, "a new copy is renamed over it");
        utest_check(ustale_pid(pid), "the running one is now stale");
        utest_check(listed(pid), "...and in the list, by its path");
        utest_check(!ustale_pid(sys_getpid()), "this test itself is current");
        sys_kill(pid, SIGKILL);
        int code;
        sys_waitpid(pid, &code);
        utest_check(!ustale_pid(pid), "a process that has gone is not stale");
    }
    unlink(PROG);
    unlink(NEXT);
    return utest_end();
}
