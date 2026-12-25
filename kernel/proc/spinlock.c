// The ticket spinlock (spinlock.h). Linux's arch_spinlock_t before
// qspinlock: one fetch-add takes a ticket, and the holder is whoever's
// ticket is being served.
#include "spinlock.h"
#include "percpu.h"
#include "barrier.h"     // cpu_relax(): KVM's pause-loop exiting
#include "irqflags.h"
#include "cpuinfo.h"     // cpu_tsc_hz()
#include "random_hw.h"   // arch_rdtsc()
#include "klog.h"
#include "kfmt.h"
#include "panic.h"
#include "scheduler.h"   // the preemption guard a holder raises
#include "bkl.h"         // bkl_first_fault(): a lockup report
#include "smp.h"         // smp_poll_ipis(): the kernel lock's waiter answers a call
#include "tlb.h"         // tlb_service(): every spinner answers a shootdown
#include "lockstat.h"
#include "ktrace.h"      // a contended wait is a trace event

int g_percpu_ready;

void spin_percpu_ready(void) { g_percpu_ready = 1; }

// One %gs load, so a migration cannot hand back the core it left
// (sched_internal.h's per-core fields, the same rule).
uint32_t spin_cpu_index_raw(void) {
    if (!g_percpu_ready) return 0;
    return this_cpu_read(index);
}

uint32_t spin_cpu_index(void) {
#ifdef SAUNAOS_DEBUG_PREEMPT
    debug_preempt_check((uintptr_t)__builtin_return_address(0));
#endif
    return spin_cpu_index_raw();
}

static unsigned g_lockups;
unsigned spin_lockups(void) { return __atomic_load_n(&g_lockups, __ATOMIC_RELAXED); }

// Read the TSC only every 64K spins: the check must not slow the spin
// it is timing, and rdtsc is this core's own (a clocksource read may
// take the BSP's port I/O).
#define CHECK_EVERY 0xFFFFu

// The last suspected lockup, for a reader on the boot core: an AP does
// not log from inside a spin (the log has a lock of its own).
static struct spin_lockup_info g_last;

void spin_lockup_last(struct spin_lockup_info *out) { *out = g_last; }

// What lockup_report() and spin_wait_overdue() share: count it, and keep
// what the boot core needs to say who the waiter was waiting on.
static void note_overdue(uintptr_t what, uintptr_t site, uintptr_t holder_site,
                         uint32_t me, uint32_t h) {
    __atomic_fetch_add(&g_lockups, 1, __ATOMIC_RELAXED);
    g_last = (struct spin_lockup_info){ .lock = what, .waiter_site = site,
                                        .holder_site = holder_site, .waiter = me, .holder = h };
    const struct cpu *hc = h != 0xFFFFFFFFu ? smp_cpu_at((int)h) : 0;
    if (hc) {
        g_last.vec = hc->bkl_vec; g_last.rax = hc->bkl_rax;
        // Resolved now: the slot may have been reused since, which a
        // diagnostic accepts.
        g_last.rip = hc->bkl_rip;
        g_last.pid = hc->bkl_slot >= 0 ? scheduler_slot_pid(hc->bkl_slot) : 0;
        g_last.now_pid = hc->sched_cur >= 0 ? scheduler_slot_pid(hc->sched_cur) : 0;
        uint64_t hz = cpu_tsc_hz() ? cpu_tsc_hz() : 3000000000ull;
        g_last.tick_age_ms = hc->tick_tsc ? (arch_rdtsc() - hc->tick_tsc) / (hz / 1000) : ~0ull;
        g_last.tick_rip = hc->tick_rip; g_last.tick_cs = hc->tick_cs;
        g_last.guard = hc->preempt_depth;   // the holder's guard, not ours
    }
}

