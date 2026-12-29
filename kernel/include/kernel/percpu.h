#ifndef KERNEL_PERCPU_H
#define KERNEL_PERCPU_H

// One `struct cpu` per core, found through GS.base -- Linux's per-CPU
// area, NT's KPRCB. Each core's GDT and TSS live inside it, so a core
// loading its own is one pointer (gdt_load_cpu()).
//
// **THE INVARIANT EVERY ENTRY PATH LEANS ON: RING 3's GS.base IS ALWAYS 0.**
// Nothing lets a program set it (no CR4.FSGSBASE, no ARCH_SET_GS, and a
// selector load from ring 3 takes base 0 from the descriptor), so a
// non-zero GS.base means the kernel's -- which is how isr.asm's paranoid
// entry tells the two apart when the saved CS cannot (an NMI inside
// syscall_entry's first instructions). Giving programs a GS.base breaks
// that test; it would need Linux's "compare against this CPU's value".
//
// The asm offsets below are checked against the struct in smp.c.

#include <stdint.h>

#define CPU_OFF_SELF      0
#define CPU_OFF_USER_RSP  8
#define CPU_OFF_TSS_RSP0  (32 + 4)   // offsetof(struct cpu, tss) + the TSS's own 4

#ifndef __ASSEMBLER__
#include "context_switch.h"   // struct kernel_context: an AP's idle context
#include "lockdep.h"          // struct lockdep_cpu, with `option lockdep`

struct ktrace_ring;

struct tss {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} __attribute__((packed));

// Ordered: a core is ONLINE from CPU_PARKED up (smp.c's online()).
enum cpu_state {
    CPU_ABSENT = 0,   // never started (nosmp, maxcpus=, or not enabled by firmware)
    CPU_FAILED,       // did not call in before the deadline; sent back to INIT
    CPU_WEDGED,       // started, then faulted or did not finish a call: no more calls
    CPU_STOPPED,      // halted for good by another core's panic (smp_stop_others())
    CPU_STARTING,     // SIPI sent, the trampoline has not called in
    CPU_ALIVE,        // in C on its own stack, replaying the BSP's setup
    CPU_PARKED,       // set up and halted -- an AP's whole life without smp=run
    CPU_RUNNING,      // the BSP, and an AP that schedules processes (smp=run)
};

