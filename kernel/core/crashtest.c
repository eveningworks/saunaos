// Deliberate kernel faults, for testing the panic path. See
// abi/crash_abi.h for what ring 3 sees and why this exists at all.
//
// **This is a hole, and it is closed by default.** Nothing here runs
// unless `faultinject` is on the GRUB command line, which is the same
// switch pattern `nokaslr`, `nopat`, `notsc` and `ata nodma` already
// use -- each of those exists so a path that is otherwise unreachable
// can be reached deliberately, and a panic on demand is exactly that.
//
// Every trigger below is written to fault in ONE specific way, because
// the point is to tell the report's cases apart: a #GP and a #PF are
// both "the kernel died" to a reader, and the panic box has to name
// which. They are also deliberately dull -- no allocation, no locks,
// nothing that could leave state half-changed if the fault somehow does
// not happen, since a trigger that quietly succeeds is worse than one
// that crashes.

#include "crashtest.h"
#include "multiboot.h"
#include "string.h"
#include "klog.h"
#include "kfmt.h" // klog_printf
#include "scheduler.h" // the lockup kinds
#include "smp.h"       // ap-gp-fault: a call to another core
#include "percpu.h"
#include "spinlock.h"  // spin_cpu_index()
#include "bootstage.h"  // boot-order
#include "panic.h"      // bad-report

static int g_armed = -1; // -1 = not yet decided

int crash_armed(void) {
    if (g_armed < 0) {
        const char *cmdline = multiboot_cmdline();
        g_armed = (cmdline && k_strstr(cmdline, "faultinject")) ? 1 : 0;
    }
    return g_armed;
}

// --- the triggers ----------------------------------------------------
//
// `volatile` throughout: at -O2 a plain null store is undefined
// behaviour GCC is entitled to delete, and a crash button that compiles
// to nothing is the worst possible outcome here.

// THE ADDRESS IS HIDDEN TOO: a constant NULL dereference is one GCC's
// -fisolate-erroneous-paths-dereference (on at -O2) compiles to `ud2`,
// so these raised "Invalid opcode" instead of the page fault they name.
static volatile uintptr_t g_null;

static void crash_null_write(void) {
    *(volatile uint64_t *)g_null = 0x1234;
}

static void crash_null_read(void) {
    volatile uint64_t v = *(volatile uint64_t *)g_null;
    (void)v;
}

// A non-canonical address -- bits 48..63 not a sign extension of bit 47.
// The CPU raises #GP rather than #PF for these, which is precisely the
// distinction worth being able to demonstrate.
static void crash_gp_fault(void) {
    *(volatile uint64_t *)0xDEADBEEFDEADBEEFULL = 1;
}

static void crash_divide_by_zero(void) {
    volatile int zero = 0;
    volatile int r = 1 / zero;
    (void)r;
}

static void crash_invalid_opcode(void) {
    __asm__ volatile ("ud2");
}

// Writes to .text, which paging_enforce_wx() made read-only and CR0.WP
// makes stick even in ring 0. A fault here proves W^X is actually on --
// without the protection this silently corrupts the kernel instead.
static void crash_write_text(void) {
    *(volatile uint8_t *)(uintptr_t)&crash_write_text = 0x90;
}

// Runs off the bottom of the current kernel stack, to prove the guard
// page below it is armed (scheduler.c). `volatile` on the recursion
// depth and a real use of the buffer, because the whole function is
// otherwise exactly what an optimiser is entitled to delete or turn
// into a loop -- the same trap the ring-3 stack-overflow test hit, where
// -O2's tail-recursion elimination reused one frame forever.
static void crash_kstack_overflow(void) {
    volatile char pad[512];
    pad[0] = 1;
    pad[511] = (char)(pad[0] + 1);
    // noinline via the volatile pointer: a direct self-call is what GCC
    // rewrites into a loop.
    static void (*volatile again)(void) = crash_kstack_overflow;
    again();
    // Read the frame AFTER the call so it cannot be collapsed away.
    if (pad[511] == 99) klog_write("");
}

// The lockup detector's three cases (kernel/lockup.h), each a hang rather
// than a fault: what reports it is the detector, or with `lockup=off`
// the hardware watchdog's reset.
// INTERRUPTS ON, explicitly: the setting that triggers this may run with
// them off, and that would be the hard case instead.
static void crash_soft_lockup(void) {
    scheduler_preempt_disable();
    __asm__ volatile ("sti");
    for (;;) __asm__ volatile ("pause");
}

static void crash_hard_lockup(void) {
    __asm__ volatile ("cli");
    for (;;) __asm__ volatile ("pause");
}

// Core 0 hung inside a call it answered while waiting for this core's
// kernel lock: it looks like a waiter, and it is the one that is stuck.
static void __attribute__((noinline)) call_spin_cb(void *arg) {
    (void)arg;
    for (;;) __asm__ volatile ("cli; pause");
}

static void crash_call_lockup(void) {
    __asm__ volatile ("cli");
    if (spin_cpu_index() == 0) {
        klog_write("crash: call-lockup must run on another core than 0 -- try again\n");
        __asm__ volatile ("sti");
        return;
    }
    while (!smp_cpu_at(0)->spin_wait_lock) __asm__ volatile ("pause");
    smp_call(0, call_spin_cb, 0, 0);
    for (;;) __asm__ volatile ("pause");
}

