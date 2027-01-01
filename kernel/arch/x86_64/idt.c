#include "idt.h"
#include "early_fault.h"
#include "msr.h"
#include "gdt.h"   // the selectors MSR_STAR names
#include "panic.h"
#include "vga.h"
#include "klog.h"
#include "kfmt.h"
#include "pic.h"
#include "irq.h"
#include "lapic.h"
#include "keyboard.h"
#include "i8042.h"
#include "timer.h"
#include "clockevent.h" // the tick, whichever device is delivering it
#include "string.h"
#include "mouse.h"
#include "syscall.h"
#include "signal.h" // signal_deliver_pending()/_fault() -- see isr_dispatch
#include "bkl.h"
#include "spinlock.h" // spin_cpu_index()
#include "smp.h"
#include "signal_abi.h" // SIGSEGV/SIGILL/SIGFPE -- fault_signal() below
#include "scheduler.h"
#include "paging.h"   // paging_kernel_leaf() -- is this stack page mapped?
#include "vmm.h"
#include "reloc.h" // kernel_reloc_delta() -- a panic RIP is meaningless without it
#include "process.h"
#include "crash_report.h" // crash_report_write() -- the ring-3 report
#include "uaddr.h" // uaddr_is_stack_guard() -- naming a stack overflow as one
#include "mmap.h"  // mmap_is_guard_below() -- a thread stack's guard, by its region
#include "ksyms.h" // a panic names the function, not just an address
#include "kversion.h" // kversion_full() -- a photographed panic identifies its build
#include "clocksource.h" // uptime, so a panic says WHEN
#include "kdebug.h" // the kernel debugger takes #DB/#BP/NMI when armed
#include "lockup.h" // lockup_nmi() -- the hard-lockup check's NMI
#include "multiboot.h" // syscall_irq=off, read once at syscall_insn_init()
#include "tlb.h"    // TLB_FLUSH_VECTOR, answered before anything shared
#include "percpu.h" // a scheduling AP takes the ordinary path (smp=run)
#include "random_hw.h"   // arch_rdtsc(): an AP's last tick, for a lockup report
#include "oom.h"    // a #PF with no frame left goes to the OOM killer
#include "ktrace.h" // interrupts and page faults are trace points

struct idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  type_attr;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t zero;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

static struct idt_entry idt[256];
static struct idt_ptr idtp;

#define KERNEL_CODE_SEGMENT 0x08

extern void idt_load(uint64_t idt_ptr_addr);

// Assembly ISR stub entry points (defined in isr.asm)
extern void isr0(void);  extern void isr1(void);  extern void isr2(void);  extern void isr3(void);
extern void isr4(void);  extern void isr5(void);  extern void isr6(void);  extern void isr7(void);
extern void isr8(void);  extern void isr9(void);  extern void isr10(void); extern void isr11(void);
extern void isr12(void); extern void isr13(void); extern void isr14(void); extern void isr15(void);
extern void isr16(void); extern void isr17(void); extern void isr18(void); extern void isr19(void);
extern void isr20(void); extern void isr21(void); extern void isr22(void); extern void isr23(void);
extern void isr24(void); extern void isr25(void); extern void isr26(void); extern void isr27(void);
extern void isr28(void); extern void isr29(void); extern void isr30(void); extern void isr31(void);
extern void isr32(void); extern void isr33(void); extern void isr34(void); extern void isr35(void);
extern void isr36(void); extern void isr37(void); extern void isr38(void); extern void isr39(void);
extern void isr40(void); extern void isr41(void); extern void isr42(void); extern void isr43(void);
extern void isr44(void); extern void isr45(void); extern void isr46(void); extern void isr47(void);
// The MSI vectors (kernel/lapic.h's LAPIC_VECTOR_BASE..LAST) and the
// LAPIC's spurious vector.
extern void isr48(void); extern void isr49(void); extern void isr50(void); extern void isr51(void);
extern void isr52(void); extern void isr53(void); extern void isr54(void); extern void isr55(void);
extern void isr56(void); extern void isr57(void); extern void isr58(void); extern void isr59(void);
extern void isr60(void); extern void isr61(void); extern void isr62(void); extern void isr63(void);
extern void isr64(void);
extern void isr65(void);
extern void isr66(void);
extern void isr67(void);
extern void isr68(void);
extern void isr69(void);
extern void isr70(void);
extern void isr71(void);
extern void isr251(void);   // SMP_CALL_VECTOR
extern void isr252(void);   // SMP_SCHED_VECTOR
extern void isr253(void);   // TLB_FLUSH_VECTOR
extern void isr255(void);

void idt_set_gate(uint8_t vector, void (*handler)(void), uint8_t ist, uint8_t type_attr) {
    uint64_t addr = (uint64_t)handler;
    idt[vector].offset_low = addr & 0xFFFF;
    idt[vector].selector = KERNEL_CODE_SEGMENT;
    idt[vector].ist = ist;
    idt[vector].type_attr = type_attr;
    idt[vector].offset_mid = (addr >> 16) & 0xFFFF;
    idt[vector].offset_high = (addr >> 32) & 0xFFFFFFFF;
    idt[vector].zero = 0;
}

static void (*const isr_table[72])(void) = {
    isr0, isr1, isr2, isr3, isr4, isr5, isr6, isr7,
    isr8, isr9, isr10, isr11, isr12, isr13, isr14, isr15,
    isr16, isr17, isr18, isr19, isr20, isr21, isr22, isr23,
    isr24, isr25, isr26, isr27, isr28, isr29, isr30, isr31,
    isr32, isr33, isr34, isr35, isr36, isr37, isr38, isr39,
    isr40, isr41, isr42, isr43, isr44, isr45, isr46, isr47,
    isr48, isr49, isr50, isr51, isr52, isr53, isr54, isr55,
    isr56, isr57, isr58, isr59, isr60, isr61, isr62, isr63,
    isr64, isr65, isr66, isr67, isr68, isr69, isr70, isr71,
};

static const char *exception_names[32] = {
    "Divide by zero", "Debug", "NMI", "Breakpoint", "Overflow",
    "Bound range", "Invalid opcode", "Device not available",
    "Double fault", "Coprocessor overrun", "Invalid TSS",
    "Segment not present", "Stack fault", "General protection fault",
    "Page fault", "Reserved", "x87 FP exception", "Alignment check",
    "Machine check", "SIMD FP exception", "Virtualization",
    "Reserved", "Reserved", "Reserved", "Reserved", "Reserved",
    "Reserved", "Reserved", "Reserved", "Reserved", "Security", "Reserved",
};

static ring3_fault_hook_fn ring3_hook = 0;


void idt_set_ring3_fault_hook(ring3_fault_hook_fn hook) {
    ring3_hook = hook;
}

// The three hardware-IRQ handlers this kernel has always had, now
// registered through irq.c's generic table (see irq.h's top comment)
// instead of being hardcoded branches in isr_dispatch() below -- one
// uniform dispatch path for every IRQ, this file just wires up which
// function handles which line, the same way the pic_clear_mask() calls
// in idt_init() already wire up which lines are even unmasked.
static void timer_irq_handler(uint64_t *regs) {
    clockevent_tick(regs);
}