// HELD WITH NO HOLDER: the served ticket's core is still in its spin --
// most likely running a cross-core call it answered there (take()'s
// smp_poll_ipis()), which must return before the take completes.
static void served_report(const struct spinlock *l) {
    uint32_t serving = l->serving;
    uint64_t hz = cpu_tsc_hz() ? cpu_tsc_hz() : 3000000000ull;
    for (int i = 0; i < smp_cpu_count(); i++) {
        const struct cpu *c = smp_cpu_at(i);
        if (!c || c->spin_wait_lock != l || c->spin_wait_ticket != serving) continue;
        void (*fn)(void *) = c->call_now;
        if (fn)
            klog_printf(KLOG_ERR "spinlock: ticket %u is core %d's, still in its wait, running call %p for %lu ms\n",
                        serving, i, (void *)fn,
                        (unsigned long)((arch_rdtsc() - c->call_start_tsc) / (hz / 1000)));
        else
            klog_printf(KLOG_ERR "spinlock: ticket %u is core %d's, still in its wait, running no call\n",
                        serving, i);
        return;
    }
    klog_printf(KLOG_ERR "spinlock: ticket %u is no waiting core's\n", serving);
}

static void lockup_report(struct spinlock *l, uintptr_t site, uint32_t me, uint32_t ticket) {
    uint32_t h = l->holder ? l->holder - 1 : 0xFFFFFFFFu;
    note_overdue((uintptr_t)l, site, l->site, me, h);
    if (me != 0) return;
    static int once;
    if (once) return;
    once = 1;
    // The tickets say which way it broke: `serving` past `next` is an
    // unlock by a core that never held it.
    klog_printf(KLOG_ERR "spinlock: lockup suspected on %p -- core %u has waited %d ms; "
                "holder core %d took it at %p, waiter at %p; tickets next %u serving %u ours %u\n",
                (void *)l, me, SPIN_LOCKUP_MS, h == 0xFFFFFFFFu ? -1 : (int)h,
                (void *)l->site, (void *)site, l->next, l->serving, ticket);
    uintptr_t fs;
    int fc, fd;
    const char *fw = bkl_first_fault(&fs, &fc, &fd);
    if (fw) klog_printf(KLOG_ERR "spinlock: the kernel lock's first fault: %s (depth %d) on core %d at %p\n",
                        fw, fd, fc, (void *)fs);
    if (h == 0xFFFFFFFFu) served_report(l);
}

void spin_wait_overdue(uintptr_t what, uintptr_t site, uint32_t me, uint32_t core) {
    note_overdue(what, site, 0, me, core);
}

// Under the lock: lockstat.h's rule. `start` is when the wait began, 0
// for a take that did not wait -- which reads no clock unless hold times
// are armed.
static void stat_taken(struct lockstat *s, uint64_t start) {
    int timed = lockstat_timing();
    uint64_t now = start || timed ? arch_rdtsc() : 0;
    s->acquired++;
    uint64_t w = 0;
    if (start) {
        w = now > start ? now - start : 1;
        s->contended++;
        s->wait_tsc += w;
        if (w > s->wait_max_tsc) s->wait_max_tsc = w;
    }
    s->held_since = timed ? now : 0;   // 0: this hold is not timed
    s->last_wait_tsc = w;
}

uint64_t lockstat_hold_end(struct lockstat *s) {
    uint64_t since = s->held_since;
    s->held_since = 0;   // billed once: the unlock after this adds nothing
    if (!since || !lockstat_timing() || since < g_lockstat_armed_tsc) return 0;
    uint64_t now = arch_rdtsc();
    // A core's own TSC on both ends: a holder releases where it took it.
    uint64_t h = now > since ? now - since : 0;
    s->hold_tsc += h;
    if (h > s->hold_max_tsc) s->hold_max_tsc = h;
    return h;
}

