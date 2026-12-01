// A permission check's walk up a path takes no mount's lock for a folder
// it has seen (kernel/dirattr.h): asked by uid 1000, whose every path
// call checks search on each folder above it.
//
//   free     a warm fs_generation_of() three folders deep takes no lock --
//            neither a mount's nor the kernel's (an MPSAFE row, answered
//            from the cache with interrupts off)
//   stat     a warm stat() takes ONE: its own entry's, none for the walk
//   refused  a 0700 folder of root's still refuses below it, cold and warm
//   changed  root opens that folder (chmod 0755): the child's next call,
//            cache warm, gets in -- the forget reached it
//
// What a broken version would still pass, and what stops it: as root no
// walk runs at all, so the counting is done by a child started as 1000
// with CRED_PERM_ENFORCE. A cache that never hit fails `free` (a cold walk
// takes one lock per folder, seven here). `changed` proves the walk sees a
// chmod end to end, not which forget did it -- any rename on the machine
// between the children forgets too; dirattr_test's KTEST pins each forget.
// SPAWNED by tools/tests/gate/usertest_run.py as root.
#include "cred_abi.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "rt/sys.h"
#include "syscall_abi.h"
#include "base/utest.h"
#include "query_abi.h"

#define SELF   "/tests/pathwalk_test"
#define D      "/var/tmp/pathwalk"
#define DEEP   D "/a/b/c"
#define SHUT   D "/shut"
#define ROUNDS 50
#define LOCKLESS_CALLS 5000

// fs_generation_of's lock-free answers so far (QUERY_BKLSTAT's row).
static uint64_t lockless_gens(void) {
    struct query_bklstat r;
    QUERY_FOREACH(QUERY_BKLSTAT, r, i) {
        if (r.kind == QUERY_BKLSTAT_SYSCALL && r.id == SYS_FS_GENERATION_OF) return r.lockless;
    }
    return 0;
}

static uint32_t hits(void) {
    struct proc_info pi;
    memset(&pi, 0, sizeof pi);
    return sys_proc_info(PROC_INFO_SELF, &pi) == 0 ? pi.iowatch_hits : 0xFFFFFFFFu;
}

// As uid 1000: the first check that goes wrong, by number, or 0. The
// counts go to stdout for the log.
static int child_main(const char *phase) {
    if (!strcmp(phase, "--after")) {
        // Root has opened SHUT since --child warmed the cache with it shut.
        return sys_fs_generation_of(SHUT "/x") >= 0 ? 0 : 1;
    }
    struct sys_stat st;
    if (sys_fs_generation_of(DEEP "/x") < 0) return 1;   // cold: fills the walk
    if (sys_stat(DEEP, &st) != 0) return 2;
    // A rename ANYWHERE empties the cache (an app's save-by-rename), so a
    // round that met one is run again; three in a row would be a cache
    // that does not hold.
    uint32_t gen_takes = 0, stat_takes = 0;
    for (int round = 0; round < 3; round++) {
        sys_prctl(PR_SET_IOWATCH, 1);
        uint32_t h0 = hits();
        for (int i = 0; i < ROUNDS; i++) (void)sys_fs_generation_of(DEEP "/x");
        uint32_t h1 = hits();
        for (int i = 0; i < ROUNDS; i++) (void)sys_stat(DEEP, &st);
        uint32_t h2 = hits();
        sys_prctl(PR_SET_IOWATCH, 0);
        gen_takes = h1 - h0;
        stat_takes = h2 - h1;
        printf("pathwalk: round %d: %d warm generation_of calls took %u locks, %d stats took %u\n",
               round, ROUNDS, gen_takes, ROUNDS, stat_takes);
        if (gen_takes == 0 && stat_takes == ROUNDS) break;
    }
    if (gen_takes != 0) return 3;
    if (stat_takes != ROUNDS) return 4;
    // NOR THE KERNEL'S: the count is the whole machine's, and the desktop's
    // pollers add to it meanwhile -- so many calls that theirs, a few a
    // second, cannot make up the number if this process's took the lock.
    uint64_t l0 = lockless_gens();
    for (int i = 0; i < LOCKLESS_CALLS; i++) (void)sys_fs_generation_of(DEEP "/x");
    uint64_t lockless = lockless_gens() - l0;
    printf("pathwalk: %d warm generation_of calls, %llu answered lock-free\n", LOCKLESS_CALLS,
           (unsigned long long)lockless);
    if (lockless < LOCKLESS_CALLS) return 6;
    errno = 0;
    int a = sys_fs_generation_of(SHUT "/x") < 0 && errno == EACCES;
    errno = 0;
    int b = sys_fs_generation_of(SHUT "/x") < 0 && errno == EACCES;
    if (!a || !b) return 5;
    return 0;
}

static int run_as_1000(const char *arg) {
    static const uint32_t groups[] = { 1000 };
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.args = arg;
    o.flags = SPAWN_CREDS;
    o.uid = 1000;
    o.gid = 1000;
    o.groups = groups;
    o.ngroups = 1;
    o.cred_flags = CRED_PERM_ENFORCE;
    int pid = sys_spawn_opts(SELF, &o);
    if (pid <= 0) return -3000;
    int code = -1;
    return sys_waitpid(pid, &code) == pid ? code : -1000;
}

int main(int argc, char **argv) {
    if (argc > 1) return child_main(argv[1]);

    utest_begin("pathwalk_test", "a warm permission walk takes no mount lock, and forgets a chmod",
                UTEST_VERDICT_FILE);
    mkdir(D, 0755);
    mkdir(D "/a", 0755);
    mkdir(D "/a/b", 0755);
    mkdir(DEEP, 0755);
    mkdir(SHUT, 0755);
    utest_check(chmod(D, 0755) == 0 && chmod(D "/a", 0755) == 0 && chmod(D "/a/b", 0755) == 0 &&
                chmod(DEEP, 0755) == 0 && chmod(SHUT, 0700) == 0,
                "the fixture: three open folders deep, and a 0700 one of root's");

    int code = run_as_1000("--child");
    utest_checkf(code == 0, "as 1000: warm walks take no lock (nor the kernel's), a stat one, a shut folder refuses "
                            "(first wrong check %d)", code);
    utest_check(chmod(SHUT, 0755) == 0, "root opens the shut folder");
    code = run_as_1000("--after");
    utest_checkf(code == 0, "as 1000: the opened folder lets the walk through (%d)", code);

    rmdir(DEEP);
    rmdir(D "/a/b");
    rmdir(D "/a");
    rmdir(SHUT);
    rmdir(D);
    return utest_end();
}