static void keyboard_irq_handler(uint64_t *regs) {
    (void)regs;
    // Keyboard and mouse share the 8042 data port, so both IRQs go
    // through the same routing poll -- see i8042.h.
    i8042_poll();
}

static void mouse_irq_handler(uint64_t *regs) {
    (void)regs;
    i8042_poll();
}

// What `int 0x80` faults with now: the IDT's (bit 1) entry 0x80.
#define INT80_FAULT_CODE ((0x80u << 3) | 2u)

// THE SYSCALL INSTRUCTION IS THE ONLY WAY IN (userland/libs/rt/sys.c). It
// reaches isr_dispatch() as vector 128 with an interrupt's frame
// (syscall_entry.asm). Every x86-64 CPU has SYSCALL, so there is no
// fallback to choose at run time. `int 0x80`, the entry before it, has
// no gate since 2026-10-17: a ring-3 caller faults, and the crash report
// names it (INT80_FAULT_CODE below) -- Linux's `ia32_emulation=0`.
//
// STAR: SYSCALL loads CS from bits 47:32 and SS 8 above it; SYSRET loads
// SS from bits 63:48 + 8 and CS from + 16 -- gdt.c's user data then user
// code. FMASK clears IF as the 0xEE gate does, TF so nothing single-steps
// the stack switch, DF for the C ABI, AC and NT as Linux does.
extern void syscall_entry(void);

#define RFLAGS_TF (1u << 8)
#define RFLAGS_IF (1u << 9)
#define RFLAGS_DF (1u << 10)
#define RFLAGS_NT (1u << 14)
#define RFLAGS_AC (1u << 18)
#define EFER_SCE  (1u << 0)

// **INTERRUPTS ARE ON INSIDE A SYSCALL BY DEFAULT** (since 2026-11-14,
// after the locking audit and a QEMU + ASUS soak; "Interruptible
// syscalls" in docs/roadmap/roadmap-details.md). `syscall_irq=off` keeps IF
// clear for the whole call -- the A/B for a race suspected of needing a
// preemption inside a syscall. `syscall_irq=on` is still accepted and
// changes nothing.
//
// **FMASK STILL CLEARS IF EITHER WAY**: SYSCALL does not switch stacks,
// so ring 0 runs on the USER's stack until syscall_entry has moved to
// the kernel's -- an interrupt there would push onto a stack ring 3
// controls. syscall_entry sets IF itself once the frame is built, as
// Linux's entry_SYSCALL_64 does.
//
// **EVERY FLIP SO FAR HAS FOUND A PATH THAT SWITCHED WITH IF SET** --
// most recently scheduler_rotate() reached from a syscall's exit. So a
// flip is tested by booting it repeatedly under load, not by the suite
// alone.
//
// LOGGED, because whether a syscall can be preempted is decided here --
// and a build or a command line that did not pick up a change to it
// looks exactly like the change not working.
uint8_t g_syscall_irq;   // syscall_entry.asm reads it: sti before the dispatch

// The per-core half: registers only, so an AP can call it (idt_load_ap()).
static void syscall_msrs_write(void) {
    wrmsr(MSR_STAR, (uint64_t)(SEL_USER_DATA - 8) << 48 | (uint64_t)SEL_KERNEL_CODE << 32);
    wrmsr(MSR_LSTAR, (uint64_t)(uintptr_t)syscall_entry);
    wrmsr(MSR_FMASK, RFLAGS_TF | RFLAGS_IF | RFLAGS_DF | RFLAGS_NT | RFLAGS_AC);
    wrmsr(MSR_EFER, rdmsr(MSR_EFER) | EFER_SCE);
}

static void syscall_insn_init(void) {
    g_syscall_irq = multiboot_cmdline_has("syscall_irq=off") ? 0 : 1;
    syscall_msrs_write();
    klog_printf(g_syscall_irq
                ? "idt: syscall entry SYSCALL/SYSRET only (interrupts ON inside a call)\n"
                : "idt: syscall entry SYSCALL/SYSRET only (IF clear for the whole call: syscall_irq=off)\n");
}

// An AP's half of idt_init(): the one IDT, which every core shares (the
// CPU only reads it), and the SYSCALL MSRs, which are per core. No PIC,
// no handlers, no log line -- those are the machine's, done once, and a
// parked AP may touch nothing shared (smp.c's ap_entry()).
void idt_load_ap(void) {
    idt_load((uint64_t)&idtp);
    syscall_msrs_write();
}

void idt_early_init(void) {
    extern char early_isr_stubs[];   // early_isr.asm: 16 bytes each
    for (int i = 0; i < 32; i++)
        idt_set_gate((uint8_t)i, (void (*)(void))(uintptr_t)(early_isr_stubs + i * 16), 0, 0x8E);
    idtp.limit = 32 * sizeof idt[0] - 1;
    idtp.base = (uint64_t)&idt;
    idt_load((uint64_t)&idtp);
}

void idt_init(void) {
    for (int i = 0; i < 72; i++) {
        idt_set_gate(i, isr_table[i], 0, 0x8E); // present, ring0, 64-bit interrupt gate
    }

    // The LAPIC's spurious vector. Installed whether or not the LAPIC is
    // ever enabled: a gate costs nothing and a vector delivered without
    // one is a #GP on top of whatever already went wrong.
    idt_set_gate(LAPIC_SPURIOUS_VECTOR, isr255, 0, 0x8E);
    idt_set_gate(SMP_CALL_VECTOR, isr251, 0, 0x8E);
    idt_set_gate(SMP_SCHED_VECTOR, isr252, 0, 0x8E);
    idt_set_gate(TLB_FLUSH_VECTOR, isr253, 0, 0x8E);

    // The DOUBLE FAULT gate runs on IST slot 1 (gdt.c's df_stack). It
    // is the ONLY gate that needs one, and it needs it for one reason:
    // a kernel stack overflow. RSP walks onto a stack's guard page, the
    // push faults, and delivering that #PF has to push onto the same
    // broken stack -- so without a known-good stack to switch to, the
    // CPU triple-faults and the machine reboots with nothing printed.
    idt_set_gate(8, isr_table[8], 1, 0x8E);
    // NMI on IST slot 2: the one interrupt that can land in
    // syscall_entry.asm's windows on the user's stack (gdt.c's nmi_stack).
    idt_set_gate(2, isr_table[2], 2, 0x8E);

    syscall_insn_init();

    idtp.limit = sizeof(idt) - 1;
    idtp.base = (uint64_t)&idt;
    idt_load((uint64_t)&idtp);

    pic_remap();

    irq_register_handler(0, timer_irq_handler);
    irq_register_handler(1, keyboard_irq_handler);
    irq_register_handler(12, mouse_irq_handler);

    // unmask timer (IRQ0), keyboard (IRQ1), cascade (IRQ2, needed for
    // any slave-PIC line to reach the CPU), and mouse (IRQ12)
    for (uint8_t irq = 0; irq < 16; irq++) pic_set_mask(irq);

    // The PIT takes the tick, which is what programs it and unmasks
    // IRQ0. Every machine boots on it; kernel_main() offers the LAPIC
    // timer later, once there is something to calibrate against.
    clockevent_init();
    irq_unmask(1);
    irq_unmask(2);
    irq_unmask(12);

    __asm__ volatile ("sti");
}

