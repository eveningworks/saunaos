// A PROCESS THAT EXITS WITH A THREAD STILL RUNNING NEVER RUNS ANYTHING
// ON THE ADDRESS SPACE IT IS DESTROYING.
//
// The last thread out of a process tears its address space down, then
// becomes a zombie (scheduler_exit_group(), kernel/proc/sched_exit.c).
// A switch in between loaded the tables being freed: a sibling still
// running in ring 3 was chosen and resumed on them, and the exiting
// thread's own slot resumed onto them too. switch_to() now refuses to
// load a freed page table, so the break is a kernel stop rather than a
// silent use of memory somebody else may already own.
//
// So: children that start a thread which spins in ring 3, then exit
// from the main thread, reaped one by one.
//
// **WHAT A BROKEN VERSION WOULD STILL PASS: every run with interrupts
// off in syscalls** (`syscall_irq=off`), and nearly every one with them
// on. Evidence at the default boot, red there with the window widened by
// hand -- for the second check, a 2 ms spin in sys_thread_exit() (docs/roadmap/roadmap-details.md, "Interruptible syscalls").
//
// THE SAME EXIT WITH A THREAD THAT IS LEAVING BY ITSELF: one inside
// SYS_THREAD_EXIT when the process dies is waited for like any other, and
// is the last one out. It has to finish the process, not only itself, or
// the leader stays a zombie its parent cannot reap, its files open.
//
// It must be SPAWNED, not `run` -- it has children.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>
#include "rt/sys.h"
#include "base/utest.h"

#define SELF "/tests/grouprace_test"
#define CHILD_CODE 7

static volatile unsigned long g_spins;

static void *spin(void *arg) {
    (void)arg;
    for (;;) g_spins++;
    return 0;
}

static int child(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, spin, NULL) != 0) return 1;
    while (g_spins < 1000) sys_yield();   // the sibling is running
    exit(CHILD_CODE);
}

static volatile int g_said;

// Its last act before it ends is to say so, and the main thread exits on
// that -- not on a join, which returns with the thread already gone.
static void *leaver(void *arg) {
    g_said = 1;
    return arg;
}

static int child_leaving(int spins) {
    pthread_t t;
    if (pthread_create(&t, NULL, leaver, NULL) != 0) return 1;
    while (!g_said) sys_yield();
    for (volatile int i = 0; i < spins; i++) { }   // a different instant each time
    _exit(CHILD_CODE);
}

// Reaped within 5 s, or not at all: a blocking wait would be the hang.
static int reap(int pid, int *code) {
    unsigned long long end = sys_monotonic_ns() + 5000000000ull;
    int r;
    while ((r = sys_waitpid_nohang(pid, code)) == SYS_RETRY && sys_monotonic_ns() < end) sys_sleep_ms(1);
    return r == pid;
}

int main(int argc, char **argv) {
    int secs = 2;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--child")) return child();
        if (!strcmp(argv[i], "--child-leaving") && i + 1 < argc)
            return child_leaving(atoi(argv[i + 1]));
        if (!strcmp(argv[i], "--secs") && i + 1 < argc) secs = atoi(argv[++i]);
    }
    utest_begin("grouprace_test", "an exit with a thread running frees its tables last",
                UTEST_VERDICT_FILE);

    unsigned long long end = sys_monotonic_ns() + (unsigned long long)secs * 1000000000ull;
    unsigned reaped = 0, bad = 0;
    while (sys_monotonic_ns() < end && bad < 8) {
        int pid = sys_spawn(SELF, "--child", -1);
        int code = -1;
        if (pid <= 0 || sys_waitpid(pid, &code) != pid || code != CHILD_CODE) bad++;
        else reaped++;
    }
    utest_checkf(reaped > 0 && bad == 0,
                 "every child is reaped with its code: %u reaped, %u wrong", reaped, bad);

    end = sys_monotonic_ns() + (unsigned long long)secs * 1000000000ull;
    unsigned left = 0, stuck = 0;
    while (sys_monotonic_ns() < end && !stuck) {
        char args[40];
        snprintf(args, sizeof args, "--child-leaving %u", left % 64 * 50);
        int pid = sys_spawn(SELF, args, -1);
        int code = -1;
        if (pid <= 0 || !reap(pid, &code) || code != CHILD_CODE) stuck++;
        else left++;
    }
    utest_checkf(left > 0 && !stuck,
                 "...and every one whose threads were ending too: %u reaped, %u not", left, stuck);
    return utest_end();
}