// **ONLY THE KERNEL LOCK'S WAITER ANSWERS A CROSS-CORE CALL** (`calls`):
// its holder may be a sender waiting on this core, and it holds no other
// lock (lockdep's LOCKDEP_BKL_IN_SPIN). Any other spinner may hold locks,
// which a call run inside its spin would run under -- a run-queue holder
// in sched_steal() ran a KTEST hammer that took the fd table, a cycle
// with fd_close()'s wake. No call sender waits holding a spinlock, so
// none waits on these; every spinner still answers a shootdown, which
// takes no lock. A call run here may still outlast this core's ticket:
// the lock then reads as held with no holder (served_report()).
static void __attribute__((noinline)) take(struct spinlock *l, uintptr_t site, int calls) {
    uint32_t me = spin_cpu_index();
    if (l->holder == me + 1) {
        // Our own ticket would wait for our own unlock. Any core: the
        // panic stops the others before this logs.
        panic_begin();
        klog_printf(KLOG_ERR "spinlock: core %u took %p again at %p; it took it at %p\n",
                    me, (void *)l, (void *)site, (void *)l->site);
        panic_finish(&(struct panic_report){
            .why = "The kernel would have waited for itself forever.",
            .what = "A lock was taken twice by one core",
            .pc = site, .sp = (uintptr_t)__builtin_frame_address(0) });
    }
    uint32_t ticket = __atomic_fetch_add(&l->next, 1, __ATOMIC_RELAXED);
    uint64_t start = 0;
    if (__atomic_load_n(&l->serving, __ATOMIC_ACQUIRE) != ticket) {
        // Recorded for a lockup report -- the OUTERMOST wait only: a call
        // run inside the kernel lock's spin may wait on a lock of its own,
        // and it is the outer ticket that can come up meanwhile.
        struct cpu *c = g_percpu_ready ? this_cpu_raw() : 0;
        if (c && c->spin_wait_lock) c = 0;
        if (c) { c->spin_wait_ticket = ticket; c->spin_wait_lock = l; }
        uint64_t hz = cpu_tsc_hz();
        uint64_t limit = (hz ? hz : 3000000000ull) / 1000 * SPIN_LOCKUP_MS;
        start = arch_rdtsc();
        uint64_t since = start;
        uint32_t epoch = smp_hold_epoch();
        int reported = 0;
        unsigned n = 0;
        while (__atomic_load_n(&l->serving, __ATOMIC_ACQUIRE) != ticket) {
            // Interrupts are usually off here, and the holder may be a
            // shootdown's or (the kernel lock's) a call's sender waiting
            // on this core (tlb.h).
            if (calls) smp_poll_ipis();
            else tlb_service();
            cpu_relax();
            if ((++n & CHECK_EVERY) == 0 && !reported) {
                // A debugger stop held every core: its time is no lockup.
                if (smp_hold_epoch() != epoch) epoch = smp_hold_epoch(), since = arch_rdtsc();
                if (arch_rdtsc() - since > limit) {
                    reported = 1;
                    lockup_report(l, site, me, ticket);
                }
            }
        }
        if (c) c->spin_wait_lock = 0;
        KTRACE(KTRACE_G_SPIN, KTRACE_EV_SPIN_WAIT, l, arch_rdtsc() - start, site, 0);
    }
    l->holder = me + 1;
    l->site = site;
    if (l->stat) stat_taken(l->stat, start);
}

// Lockdep's hooks (lockdep.h): a take is checked BEFORE it spins, so an
// inversion that deadlocks is reported rather than hung on (Linux's
// lock_acquire()); a trylock only once it has the lock, since it cannot
// wait. A release is forgotten before the unlock.
#ifdef SAUNAOS_LOCKDEP
#define LD_TAKEN(l, site, try) lockdep_spin_acquired((l), (site), (try))
#define LD_TAKEN_SUB(l, site, try, sub) lockdep_spin_acquired_nested((l), (site), (try), (sub))
#define LD_RELEASE(l) lockdep_spin_release(l)
#define LD_BKL(site) lockdep_bkl_acquire(site)
#else
#define LD_TAKEN(l, site, try) ((void)0)
#define LD_TAKEN_SUB(l, site, try, sub) ((void)(sub))
#define LD_RELEASE(l) ((void)0)
#define LD_BKL(site) ((void)0)
#endif

// **A HOLDER IS NOT PREEMPTED**, Linux's spin_lock() and its
// preempt_disable(): preempted, it would keep the other cores spinning
// for a whole slice, and the next context on this core to take the lock
// would read as this core taking it twice. The guard is each core's own
// (percpu.h's preempt_depth), so any core raises it, kernel lock or not
// -- a parked core's call function included.
static void guard_raise(void) { scheduler_preempt_disable(); }
static void guard_drop(void)  { scheduler_preempt_enable(); }