struct cpu {
    struct cpu *self;          // CPU_OFF_SELF: gs:0, how this_cpu() finds the rest
    uint64_t user_rsp;         // CPU_OFF_USER_RSP: syscall_entry's scratch word
    uint32_t index;            // 0 is the BSP
    uint32_t apic_id;
    volatile uint32_t state;   // enum cpu_state; the AP writes it, the BSP polls
    uint32_t pad0;
    struct tss tss;            // offset 32 -- CPU_OFF_TSS_RSP0 depends on it
    uint64_t gdt[7];           // gdt.h's layout; 5-6 are this core's TSS
    // What the AP read back after replaying the BSP's setup: smp_test.c
    // compares them, so a register the replay forgets shows as a red test
    // rather than as a fault the first time stage 5 runs code there.
    uint64_t seen_cr0, seen_cr4, seen_efer, seen_pat, seen_mtrr_def;
    int bkl_depth;             // bkl.h: this core's nesting of the kernel lock
    uint32_t pad1;
    // smp_call()'s mailbox: the BSP writes fn/arg, then bumps call_seq
    // and sends the IPI; the core runs it and stores call_seq to
    // call_done.
    void (*volatile call_fn)(void *);
    void *volatile call_arg;
    volatile uint32_t call_seq, call_done;
    volatile uint32_t call_running;   // inside fn: a spin in it must not run it again
    uint32_t pad3;
    // tlb.h: the address space this core last loaded -- kept while it
    // idles in the kernel (lazy TLB), so a shootdown for that space
    // still reaches it -- and its shootdown mailbox, written by the one
    // sender the kernel lock allows.
    volatile uint64_t cr3;
    volatile uint64_t cr3_old;     // the space being switched away from, until CR3 is written (tlb_load_cr3())
    volatile uint64_t tlb_leave;   // a space being destroyed: load the kernel's if it is ours
    volatile uint32_t tlb_seq, tlb_done;
    // The scheduler's per-core state (sched_internal.h's current_index,
    // rotation_pos and g_need_resched are these): what runs HERE. The
    // BSP's starts as gdt.c sets it -- -1 and ROT_KERNEL, not 0.
    int sched_cur, sched_rot;
    volatile int sched_resched;
    volatile int sched_go;     // smp=run: leave the park loop and schedule
    uint64_t run_start_ns, slice_start_ns, slice_end_ns;
    // An AP's idle context: what a switch away from its idle loop saves,
    // as scheduler.c's kernel_* statics are the BSP kernel context's.
    struct kernel_context idle_kctx;
    int idle_isr_depth, idle_preempt_depth, idle_bkl_depth;
    uint32_t pad2;
    uint64_t idle_left_tsc, idle_offcpu_tsc;
    uint64_t busy_ns;          // time a process ran here: QUERY_CORELOAD (cpuload_query.c)
    // How this core last took the kernel lock from an entry (bkl_enter()):
    // read by a waiter that has waited too long (spinlock.c).
    uint64_t bkl_vec, bkl_rax, bkl_rip;
    int bkl_slot;   // the slot it ran (-1: none), resolved to a pid only when read
    uint64_t tick_tsc, tick_rip, tick_cs;   // its last tick (the BSP's: any clockevent): "is it ticking?"
    uint64_t wedge_vec;   // the exception that wedged it, + 1 (0: none)
    uint32_t nmi_stray;   // NMIs taken here that no stop asked for (smp_ap_interrupt())
    uint32_t calls_taken;     // cross-core calls run here (call_service())
    uint32_t flushes_taken;   // shootdowns answered here (tlb_service())
    uint32_t pad4;
    // The scheduler here, written by this core with interrupts off: its
    // timer and reschedule events (an AP's; the BSP's clockevent is not
    // counted), and the switches it made -- QUERY_CPUSTATE.
    uint64_t sched_events, sched_switches;
    uint64_t sched_lockless;   // ...of those events, the ones handled without the kernel lock
    int sched_lock_depth;      // 1 while this core holds its own queue's lock across a switch (sched_rq.c)
    int idle_live;             // the "live" word for this core's idle context (scheduler.c's live_of())
    // The RUNNING CONTEXT's preemption-guard and interrupt nesting
    // (scheduler.c, idt.c): saved into the outgoing context and loaded
    // from the incoming one at every switch, so each is per context and
    // a core only ever moves its own. Moved only by this_cpu_add() and
    // friends -- one %gs instruction, which a migration cannot split.
    int preempt_depth;
    int isr_depth;
    // How this core uses the kernel lock (bkl.c, QUERY_BKLSTAT): the
    // entry that took it now (bkl.h's BKL_KEY_*), and its totals.
    uint32_t bkl_key;
    uint32_t pad5;
    uint64_t bkl_takes, bkl_contended, bkl_wait_tsc, bkl_hold_tsc;
    // Syscalls answered WITHOUT it (syscall_try_lockless()), in all and by
    // number -- this core's own, so the count needs no atomic. The bound
    // is bkl.h's BKL_SYSCALLS, which kernel/proc/bkl.c asserts it equals.
#define CPU_LOCKLESS_SYSCALLS 192
    uint64_t bkl_lockless;
    uint64_t lockless_calls[CPU_LOCKLESS_SYSCALLS];
    // This core's kernel-trace ring (ktrace.h), or NULL: only ever
    // written by the core itself, inside a cross-core call.
    struct ktrace_ring *ktrace;
    // THIS CORE'S BOUNCE BUFFER for a lock-free read or write
    // (syscall_fd.c's fd_bounce_get()): such a call runs with interrupts
    // off, never sleeps and frees it before any park, so one buffer per
    // core serves every one of them with no lock -- the heap's was taken
    // twice a call. Allocated at first use; `bounce_busy` makes a second
    // user on this core fall back to the heap rather than share it.
    void *bounce;
    int bounce_busy;
    // THIS CORE'S NOWAIT FILESYSTEM READ (fs_ops.read_range_nowait):
    // its scratch, since readers on several cores share the mount's lock
    // and so cannot share the volume's (tfs3.c's struct t3_nowait). Owned
    // by the backend, allocated at first use; one at a time per core.
    void *fs_nowait;
    // The directory-attribute cache's answers here (kernel/fs/dirattr.c):
    // a lock-free permission walk asks it on every core at once, and one
    // shared counter would bounce between them.
    uint64_t dirattr_hits, dirattr_misses;
    // Held by the kernel debugger (smp_hold_others()): the frame it was
    // interrupted at, while dbg_held says so.
    volatile uint32_t dbg_held;
    uint64_t *volatile dbg_frame;
    // The ticket this core is spinning for (spinlock.c's take()) and the
    // cross-core call it is running (call_service()), read by a lockup
    // report: a lock held with NO holder is a waiter whose ticket came up
    // while it ran a call inside its own spin.
    const void *volatile spin_wait_lock;
    volatile uint32_t spin_wait_ticket;
    uint32_t pad6;
    void (*volatile call_now)(void *);
    volatile uint64_t call_start_tsc;
    // smp_frame_of(): another core wants the frame this one is stopped at.
    volatile uint32_t frame_ask, frame_done;
#ifdef SAUNAOS_LOCKDEP
    struct lockdep_cpu ld;   // the spinlocks held here, and slot -1's kmutexes (lockdep.h)
#endif
};