// How deep THIS context is inside isr_dispatch(). Saved and restored by
// the wrapper, per call on the C stack, and swapped by the scheduler
// when a context switch changes whose kernel stack this describes --
// the same treatment g_next_kernel_rsp gets, because it is the same
// kind of fact. A plain global counter leaked to 348 the moment
// syscalls became preemptible: the increment ran on one context and the
// decrement on another. isr_reset_depth() still covers the longjmp
// teardown, which restores nothing. It is struct cpu's isr_depth
// (percpu.h), each core's own.

// Spurious LAPIC interrupts. A handful over a boot is normal (a masked
// line racing an in-flight delivery); a rising count is a real symptom,
// which is why it is counted rather than ignored silently.
static volatile uint32_t g_spurious = 0;

uint32_t idt_spurious_count(void) { return g_spurious; }

// WHICH SIGNAL AN EXCEPTION IS, or 0 for one no program may catch.
//
// The three POSIX names that mean something on this CPU. #PF and #GP are
// both SIGSEGV -- Linux makes the same call, because from a program's
// point of view "I touched memory I may not touch" is one event and the
// distinction between a missing page and a bad segment is the kernel's
// business. Everything else -- #DF, machine check, the ones a ring-3
// program cannot raise at all -- has no signal on purpose: a name for
// something no handler could sensibly act on is a name that invites
// somebody to try.
//
// dispatch-ok: bounded by the CPU's exception vectors, and by the three
// of them that have a meaning in ring 3.
static int fault_signal(uint64_t vector) {
    switch (vector) {
    case 0:  return SIGFPE;  // #DE -- integer divide by zero
    case 6:  return SIGILL;  // #UD -- an instruction that is not one
    case 13: return SIGSEGV; // #GP
    case 14: return SIGSEGV; // #PF
    default: return 0;
    }
}

int isr_in_progress(void) {
    return this_cpu_read(isr_depth) > 0;
}

void isr_reset_depth(void) {
    this_cpu_write(isr_depth, 0);
}

// The scheduler's half: a context switch changes whose kernel stack
// these describe, so both travel with kernel_rsp.
int isr_depth_get(void) { return this_cpu_read(isr_depth); }
void isr_depth_set(int d) { this_cpu_write(isr_depth, d); }



// Called from isr.asm's common stub with rdi = pointer to saved GP regs.
// Stack layout above saved regs (low->high addr): vector, error_code, then
// the CPU-pushed iretq frame (rip, cs, rflags, rsp, ss).
extern char __ktext_start[];
extern char __ktext_end[];

// The backtrace is a STACK SCAN, not a frame-pointer walk: this kernel
// builds at -O2, which omits frame pointers, so an RBP chain would be
// fiction. Scanning for values that land inside .text overreports --
// stale return addresses from earlier calls are still down there -- and
// that is the honest trade, because the alternative is nothing at all.
// Read the list as candidates, most recent first, not as a call chain.
// no_sanitize_address: it reads every word of the stack on purpose,
// live frames' redzones included.
__attribute__((no_sanitize_address))
void idt_log_stack_scan(uint64_t rsp, int max_shown) {
    uint64_t delta = kernel_reloc_delta();
    uint64_t tstart = (uint64_t)(uintptr_t)__ktext_start;
    uint64_t tend   = (uint64_t)(uintptr_t)__ktext_end;

    // Only walk a stack that could plausibly be one. A wild RSP is
    // exactly what some faults leave behind, and faulting again inside
    // the panic handler loses the report entirely -- which is the one
    // outcome worse than a missing backtrace.
    // The identity map's END, not 4 GiB: on a machine with more RAM the
    // kernel stacks live above it (the ASUS's at 0x100fcf990).
    if (rsp < 0x1000 || rsp >= paging_identity_limit() || (rsp & 7)) {
        klog_printf("  no backtrace: RSP=0x%lx is not a walkable stack\n", rsp);
        return;
    }

    klog_printf("  stack scan from RSP=0x%lx (candidates, newest first):\n", rsp);
    const uint64_t *sp = (const uint64_t *)(uintptr_t)rsp;
    int shown = 0;
    for (int i = 0; i < 128 && shown < max_shown; i++) {
        // Every page, not just the first: a stack OVERFLOW leaves RSP on
        // an unmapped guard page, so the plausibility check above is
        // satisfied and the read still faults -- inside the panic
        // handler, which loses the report. That is not hypothetical; it
        // is what the first armed guard page did.
        uint64_t at = (uint64_t)(uintptr_t)&sp[i];
        if ((at & 0xFFF) < 8 || i == 0) {
            if (!(paging_kernel_leaf(at) & 1 /* PRESENT */)) {
                klog_printf("    (stack scan stopped: 0x%lx is not mapped -- "
                            "an overflow leaves RSP on a guard page)\n", at);
                break;
            }
        }
        uint64_t v = sp[i];
        if (v < tstart || v >= tend) continue;
        uint32_t off = 0;
        const char *nm = ksyms_lookup(v, &off);
        if (nm) klog_printf("    [%d] %s+0x%x  (0x%lx)\n", i, nm, off, v - delta);
        else    klog_printf("    [%d] 0x%lx  -> 0x%lx\n", i, v, v - delta);
        shown++;
    }
    if (!shown) klog_printf("    (nothing in .text found on the stack)\n");
}


// The scan above as addresses, for a report that is not the log.
__attribute__((no_sanitize_address))
int idt_stack_candidates(uint64_t rsp, uint64_t *out, int max) {
    uint64_t tstart = (uint64_t)(uintptr_t)__ktext_start;
    uint64_t tend   = (uint64_t)(uintptr_t)__ktext_end;
    int n = 0;
    if (rsp < 0x1000 || rsp >= paging_identity_limit() || (rsp & 7)) return 0;
    for (uint64_t at = rsp; at < rsp + 128 * 8 && n < max; at += 8) {
        if ((at == rsp || !(at & 0xFFF)) && !(paging_kernel_leaf(at) & 1)) break;
        uint64_t v = *(const uint64_t *)(uintptr_t)at;
        if (v >= tstart && v < tend) out[n++] = v;
    }
    return n;
}

const char *idt_exception_name(uint64_t vector) {
    return vector < 32 ? exception_names[vector] : "Unknown fault";
}

