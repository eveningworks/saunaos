// The syscall dispatcher: entry and exit plumbing, and nothing else.
//
// Every ring-3 `syscall` arrives here. What happens next is one
// bounds-checked call through the table in syscall_table.c; the
// handlers themselves live with the subsystem that owns them
// (syscall_fd.c, ../fs/fs_syscalls.c, ../net/net_syscalls.c, proc_syscalls.c,
// win_syscalls.c, ../core/sys_syscalls.c).
//
// This file used to be that chain -- 37 branches of `else if (rax ==
// ...)` over 40 syscalls, with every handler's locals summed onto one
// frame. Keep it thin: a local added HERE is paid for by every syscall,
// which is exactly how this function's frame reached 4832 bytes on a
// 16 KiB per-process kernel stack. It is 96 bytes now.
#include "sandbox.h"
#include "privilege.h" // priv_admin_check(): the euid gate on admin rows
#include "sandbox_abi.h"
#include "syscall.h"
#include "userfs.h"   // userfs_space_gone()
#include "mmap.h" // mmap_release_regions -- the region list is allocated
#include "syscall_stall.h"
#include "ktrace.h"   // entry and exit are trace points
#include "syscalls.h"
#include "usb_claim.h"
#include "dev_claim.h"
#include "fs_defer.h"   // fs_settle_exit()
#include "futex.h"
#include "syscall_table.h"
#include "vmm.h"
#include "win_surface.h" // win_surface_space_gone()
#include "scheduler.h"
#include "smp.h"            // smp_resched_self(): a yield resumed with a signal waiting
#include "strace.h"
#include "sound.h"
#include "shm.h"
#include "klog.h"
#include "bkl.h"       // bkl_note_lockless()
#include "irqflags.h"
#include "lockdep.h"
#include "pmon.h"      // the monitor ring
#include "iowatch.h"   // a watched thread's call, named in its hits
#include <stddef.h>

// Called from a process's last moments -- a normal SYS_EXIT, or a
// ring-3 fault idt.c caught and is recovering from.
//
// Two halves, and the second is why this is not just
// vmm_destroy_address_space(): the address space covers everything the
// process MAPPED (its heap, a window buffer), but each syscall file
// also keeps kernel-side bookkeeping keyed by that address space, and
// none of that is a mapping. Each file drops its own (syscalls.h).
// The kernel-side bookkeeping keyed to one address space. None of it
// is a MAPPING, so destroying the address space frees none of it -- and
// each syscall file owns its own share (syscalls.h).
static void release_process_state(uint64_t pml4_phys, int tgid) {
    // Tracing first -- this address space is about to be destroyed, and
    // a recycled CR3 landing on the same value later must not silently
    // inherit the trace (see strace.c).
    strace_release(pml4_phys);
    win_surface_space_gone(pml4_phys); // before a page of it is freed

    fd_release_all(pml4_phys);
    fs_settle_exit(tgid);   // what its closes left for later, on a stick
    proc_syscall_release(pml4_phys);
    win_syscall_release(pml4_phys);
    sound_process_gone(pml4_phys);
    shm_process_gone(pml4_phys);
    userfs_space_gone(pml4_phys);   // a dead daemon serves no share
    futex_wakeword_release(pml4_phys);
    mmap_release_regions(pml4_phys); // the region LIST, not the mappings
    dev_claim_space_gone(pml4_phys); // a claimed device, left UNBOUND
    sound_proc_space_gone(pml4_phys); // ...and the sound device it was
    usb_claim_space_gone(pml4_phys); // a USB device held from ring 3
}

void syscall_process_exit_cleanup(uint64_t pml4_phys) {
    release_process_state(pml4_phys, scheduler_current_tgid());
    scheduler_exit_drop_space();   // a switch back must not load what is freed next
    // AGAIN, now no lookup can find this space: a lease granted between
    // the first call and the drop would otherwise outlive the tables.
    win_surface_space_gone(pml4_phys);

    // CR3 first -- see vmm_destroy_address_space()'s comment for why
    // freeing the frame CR3 still points at, before switching away from
    // it, would be a use-after-free. Safe here because the caller IS the
    // dying process: it is leaving anyway.
    vmm_switch_address_space(vmm_kernel_pml4_phys());
    vmm_destroy_address_space(pml4_phys);
}

