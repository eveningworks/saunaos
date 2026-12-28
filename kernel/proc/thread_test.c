// Threads: the kernel-side invariants, plus the ring-3 test that cannot
// be written here.
//
// The split is the same one cputime_test.c makes. What a KTEST can
// assert directly is the shape of the process table -- that a thread
// shares its leader's address space, that it is not a child, that
// killing any of them kills all of them. What it cannot do is CREATE
// one: SYS_THREAD_CREATE runs on the calling process's address space,
// and a KTEST runs in the kernel context, which has none. So the
// creation side lives in userland/tests/thread_test.c and this drives
// it by exit code.
#include "ktest.h"
#include "scheduler.h"
#include "timer.h"
#include "fs.h"
#include "proc_info.h"
#include "string.h" // k_strcmp -- a thread carries its leader's name; k_memset
#include "heap.h"

#define THREAD_TEST_PATH "/tests/thread_test"
#define THREAD_TEST_OUT  "/tmp/thread_test.out"
#define HEAPRACE_PATH    "/tests/heaprace_test"

// A HANG GUARD, NOT A DEADLINE: under PROFILE=debug (KASAN and UBSAN in
// ring 3) on a loaded TCG host one run takes over 16 s.
#define TIMEOUT_TICKS 6000

// ONE RUN OF THE PROGRAM, THREE TESTS ASSERTING ON IT: a run is seconds
// of CPU under TCG, and each test used to spawn its own. Every observation the
// three need is taken during the one run -- the table before and after,
// and a thread's identity while it lives -- and whichever test comes
// first does the run (ktest_run_id(): once per `ktest`).
struct observed {
    uint32_t run_id;
    int spawned, exited, code;
    int before, after;                  // live slots, around the run
    int found, leader_ok;               // a thread of the run's, seen live
    struct proc_info thread, leader;    // ...and its leader, read in the same pass
};
static struct observed g_obs;

static int live_slots(void) {
    int n = 0;
    for (int i = 0; i < scheduler_max_procs(); i++) {
        struct proc_info info;
        if (scheduler_proc_info(i, &info) && info.pid) n++;
    }
    return n;
}

static const struct observed *observed_run(void) {
    if (g_obs.run_id == ktest_run_id()) return &g_obs;
    k_memset(&g_obs, 0, sizeof g_obs);
    g_obs.run_id = ktest_run_id();
    g_obs.code = -1;
    g_obs.before = live_slots();

    uint64_t t0 = coarse_ticks();
    int pid = scheduler_spawn(THREAD_TEST_PATH, 0);
    g_obs.spawned = pid != 0;
    while (pid && coarse_ticks() - t0 < TIMEOUT_TICKS) {
        // Until one appears: the child creates its first thread within a
        // few instructions of starting. The leader is read in the same
        // pass, while it is certainly alive.
        for (int i = 0; i < scheduler_max_procs() && !g_obs.found; i++) {
            struct proc_info info;
            if (!scheduler_proc_info(i, &info) || !info.pid) continue;
            if (info.tgid == info.pid) continue;   // a process, not a thread
            if (info.tgid != pid) continue;         // somebody else's thread
            g_obs.thread = info;
            g_obs.found = 1;
            g_obs.leader_ok = scheduler_proc_info_pid(pid, &g_obs.leader);
        }
        if (scheduler_poll(pid, &g_obs.code) == SCHED_POLL_EXITED) { g_obs.exited = 1; break; }
    }
    // The spawn is reaped by the poll above, so the table must be back
    // where it started -- one leaked thread makes this larger.
    g_obs.after = live_slots();
    return &g_obs;
}

// The run's failed checks, said in the report: the exit code only counts them.
static void say_failed_checks(void) {
    enum { CAP = 32768 };
    char *buf = kmalloc(CAP);
    if (!buf) return;
    uint32_t n = fs_read_into(THREAD_TEST_OUT, buf, CAP);
    buf[n] = '\0';
    for (char *l = buf; *l; ) {
        char *end = l;
        while (*end && *end != '\n') end++;
        int more = *end != 0;
        *end = '\0';
        if (k_strstr(l, ": FAIL")) ktest_note(l);
        l = end + more;
    }
    if (!n) ktest_note("no " THREAD_TEST_OUT " to read");
    kfree(buf);
}

KTEST("thread", "a ring-3 program can create, join and share with threads") {
    if (!fs_exists(THREAD_TEST_PATH)) KTEST_SKIP("no " THREAD_TEST_PATH " on this boot");
    const struct observed *o = observed_run();
    KTEST_ASSERT(o->spawned);
    KTEST_ASSERT(o->exited);
    // The exit code is the number of failed checks. The child names
    // each one on its own stdout and in /tmp/thread_test.out; the
    // report repeats them.
    if (o->code) say_failed_checks();
    KTEST_ASSERT_EQ(o->code, 0);
}

