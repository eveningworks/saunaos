// THE IO WATCH COUNTS A WATCHED THREAD'S FILESYSTEM CALLS, AND NOTHING ELSE.
//
// SYS_PRCTL's PR_SET_IOWATCH (kernel/iowatch.h): while on, every take of a
// mount's lock by THIS thread adds to its proc_info `iowatch_hits`.
//
//   off     a stat before the watch is on counts nothing
//   path    a stat on /etc counts
//   fd      a read() on a file already open counts: the call that waits on
//           the disk is not always one that names a path
//   free    getpid, the clock and fs_generation polls take no mount's lock
//   thread  another thread's stats count in neither thread
//   stop    turned off, a stat counts nothing and the count is kept
//   fault   touching a file mapping's pages counts: a page fault reads too
//   current after mlockall(MCL_CURRENT), touching another mapping of the
//           file counts nothing -- it was read in by the call
//   future  after MCL_FUTURE, a NEW mapping is read in at its mmap
//
// The mapped file is on the disk and outside /bin, /lib and /tests, so
// no page of it comes from the image cache without a read.
//
// It must be SPAWNED, not `run` -- it runs a thread.
#include <stdint.h>
#include <string.h>
#include <pthread.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/mman.h>
#include "rt/sys.h"
#include "base/utest.h"

static uint32_t hits(void) {
    struct proc_info pi;
    memset(&pi, 0, sizeof pi);
    return sys_proc_info(PROC_INFO_SELF, &pi) == 0 ? pi.iowatch_hits : 0xFFFFFFFFu;
}

static void stat_root(int n) {
    struct sys_stat st;
    for (int i = 0; i < n; i++) sys_stat("/etc", &st);
}

#define MAPPED "/var/tmp/iowatch_test.map"
#define MAP_PAGES 16

// Every page read once; the sum keeps the reads from being optimised out.
static unsigned touch(const volatile unsigned char *m) {
    unsigned sum = 0;
    for (int i = 0; i < MAP_PAGES; i++) sum += m[i * 4096];
    return sum;
}

static void *map_it(int fd) {
    void *m = mmap(NULL, MAP_PAGES * 4096, PROT_READ, MAP_PRIVATE, fd, 0);
    return m == MAP_FAILED ? NULL : m;
}

static void *other(void *arg) {
    stat_root(20);
    *(uint32_t *)arg = hits();
    return 0;
}

int main(void) {
    utest_begin("iowatch_test", "the io watch counts a watched thread's filesystem calls", UTEST_VERDICT_FILE);

    // EVERY MEASUREMENT BEFORE ANY CHECK: a check writes the verdict file,
    // which is a filesystem call of this thread's too.
    int fd = open("/tests/iowatch_test", O_RDONLY);   // this program: always there
    stat_root(3);
    uint32_t off = hits();

    int on_rc = sys_prctl(PR_SET_IOWATCH, 1);
    uint32_t h0 = hits();
    stat_root(1);
    uint32_t h1 = hits();

    char buf[16];
    long got = fd >= 0 ? read(fd, buf, sizeof buf) : -1;
    uint32_t h2 = hits();

    for (int i = 0; i < 50; i++) {
        (void)sys_getpid();
        (void)sys_monotonic_ns();
        (void)sys_fs_generation();
    }
    uint32_t h3 = hits();

    pthread_t t;
    uint32_t theirs = 0xFFFFFFFFu;
    int made = pthread_create(&t, NULL, other, &theirs) == 0;
    if (made) pthread_join(t, NULL);
    uint32_t h4 = hits();

    int off_rc = sys_prctl(PR_SET_IOWATCH, 0);
    stat_root(3);
    uint32_t h5 = hits();

    // The mappings: two of one file made before any touch, a third after
    // MCL_FUTURE. Made unwatched; only the touches and mlockall are.
    static unsigned char page[4096];
    int mfd = open(MAPPED, O_RDWR | O_CREAT | O_TRUNC);
    int wrote = mfd >= 0;
    for (int i = 0; wrote && i < MAP_PAGES; i++) {
        memset(page, 'a' + i, sizeof page);
        wrote = write(mfd, page, sizeof page) == (long)sizeof page;
    }
    unsigned char *m1 = wrote ? map_it(mfd) : NULL, *m2 = wrote ? map_it(mfd) : NULL;
    sys_prctl(PR_SET_IOWATCH, 1);
    uint32_t f0 = hits();
    unsigned s1 = m1 ? touch(m1) : 0;
    uint32_t f1 = hits();
    int lock_rc = mlockall(MCL_CURRENT | MCL_FUTURE);
    uint32_t f2 = hits();
    unsigned s2 = m2 ? touch(m2) : 0;
    uint32_t f3 = hits();
    sys_prctl(PR_SET_IOWATCH, 0);
    unsigned char *m3 = wrote ? map_it(mfd) : NULL;
    sys_prctl(PR_SET_IOWATCH, 1);
    uint32_t f4 = hits();
    unsigned s3 = m3 ? touch(m3) : 0;
    uint32_t f5 = hits();
    sys_prctl(PR_SET_IOWATCH, 0);

    utest_checkf(off == 0, "off: unwatched stats count nothing (%u)", off);
    utest_check(on_rc == 0 && off_rc == 0, "PR_SET_IOWATCH 1 and 0 answer 0");
    utest_checkf(h1 > h0, "path: a stat on /etc counts (+%u)", h1 - h0);
    utest_checkf(got >= 0 && h2 > h1, "fd: a read() on an open file counts (+%u, read %ld)", h2 - h1, got);
    utest_checkf(h3 == h2, "free: getpid, the clock and fs_generation count nothing (+%u)", h3 - h2);
    utest_checkf(made && theirs == 0 && h4 == h3,
                 "thread: another thread's 20 stats count in neither (theirs %u, ours +%u)", theirs, h4 - h3);
    utest_checkf(h5 == h4 && h5 > 0, "stop: off, stats count nothing and the count is kept (%u)", h5);
    utest_check(m1 && m2 && m3, "three mappings of a 16-page file on the disk");
    unsigned want = 0;
    for (int i = 0; i < MAP_PAGES; i++) want += (unsigned)('a' + i);
    utest_checkf(m1 && s1 == want && f1 > f0, "fault: touching a file mapping counts (+%u)", f1 - f0);
    utest_checkf(lock_rc == 0 && f2 > f1, "mlockall(MCL_CURRENT|MCL_FUTURE) answers 0 and reads (+%u)", f2 - f1);
    utest_checkf(m2 && s2 == want && f3 == f2, "current: the other mapping was read in, touching it counts nothing (+%u)", f3 - f2);
    utest_checkf(m3 && s3 == want && f5 == f4, "future: a later mapping is read in at mmap, touching it counts nothing (+%u)", f5 - f4);
    if (mfd >= 0) close(mfd);
    unlink(MAPPED);

    if (fd >= 0) close(fd);
    return utest_end();
}