// The same teardown for a process killed from OUTSIDE (scheduler_kill()).
//
// It cannot be the exit path, and the difference is CR3: there the
// dying process is the one running, so switching to the kernel's
// address space costs it nothing. Here the caller is a DIFFERENT,
// still-running process -- the window manager force-quitting a client,
// say -- and moving CR3 out from under it would resume it in the wrong
// address space. So the victim's tables are destroyed without touching
// the live mapping, which is sound precisely because they are not the
// live one.
//
// Why this exists at all: scheduler_kill() zombied a process and
// scheduler_poll() reaped it by marking the slot unused, and NEITHER
// ever tore the address space down -- that only happened when a process
// called sys_exit on itself. So every kill leaked the victim's ELF
// pages, stack, heap and window buffer, permanently, measured at ~18
// frames a time. Force Quit reaches this, so it was reachable from the
// desktop rather than only from a test.
void syscall_process_kill_cleanup(uint64_t pml4_phys, int tgid) {
    if (!pml4_phys) return;
    if (pml4_phys == vmm_current_pml4()) {
        // The caller's own address space. scheduler_kill() refuses the
        // current process precisely so this cannot happen; if it ever
        // does, leaking is survivable and pulling CR3 out from under
        // the running process is not.
        klog_write(KLOG_ERR "syscall: kill cleanup refused -- that is the CALLER's address space\n");
        return;
    }
    release_process_state(pml4_phys, tgid);
    vmm_destroy_address_space(pml4_phys);
}

static volatile int g_lockless_on = 1;

int  syscall_lockless_enabled(void) { return g_lockless_on; }
void syscall_lockless_set(int on) { g_lockless_on = on ? 1 : 0; }

// FreeBSD's SYF_MPSAFE: a row that says its handler needs no kernel lock
// is run here, BEFORE isr_dispatch() takes it, so a getpid on one core no
// longer queues behind a read on another (docs/design/smp-design.md, stage 7).
//
// **EVERYTHING THE LOCKED PATH DOES AROUND THE HANDLER IS EITHER ABSENT
// HERE OR A REASON TO DECLINE**: strace anywhere (one word; the trace
// table is the lock's), a monitor ring running (kernel/pmon.h), a sandboxed process (its `struct sandbox` is
// swapped by a sibling's pledge and freed under the lock, so only the
// pointer may be looked at here), the signal and
// re-issue checks at entry and the reschedule and delivery at exit
// (declined when due -- scheduler_lockless_ok()). A handler parks only
// through scheduler_block_current_lockless(). Interrupts stay off
// throughout, so nothing becomes due here that does not also send this
// core an interrupt: a remote wake or signal kicks it, and the kick lands
// the moment SYSRET reopens IF. `stalls` and `kstack` do not see these
// calls -- their tables are written under the lock.
int syscall_try_lockless(uint64_t *regs) {
    if (!(regs[18] & 3)) return 0;
    uint64_t nr = regs[14];
    const struct syscall_desc *d = syscall_desc_at(nr);
    // SYS_YIELD IS NOT A ROW'S FLAG: it may switch, and may decline after
    // looking, which an MPSAFE handler may do neither of
    // (scheduler_yield_lockless()).
    int yield = nr == SYS_YIELD && scheduler_lockless_sched_enabled();
    if (!d || !d->fn || (!yield && !(d->flags & SYSCALL_F_MPSAFE)) || !g_lockless_on) return 0;
    uint64_t f = irq_save();
    if (strace_any() || pmon_any() || sandbox_active() || !scheduler_lockless_ok()) {
        irq_restore(f);
        return 0;
    }
    if (yield) {
        // Traced before the switch it may make; a decline then traces the
        // entry twice, the ordinary path's being the second.
        KTRACE(KTRACE_G_SYSCALL, KTRACE_EV_SYS_ENTER, nr, regs[9], regs[10], regs[11]);
        if (!scheduler_yield_lockless(regs)) { irq_restore(f); return 0; }
        // Resumed, perhaps on another core: what follows is that core's.
        KTRACE(KTRACE_G_SYSCALL, KTRACE_EV_SYS_EXIT, nr, regs[14], 0, 0);
        bkl_note_lockless(nr);
#ifdef SAUNAOS_LOCKDEP
        lockdep_user_return();
#endif
        // Posted while it waited, a signal goes the ordinary way back
        // (idt.c's ap_sched_lockless() says why).
        if (!scheduler_lockless_ok()) smp_resched_self();
        return 1;
    }
    struct syscall_ctx c = {
        .regs = regs,
        .a0 = regs[9],
        .a1 = regs[10],
        .a2 = regs[11],
        .pml4 = vmm_current_pml4(),
        .lockless = 1,
    };
    KTRACE(KTRACE_G_SYSCALL, KTRACE_EV_SYS_ENTER, nr, c.a0, c.a1, c.a2);
    // It may decline, and the locked path then traces the entry a second
    // time, as a declined yield does; it may park (a pipe), and resume on
    // another core.
    if (iowatch_any()) iowatch_call_begin(nr, d, c.a0);
    int r = d->fn(&c);
    if (iowatch_any()) iowatch_call_end();
    if (r == SYSCALL_DECLINE) { irq_restore(f); return 0; }
    KTRACE(KTRACE_G_SYSCALL, KTRACE_EV_SYS_EXIT, nr, regs[14], 0, 0);
    bkl_note_lockless(nr);
#ifdef SAUNAOS_LOCKDEP
    lockdep_user_return();   // and holds nothing on the way out
#endif
    // A signal posted while it was parked, or a process its wake outranks
    // here (wake_slot() set need_resched), goes the ordinary way back.
    if (!scheduler_lockless_ok()) smp_resched_self();
    // Left off: the way out clears IF anyway, and SYSRET restores the
    // caller's.
    return 1;
}

