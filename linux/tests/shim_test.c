// shim_test -- what the Linux shim promises beyond SaunaOS's own /tests:
// where a path leads, whose a shared name is, and the races of a thread's
// end. Run by tools/hostchecks/linux_shim_hostcheck.py over a root that is
// NOT sealed, with the host's own files in reach.
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "rt/sys.h"

static int g_bad;

static void check(int ok, const char *what) {
    printf("shim_test: %s%s\n", ok ? "ok   " : "FAIL ", what);
    g_bad += !ok;
}

// This root's own file, not the host's: its first line says so.
static int is_ours(const char *path) {
    char b[8] = { 0 };
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    long n = read(fd, b, 7);
    close(fd);
    return n == 7 && !strcmp(b, "shimtst");
}

static void *nothing(void *p) { return p; }

int main(void) {
    char cwd[512];
    struct stat st;

    check(is_ours("/etc/shim-mark"), "/etc is the root's");
    check(chdir("/") == 0 && getcwd(cwd, sizeof cwd) && !strcmp(cwd, "/"), "chdir to / and back by name");
    check(is_ours("etc/shim-mark"), "a relative path from / is the root's too");
    check(chdir("/tmp") == 0 && is_ours("../etc/shim-mark"), "...and one that climbs with ..");
    check(chdir("/usr/share") == 0 && getcwd(cwd, sizeof cwd) && !strcmp(cwd, "/usr/share"), "the root's /usr/share by its name");
    check(stat("/host/usr/bin/env", &st) == 0 && stat("/usr/bin/env", &st) != 0, "the host's /usr is under /host");
    check(chdir("/host/usr/bin") == 0 && getcwd(cwd, sizeof cwd) && !strcmp(cwd, "/host/usr/bin") && stat("env", &st) == 0,
          "...and getcwd() there says so");
    chdir("/");

    static char far[600];
    memset(far, 'x', sizeof far - 1);
    far[0] = '/';
    check(stat(far, &st) != 0, "a 600-character path is refused, traced or not");

    // A joiner may read the thread's word just as the thread changes it.
    int joined = 0;
    for (int i = 0; i < 4000; i++) {
        pthread_t t;
        if (pthread_create(&t, 0, nothing, 0) == 0 && pthread_join(t, 0) == 0) joined++;
    }
    check(joined == 4000, "4000 threads joined as they started");

    // Another program's live name is not ours to take away.
    int up[2], done[2], code = -1;
    char c;
    pipe(up);
    pipe(done);
    int pid = fork();
    if (!pid) {
        close(done[1]);
        int fd = sys_shm_open("shimt-name", 4096, SHM_CREATE | SHM_PUBLIC);
        write(up[1], fd >= 0 ? "y" : "n", 1);
        read(done[0], &c, 1);
        _exit(0);
    }
    read(up[0], &c, 1);
    errno = 0;
    check(c == 'y' && sys_shm_unlink("shimt-name") < 0 && errno == EPERM, "a live program's shared name is its own");
    close(done[1]);
    sys_waitpid(pid, &code);
    check(sys_shm_open("shimt-name", 0, 0) < 0, "...and goes with it");

    gid_t one[1];
    int n = getgroups(0, 0);
    check(n <= 1 || (getgroups(1, one) < 0 && errno == EINVAL), "getgroups() into too small a list is EINVAL");

    const char *zone = getenv("SHIM_ZONE_MINUTES");   // what the runner knows of the host's
    tzset();
    check(!zone || timezone == -60l * atoi(zone), "localtime() is the host's zone");
    return g_bad;
}
