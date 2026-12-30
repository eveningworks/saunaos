// The process TREE: parentage, reparenting, and reaping any child.
//
// There was no parent link at all before this -- `struct sched_process`
// knew a process's page tables, its stack and its name, and nothing
// about who started it. So there was no tree to walk, no way to adopt
// an orphan, and no way to ask "has any child of mine died", which is
// the question an init asks all day (docs/design/init-design.md, stage 0).
//
// These run against the scheduler's own API rather than through
// syscalls, because the thing under test is the bookkeeping and not the
// ABI: a KTEST can spawn, kill and reap with no VM, no injected keys
// and no desktop.
#include "ktest.h"
#include "scheduler.h"
#include "timer.h"
#include "fs.h"
#include "kapi.h"
#include "mmap.h"
#include "signal_abi.h"   // SIGSTOP
#include "tty.h"

#define SPIN_PATH "/tests/spin_test"
#define TIMEOUT_TICKS 200

// Every use here follows a kill. Under smp=run a victim running on
// another core dies at its next entry there -- deferred, as one parked
// mid-call is on any machine (scheduler_kill()) -- so the poll waits for
// it, bounded, rather than asking once.
static enum sched_poll_result reap(int pid, int *code) {
    uint64_t t0 = coarse_ticks();
    enum sched_poll_result r;
    while ((r = scheduler_poll(pid, code)) == SCHED_POLL_RUNNING &&
           coarse_ticks() - t0 < TIMEOUT_TICKS) { }
    return r;
}

// The kernel context is not a scheduled process, so anything a KTEST
// spawns has ppid 0 -- "the kernel did it". A KTEST cannot pretend to
// be a process, so where a real parent is needed these use
// scheduler_reparent(), which is the same call stage 1's adoption will
// use rather than a hook that exists only for tests.
static int find_slot(int pid) { return scheduler_pid_slot(pid); }

KTEST("proctree", "a kernel-spawned process has no parent") {
    if (!fs_exists(SPIN_PATH)) KTEST_SKIP("no " SPIN_PATH " on this boot");

    int pid = scheduler_spawn(SPIN_PATH, 0);
    KTEST_ASSERT(pid > 0);

    struct proc_info info;
    KTEST_ASSERT(scheduler_proc_info(find_slot(pid), &info));
    KTEST_ASSERT_EQ(info.pid, pid);
    // 0, not the caller's slot: scheduler_current_pid() is 0 in kernel
    // context, and "the kernel started it" is exactly what that means.
    KTEST_ASSERT_EQ(info.ppid, 0);

    scheduler_kill(pid, 0);
    int code = 0;
    reap(pid, &code);
}

KTEST("proctree", "waiting for ANY child tells apart 'not yet' from 'never'") {
    if (!fs_exists(SPIN_PATH)) KTEST_SKIP("no " SPIN_PATH " on this boot");

    int child = 0, code = 0;

    // A process with no children at all. The distinction this asserts is
    // the one a caller most easily gets wrong: INVALID is permanent,
    // where RUNNING is "ask again". An init that treated them alike
    // would either spin forever or stop reaping.
    int a = scheduler_spawn(SPIN_PATH, 0);
    KTEST_ASSERT(a > 0);
    KTEST_ASSERT(scheduler_poll_any(a, &child, &code) == SCHED_POLL_INVALID);

    // Give it one. Nothing has died, so this is a "not yet".
    int b = scheduler_spawn(SPIN_PATH, 0);
    KTEST_ASSERT(b > 0);
    scheduler_reparent(b, a);
    KTEST_ASSERT(scheduler_poll_any(a, &child, &code) == SCHED_POLL_RUNNING);

    // Now it has died, so exactly one reap succeeds and names it. Waited
    // for, as reap() does: under smp=run a child in a syscall on another
    // core dies when it leaves the kernel, not at the kill.
    scheduler_kill(b, 7);
    uint64_t t0 = coarse_ticks();
    enum sched_poll_result r;
    while ((r = scheduler_poll_any(a, &child, &code)) == SCHED_POLL_RUNNING &&
           coarse_ticks() - t0 < TIMEOUT_TICKS) { }
    KTEST_ASSERT(r == SCHED_POLL_EXITED);
    KTEST_ASSERT_EQ(child, b);
    KTEST_ASSERT_EQ(code, 7);

    // Reaped exactly once: the second ask is back to "no children",
    // not a second corpse.
    KTEST_ASSERT(scheduler_poll_any(a, &child, &code) == SCHED_POLL_INVALID);

    scheduler_kill(a, 0);
    reap(a, &code);
}