// What a panic needs to be diagnosable from a pasted log rather than a
// photograph, printed to the SERIAL log (klog) where it can be copied.
//
// **The relocation offset is the load-bearing line.** The kernel moves
// itself to a random base at boot, so a raw RIP means nothing on its
// own -- resolving one used to mean scrolling back to the boot banner
// and doing the subtraction by hand. It prints the link-time address
// here, ready to paste into `addr2line -f -e build/kernel.bin`.
//
// `scan_from` overrides where the stack scan starts. 0 means "use RSP",
// which is right for every fault except a kernel stack OVERFLOW: there
// RSP is on the unmapped guard page, so the scan reads nothing and the
// one thing worth having -- the call chain that got too deep -- is
// exactly what is missing. For that case the caller passes the stack's
// BASE, i.e. the first mapped word above the guard, where the deepest
// frames are.
static void panic_report_context(uint64_t rip, const uint64_t *regs,
                                  uint64_t scan_from) {
    uint64_t delta = kernel_reloc_delta();

    if (delta) {
        klog_printf("  kernel relocated +0x%lx -- link-time RIP = 0x%lx\n",
                     delta, rip - delta);
    }
    // The name in the LOG too, not only on screen: the log is what gets
    // pasted into a report, and an address alone was the whole problem.
    uint32_t rip_off = 0;
    const char *rip_sym = ksyms_lookup(rip, &rip_off);
    if (rip_sym) klog_printf("  in %s+0x%x\n", rip_sym, rip_off);
    klog_printf("  resolve with: addr2line -f -e build/kernel.bin 0x%lx\n",
                 rip - delta);

    idt_log_stack_scan(scan_from ? scan_from : regs[20], 12);
}

void idt_report_frame(const uint64_t *regs) {
    panic_report_context(regs[17], regs, 0);
}

static void ap_sched_ack(uint64_t *regs);   // below: an AP's scheduler event taken