// A PROCESS THAT LEAVES THREADS BEHIND WOULD LEAK SLOTS FOREVER, and
// nothing in the child could notice: it is dead by the time the
// question is asked. So it is asked from out here, across the whole
// table, before and after.
//
// This is also the only check that would catch the group teardown being
// dropped -- every ring-3 assertion passes with it removed, because a
// leaked thread does no harm to the program that spawned it.
KTEST("thread", "a process's threads are gone when it is") {
    if (!fs_exists(THREAD_TEST_PATH)) KTEST_SKIP("no " THREAD_TEST_PATH " on this boot");
    const struct observed *o = observed_run();
    KTEST_ASSERT(o->spawned);
    KTEST_ASSERT(o->exited);
    KTEST_ASSERT_EQ(o->after, o->before);
}

// THE ALLOCATOR, FROM FOUR THREADS AT ONCE. Every existing malloc test
// is single-threaded, so all of them pass against an unlocked free list
// -- which is what ring 3 had until threads arrived. Driven from here
// for the usual reason: threads need a scheduler slot.
KTEST("thread", "the ring-3 allocator survives four threads hammering it") {
    if (!fs_exists(HEAPRACE_PATH)) KTEST_SKIP("no " HEAPRACE_PATH " on this boot");

    uint64_t t0 = coarse_ticks();
    int pid = scheduler_spawn(HEAPRACE_PATH, 0);
    KTEST_ASSERT(pid != 0);

    int code = -1, exited = 0;
    while (coarse_ticks() - t0 < TIMEOUT_TICKS) {
        if (scheduler_poll(pid, &code) == SCHED_POLL_EXITED) { exited = 1; break; }
    }
    // A CRASH IS A FAILURE OF THIS TEST, not an inconclusive run: a
    // corrupted free list is at least as likely to fault as to hand out
    // an overlap, so "it did not finish" is one of the two answers this
    // is looking for and both mean the same thing.
    KTEST_ASSERT(exited);
    KTEST_ASSERT_EQ(code, 0);
}

// WHAT `ps --threads` READS. The reporting path is separate from the
// scheduling one -- a thread can work perfectly while proc_info reports
// it as an unrelated process -- so this asserts the three fields that
// make a thread recognisable from ring 3: it names its leader's group,
// it is not its own leader, and it carries its leader's name.
KTEST("thread", "a thread is reported as one, with its leader's identity") {
    if (!fs_exists(THREAD_TEST_PATH)) KTEST_SKIP("no " THREAD_TEST_PATH " on this boot");
    const struct observed *o = observed_run();
    KTEST_ASSERT(o->spawned);
    KTEST_ASSERT(o->found);
    KTEST_ASSERT(o->leader_ok);
    KTEST_ASSERT_EQ(o->thread.tgid, o->leader.pid);
    KTEST_ASSERT(o->thread.pid != o->leader.pid);
    // A thread has no name of its own -- `ps` prints its leader's in
    // braces, and that only works because the kernel copies it.
    KTEST_ASSERT(k_strcmp(o->thread.name, o->leader.name) == 0);
    // Its parent is its leader, which is what nests it under the right
    // process in `ps --tree`.
    KTEST_ASSERT_EQ(o->thread.ppid, o->leader.pid);
}

// THE TGID IS WHAT TELLS A THREAD FROM A PROCESS, so an ordinary
// process must lead its own group -- otherwise every walk that skips
// threads would skip everything.
KTEST("thread", "an ordinary process is its own thread group") {
    int pid = scheduler_spawn("/bin/hello", 0);
    if (!pid) KTEST_SKIP("no /bin/hello on this boot");

    struct proc_info info;
    KTEST_ASSERT(scheduler_proc_info_pid(pid, &info));
    KTEST_ASSERT_EQ(info.tgid, pid);
    KTEST_ASSERT_EQ(scheduler_tgid(pid), pid);

    uint64_t t0 = coarse_ticks();
    int code = 0;
    while (coarse_ticks() - t0 < TIMEOUT_TICKS)
        if (scheduler_poll(pid, &code) == SCHED_POLL_EXITED) break;
}

// The kernel context is not a process, so it has no group -- and every
// caller that asks gets 0 rather than a slot number that happens to be
// lying around.
KTEST("thread", "the kernel context has no thread group") {
    KTEST_ASSERT_EQ(scheduler_current_tgid(), 0);
    KTEST_ASSERT_EQ(scheduler_tgid(0), 0);
    KTEST_ASSERT_EQ(scheduler_tgid(scheduler_max_procs() + 1), 0);
}

// A thread pointer is per THREAD, and setting one from the kernel
// context has to land somewhere too -- that is the legacy loader's
// slot, which switch_to_kernel() reloads. Refusing here instead (which
// it did for one build) makes every ring-3 program die in crt0, since
// errno is thread-local now.
KTEST("thread", "the kernel context can still set a thread pointer") {
    KTEST_ASSERT_EQ(scheduler_set_tls(0), 0);
}