KTEST("proctree", "a dead parent's children are reparented, not left pointing at it") {
    if (!fs_exists(SPIN_PATH)) KTEST_SKIP("no " SPIN_PATH " on this boot");

    int parent = scheduler_spawn(SPIN_PATH, 0);
    int child  = scheduler_spawn(SPIN_PATH, 0);
    KTEST_ASSERT(parent > 0 && child > 0);
    scheduler_reparent(child, parent);

    struct proc_info info;
    KTEST_ASSERT(scheduler_proc_info(find_slot(child), &info));
    KTEST_ASSERT_EQ(info.ppid, parent);

    // The parent dies. THE POINT: a pid is a slot index plus one and
    // slots are reused, so a child still naming its dead parent would
    // become the child of whatever process is handed that slot next --
    // and that process's waitpid(-1) would hand it somebody else's
    // corpse.
    scheduler_kill(parent, 0);

    // The heir is INIT where there is one and 0 ("nobody") where there
    // is not, so this asks the kernel rather than hardcoding either --
    // the same test then covers a normal boot and one where /bin/init
    // is missing. What must NOT survive is the dead parent's pid.
    // A parent running on another core (smp=run) dies at its next entry
    // there, as one parked mid-call does here (scheduler_kill()).
    uint64_t t0 = coarse_ticks();
    while (coarse_ticks() - t0 < TIMEOUT_TICKS && scheduler_proc_info(find_slot(child), &info) &&
           info.ppid == parent) { }
    int heir = scheduler_init_pid();
    KTEST_ASSERT(scheduler_proc_info(find_slot(child), &info));
    KTEST_ASSERT_EQ(info.ppid, heir);
    KTEST_ASSERT(info.ppid != parent);

    int code = 0;
    reap(parent, &code);
    scheduler_kill(child, 0);
    reap(child, &code);
}

// It stayed until the slot was next used: ~19 KB for each killed program
// with a shared library. STOPPED FIRST: a victim running on another core
// dies by the exit path, which always freed it. Looked at before the reap,
// while the slot is still the victim's.
KTEST("proctree", "a kill gives back the victim's list of mappings") {
    if (!fs_exists(SPIN_PATH)) KTEST_SKIP("no " SPIN_PATH " on this boot");

    int pid = scheduler_spawn(SPIN_PATH, 0);
    KTEST_ASSERT(pid > 0);
    scheduler_stop(pid, SIGSTOP);
    uint64_t t0 = coarse_ticks();
    while (coarse_ticks() - t0 < 3) { }   // the other core's interrupt takes it off
    struct sched_mm *mm = scheduler_mm_for_pid(pid);
    int listed = mm && mmap_test_free_slot(mm) && mm->region_cap > 0;
    scheduler_kill(pid, 0);
    t0 = coarse_ticks();   // still on that core after all: it dies there, a moment later
    while (listed && __atomic_load_n(&mm->region_cap, __ATOMIC_ACQUIRE) &&
           coarse_ticks() - t0 < TIMEOUT_TICKS) { }
    int left = mm ? mm->region_cap : -1;
    int code = 0;
    reap(pid, &code);

    KTEST_ASSERT(listed);
    KTEST_ASSERT_EQ(left, 0);
}

static void drop_output(struct tty *t, const char *buf, unsigned len) { (void)t; (void)buf; (void)len; }

KTEST("proctree", "a killed session leader lets its terminal go") {
    if (!fs_exists(SPIN_PATH)) KTEST_SKIP("no " SPIN_PATH " on this boot");

    int pid = scheduler_spawn(SPIN_PATH, 0);   // leads its own session
    KTEST_ASSERT(pid > 0);
    static const struct tty_driver mute = { .name = "test", .output = drop_output };
    struct tty *t = tty_create(&mute, 0);
    if (t) tty_set_owner(t, pid);
    int led = t && scheduler_sid(pid) == pid && tty_session(t) == pid;
    scheduler_kill(pid, 0);
    int code = 0;
    reap(pid, &code);
    int sid = t ? tty_session(t) : -1, owner = t ? tty_owner(t) : -1;
    if (t) tty_destroy(t);

    KTEST_ASSERT(led);
    KTEST_ASSERT_EQ(sid, 0);
    KTEST_ASSERT_EQ(owner, 0);
}