static void isr_dispatch_body(uint64_t *regs) {
    uint64_t vector = regs[15];

    // The default -- resume exactly what was interrupted -- is the
    // wrapper's initialiser now. Only scheduler_tick() (and
    // scheduler_on_exit(), called from syscall.c) ever override it, and
    // only when the scheduler is armed. See scheduler.c's design comment.

    // WHOSE SIGNALS MAY BE ACTED ON WHEN THIS TRAP FINISHES, or 0 for
    // "none, not now". Captured HERE, before anything runs, because both
    // halves of the answer are only true at this instant.
    //
    // The CS check is the whole safety argument, and it is worth stating
    // rather than leaving to be re-derived: if the interrupted frame was
    // RING 3, then the kernel was not part-way through anything on
    // anybody's behalf -- no half-taken lock, no heap call in flight --
    // and the process that was running is the one whose address space we
    // may now free. If it was ring 0, this trap landed inside kernel
    // work (possibly somebody else's kmalloc) and terminating anything
    // from here would be the classic interrupt-context corruption.
    //
    // scheduler_current_pid() is sampled now because a timer tick may
    // switch away before the end of this function; signal.c compares
    // against the value it finds later precisely to notice that.
    // 0 covers both "kernel code was interrupted" and "ring-3 code with
    // no scheduler slot" (the legacy process_run_ring3() loader), which
    // has no pid to signal.
    int sig_pid = (regs[18] /* cs */ & 3) ? scheduler_current_pid() : 0;

#ifdef SAUNAOS_LOCKDEP
    // A HARDWARE INTERRUPT'S HANDLER, for lockdep's irq-safety check: not
    // an exception, not a syscall (vector 128), and only up to trap_exit
    // -- the way back to ring 3 below it (a signal, an exit) is not
    // interrupt context, Linux's irq_exit() before exit_to_user_mode().
    // The depth is the context's; isr_dispatch() restores it on any path.
    int ld_was = vector >= 32 && vector != 128 ? lockdep_hardirq_enter() : -1;
#endif

    if (vector >= 32 && vector < 48) {
        // Every hardware IRQ (timer, keyboard, mouse, and -- once a
        // driver registers one -- anything else, a NIC chief among
        // them) goes through the same generic lookup-call-EOI path now,
        // instead of a hardcoded if/else chain with a special case per
        // line. See irq.h/irq.c for the registration table, and
        // idt_init() just above for which function is registered for
        // which line -- timer_irq_handler() (IRQ0) is the one that
        // still calls scheduler_tick(), just from inside its own
        // registered handler now rather than as a separate line here.
        irq_dispatch((uint8_t)(vector - 32), regs);
    } else if (vector >= 64 && vector < 72) {
        // An I/O APIC input above the ISA range -- a PCI INTx pin a
        // `_PRT` entry routed to GSI 16-23. Same table, one line each.
        irq_dispatch((uint8_t)(16 + vector - 64), regs);
    } else if (vector >= LAPIC_VECTOR_BASE && vector <= LAPIC_VECTOR_LAST) {
        // AN MSI. Acknowledged to the LAPIC, never to the 8259 -- a PIC
        // EOI here would clear an in-service bit belonging to whichever
        // line happened to be live, and the LAPIC's would stay set.
        lapic_dispatch_vector((uint8_t)vector, regs);
    } else if (vector == SMP_SCHED_VECTOR) {
        // An AP's tick or a reschedule IPI (smp.h). EOI first: the
        // rotation may switch away and return here much later.
        if (spin_cpu_index() != 0) {
            ap_sched_ack(regs);
            scheduler_ap_event(regs);
        } else {
            lapic_eoi();
            scheduler_trap_exit(regs);
        }
    } else if (vector == LAPIC_SPURIOUS_VECTOR) {
        // BY ARCHITECTURE, NO EOI. The LAPIC did not set an in-service
        // bit for a spurious interrupt, so acknowledging one would
        // retire somebody else's.
        g_spurious++;
    } else if (vector == 128) {
        // A PENDING SIGNAL BEATS THE SYSCALL, and this is not an
        // optimisation -- it is what makes interrupting a blocked
        // program reliable.
        //
        // The problem it solves: a process parked in read() is woken
        // with -EINTR so that it can reach a delivery point, and it
        // resumes in ring 3 a few instructions from its next syscall.
        // With delivery only at the END of a trap, whichever of "the
        // timer ticks" and "the process calls exit()" happened first
        // decided whether it died of the signal or exited 0 -- and the
        // exit path zombies the slot, so the pending bit is then
        // unreachable forever. It passed anyway, most of the time,
        // which is the worst way for a race to behave.
        //
        // Checking here makes the process's OWN next syscall the
        // delivery point, which it always reaches. Linux does the same
        // thing from the other direction: a fatal signal pending means
        // the syscall returns without doing anything.
        //
        // Here and not at the top of isr_dispatch, because a hardware
        // IRQ must reach its handler to be acknowledged to the PIC --
        // returning early from one would stop interrupts for the rest of
        // the boot. The timer's own delivery is the check at the bottom.
        //
        // **`_deliverable` RATHER THAN `_pending`, AND THE RETURN VALUE
        // IS CHECKED.** Both halves are the same bug, found the hour
        // handlers landed: `pending` counts signals BLOCKED by a running
        // handler, so a handler's own SYS_SIGRETURN took this branch,
        // delivered nothing, and was never dispatched -- the restorer
        // returned from a `syscall` that had done nothing and ran
        // into its own `ud2`. Falling through to the syscall when
        // nothing was delivered makes that unreachable rather than
        // merely fixed.
        //
        // THE `1` IS SA_RESTART, and this is the only call site that
        // may pass it: the syscall has not run yet, so the frame saved
        // here can be rewound over the `syscall` and the call made
        // again after the handler returns. See kernel/signal.h.
        // A call a signal wake rewound is the interrupted one, and may
        // fail with -EINTR; any other has never waited (signal.h).
        int reissued = sig_pid && scheduler_syscall_reissue_pending(sig_pid);
        if (sig_pid) scheduler_syscall_entered(sig_pid); // the re-issue window is closed
        if (sig_pid && scheduler_signal_deliverable(sig_pid) &&
            signal_deliver_pending(sig_pid, regs,
                                   reissued ? SIG_AT_SYSCALL_ENTRY : SIG_FRESH_SYSCALL)) {
            sig_pid = 0; // acted on; the check at the bottom must not repeat it
        } else {
            // A ring-3 SYSCALL (syscall_entry.asm) -- not a hardware IRQ,
            // so no PIC EOI. syscall_dispatch() may not return (see
            // syscall.h): the exit syscall jumps straight back into
            // whichever kernel code called process_run_ring3() instead of
            // rejoining isr_common's normal epilogue below.
            syscall_dispatch(regs);
        }
    } else if (vector < 32) {
        // THE KERNEL DEBUGGER SEES ITS OWN TRAPS FIRST (kdebug.h) -- and
        // only when `kdebug=` armed it; otherwise these three panic as
        // they always did.
        // The lockup detector's cycle-counter NMI before the debugger's,
        // which would take any NMI as a stop.
        if (vector == 2 && lockup_nmi(regs)) return;
        if ((vector == 1 || vector == 2 || vector == 3) && kdebug_trap(vector, regs))
            return;
        uint64_t error_code = regs[16];
        uint64_t rip = regs[17];
        uint64_t cs = regs[18];
        uint64_t cr2 = 0;
        if (vector == 14) { // page fault: CR2 holds the faulting address
            __asm__ volatile ("mov %%cr2, %0" : "=r"(cr2));
            KTRACE(KTRACE_G_FAULT, KTRACE_EV_FAULT, cr2, error_code, rip, 0);

            // DEMAND PAGING, and it belongs here -- before any of the
            // reporting below -- because a heap page arriving on first
            // touch is not an exception, it is the normal way memory
            // gets mapped now (SYS_SBRK reserves and maps nothing, see
            // kernel/uaddr.h). Returning immediately retries the
            // faulting instruction with the page present.
            //
            // The handler answers only for an address inside the
            // faulting address space's own heap reservation; anything
            // else -- a wild pointer, the stack guard, a page past the
            // break -- falls through to the report exactly as before.
            // So this cannot swallow a real fault: it can only satisfy
            // one the process was entitled to.
            if ((cs & 3) == 3 && vmm_fault_in(vmm_current_pml4(), cr2, error_code)) return;

            // OUT OF MEMORY IS NOT A CRASH: the OOM killer makes room and
            // the fault is retried, or this process was the one chosen and
            // dies of the SIGKILL it raised -- delivered at the bottom,
            // where a termination may happen, with no crash report.
            if ((cs & 3) == 3 && oom_fault_take()) {
                int r = oom_recover_fault(vmm_current_pml4(), cr2, error_code);
                if (r > 0) return;
                if (r == 0) goto trap_exit;
            }
        }

        // A ring-3 fault is recoverable -- tear the process down and
        // hand control to whatever runs next -- only if there's
        // actually somewhere to hand it TO: a scheduler-managed process
        // (scheduler_on_exit() already knows how to pick the next one),
        // or a process_run_ring3() call with its context still armed
        // (process.h). ring3_test.c/elf_test.c's deliberate faults are
        // neither -- they drop to ring 3 with their own raw, manual
        // iretq, not through process_run_ring3() -- so they still fall
        // through to the unconditional halt below, exactly as before:
        // there's nowhere for them to recover TO. A ring-0 (kernel-mode)
        // fault always falls through too -- a kernel bug staying fatal
        // is correct, not a gap this closes.
        int recoverable = (cs & 3) == 3 &&
                           (scheduler_current_pid() || process_context_is_armed());

        // **A FAULT IS OFFERED TO THE PROCESS BEFORE IT IS FATAL TO IT.**
        // A ring-3 program with a handler installed for the signal this
        // exception maps to gets that handler instead of the teardown
        // below -- so `catching SIGSEGV` means what it means everywhere
        // else, and a program can log its own crash, or fix the cause
        // and simply return.
        //
        // Deliberately BEFORE the report: a program that catches a fault
        // on purpose is not crashing, and printing a panic-grade page of
        // registers every time it does would make the report worthless
        // for the case it exists to serve. signal.c logs one line.
        //
        // WHAT KEEPS THIS FROM BECOMING A LOOP is the blocked mask, not
        // a counter: entering the handler blocks the signal, so a fault
        // INSIDE it finds the bit set, gets no handler, and falls
        // through to everything below (signal.c's signal_deliver_fault).
        //
        // **ALREADY KILLED COMES FIRST**: a thread of a dying group, still
        // in ring 3 on another core when its SIGKILL was raised, faulted
        // before the kick landed. It dies of the SIGKILL, with no crash
        // report -- and no handler, which would run user code after the
        // group's exit.
        if (recoverable && scheduler_current_pid() && scheduler_current_killed()) {
            scheduler_exit_group(SIGNAL_EXIT_BASE + SIGKILL);
            return;
        }
        int fault_sig = fault_signal(vector);
        if (recoverable && fault_sig && scheduler_current_pid() &&
            signal_deliver_fault(scheduler_current_pid(), fault_sig, regs)) {
            return;        // resume into the handler; regs now points at it
        }

        // This block was eleven calls to print three lines before
        // kfmt.h existed. It formats into a stack buffer, which is fine
        // in an exception handler -- KFMT_LINE_MAX is 256 bytes and this
        // is the deepest the fault path ever goes.
        // A ring-3 #PF in the unmapped guard region below the user
        // stack is a stack overflow, and saying so is the whole point
        // of reserving that region: the fault happened either way, but
        // "Page fault, CR2=0x80001fc..." points at nothing, and the
        // last time a client outgrew its stack the symptom was exactly
        // that. Ring 0 is excluded because the kernel's own stacks are
        // elsewhere entirely (scheduler.c's per-process kstacks), so a
        // supervisor fault at this address is a wild pointer, not an
        // overflow, and mislabelling it would be worse than not
        // labelling it.
        // Asked for a ring-3 fault only: an early ring-0 one may come before
        // there is a scheduler to ask.
        const struct sched_mm *ump = (cs & 3) == 3 ? scheduler_current_mm() : 0;
        uint64_t ustack = ump ? ump->stack_vaddr : UADDR_STACK_HIGHEST;  // none: elf_run.c's
        int stack_overflow = vector == 14 && (cs & 3) == 3 &&
                              uaddr_is_stack_guard(ustack, cr2);
        // A pthread's stack has its guard right below the range it was
        // created with: whatever PROT_NONE region ends there.
        uint64_t tlo = 0, thi = 0;
        int thread_overflow = vector == 14 && (cs & 3) == 3 && !stack_overflow &&
            scheduler_thread_stack(scheduler_current_pid(), &tlo, &thi) &&
            cr2 < tlo && mmap_is_guard_below(cr2, tlo);
        if (thread_overflow) stack_overflow = 1;

        // The KERNEL's own stacks have guard pages too (scheduler.c), so
        // the same question gets asked of them. Two ways in: the
        // ordinary one is a #PF whose CR2 lands in a slot's guard page;
        // the violent one is a #DF, raised because the push that would
        // report the #PF cannot itself happen -- RSP is already on the
        // broken stack. That second case is why the #DF gate runs on an
        // IST (idt_init()); without it the CPU triple-faults and the
        // machine reboots with nothing printed at all.
        int kstack_slot = -1;
        int kstack_legacy = 0;
        uint64_t guard_at = vector == 14 ? cr2 : (vector == 8 ? regs[20] : 0);
        if (vector == 14 || vector == 8) {
            kstack_slot = scheduler_kstack_guard_slot(guard_at);
            // The legacy loader's stack is not a scheduler slot, and it
            // is the one `run`/`config set` from the shell use -- so
            // asking only the scheduler would report the commonest case
            // as a bare "Double fault".
            if (kstack_slot < 0) kstack_legacy = process_kstack_guard_hit(guard_at);
        }
        int kstack_overflow = kstack_slot >= 0 || kstack_legacy;

        if (!recoverable) panic_begin();   // the other cores stopped first
        vga_set_color(VGA_WHITE, VGA_RED);
        vga_printf("\n*** %s%s ***\n",
                    recoverable ? "RING-3 PROCESS CRASHED: " : "KERNEL PANIC: ",
                    stack_overflow ? "Stack overflow" : exception_names[vector]);
        // Name the function. The whole reason the symbol table is baked
        // into the image (kernel/arch/x86_64/linker.ld's .ksyms, tools/gen/gen_syms.py): a bare
        // address is unreadable on the machine it happened on, because
        // the kernel relocated itself to a random base at boot.
        uint32_t sym_off = 0;
        const char *sym = ksyms_lookup(rip, &sym_off);
        if (sym) vga_printf("in %s+0x%x\n", sym, sym_off);
        vga_printf("RIP=0x%lx  CS=0x%lx (ring %lu)\n", rip, cs, cs & 3);
        if (vector == 14) {
            vga_printf("error_code=0x%lx  CR2=0x%lx\n", error_code, cr2);
        } else {
            vga_printf("error_code=0x%lx\n", error_code);
        }
        if (thread_overflow) {
            vga_printf("A thread ran off its %lu KiB stack (0x%lx-0x%lx) onto the "
                       "guard page below it.\n", (unsigned long)((thi - tlo) / 1024),
                       tlo, thi);
            vga_printf("Give it a bigger one (pthread_attr_setstacksize), "
                       "or move a big local off it.\n");
        } else if (stack_overflow) {
            vga_printf("The user stack hit its limit: it may grow down to "
                       "0x%lx (top 0x%lx) and went past it.\n",
                       uaddr_stack_floor(ustack), uaddr_stack_end(ustack));
            vga_printf("That is %lu KiB of stack -- shorten the call chain, "
                       "or move a big local off it.\n",
                       (unsigned long)((uaddr_stack_end(ustack)
                                        - uaddr_stack_floor(ustack)) / 1024));
        }
        if (kstack_overflow && kstack_legacy) {
            vga_printf("The LEGACY loader's kernel stack overflowed into its "
                       "guard page (a `run`/`config` from the shell).\n");
        } else if (kstack_overflow) {
            vga_printf("Process slot %d (pid %d) ran off the bottom of its "
                       "KERNEL stack into the guard page below it.\n",
                       kstack_slot, scheduler_slot_pid(kstack_slot));
            vga_printf("The call chain in the stack scan below is too deep "
                       "for one -- shorten it, or move a big local off it.\n");
        }

        // WHO was running, which is the line that would have pointed
        // straight at a WM/ring-3 interleaving bug this kernel spent a
        // session on. `pid 0` means the kernel context itself -- the
        // scheduler participant the desktop runs in, not "no process".
        int pid = scheduler_current_pid();
        if (pid) vga_printf("context: pid %d on core %u\n", pid, spin_cpu_index());
        else     vga_printf("context: kernel context (no process) on core %u\n",
                            spin_cpu_index());

        // Registers. A wild pointer is usually sitting in one of them,
        // and on a #GP there is no CR2 to consult.
        // isr.asm pushes rax..r15 in that order and the stack grows
        // DOWN, so the last push (r15) is regs[0] and rax is regs[14].
        // Worth stating: the obvious reading of the push list is exactly
        // backwards, and six of these eight were wrong the first time.
        vga_printf("RAX=%lx RBX=%lx RCX=%lx RDX=%lx\n",
                    regs[14], regs[13], regs[12], regs[11]);
        vga_printf("RSI=%lx RDI=%lx RBP=%lx RSP=%lx\n",
                    regs[10], regs[9], regs[8], regs[20]);
        klog_printf(KLOG_CRIT "  RAX=%lx RBX=%lx RCX=%lx RDX=%lx\n",
                    regs[14], regs[13], regs[12], regs[11]);
        klog_printf(KLOG_CRIT "  RSI=%lx RDI=%lx RBP=%lx RSP=%lx\n",
                    regs[10], regs[9], regs[8], regs[20]);

        // Build and uptime, so a photograph identifies itself: matching a
        // panic against the wrong build is a whole wasted round trip.
        vga_printf("%s  up %lus\n", kversion_full(),
                    (unsigned long)(clocksource_now_ns() / 1000000000ULL));

        klog_printf("%s%s\n", recoverable ? "RING-3 CRASH: " : "PANIC: ",
                     kstack_overflow ? "Kernel stack overflow"
                                     : stack_overflow ? "Stack overflow"
                                                      : exception_names[vector]);
        // A program built before SYSCALL calls through the retired gate,
        // which reads as a bare "Segment not present" without this.
        if (recoverable && (vector == 11 || vector == 13) && error_code == INT80_FAULT_CODE) {
            vga_printf("It called the kernel with `int 0x80`, retired 2026-10-17: rebuild it.\n");
            klog_printf("  it called the kernel with `int 0x80`, which is no longer a "
                        "syscall entry -- a program built before SYSCALL; rebuild it\n");
        }
        if (kstack_overflow) {
            if (kstack_legacy) {
                klog_printf("  the LEGACY loader's %d KiB kernel stack overran "
                            "into its guard page -- the call chain below is "
                            "too deep for one\n", scheduler_kstack_kib());
            } else {
                klog_printf("  process slot %d (pid %d) overran its %d KiB "
                            "KERNEL stack into the guard page below it -- the "
                            "call chain below is too deep for one\n",
                            kstack_slot, scheduler_slot_pid(kstack_slot),
                            scheduler_kstack_kib());
            }
        }
        // Everything above went to the SCREEN only, which is why a panic
        // used to arrive as a photograph. The serial log is where a
        // report can actually be pasted from, so it gets the same facts.
        klog_printf(KLOG_CRIT "  RIP=0x%lx  CS=0x%lx (ring %lu)  error_code=0x%lx\n",
                     rip, cs, cs & 3, error_code);
        if (!recoverable)
            klog_printf(KLOG_CRIT "  on core %u, %s %d\n", spin_cpu_index(),
                        pid ? "pid" : "kernel context, pid", pid);
        if (vector == 14) klog_printf("  CR2=0x%lx\n", cr2);
        // Ring 0 only. A ring-3 fault's RIP is an address in some
        // userland ELF, so resolving it against the kernel image would
        // be confidently wrong -- and its stack is a user mapping this
        // has no business walking.
        if ((cs & 3) == 0) {
            uint64_t scan_from = 0;
            if (kstack_legacy)         scan_from = process_kstack_base();
            else if (kstack_slot >= 0) scan_from = scheduler_kstack_base(kstack_slot);
            panic_report_context(rip, regs, scan_from);
        }

        // The console draws into a back buffer and normally publishes
        // from the keyboard's idle loop (see vga.h's vga_present()). A
        // kernel panic never reaches that loop -- it halts below -- so
        // without this the banner reporting the panic is the one thing
        // that never makes it to the screen.
        //
        // **A RING-3 CRASH IS NOT A PANIC**: the system carries on, and
        // this present leaves a running desktop's screen alone (the
        // report is in /var/crash and the klog). A panic's screen is
        // panic_finish()'s.
        if (recoverable) vga_present();

        if ((cs & 3) == 3 && ring3_hook) {
            ring3_hook(vector, error_code, cs, cr2);
        }
        // THE CRASH REPORT, while the process's page tables are still
        // live and after a caught signal has had its chance above. A
        // kernel fault writes nothing here, on purpose.
        if (recoverable) {
            crash_report_write(kstack_overflow ? "Kernel stack overflow"
                                              : stack_overflow ? "Stack overflow"
                                                               : exception_names[vector],
                               regs, cr2, stack_overflow);
        }

        if (recoverable) {
            vga_set_color(VGA_LIGHT_RED, VGA_BLACK);
            vga_write("Process torn down (address space + fds/heap/window\n");
            vga_write("state freed) -- ");
            vga_write(scheduler_current_pid()
                          ? "handing the CPU to the next ready process.\n\n"
                          : "returning control to whatever ran it.\n\n");
            vga_set_color(VGA_LIGHT_GREY, VGA_BLACK);

            if (scheduler_current_pid()) {
                // A DEATH BY THE FAULT'S SIGNAL, reported as one: 128 +
                // SIGSEGV/SIGILL/SIGFPE, what a signalled child reports
                // everywhere else (signal_abi.h), so a parent's WIF*
                // macros decode it. It was -1, which none of them do --
                // a shell or make could not tell a crash from a lost
                // child. A vector with no signal of its own is SIGSEGV.
                int sig = fault_sig ? fault_sig : SIGSEGV;
                scheduler_exit_group(SIGNAL_EXIT_BASE + sig);
                return; // g_next_kernel_rsp now points elsewhere; isr_common's epilogue resumes it
            } else {
                syscall_process_exit_cleanup(vmm_current_pml4());
                process_context_recover(); // never returns
            }
        }

        // A debugger gets the faulting frame before the machine goes.
        if ((cs & 3) == 0) kdebug_fatal(vector, regs);
        char what[80];
        if (kstack_overflow)   k_strlcpy(what, "Kernel stack overflow", sizeof what);
        else if (vector == 14) k_snprintf(what, sizeof what, "Page fault at address 0x%lx", cr2);
        else                   k_strlcpy(what, idt_exception_name(vector), sizeof what);
        panic_finish(&(struct panic_report){
            .why = kstack_overflow ? "The kernel ran out of room for its own calls."
                                   : "The kernel hit an error it cannot continue from.",
            .what = what, .regs = regs,
            .sp = kstack_legacy ? process_kstack_base()
                : kstack_slot >= 0 ? scheduler_kstack_base(kstack_slot) : 0 });
    }

trap_exit:
#ifdef SAUNAOS_LOCKDEP
    if (ld_was >= 0) lockdep_hardirq_exit(ld_was);
#endif
    // A WOKEN PROCESS THAT OUTRANKS THIS ONE RUNS NOW, before the
    // signal check -- which still runs for this process when it resumes.
    scheduler_trap_exit(regs);

    // THE ONE PLACE A SIGNAL IS ACTED ON: on the way back to ring 3,
    // which is where Unix delivers and for the same reason (see
    // kernel/signal.h). After the depth decrement, because this may not
    // return in the ordinary sense -- terminating the current process
    // hands the CPU to another one exactly as SYS_EXIT does, and leaving
    // the depth raised would make isr_in_progress() lie for the rest of
    // the boot.
    //
    // Nothing pending is one load and one branch, which is what it has
    // to be: this runs on every syscall and every timer tick.
    // 0, not 1: whatever trap this was, it is FINISHED. A syscall here
    // has already produced its result, and rewinding it would run it a
    // second time.
    // ...unless the trap landed on the one instruction between a signal
    // wake and the syscall it rewound: that syscall has NOT run, and the
    // delivery must say so or it runs after the handler as if never
    // interrupted.
    if (sig_pid)
        signal_deliver_pending(sig_pid, regs,
                               scheduler_syscall_reissue_pending(sig_pid) ? SIG_BEFORE_REISSUE
                                                                          : SIG_TRAP_DONE);
}