// Parked on a channel nothing wakes, as a deadlocked lock waiter is.
static void crash_hung_task(void) {
    static char chan;
    while (scheduler_block_kernel(&chan, SCHED_WAIT_LOCK)) { }
}

// The #GP above, on ANOTHER core, inside a cross-core call: interrupts
// off and no kernel lock there, while this core waits holding it -- the
// fault an AP used to halt on silently.
static void ap_fault_cb(void *arg) {
    (void)arg;
    crash_gp_fault();
}

// An AP first, the BSP only when the caller is the one AP.
static void crash_ap_gp_fault(void) {
    uint32_t me = spin_cpu_index();
    for (int k = 1; k <= smp_cpu_count(); k++) {
        int i = k % smp_cpu_count();
        const struct cpu *c = smp_cpu_at(i);
        if ((uint32_t)i == me || !c || (c->state != CPU_PARKED && c->state != CPU_RUNNING))
            continue;
        klog_printf("crash: core %u hands the fault to core %d\n", me, i);
        smp_call(i, ap_fault_cb, 0, 1);
        return;
    }
    klog_write("crash: ap-gp-fault needs a second core that is online\n");
}

// Past the end of a local, through a pointer the compiler cannot follow.
static void __attribute__((noinline)) crash_stack_smash(void) {
    char buf[16];
    char *volatile p = buf;
    for (int i = 0; i < 64; i++) ((volatile char *)p)[i] = 0x5A;
}

// The empty asm()s keep the last call a call: a tail jump takes this
// function's name out of the report.
static void __attribute__((noinline)) crash_boot_order(void) {
    boot_require(1u << 31, "crash_boot_order()");
    __asm__ volatile ("");
}

static void __attribute__((noinline)) crash_lock_twice(void) {
    static struct spinlock lock;
    spin_lock(&lock);
    spin_lock(&lock);
    __asm__ volatile ("");
}

// A panic whose own screen faults: the text is at an address no pointer has.
static void crash_bad_report(void) {
    panic_finish(&(struct panic_report){
        .why = (const char *)0xDEADBEEFDEADBEEFULL, .what = "A report that cannot be drawn",
        .pc = (uintptr_t)__builtin_return_address(0),
        .sp = (uintptr_t)__builtin_frame_address(0) });
}

// ARMED, not raised: the fault waits for the next real restart, whose last
// steps (desktop gone, logd stopped, USB halted) no other kind reaches.
static int g_at_restart;

static void crash_arm_restart(void) {
    g_at_restart = 1;
    klog_write("crash: armed -- the next restart faults once USB is halted\n");
}

void crash_restart_point(void) {
    if (g_at_restart) crash_gp_fault();
}

static const struct crash_kind g_kinds[] = {
    { "null-write",  "Write to address 0 (page fault)",        crash_null_write },
    { "null-read",   "Read from address 0 (page fault)",       crash_null_read },
    { "gp-fault",    "Write a non-canonical address (#GP)",    crash_gp_fault },
    { "divide-zero", "Integer divide by zero (#DE)",           crash_divide_by_zero },
    { "bad-opcode",  "Execute ud2 (invalid opcode, #UD)",      crash_invalid_opcode },
    { "write-text",  "Write to .text -- proves W^X is on",     crash_write_text },
    { "ap-gp-fault", "The #GP on another core, in a cross-core call", crash_ap_gp_fault },
    { "kstack-overflow", "Overrun the kernel stack -- proves its guard page",
      crash_kstack_overflow },
    { "stack-smash", "Write past a local on the stack",         crash_stack_smash },
    { "boot-order",  "Use a subsystem before its init()",       crash_boot_order },
    { "lock-twice",  "Take a spinlock this core already holds", crash_lock_twice },
    { "bad-report",  "Panic with a report that faults as it is drawn", crash_bad_report },
    { "soft-lockup", "Spin with preemption off (soft lockup)",  crash_soft_lockup },
    { "hard-lockup", "Spin with interrupts off (hard lockup)",  crash_hard_lockup },
    { "call-lockup", "Hang core 0 in a call it answered while waiting", crash_call_lockup },
    { "hung-task",   "Park in the kernel forever (hung task)",  crash_hung_task },
    { "at-restart",  "The #GP at the end of the next restart",  crash_arm_restart },
};

int crash_kind_count(void) {
    return (int)(sizeof g_kinds / sizeof g_kinds[0]);
}

const struct crash_kind *crash_kind_at(int index) {
    if (index < 0 || index >= crash_kind_count()) return 0;
    return &g_kinds[index];
}

int crash_trigger(int index) {
    const struct crash_kind *k = crash_kind_at(index);
    if (!k) return 0;
    if (!crash_armed()) {
        klog_printf(KLOG_ERR "crash: refusing \"%s\" -- boot with `faultinject` to arm\n",
                     k->name);
        return 0;
    }
    // Announced BEFORE the fault, and to the log rather than the screen:
    // the panic that follows may be the last thing this kernel does, and
    // a reader needs to know it was asked for rather than spontaneous.
    klog_printf("crash: deliberately triggering \"%s\" (%s)\n", k->name, k->desc);
    k->trigger();
    if (k->trigger == crash_arm_restart) return 1;
    // Reached only if a trigger somehow did not fault, which is itself
    // worth reporting -- silence would read as "the button did nothing".
    klog_printf("crash: \"%s\" returned WITHOUT faulting\n", k->name);
    return 1;
}
