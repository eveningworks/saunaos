#ifndef KERNEL_SMP_H
#define KERNEL_SMP_H

// The other cores (docs/design/smp-design.md). Stage 3: each AP the MADT lists
// as enabled is started, set up like the BSP and PARKED -- halted,
// running nothing but what smp_call() hands it. Stage 5's smp=run (below)
// has them schedule processes; without it the scheduler runs on the BSP
// alone; `nosmp` (or `maxcpus=1`) starts none, `maxcpus=N` at most N
// cores counting the BSP, as Linux's words do.

#include <stdint.h>

struct cpu;

// After lapic_init(), cpu_info_init() and the clocksource, before the
// scheduler. Never fails the boot: a core that does not call in is
// logged and left in INIT.
void smp_init(void);

// Cores known to this kernel: the BSP, then every AP it tried to start.
// The struct is read-only to anyone but smp.c and the core itself.
int smp_cpu_count(void);
const struct cpu *smp_cpu_at(int index);

// How many are online (the BSP counts), and whether the core with this
// APIC id is one of them -- QUERY_CPUS's QUERY_CPU_ONLINE.
int smp_online_count(void);
int smp_apic_online(uint32_t apic_id);
// ...and whether it picks processes: QUERY_CPU_SCHEDULING.
int smp_apic_scheduling(uint32_t apic_id);

// Where the AP trampoline was (0 if none) -- for smp_test.c, which
// checks the page went back to writable and NX.
uint64_t smp_trampoline_phys(void);

// Run fn(arg) on core `index` (the caller's own runs it here, interrupts
// off). A parked or scheduling core takes it; any core may call under
// smp=run. `wait` waits up to a second for it to START, then for it to
// finish however long; a call not started by then is TAKEN BACK, never
// run later. 0 for a core that is not parked or scheduling, a mailbox
// still holding the last call (a wait = 0 call is followed by
// smp_call_wait()), or a call taken back -- which leaves a parked core
// CPU_WEDGED, given no more calls. A waiting sender answers calls and
// shootdowns sent to its own core meanwhile.
// fn runs with interrupts off on a core that may touch nothing shared
// but what fn's caller arranged: no log, no heap, no kernel lock.
#define SMP_CALL_VECTOR 0xFB   // Linux's CALL_FUNCTION_VECTOR
int smp_call(int index, void (*fn)(void *), void *arg, int wait);
int smp_call_wait(int index, uint32_t ms);    // a call made with wait = 0
int smp_call_others(void (*fn)(void *), void *arg);   // every other core, waiting; how many ran it

// smp=run (docs/design/smp-design.md, stage 5): the APs leave the park loop and
// schedule processes, each with its own LAPIC tick on SMP_SCHED_VECTOR,
// which is also the reschedule IPI another core sends. Off by default
// (`smp=park`): the APs stay parked and nothing below does anything.
#define SMP_SCHED_VECTOR 0xFC   // Linux's RESCHEDULE_VECTOR's role
void smp_start_scheduling(void);   // end of boot, after init and the kernel threads
int  smp_scheduling(void);         // any AP is scheduling
void smp_resched(int index);       // the IPI alone; sched_kick_core() is the caller
void smp_resched_self(void);       // the same to this core: taken as interrupts reopen
// A pending call or shootdown, answered by a core spinning with
// interrupts off for the KERNEL lock (spinlock.c's take()), or in a
// call's or shootdown's own wait: the sender may be waiting on it. Every
// other spin answers shootdowns alone (tlb_service()).
void smp_poll_ipis(void);

// The boot core's clockevent (clockevent_tick()): its "last tick" for
// QUERY_CPUSTATE, as an AP's tick records its own.
void smp_note_boot_tick(const uint64_t *regs);

// Every core's state, a line each, through `out` (the debug console's
// `cpus`; QUERY_CPUSTATE's record for ring 3). Reads; stops nothing.
void smp_report(void (*out)(const char *));

// Every AP takes the BSP's PAT and MTRRs again (after a WC change).
void smp_memory_types_changed(void);

// isr_dispatch() on an AP: before anything shared.
void smp_ap_interrupt(uint64_t vector);

// A panic's first act (panic_begin()): every other online core is sent
// an NMI and halts in CPU_STOPPED. Waits ~100 ms; how many stopped.
// isr_dispatch() checks smp_stop_requested() first on every NMI.
int  smp_stop_others(void);

// WHERE ANOTHER CORE IS, interrupts off there or not: an NMI has it copy
// the frame it was interrupted at (isr.asm's layout) and carry on. For a
// lockup report about the core that is stuck, not the one that noticed.
// 1 with the frame in `out`; 0 when it did not answer in 100 ms. One asker
// at a time: core 0 (lockup.c), or a KTEST with interrupts off.
#define SMP_FRAME_WORDS 22
int  smp_frame_of(int index, uint64_t out[SMP_FRAME_WORDS]);
int  smp_frame_answer(const uint64_t *regs);   // isr_dispatch(): 1 when this NMI was the asking
int  smp_stop_requested(void);
void smp_stop_here(void) __attribute__((noreturn));

// The kernel debugger's roundup (kernel/debug/kdebug.c), KGDB's
// kgdb_roundup_cpus(): hold_others() NMIs every other online core into
// smp_hold_here(), which keeps the interrupted frame and spins until
// release_others(0); each then runs `on_resume` (the debug registers)
// before returning. Waits up to a second; how many are held. A held core
// is NMI'd again by nobody: a second hold_others() skips it.
// release_others(ms) with ms > 0 keeps them held for a single step, but
// lets them go by themselves after `ms` in case the step never traps.
// The epoch moves at every release: a wait that spans one was stopped.
int  smp_hold_others(void (*on_resume)(void));
void smp_release_others(uint64_t after_ms);
int  smp_hold_requested(void);   // isr_dispatch(): an NMI here means hold
void smp_hold_here(uint64_t *regs);
uint32_t smp_hold_epoch(void);
// Core `index`'s interrupted frame while held, else NULL -- writable,
// since the core resumes from it.
uint64_t *smp_held_frame(int index);
// A core waiting in its own trap for another's stop: the frame a hold
// keeps for it (NULL to forget it), rather than the NMI's inside the wait.
void smp_hold_note_frame(uint64_t *regs);

#endif