// THE DEPTH IS PER KERNEL STACK, AND THIS WRAPPER IS WHAT MAKES IT SO.
//
// isr_in_progress() asks "is the CPU inside a dispatch on THIS stack?",
// and a context switch changes which stack that is -- so the counter is
// saved into the outgoing context and reloaded from the incoming one
// (scheduler.c's switch_to()), and this wrapper keeps each call's own
// outer value on its own frame so nesting is correct by construction.
//
// **NOTHING HERE DECIDES WHERE TO RESUME ANY MORE.** It used to: the
// body nominated an incoming trapframe and the return value became
// isr_common's `mov rsp, rax`, which is why a whole apparatus existed
// to keep a nomination, a resume slot and a depth consistent across a
// dispatch the switch abandoned. A switch moves the CPU itself now, so
// a resumed context returns THROUGH here in the ordinary way and the
// epilogue below it iretqs from the frame it arrived on.
//
// A noreturn path (process_context_exit()/recover()) longjmps out and
// never restores the outer value. That is fine rather than merely
// tolerated: it abandons the C stack the outer frame lived on, and
// isr_reset_depth() covers the counter at the same landing point.
// Which entries take the kernel lock: every one from ring 3 (a ring-3
// int3 can end in a signal and a switch), and from ring 0 all but the
// paranoid vectors -- an NMI inside take() on the holding core would
// queue behind its own ticket, so those may touch nothing shared, and
// stage 5's kdebug roundup stops the other cores instead -- and the call
// IPI, whose sender waits for it with the lock held.
static int takes_bkl(const uint64_t *regs) {
    uint64_t vector = regs[15];
    if (regs[18] & 3) return 1;
    return vector != 1 && vector != 2 && vector != 3 && vector != 8 && vector != 18 &&
           vector != SMP_CALL_VECTOR;
}