void spin_lock(struct spinlock *l) {
    guard_raise();
    uintptr_t site = (uintptr_t)__builtin_return_address(0);
    LD_TAKEN(l, site, 0);
    take(l, site, 0);
}

// The kernel lock is not a lockdep class (docs/design/lockdep-design.md): it is
// held whenever the kernel runs, so it precedes everything. What is
// checked is that a fresh take never happens holding a spinlock.
void spin_lock_raw(struct spinlock *l, uintptr_t site) {
    LD_BKL(site);
    take(l, site, 1);
}

// Interrupts already off, and no guard: the scheduler's queue, slot and
// RT locks, taken around a switch -- a guard raised there is the outgoing context's,
// saved with it (context_save_globals()). A core with IF clear cannot be
// preempted, which is all the guard would add.
void spin_lock_noguard(struct spinlock *l) {
    uintptr_t site = (uintptr_t)__builtin_return_address(0);
    LD_TAKEN(l, site, 0);
    take(l, site, 0);
}

// A SECOND LOCK OF ONE CLASS, held with the first: its own lockdep node
// (Linux's spin_lock_nested(), SINGLE_DEPTH_NESTING) -- two run queues
// for a move.
void spin_lock_noguard_nested(struct spinlock *l, int sub) {
    uintptr_t site = (uintptr_t)__builtin_return_address(0);
    LD_TAKEN_SUB(l, site, 0, sub);
    take(l, site, 0);
}

int spin_trylock_noguard_nested(struct spinlock *l, int sub) {
    uint32_t serving = __atomic_load_n(&l->serving, __ATOMIC_ACQUIRE);
    uint32_t expect = serving;
    if (!__atomic_compare_exchange_n(&l->next, &expect, serving + 1, 0,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return 0;
    l->holder = spin_cpu_index() + 1;
    l->site = (uintptr_t)__builtin_return_address(0);
    if (l->stat) stat_taken(l->stat, 0);
    LD_TAKEN_SUB(l, l->site, 1, sub);
    return 1;
}

void spin_unlock_noguard(struct spinlock *l) {
    LD_RELEASE(l);
    spin_unlock_raw(l);
}

int spin_trylock(struct spinlock *l) {
    guard_raise();
    uint32_t serving = __atomic_load_n(&l->serving, __ATOMIC_ACQUIRE);
    uint32_t expect = serving;
    // Free means no ticket outstanding past the one being served.
    if (!__atomic_compare_exchange_n(&l->next, &expect, serving + 1, 0,
                                     __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        guard_drop();
        return 0;
    }
    l->holder = spin_cpu_index() + 1;
    l->site = (uintptr_t)__builtin_return_address(0);
    if (l->stat) stat_taken(l->stat, 0);
    LD_TAKEN(l, l->site, 1);
    return 1;
}

void spin_unlock_raw(struct spinlock *l) {
    if (l->stat) lockstat_hold_end(l->stat);
    l->holder = 0;
    // Only the holder writes `serving`, so a plain increment published
    // with release ordering is the whole unlock.
    __atomic_store_n(&l->serving, l->serving + 1, __ATOMIC_RELEASE);
}

void spin_unlock(struct spinlock *l) {
    LD_RELEASE(l);
    spin_unlock_raw(l);
    guard_drop();
}

uint64_t spin_lock_irqsave(struct spinlock *l) {
    uint64_t f = irq_save();
    guard_raise();
    uintptr_t site = (uintptr_t)__builtin_return_address(0);
    LD_TAKEN(l, site, 0);
    take(l, site, 0);
    return f;
}

void spin_unlock_irqrestore(struct spinlock *l, uint64_t flags) {
    spin_unlock(l);
    irq_restore(flags);
}

int spin_held(const struct spinlock *l) {
    return __atomic_load_n(&l->serving, __ATOMIC_ACQUIRE) !=
           __atomic_load_n(&l->next, __ATOMIC_ACQUIRE);
}

int spin_held_here(const struct spinlock *l) {
    return l->holder == spin_cpu_index() + 1;
}