// ONE FIELD OF THIS CORE'S struct cpu IN ONE `%gs` INSTRUCTION, Linux's
// this_cpu_read()/this_cpu_write(): a migration cannot split it, which a
// load through this_cpu()'s pointer can (two steps, the core between
// them). `mov` takes its width from the register. **A 4- OR 8-BYTE FIELD
// ONLY, AND ENFORCED**: `+ 0` drops a volatile qualifier, and it also
// promotes a 1- or 2-byte field to int, so its `mov` would read or write
// the bytes beside it. Only after GS.base is set (gdt_init());
// spinlock.h's g_percpu_ready says.
#define this_cpu_read(f) __extension__ ({                                     \
    _Static_assert(sizeof(((struct cpu *)0)->f) == 4 ||                       \
                   sizeof(((struct cpu *)0)->f) == 8, "this_cpu_read: 4 or 8 bytes"); \
    __typeof__(((struct cpu *)0)->f + 0) this_cpu_v_;                         \
    __asm__ volatile ("mov %%gs:%c1, %0" : "=r"(this_cpu_v_)                  \
                      : "i"(__builtin_offsetof(struct cpu, f)) : "memory");   \
    this_cpu_v_; })
// The local's name is its own: a caller's `v_` passed as `val` would
// otherwise initialise the new variable from itself.
#define this_cpu_write(f, val) do {                                           \
    _Static_assert(sizeof(((struct cpu *)0)->f) == 4 ||                       \
                   sizeof(((struct cpu *)0)->f) == 8, "this_cpu_write: 4 or 8 bytes"); \
    __typeof__(((struct cpu *)0)->f + 0) this_cpu_w_ = (val);                 \
    __asm__ volatile ("mov %0, %%gs:%c1"                                      \
                      :: "r"(this_cpu_w_), "i"(__builtin_offsetof(struct cpu, f)) \
                      : "memory");                                            \
} while (0)

// `f += n` in one instruction (Linux's this_cpu_add()), for a field
// that travels with the running context: a move between a read and a
// write would be harmless too, but one `add` needs no argument.
#define this_cpu_add(f, n) do {                                               \
    _Static_assert(sizeof(((struct cpu *)0)->f) == 4 ||                       \
                   sizeof(((struct cpu *)0)->f) == 8, "this_cpu_add: 4 or 8 bytes"); \
    __typeof__(((struct cpu *)0)->f + 0) this_cpu_a_ = (n);                   \
    __asm__ volatile ("add %0, %%gs:%c1"                                      \
                      :: "r"(this_cpu_a_), "i"(__builtin_offsetof(struct cpu, f)) \
                      : "memory", "cc");                                      \
} while (0)

// UNCHECKED: for a reader that knows a move cannot matter -- the check
// itself, a diagnostic, a field it re-reads with interrupts off.
static inline struct cpu *this_cpu_raw(void) { return this_cpu_read(self); }

// **THE CORE CAN CHANGE THE MOMENT THIS RETURNS** if the caller may be
// preempted: interrupts on, the guard down, a process running (Linux's
// smp_processor_id() rule). `make DEBUG_PREEMPT=1` logs every call site
// that reads it so (preempt_debug.c, Linux's CONFIG_DEBUG_PREEMPT).
#ifdef SAUNAOS_DEBUG_PREEMPT
void debug_preempt_check(uintptr_t site);   // the read's own address, or its caller's
#endif
// The rule the check applies, and how many reads broke it (0 in a
// build without the flag).
int debug_preempt_unsafe(int irqs_on, int guard_depth, int slot, int scheduling);
unsigned debug_preempt_reports(void);
static inline struct cpu *this_cpu(void) {
#ifdef SAUNAOS_DEBUG_PREEMPT
    debug_preempt_check(({ __label__ here; here: (uintptr_t)&&here; }));
#endif
    return this_cpu_raw();
}

#endif
#endif