// An AP's scheduler event taken: the EOI, its last tick (for a waiter's
// lockup report) and the slice timer re-armed -- a reschedule IPI restarts
// it too. Once per event, whichever path takes it.
static void ap_sched_ack(uint64_t *regs) {
    lapic_eoi();
    struct cpu *tc = this_cpu();
    tc->tick_tsc = arch_rdtsc(); tc->tick_rip = regs[17]; tc->tick_cs = regs[18];
    lapic_timer_rearm_here();
}

// **AN AP'S EVENT THAT NEEDS NO KERNEL LOCK TAKES NONE**
// (scheduler_ap_event_lockless()): the depth raised and restored as the
// ordinary path does, since a switch saves it with the context. Returns 0
// having taken nothing. A context resumed here may have had work posted
// for the ordinary way back to ring 3 while it waited -- a signal, sent
// when it was not running, so nothing kicked it -- and a reschedule to
// this core, taken as soon as the return reopens interrupts, declines
// and gets it there.
static int ap_sched_lockless(uint64_t *regs) {
    int outer = this_cpu_read(isr_depth);
    this_cpu_write(isr_depth, outer + 1);
#ifdef SAUNAOS_LOCKDEP
    int ld = lockdep_hardirq_enter();
#endif
    int done = scheduler_ap_event_lockless(regs, ap_sched_ack);
#ifdef SAUNAOS_LOCKDEP
    lockdep_hardirq_exit(ld);
    if (done && (regs[18] & 3)) lockdep_user_return();
#endif
    this_cpu_write(isr_depth, outer);
    if (done && (regs[18] & 3) && !scheduler_lockless_ok()) smp_resched_self();
    return done;
}