void syscall_dispatch(uint64_t *regs) {
    uint64_t nr = regs[14]; // the syscall number, and later its return value
    struct syscall_ctx c = {
        .regs = regs,
        .a0 = regs[9],
        .a1 = regs[10],
        .a2 = regs[11],
        .pml4 = vmm_current_pml4(),
    };
    KTRACE(KTRACE_G_SYSCALL, KTRACE_EV_SYS_ENTER, nr, c.a0, c.a1, c.a2);

    // `strace` (kernel/shell/shell_sys.c) hooks in here, and only here -- every
    // ring-3 syscall goes through this one dispatcher, so nothing
    // per-syscall is needed. An untraced process pays strace_active()'s
    // single global compare. The line is FORMATTED here (the arguments
    // must be read before a handler can overwrite what they point at)
    // but emitted after the handler returns, once the return value is
    // known -- see kernel/proc/strace.c's top comment.
    int traced = strace_active();
    if (traced && strace_wait_for_room(regs)) return;
    // Set by a handler that parked its caller instead of returning a
    // value (SYS_WAIT_EVENT, SYS_WAITPID, a pipe SYS_READ) -- see the
    // strace_end() call at the bottom.
    int blocked = 0;
    if (traced) {
        strace_begin(nr, c.a0, c.a1, c.a2);
        if (nr == SYS_EXIT || nr == SYS_THREAD_EXIT) {
            // The two handlers that may never return (the legacy
            // process_context_exit() path doesn't, and a thread exit
            // switches away), so the line has to be closed out before
            // dispatching rather than after.
            strace_end_noreturn(nr);
            traced = 0;
        }
    }

    // A number with no handler -- an empty row, a retired one, or one
    // past the table -- answers -ENOSYS through the same exit path as
    // any failure, so the tracer and the stack tracker see it. Leaving
    // RAX alone handed the caller the number it asked for, which a
    // program probing for a call reads as success (abi/syscall_abi.h).
    const struct syscall_desc *d = syscall_desc_at(nr);
    // THE SANDBOX'S GATE (kernel/sandbox.h): a group the process gave up
    // ends it here, before the handler can act on anything. Unsandboxed,
    // which is almost every process, this is one pointer test.
    if (d && d->fn && !sandbox_allows(d->promise)) {
        if (traced) strace_end_noreturn(nr);
        sandbox_violation(d->name, d->promise, regs);
        return;
    }
    // Brackets the HANDLER only, which is the stretch that runs with
    // interrupts off and therefore the stall everything else feels.
    // Disarmed this is one global compare; armed it is two clocksource
    // reads (kernel/syscall_stall.h says what that costs).
    // THE PRIVILEGE GATE (kernel/privilege.h): an admin row needs euid
    // 0, bar the seat's rights. -EPERM is an answer, not a kill -- a
    // program asks, and goes to privd when told no.
    int denied = d && d->fn && d->promise == PROMISE_ADMIN && priv_admin_check(nr);
    struct syscall_stall_mark stall = syscall_stall_begin();
    if (iowatch_any()) iowatch_call_begin(nr, d, c.a0);
    if (pmon_any()) pmon_call_begin(nr, d, &c);
    if (denied) c.regs[14] = (uint64_t)(int64_t)-EPERM;
    else if (d && d->fn) blocked = d->fn(&c);
    else c.regs[14] = (uint64_t)(int64_t)-ENOSYS;
    if (pmon_any()) pmon_call_end(nr, &c, blocked);
    if (iowatch_any()) iowatch_call_end();
    syscall_stall_end((int)nr, stall);
    // AN ARM NEVER OUTLIVES THE CALL THAT MADE IT. A wait arms before
    // its test and the park consumes the arm, so only a call that decided
    // not to park leaves one -- and a stale arm counts as woken, which
    // would spend a futex_wake(1) on a process not waiting at all.
    scheduler_wait_disarm();

    // Diagnostic only, and a no-op unless `kstack track on` armed it.
    // Here rather than at entry because the point is how deep the
    // HANDLER went, and here rather than inside each handler because
    // every syscall reaches this line.
    scheduler_kstack_track_syscall((int)nr);

    if (traced) {
        // A call that parked has been woken by now -- the switch away
        // returns here -- so the value the wake wrote is in RAX.
        if (blocked) strace_end_resumed(nr, regs[14]);
        else         strace_end(nr, regs[14]);
    }
    KTRACE(KTRACE_G_SYSCALL, KTRACE_EV_SYS_EXIT, nr, regs[14], 0, 0);
}
