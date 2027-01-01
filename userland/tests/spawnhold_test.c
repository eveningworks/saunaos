// A SPAWN HELD STOPPED HOLDS ITS OWN CHILD, AND NO SIBLING THREAD'S.
//
// SPAWN_STOPPED (and SPAWN_SETSID and SPAWN_FOREGROUND, which hold the child
// while its session is set) is armed before the spawn and taken by it, and
// the spawn sleeps loading the program. Keyed by the PROCESS, as it was
// until 2027-01-01, another thread's spawn in that time started ITS child
// stopped, with nobody to continue it -- or finished first, and its disarm
// let the held child run.
//
// So: one thread spawns children stopped, and wants each still there until
// it is continued; another spawns plain ones, and wants each to run and
// exit. Both are this program with an argument, which exits at once.
//
// It must be SPAWNED, not `run`: it has threads and children.
#include <pthread.h>
#include <string.h>
#include "rt/sys.h"
#include "base/utest.h"

#define SELF   "/tests/spawnhold_test"
#define ROUNDS 150
#define GIVE_UP_MS 5000   // a hang guard: a child nobody continues never exits

static volatile int g_stuck, g_plain, g_failed;

static int reap(int pid) {
    int code = -1;
    for (int ms = 0; ms < GIVE_UP_MS; ms++) {
        if (sys_waitpid_nohang(pid, &code) != SYS_RETRY) return code;
        sys_sleep_ms(1);
    }
    return -1;
}

static void *plain(void *arg) {
    (void)arg;
    for (int i = 0; i < ROUNDS && g_stuck < 3; i++) {
        int pid = sys_spawn(SELF, "--child", -1);
        if (pid <= 0) { g_failed++; continue; }
        g_plain++;
        if (reap(pid) != 0) {
            g_stuck++;
            sys_kill(pid, SIGKILL);
            reap(pid);
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--child")) return 0;
    utest_begin("spawnhold_test", "a child held stopped is its own spawner's", UTEST_VERDICT_FILE);

    pthread_t t;
    if (pthread_create(&t, NULL, plain, NULL)) {
        utest_check(0, "a second thread starts");
        return utest_end();
    }
    int held = 0, early = 0, lost = 0, failed = 0;
    for (int i = 0; i < ROUNDS; i++) {
        int pid = sys_spawn_flags(SELF, "--child", -1, 0, 0, SPAWN_STOPPED);
        if (pid <= 0) { failed++; continue; }
        held++;
        sys_sleep_ms(3);
        int code;
        if (sys_waitpid_nohang(pid, &code) != SYS_RETRY) { early++; continue; }
        sys_kill(pid, SIGCONT);
        if (reap(pid) != 0) lost++;
    }
    pthread_join(t, NULL);
    utest_checkf(held == ROUNDS && !failed && !g_failed, "every spawn gave a child: %d held, %d plain, "
                 "%d refused", held, g_plain, failed + g_failed);
    utest_checkf(!early, "a held child waits to be continued: %d of %d ran first", early, held);
    utest_checkf(!lost, "a continued child runs and exits: %d of %d did not", lost, held);
    utest_checkf(!g_stuck, "a plain child is never held: %d of %d were", g_stuck, g_plain);
    return utest_end();
}