void isr_dispatch(uint64_t *regs) {
    uint64_t vector = regs[15];
    // ANOTHER CORE'S PANIC STOPS THIS ONE (smp_stop_others()), on any core,
    // before anything else -- the lockup NMI and the kernel lock included.
    // Never the core that owns the panic: an NMI reaching it mid-report
    // (its lockup counter's) would halt it before the record is kept.
    if (vector == 2 && smp_stop_requested() && !panic_owned_here()) smp_stop_here();
    // Or it asks where this core is (a lockup report). Two NMIs can arrive
    // as one, so a debugger's stop is still looked for after the answer.
    if (vector == 2 && smp_frame_answer(regs) && !smp_hold_requested()) return;
    // So does another core's debugger stop, until it lets go (smp.h).
    if (vector == 2 && smp_hold_requested()) {
        smp_hold_here(regs);
        return;
    }
    // A shootdown's sender waits with the kernel lock held, on any core
    // and from either ring: answered here, taking nothing (tlb.h).
    if (vector == TLB_FLUSH_VECTOR) {
        lapic_eoi();
        tlb_service();
        return;
    }
    // The call IPI reaches the BSP too once an AP may send one (smp=run);
    // like the shootdown, its sender waits holding the kernel lock.
    // **FROM EITHER RING, ON EVERY CORE**: isr_dispatch_body() has no case
    // for it, so one sent there is never EOI'd and the vector stays in
    // service, holding off that core's tick and every later IPI.
    if (vector == SMP_CALL_VECTOR) {   // interrupts off: an IPI
        smp_ap_interrupt(vector);   // an exception never reaches it
        return;
    }
    // A syscall whose row needs no kernel lock never takes it (syscall.h).
    // Only from ring 3 -- the only way vector 128 arrives -- so on any
    // core, scheduling or not.
    if (vector == 128 && syscall_try_lockless(regs)) return;
    // **A KERNEL FAULT IS REPORTED BY THE SAME BODY ON EVERY CORE, AND
    // TAKES NO KERNEL LOCK**: its holder may be waiting on this core (a
    // call or a shootdown), and a parked core holds none. The panic stops
    // every other core before the first line, so nothing shared is written
    // under anyone's feet. A ring-0 exception only ever panics there; a
    // return is a kdebug trap that took it (the BSP's #DB/#BP below).
    // RAW: a syscall arrives with interrupts on and may move cores before
    // the next line, and every branch below is right on either core (an
    // exception or an IPI arrives with them off).
    int core = (int)spin_cpu_index_raw();
    // THE DEPTH IS RAISED AS THE ORDINARY PATH RAISES IT: a wait the
    // report reaches (a display flush) asks isr_in_progress() whether to
    // poll, and a tick-bounded wait never ends with interrupts off.
    if (vector < 32 && !(regs[18] & 3) && vector != 2 &&
        (core != 0 || (vector != 1 && vector != 3))) {
        struct cpu *c = core != 0 ? this_cpu_raw() : 0;
        uint64_t was = c ? c->wedge_vec : 0;
        if (c) c->wedge_vec = vector + 1;
        int outer_depth = this_cpu_read(isr_depth);
        this_cpu_write(isr_depth, outer_depth + 1);
        isr_dispatch_body(regs);
        this_cpu_write(isr_depth, outer_depth);
        if (c) c->wedge_vec = was;   // returned: a kdebug trap took it, nothing wedged
        return;
    }
    if (core != 0) {
        // An NMI no stop asked for, from either ring: counted and dropped
        // (smp_ap_interrupt()). The ordinary path would read it as a fault
        // -- a crash in ring 3, a panic in ring 0 -- and an AP has no
        // lockup counter of its own to answer it.
        if (vector == 2) {
            smp_ap_interrupt(vector);
            return;
        }
        // A PARKED one touches nothing shared. One scheduling under
        // smp=run takes the ordinary path, but for what takes no kernel
        // lock -- the call IPI, an NMI -- which needs none of it.
        if (this_cpu_raw()->state != CPU_RUNNING || !takes_bkl(regs)) {   // as `core`
            smp_ap_interrupt(vector);
            return;
        }
        if (vector == SMP_SCHED_VECTOR && ap_sched_lockless(regs)) return;
    }
    int bkl = takes_bkl(regs);
    if (bkl) bkl_enter(regs);
    int outer_depth = this_cpu_read(isr_depth);
    this_cpu_write(isr_depth, outer_depth + 1);
    // An interrupt, not a syscall (its own events) or an exception.
    int traced = ktrace_on(KTRACE_G_IRQ) && vector >= 32 && vector != 128;
    if (traced) ktrace_write(KTRACE_EV_IRQ, vector, regs[17], regs[18], 0);
#ifdef SAUNAOS_LOCKDEP
    // The body lowers it at trap_exit; a return before that does not.
    int ld_outer = vector >= 32 && vector != 128 ? lockdep_hardirq_depth() : -1;
#endif
    isr_dispatch_body(regs);
#ifdef SAUNAOS_LOCKDEP
    if (ld_outer >= 0) lockdep_hardirq_exit(ld_outer);
    if (regs[18] & 3) lockdep_user_return();
#endif
    // On the core it resumed on, if a tick in the body switched away.
    if (traced) KTRACE(KTRACE_G_IRQ, KTRACE_EV_IRQ_EXIT, vector, 0, 0, 0);
    // RESTORED, not decremented: it describes THIS kernel stack, and a
    // switch part-way through the body reloaded it for another one --
    // then put this stack's back when we were resumed.
    this_cpu_write(isr_depth, outer_depth);
    if (bkl) bkl_exit(regs);
}