KTEST("proctree", "a reused slot does not inherit the last tenant's children") {
    if (!fs_exists(SPIN_PATH)) KTEST_SKIP("no " SPIN_PATH " on this boot");

    // The end-to-end form of the test above, and the one that would
    // actually bite: kill a parent, let its slot be handed out again,
    // and check the new tenant has not silently adopted the orphan.
    int parent = scheduler_spawn(SPIN_PATH, 0);
    int child  = scheduler_spawn(SPIN_PATH, 0);
    KTEST_ASSERT(parent > 0 && child > 0);
    KTEST_ASSERT(scheduler_reparent(child, parent));

    int code = 0;
    scheduler_kill(parent, 0);
    KTEST_ASSERT(reap(parent, &code) == SCHED_POLL_EXITED); // slot free

    int reused = scheduler_spawn(SPIN_PATH, 0);
    KTEST_ASSERT(reused > 0);

    // Spawn takes the LOWEST free slot, so the pid just freed is the one
    // handed out again -- which is what makes this test able to fail at
    // all. If that ever stops being true the test is measuring nothing,
    // so say so rather than passing quietly.
    if (reused != parent) {
        scheduler_kill(reused, 0);
        reap(reused, &code);
        scheduler_kill(child, 0);
        reap(child, &code);
        KTEST_SKIP("spawn did not reuse the freed slot -- nothing to test");
    }

    // The orphan must NOT be this process's child. Unconditional: with
    // reparenting broken the orphan still names this pid, and this
    // reports RUNNING ("you have a live child") instead of INVALID.
    int found = 0, dummy = 0;
    KTEST_ASSERT(scheduler_poll_any(reused, &found, &dummy) == SCHED_POLL_INVALID);

    scheduler_kill(reused, 0);
    reap(reused, &code);
    scheduler_kill(child, 0);
    reap(child, &code);
}

// --- stage 1: init, and what having one changes -----------------------
//
// These SKIP when there is no init rather than failing: a boot with no
// /bin/init is a supported outcome (the kernel warns and carries on),
// and a test that demanded one would fail on exactly the configuration
// where declining was correct -- the same rule reloc_test.c applies to
// a boot that did not relocate.

KTEST("proctree", "init cannot be killed") {
    int init = scheduler_init_pid();
    if (init <= 0) KTEST_SKIP("no init on this boot");

    // Killing it would leave every orphan unreapable and nothing
    // supervising anything -- Linux discards SIGKILL to pid 1 for the
    // same reason.
    KTEST_ASSERT(!scheduler_kill(init, 0));

    // And it is still there, which is the half that matters: a refusal
    // that had already zombied the slot would report the same 0.
    struct proc_info info;
    KTEST_ASSERT(scheduler_proc_info(find_slot(init), &info));
    KTEST_ASSERT_EQ(info.pid, init);
    KTEST_ASSERT(info.state != PROC_STATE_ZOMBIE);
}

KTEST("proctree", "an orphan is adopted by init, and init can reap it") {
    if (!fs_exists(SPIN_PATH)) KTEST_SKIP("no " SPIN_PATH " on this boot");
    int init = scheduler_init_pid();
    if (init <= 0) KTEST_SKIP("no init on this boot");

    int parent = scheduler_spawn(SPIN_PATH, 0);
    int child  = scheduler_spawn(SPIN_PATH, 0);
    KTEST_ASSERT(parent > 0 && child > 0);
    KTEST_ASSERT(scheduler_reparent(child, parent));

    int code = 0;
    scheduler_kill(parent, 0);
    reap(parent, &code);

    // Adopted, not orphaned. This is the one line of stage 1 that turns
    // a zombie from permanent into reapable.
    struct proc_info info;
    KTEST_ASSERT(scheduler_proc_info(find_slot(child), &info));
    KTEST_ASSERT_EQ(info.ppid, init);

    // And the adoption is REAL, not just a number: init's own wait-any
    // must now hand back this corpse. Asserted here rather than left to
    // the ring-3 tool, because "the ppid changed" is satisfied by a
    // kernel that writes the field and reaps nothing.
    scheduler_kill(child, 3);
    // Dead before init is asked -- a zombie, or already reaped by init --
    // without this test reaping it (reap() would take the corpse).
    uint64_t t0 = coarse_ticks();
    while (coarse_ticks() - t0 < TIMEOUT_TICKS && scheduler_pid_valid(child) &&
           scheduler_proc_info(find_slot(child), &info) && info.state != PROC_STATE_ZOMBIE) { }
    int got = 0, got_code = 0;
    int found = 0;
    for (int i = 0; i < scheduler_slot_end() && !found; i++) {
        if (scheduler_poll_any(init, &got, &got_code) != SCHED_POLL_EXITED) break;
        if (got == child) found = 1; // somebody else's orphan; keep looking
    }
    // INIT MAY GET THERE FIRST: the kill notifies it, and it drains on
    // every wake -- so the corpse being gone is the same proof, made by
    // the reaper this test is about (slow builds lose the race: KASAN).
    KTEST_ASSERT(found || !scheduler_pid_valid(child));
    if (found) KTEST_ASSERT_EQ(got_code, 3);
}
