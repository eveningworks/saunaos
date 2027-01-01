// The process syscalls: exiting, yielding, the heap, spawning, waiting,
// killing, and the two clocks a process can read.
#include "oom.h"     // oom_note() -- a failed fault-in that was out of memory
#include "syscalls.h"
#include "heap.h"  // the environment blob, kept off syscall_dispatch()'s frame
#include "syscall.h"   // syscall_reset_mm()'s own declaration
#include "cred.h"      // SPAWN_CREDS: who may name the child's identity
#include "cred_abi.h"
#include "privilege.h" // SPAWN_ELEVATED's grant, and who kill() may reach
#include "sandbox.h"   // SPAWN_SANDBOX, and kill() of another pid wants PROC
#include "sandbox_abi.h"
#include "syscall_abi.h"
#include "errno.h"
#include "klog.h"
#include "kfmt.h"      // klog_printf
#include "mmap.h"      // mmap_fault_in -- the arena's slice of uheap_fault()
#include "vmm.h"
#include "pmm.h"
#include "scheduler.h"
#include "futex.h"   // futex_wake_addr() -- a thread's clear_tid at exit
#include "process.h"
#include "panic.h"     // sys_exit()'s refusal of an unarmed legacy exit
#include "spinlock.h"  // spin_cpu_index(), for the same
#include "pipe.h"
#include "signal_abi.h" // PGID_NEW -- SYS_SPAWN's three-way group argument
#include "signal.h"  // signal_send(), signal_send_group() -- SYS_KILL is a signal now
#include "ksignal.h" // signal_name(), for the log line
#include "fs.h"
#include "kpath_buf.h" // a path is 4096 now and may not be a kernel local
#include "timer.h"       // coarse_ticks() -- SYS_TICKS
_Static_assert(COARSE_HZ == USER_HZ, "SYS_TICKS returns coarse_ticks()");
#include "clocksource.h" // clocksource_now_ns() -- SYS_MONOTONIC_NS
#include "uaddr.h"
#include "elf.h"     // struct elf_dyn_info -- syscall_reset_mm()
#include "string.h"
#include "strace.h"
#include "elf_run.h"  // elf_argv_from_string -- the string form is split here
#include "tty.h"      // tty_set_fg_pgid -- SPAWN_FOREGROUND
#include "iowatch.h"  // PR_SET_IOWATCH
#include "splash.h"   // PR_GIVE_UP_CONSOLE
#include "target.h"
#include <stddef.h>

// The demand-paged memory of the LEGACY single process
// syscall_reset_mm() was last armed for -- elf_run.c's blocking loader,
// which has no scheduler slot to keep this in (same reasoning as
// g_process_ctx above).
//
// A scheduler-spawned process does NOT use this: it carries its own
// `struct sched_mm`, armed when its slot is created. Both are the same
// TYPE and go through the same handler, so the two owners cannot drift
// in behaviour -- which is the whole reason the legacy side is a struct
// here rather than the loose pair of globals it used to be.
static uint64_t g_heap_pml4 = 0;
static struct sched_mm g_legacy_mm;

void syscall_reset_mm(uint64_t pml4_phys, uint64_t image_end, const struct elf_dyn_info *dyn) {
    struct uaddr_layout lay;
    uaddr_layout_from(&lay, 0, 0, 0);   // elf_run.c maps its stack at the fixed top
    uint64_t heap_base = uaddr_heap_base(&lay, image_end);
    g_heap_pml4 = pml4_phys;
    g_legacy_mm.image_end    = image_end;
    g_legacy_mm.bss_lo       = dyn->bss_lo;
    g_legacy_mm.bss_hi       = dyn->bss_hi;
    g_legacy_mm.stack_vaddr  = lay.stack_vaddr;
    g_legacy_mm.mmap_base    = lay.mmap_base;
    g_legacy_mm.heap_base    = heap_base;
    g_legacy_mm.brk          = heap_base;
    g_legacy_mm.stack_bottom = uaddr_stack_init_bottom(lay.stack_vaddr);
    g_legacy_mm.exec_stack   = dyn->exec_stack;
    g_legacy_mm.data_cur     = SYS_RLIM_INFINITY;
    g_legacy_mm.data_max     = SYS_RLIM_INFINITY;
}

SYSCALL_HANDLER sys_do_proc_info(uint64_t *regs, uint64_t rdi, uint64_t rsi) {
    uint64_t pml4 = vmm_current_pml4();
    struct proc_info info;
    if (!scheduler_proc_info((int)rdi, &info)) {
        // -EINVAL for a bad index -- which is also every enumerator's
        // TERMINATOR, so a caller loops on `== 0` now and still skips
        // empty slots (pid 0) itself: an empty slot is a SUCCESS.
        regs[14] = (uint64_t)(int64_t)-EINVAL;
    } else if (!vmm_copy_to_user(pml4, rsi, &info, sizeof info)) {
        klog_write(KLOG_ERR "syscall: proc_info() rejected -- invalid user pointer\n");
        regs[14] = (uint64_t)(int64_t)-EFAULT;
    } else {
        // Filled in a KERNEL struct and copied out, never written
        // through the user pointer (vmm.h).
        regs[14] = 0;
    }
}

int sys_exit(struct syscall_ctx *c) {
    int code = (int)c->a0;
    // A STATUS IS A BYTE, as on every Unix. Above that are the codes
    // waitpid() reports a STOP with (SIGNAL_STOP_BASE), so `exit(300)`
    // read as a child stopped by signal 44, which nobody then reaped.
    if (code > 0xff) code &= 0xff;
    if (scheduler_current_pid()) {
        // Scheduler-managed process (spawned by scheduler_demo_run(),
        // see scheduler.c) -- hand its CPU slot to the next ready
        // process (or back to the shell) instead of the old
        // single-process longjmp-style return below. Returns
        // normally; isr_common's epilogue resumes whatever
        // scheduler_on_exit() picked, via g_next_kernel_rsp.
        scheduler_exit_group(code);
    } else if (process_context_is_armed()) {
        // Legacy path (process.c's process_context_exit()) --
        // doesn't return.
        syscall_process_exit_cleanup(vmm_current_pml4());
        process_context_exit(code);
    } else {
        // **NO PID AND NOTHING ARMED: A THREAD WHOSE SLOT WAS FREED UNDER
        // IT.** process_context_exit() would restore a context nobody
        // saved -- RIP 0, RSP 0, a double fault that names nothing. Its
        // slot may already be someone else's, so it is not killed either.
        panic_begin();
        klog_printf(KLOG_ERR "PANIC: exit(%d) from ring 3 with no pid and no legacy "
                    "context, core %u\n", code, spin_cpu_index());
        scheduler_orphan_report("the exiting thread's slot");
        panic_finish(&(struct panic_report){
            .why = "The kernel lost track of a running program.",
            .what = "exit() from a thread with no process",
            .pc = (uintptr_t)__builtin_return_address(0),
            .sp = (uintptr_t)__builtin_frame_address(0) });
    }
    return 0;
}

// --- threads ---------------------------------------------------------
//
// The kernel half is deliberately four small calls: create a thread on
// a stack ring 3 supplies, end one, collect one, and forget one. The
// library on top of them -- pthread_t, return values, destructors,
// stack allocation -- is userland/libs/libc/pthread.c, because none of it
// needs a privilege the kernel has and all of it needs a malloc.

int sys_thread_create(struct syscall_ctx *c) {
    struct thread_create_msg msg;
    if (!vmm_copy_from_user(c->pml4, &msg, c->a0, sizeof msg)) {
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
        return 0;
    }
    int64_t rc = scheduler_thread_create(msg.entry, msg.stack_top, msg.arg,
                                          msg.tls, msg.detached, msg.stack_size);
    c->regs[14] = (uint64_t)rc;
    return 0;
}

int sys_thread_exit(struct syscall_ctx *c) {
    int code = (int)c->a0;
    // NO syscall_process_exit_cleanup() HERE, and that is the whole
    // difference from sys_exit(): the address space, the fd table and
    // the window state belong to the PROCESS, and its other threads are
    // still using every one of them. A thread that tore them down would
    // leave its siblings running with no memory.
    //
    // Called from the group leader this exits the process instead, and
    // that path does need the cleanup -- so it goes through sys_exit()'s
    // code rather than around it.
    if (scheduler_current_pid() && scheduler_current_tgid() != scheduler_current_pid()) {
        // OFF ITS STACK NOW: zero the word and wake it, before the slot
        // goes -- a reaper that sees 0 may unmap the stack at once.
        uint64_t ct = scheduler_clear_tid();
        uint32_t zero = 0;
        if (ct && vmm_copy_to_user(c->pml4, ct, &zero, sizeof zero))
            futex_wake_addr(c->pml4, ct);
        scheduler_on_thread_exit(code);
        return 0;
    }
    return sys_exit(c);
}

int sys_thread_join(struct syscall_ctx *c) {
    int tid = (int)c->a0;
    int code = 0;
    // Armed before the test, as SYS_WAITPID is: the exit that would wake
    // us can land between "still running" and the park.
    scheduler_wait_arm(scheduler_wait_chan_pid(tid));
    enum sched_poll_result r = scheduler_thread_poll(tid, &code);
    if (r == SCHED_POLL_EXITED) {
        c->regs[14] = (uint64_t)(int64_t)code;
        return 0;
    }
    if (r == SCHED_POLL_INVALID) {
        c->regs[14] = (uint64_t)(int64_t)-ESRCH;
        return 0;
    }
    // Still running: park on the thread being joined -- or not, if the
    // exit already found our arm.
    if (!scheduler_block_current(c->regs, scheduler_wait_chan_pid(tid),
                                  SCHED_WAIT_THREAD)) {
        c->regs[14] = (uint64_t)(int64_t)-EPERM; // nowhere to park
        return 0;
    }
    return 1; // parked -- the wake writes SYS_RETRY and ring 3 asks again
}

int sys_thread_detach(struct syscall_ctx *c) {
    c->regs[14] = (uint64_t)(int64_t)scheduler_thread_detach((int)c->a0);
    return 0;
}

int sys_gettid(struct syscall_ctx *c) {
    int tid = scheduler_current_pid();
    c->regs[14] = (uint64_t)(int64_t)(tid > 0 ? tid : -1);
    return 0;
}

int sys_set_tid_address(struct syscall_ctx *c) {
    c->regs[14] = (uint64_t)(int64_t)scheduler_set_clear_tid(c->a0);
    return 0;
}

// **A SANDBOXED PROCESS CANNOT GO QUIET**: a parser pledges before its
// first byte of hostile input, so one that asks now may be the input
// asking, and its crashes and violations are what must be seen. Set
// before the pledge, it holds -- a test planting a violation.
int sys_prctl(struct syscall_ctx *c) {
    int64_t rc = -EINVAL;
    if (c->a0 == PR_GET_DUMPABLE) rc = scheduler_dumpable();
    else if (c->a0 == PR_SET_DUMPABLE && c->a1 == 0 && sandbox_active()) rc = -EPERM;
    else if (c->a0 == PR_SET_DUMPABLE && c->a1 <= 1) { scheduler_set_dumpable((int)c->a1); rc = 0; }
    else if (c->a0 == PR_SET_IOWATCH && c->a1 <= PR_IOWATCH_EVERY) rc = iowatch_set((int)c->a1);
    else if (c->a0 == PR_GIVE_UP_CONSOLE) {
        int me = scheduler_current_pid();
        rc = -EPERM;
        if (me && me == scheduler_init_pid()) {
            splash_end(1);   // the boot logo, which nothing will replace
            target_console_give_up();
            rc = 0;
        }
    }
    c->regs[14] = (uint64_t)rc;
    return 0;
}

int sys_set_tls(struct syscall_ctx *c) {
    c->regs[14] = (uint64_t)(int64_t)scheduler_set_tls(c->a0);
    return 0;
}

int sys_sbrk(struct syscall_ctx *c) {
    uint64_t pml4 = c->pml4;
    uint64_t inc = c->a0;

    // Refuse unless syscall_reset_mm() armed a heap for exactly
    // this address space -- e.g. a process that never had its heap
    // set up (heap_base defaults to 0, which can't equal a real
    // CR3) or, in principle, a scheduler-managed process (this
    // whole mechanism is legacy-single-process-only, see the header
    // comment) gets a clean -1 instead of silently mapping pages
    // into the wrong address space.
    // WHOSE break this is. A scheduler-spawned process carries its
    // own, armed when its slot is created; the kernel context is the
    // legacy elf_run.c loader, whose single slot syscall_reset_mm()
    // arms. Two OWNERS because the legacy loader has no scheduler
    // slot to hold state in -- but one representation and one
    // handler, so the two cannot drift in behaviour, and everything
    // below writes through `hp` rather than to either directly.
    struct sched_mm *sh = scheduler_current_mm();
    struct sched_mm *hp = sh ? sh : &g_legacy_mm;

    // The pml4 check applies only to the legacy slot, which is armed
    // for one address space at a time and would otherwise hand a
    // later, unrelated process the previous one's break. A scheduled
    // process needs no such check: its heap is reached THROUGH the
    // scheduler's notion of who is running, so it cannot be the
    // wrong one.
    mm_lock(hp);   // the break and the data limit, against a sibling's mmap
    if (!sh && (g_heap_pml4 == 0 || pml4 != g_heap_pml4)) {
        // sbrk KEEPS RETURNING -1 ON FAILURE, and that is deliberate:
        // it hands back a POINTER, and (void *)-1 is the value every
        // caller here already tests against (userland/libs/libc/heap_os.c,
        // ugfx.c, the WM). A small negative code would be a plausible
        // -- and wrong -- address. libsys turns the sign into errno
        // without touching the value, exactly as POSIX sbrk() does.
        klog_write(KLOG_ERR "syscall: sbrk() rejected -- no heap armed for this process\n");
        c->regs[14] = (uint64_t)-1;
    } else if (inc > uaddr_heap_limit(hp->stack_vaddr) - hp->brk) {
        // The heap grows UP toward the stack's guard region, and
        // nothing else stops it: before this check, sbrk() past the
        // ~1 MiB gap happily mapped pages straight over the live
        // stack -- no fault, no message, just a process whose locals
        // started changing under it. Refuse at the guard instead, so
        // the failure is the ordinary out-of-memory answer sbrk()
        // callers already handle.
        //
        // Written as `inc > LIMIT - brk` rather than
        // `brk + inc > LIMIT` on purpose: the sum overflows for a
        // large enough inc and the comparison then passes.
        klog_write(KLOG_ERR "syscall: sbrk() rejected -- would grow into the stack guard\n");
        c->regs[14] = (uint64_t)-1;
    } else if (!mm_data_allows(hp, inc)) {
        c->regs[14] = (uint64_t)-1;   // SYS_RLIMIT_DATA; mm_data_allows() logged it
    } else {
        // THE BREAK IS A RESERVATION. Nothing is mapped here: the frame
        // for a heap page arrives when something first touches it, via
        // uheap_fault() below. Two consequences a caller must know.
        //
        // sbrk() can no longer report OUT OF MEMORY -- it only refuses
        // a request that runs past uaddr_heap_limit(). The machine
        // running out is discovered at the page that cannot be given,
        // which kills the process. That is OVERCOMMIT, and it is the
        // only reason a ~2 GiB heap is affordable at all: mapping what
        // it reserves would have meant handing out 2 GiB of frames to a
        // process that asked for address space. Linux makes the same
        // trade and backs it with an OOM killer; here the fault is
        // fatal to the process that took it, which is a smaller blast
        // radius than a kernel that cannot allocate.
        //
        // And the break only ever moves UP. sbrk() with a negative
        // increment is not supported (`inc` is unsigned and the check
        // above refuses anything that would run past the limit), so
        // there is no unmapping path to get wrong.
        uint64_t old_brk = hp->brk;
        hp->brk = old_brk + inc;
        c->regs[14] = old_brk; // classic sbrk() contract: returns the OLD break
    }
    mm_unlock(hp);
    return 0;
}

// Faults in one page of a process's demand-paged memory, for whatever
// is asking -- the #PF handler, or vmm's copy helpers walking to a frame
// that is not there yet.
//
// Registered with vmm at boot (uheap_fault_init()), rather than called
// from idt.c directly, because the fault handler is NOT the only entry:
// a freshly sbrk'd buffer handed to sys_read() never faults at all --
// the kernel walks to the frame instead of dereferencing the user
// address -- so without the hook that buffer would be reported as
// unmapped and demand paging would silently break every syscall taking
// a pointer. See vmm.h.
//
// **THE STACK GOES THROUGH THE SAME HOOK, AND IT HAS TO.** A syscall
// whose output lands in a not-yet-grown stack page reaches it through
// the copy helpers, exactly as an sbrk'd buffer does -- so a growth path
// wired only into the #PF handler would work for ordinary code and fail
// for `read(fd, buf, n)` with `buf` a deep local. That is the same bug
// the heap had before this hook existed, and it would have come back
// with the opposite symptom.
//
// Returns 1 only if it mapped something and the access should be
// retried. Everything else is 0 and stays fatal: a wild pointer, the
// stack guard, an address past the break, a growth leap too deep to be
// a stack frame, or a page it could not find a frame for.

// Zeroed, because a fresh page carrying somebody else's data is both a
// surprise to the program and a disclosure between processes. sbrk's
// eager version zeroed too; nothing changes for a caller.
static int map_zeroed_user_page(uint64_t pml4_phys, uint64_t page, int exec) {
    uint64_t frame = pmm_alloc_user_frame();
    if (!frame) {
        oom_note();
        return 0;
    }
    k_memset((void *)(uintptr_t)frame, 0, 4096);

    // Only where still absent: another thread's fault-in of this page may
    // have won while we allocated, and its page is the one in use.
    int r = vmm_map_user_fresh(pml4_phys, page, frame, 1, exec, 0);
    if (r != 1) pmm_free_frame(frame);
    return r != 0;
}

// Grows the stack down to cover `page`, which the caller has already
// established lies inside the reservation and below the current bottom.
//
// EVERY PAGE FROM THE OLD BOTTOM DOWN TO THE FAULTING ONE IS MAPPED, not
// just the faulting one, and `stack_bottom` is what says so: the field
// means "every page from here up is mapped", and leaving a hole under a
// lowered bottom would make that a lie in the direction that never
// faults -- the next access into the hole would be answered by this same
// function deciding there was nothing to do.
static int grow_stack(struct sched_mm *mm, uint64_t pml4_phys, uint64_t page) {
    while (mm->stack_bottom > page) {
        uint64_t next = mm->stack_bottom - 4096;
        if (!map_zeroed_user_page(pml4_phys, next, mm->exec_stack)) return 0;
        // Committed one page at a time, so a failure part way down
        // leaves a SHORTER stack that is still entirely mapped rather
        // than a bottom pointing at a page that was never allocated.
        mm->stack_bottom = next;
    }
    return 1;
}

static int uheap_fault(uint64_t pml4_phys, uint64_t vaddr) {
    // WHOSE memory this is, resolved by address space rather than by
    // "who is running": the copy helpers run inside a syscall made by
    // the owner, but saying so is an assumption, and the legacy loader's
    // single slot is armed per pml4 anyway.
    struct sched_mm *hp = scheduler_mm_for_pml4(pml4_phys);
    if (!hp && g_heap_pml4 && pml4_phys == g_heap_pml4) hp = &g_legacy_mm;
    if (!hp) {
        if (uaddr_is_mmap_range(vaddr))
            mm_fault_unserved(vaddr & ~0xFFFULL, "no address space for its page table");
        return 0;
    }

    uint64_t page = vaddr & ~0xFFFULL;

    // --- the stack, growing DOWN ---------------------------------------
    if (uaddr_is_stack_range(hp->stack_vaddr, vaddr)) {
        // Already mapped, or above the bottom: not ours to answer. The
        // access faulted for some other reason (a write to a read-only
        // page, say), and reporting it is the classifier's job.
        if (page >= hp->stack_bottom) return 0;

        // However far below the bottom: growth, as Linux since 4.20
        // (uaddr.h). grow_stack() maps every page in between.
        if (!grow_stack(hp, pml4_phys, page)) return 0;
        return 1;
    }

    // --- the mmap arena ------------------------------------------------
    if (uaddr_is_mmap_range(vaddr))
        return mmap_fault_in(hp, pml4_phys, vaddr);

    // --- .bss the loader left out (elf.h) ------------------------------
    if (page >= hp->bss_lo && page < hp->bss_hi)
        return map_zeroed_user_page(pml4_phys, page, 0);

    // --- the heap, growing UP ------------------------------------------
    //
    // Past the break is NOT a heap page. This is the check that keeps
    // the reservation meaningful -- without it the whole ~2 GiB region
    // would fault in on any stray pointer, and a wild write would be
    // answered with memory instead of a fault report.
    if (page < hp->heap_base || page >= hp->brk) return 0;

    return map_zeroed_user_page(pml4_phys, page, 0);
}

void uheap_fault_init(void) { vmm_set_fault_handler(uheap_fault); }

int sys_yield(struct syscall_ctx *c) {
    // Reuse the timer's exact rotation instead of inventing a second
    // reschedule path -- `c->regs` is this process's own trapframe,
    // laid out identically to what idt.c hands the timer on a real
    // interrupt. A no-op for non-scheduler-managed processes
    // (scheduler_current_pid() == 0) -- nothing to yield to under
    // the older single-process path.
    //
    // scheduler_yield(), NOT scheduler_tick(): the two differ only
    // in that this one charges no CPU time. It used to call the
    // timer's entry point, on the reasoning that a yield is
    // "indistinguishable from the timer happening to fire right
    // now" -- true for rescheduling and false for ACCOUNTING, since
    // a yield elapses microseconds rather than a whole tick.
    if (scheduler_current_pid()) {
        scheduler_yield(c->regs);
    }
    c->regs[14] = 0;
    return 0;
}

int sys_fork(struct syscall_ctx *c) {
    int r = scheduler_fork(c->regs);
    c->regs[14] = (uint64_t)(int64_t)r;
    return 0;
}

int sys_getpid(struct syscall_ctx *c) {
    // THE PROCESS, not the thread: every thread of one program answers
    // the same pid, which is what getpid() means and what SYS_GETTID is
    // for when a caller wants them told apart.
    //
    // scheduler_current_tgid() answers 0 for the kernel context and for
    // the legacy loader's unscheduled path. Reported as -1 rather than
    // passed through, because 0 is not a pid a caller can do anything
    // with and -1 is the value every other "no answer" here uses.
    int pid = scheduler_current_tgid();
    c->regs[14] = (uint64_t)(int64_t)(pid > 0 ? pid : -1);
    return 0;
}

int sys_notify_ready(struct syscall_ctx *c) {
    // No arguments to validate and nothing to copy: the caller's
    // identity IS the message, which is the whole reason this is a
    // syscall rather than a byte on a channel somebody could lie on.
    int64_t rc = scheduler_mark_current_ready() ? 0 : -ESRCH;
    c->regs[14] = (uint64_t)rc;
    return 0;
}

int sys_proc_info(struct syscall_ctx *c) {
    sys_do_proc_info(c->regs, c->a0, c->a1);
    return 0;
}

int sys_ticks(struct syscall_ctx *c) {
    c->regs[14] = coarse_ticks();
    return 0;
}

int sys_monotonic_ns(struct syscall_ctx *c) {
    // The clocksource, not the tick counter -- see syscall_abi.h. MPSAFE:
    // the read writes nothing (clocksource.h).
    c->regs[14] = clocksource_now_ns();
    return 0;
}

int sys_clock_page(struct syscall_ctx *c) {
    uint64_t va = vmm_clock_page_addr();
    c->regs[14] = va ? va : (uint64_t)(int64_t)-ENOSYS;
    return 0;
}

int sys_kill(struct syscall_ctx *c) {
    // Unprivileged on purpose -- see SYS_KILL in abi/syscall_abi.h.
    // A process signalling ITSELF is legal, and for a fatal signal
    // behaves like exiting (delivery happens a few instructions later,
    // on the way back to ring 3).
    int target = (int)(int32_t)c->a0;
    int sig    = (int)(int32_t)c->a1;
    // 0 IS THE CALLER'S OWN GROUP, Linux's kill_something_info(): dash's
    // job control stops itself with killpg(0, SIGTTIN) and spun at 100%
    // while that failed. -1 ("everyone I may signal") is refused, as is
    // a negative number with no group behind it.
    if (target == -1 || target == INT32_MIN) {
        c->regs[14] = (uint64_t)(int64_t)-EINVAL;
        return 0;
    }
    if (target == 0) target = -scheduler_pgid(scheduler_current_tgid());
    // The row is STDIO so a sandboxed process can still raise() and
    // abort(); anyone else is PROC's.
    if (target != scheduler_current_tgid() &&
        sandbox_require(PROMISE_PROC, "kill of another process", c->regs))
        return 0;

    // A NEGATIVE TARGET IS A GROUP, POSIX's `kill(-pgid, sig)`. Pids are
    // 1-based, so this cannot collide with one -- which is exactly why
    // POSIX could spell it this way and why copying the spelling costs
    // nothing.
    // THE KILL RULE (kernel/privilege.h): a process the caller does not
    // own is -EPERM; a group reaches the members it may, and is -EPERM
    // only when there were some and it may reach none (Linux's).
    int denied = 0;
    if (target > 0 && target != scheduler_current_tgid() && !priv_may_signal(target)) {
        c->regs[14] = (uint64_t)(int64_t)-EPERM;
        return 0;
    }
    int reached = target < 0 ? signal_send_group_may(-target, sig, priv_may_signal, &denied)
                              : sig ? signal_send(target, sig)
                              : scheduler_pid_alive(target);   // `kill -0`: is it there?
    if (!reached && denied) {
        c->regs[14] = (uint64_t)(int64_t)-EPERM;
        return 0;
    }
    if (reached && sig) {
        klog_printf("syscall: kill(%s %d, SIG%s) by pid %d\n",
                    target < 0 ? "pgid" : "pid",
                    target < 0 ? -target : target,
                    signal_name(sig), scheduler_current_pid());
    }
    // 0 success / -ESRCH: converted with every caller in one commit
    // (docs/design/errno-design.md's leftover bucket). ESRCH covers both an
    // absent pid and an empty group, which is POSIX's answer too.
    c->regs[14] = reached ? 0 : (uint64_t)(int64_t)-ESRCH;
    return 0;
}

// Copies the environment blob out of user memory into a kmalloc'd
// buffer sized to it (`*out`, the caller's to free). It is NOT a C string
// -- it is a run of them ending in an empty one -- so it cannot go
// through vmm_copy_string_from_user(), which would stop at the first
// entry's terminator and hand back one variable out of ten.
//
// Two passes: MEASURE in small chunks that never cross a page (a range
// this has not measured is not validated as one), then copy exactly that
// many bytes. Another thread may rewrite the blob between the passes, so
// the copy's last bytes are checked again: whatever it holds, the kernel
// sees a terminated run no longer than it measured.
//
// The length (terminator included), or -E2BIG past `cap`, -ENOMEM, and
// -EFAULT for an unreadable blob -- REFUSED, never truncated. Never
// -EINVAL: libsys reads that on a vector spawn as "this kernel predates
// SPAWN_ARGV" and retries with the arguments joined by spaces.
static long copy_env_from_user(uint64_t pml4, uint64_t uptr, size_t cap, char **out) {
    *out = 0;
    if (!uptr) return -EFAULT;
    size_t n = 0;
    int prev_nul = 0;
    for (;;) {
        char chunk[256];
        size_t want = 4096 - (size_t)((uptr + n) & 4095);
        if (want > sizeof chunk) want = sizeof chunk;
        if (!vmm_copy_from_user(pml4, chunk, uptr + n, want)) return -EFAULT;
        size_t i = 0;
        for (; i < want; i++) {
            if (chunk[i] != '\0') { prev_nul = 0; continue; }
            if (prev_nul || n + i == 0) break;   // the empty string that ends it
            prev_nul = 1;
        }
        if (i < want) { n += i + 1; break; }
        n += want;
        if (n >= cap) return -E2BIG;
    }
    if (n > cap) return -E2BIG;
    char *buf = kmalloc(n);
    if (!buf) return -ENOMEM;
    if (!vmm_copy_from_user(pml4, buf, uptr, n) || buf[n - 1] != '\0' ||
        (n > 1 && buf[n - 2] != '\0')) {
        kfree(buf);
        return -EFAULT;
    }
    *out = buf;
    return (long)n;
}

// The child's fd 1, resolved to a description index the spawn can
// install: a pipe's write end, or a connected SOCKET, which is what lets
// a handler spawned per connection be an ordinary filter. Returns -1 for
// anything else, including an fd this process does not hold.
static int spawn_out_desc(uint64_t pml4, int fd) {
    // The sentinel is not an fd and is not looked up: it asks for a
    // FRESH log description, which the child then owns.
    if (fd == SPAWN_FD_LOG)
        return fd_desc_alloc(&applog_fd_ops, -1);
    struct open_file *f = fd_get(pml4, fd);
    if (!f) return -1;
    if (f->ops != &pipe_write_fd_ops && f->ops != &socket_fd_ops) return -1;
    return fd_desc_index(pml4, fd);
}

// The child's fd 0. Anything the caller holds that can be READ -- a
// pipe's read end, a socket, a file open for reading, a device -- so a
// shell's `cmd < file` leaves its own fd 0 on the terminal, which is the
// one SPAWN_FOREGROUND hands over.
static int spawn_in_desc(uint64_t pml4, int fd) {
    struct open_file *f = fd_get(pml4, fd);
    if (!f || !f->ops->read) return -1;
    if (f->ops == &file_fd_ops && !fd_mode_reads(f->file.mode)) return -1;
    return fd_desc_index(pml4, fd);
}

// The child's fd 2. Anything the caller holds that an error can be
// WRITTEN to -- a terminal, a log, a pipe's write end, a socket, a file
// open for writing -- rather than stdout_fd's pipe-or-socket rule, which
// exists because a parent READS its child's stdout. Refused by listing
// what is allowed, not what is not: a pty MASTER is writable too, and a
// write to it is INPUT, so a child's errors would be typed at the shell.
static int spawn_err_desc(uint64_t pml4, int fd) {
    if (fd == SPAWN_FD_LOG) return fd_desc_alloc(&applog_fd_ops, -1);
    if (fd == SPAWN_FD_KMSG) return fd_desc_alloc(&klog_fd_ops, -1);
    struct open_file *f = fd_get(pml4, fd);
    if (!f) return -1;
    if (!f->ops->write || (f->ops->flags & FD_OPS_WRITE_IS_INPUT)) return -1;
    if (f->ops == &file_fd_ops && !fd_mode_writes(f->file.mode)) return -1;
    return fd_desc_index(pml4, fd);
}

// The three things a program is started with -- path, argument vector,
// environment -- copied out of the caller's address space into memory
// the kernel owns, for a spawn and for an exec alike (an exec's copies
// outlive the address space they came from). `envbuf`/`argbuf` are
// kmalloc'd and sized to the call: neither belongs on a 16 KiB kernel
// stack, and a STATIC buffer held across an ELF load would be overwritten
// by a concurrent spawn.
// 0 or -errno; on an error nothing is held.
struct spawn_args {
    // Pooled, not inline: a struct spawn_args is a LOCAL in sys_spawn()
    // and sys_exec(), and at FS_PATH_MAX = 4096 that put a quarter of a
    // kernel stack in each. It rides the alloc/free pair this struct
    // already had.
    char       *path;
    char       *envbuf;
    const char *env;
    char       *argbuf;
    const char *args;
    size_t      args_len;
};

static void spawn_args_free(struct spawn_args *a) {
    if (a->envbuf) kfree(a->envbuf);
    if (a->argbuf) kfree(a->argbuf);
    if (a->path)   kpath_put(a->path);
    a->envbuf = a->argbuf = 0;
    a->path = 0;
}

static int spawn_args_collect(uint64_t pml4, const struct spawn_msg *msg,
                              struct spawn_args *a, const char *who) {
    k_memset(a, 0, sizeof *a);
    a->path = kpath_get();
    if (!a->path) return -ENOMEM;
    // RESOLVED AGAINST THE CWD, like every other path a syscall takes
    // (kernel/syscalls.h). This used to be a raw copy, so `./prog` was
    // looked up from the ROOT and failed with ENOENT from the very
    // directory holding it -- and a shell answers a failed exec by
    // trying the file as a script, which is why running a binary
    // printed a syntax error rather than "not found".
    int perr = resolve_user_path(pml4, (uint64_t)(uintptr_t)msg->path, a->path, UNVEIL_X, FSP_ASK_EXEC);
    if (perr < 0) {
        klog_printf(KLOG_ERR "syscall: %s() rejected -- bad path (%d)\n", who, perr);
        spawn_args_free(a);
        return perr;
    }
    // `args` becomes the VECTOR the loader carries. With SPAWN_ARGV it
    // arrives as one (copied like the environment, and refused past the
    // cap or without its final NUL); otherwise the string form is split
    // here -- the ring-3 edge is the one place that happens. NOTE the
    // string form TRUNCATES rather than rejects an over-long argument
    // (vmm_copy_string_from_user() terminates at max-1).
    // `args_len` is READ ONLY WITH THE FLAG: a binary built before the
    // field existed passes a shorter struct.
    int bad = 0;
    // TOO BIG IS E2BIG, not the EINVAL below: libsys reads EINVAL on a
    // vector as "this kernel predates SPAWN_ARGV" and retries with the
    // string form, so an oversized vector answered EINVAL ran truncated.
    if ((msg->flags & SPAWN_ARGV) && msg->args && msg->args_len > SPAWN_ARGS_MAX) {
        klog_printf(KLOG_ERR "syscall: %s() rejected -- %u bytes of arguments, over SPAWN_ARGS_MAX\n",
                    who, (unsigned)msg->args_len);
        spawn_args_free(a);
        return -E2BIG;
    }
    if ((msg->flags & SPAWN_ARGV) && (!msg->args || msg->args_len == 0)) {
        bad = 1;
    } else if (msg->args) {
        // Sized to THIS call: the vector's own length, or what the string
        // form can split into (it never outgrows the path and the string).
        a->argbuf = kmalloc((msg->flags & SPAWN_ARGV) ? msg->args_len
                                                      : SPAWN_ARGSTR_MAX + FS_PATH_MAX + 2);
        if (!a->argbuf) {
            bad = 1;
        } else if (msg->flags & SPAWN_ARGV) {
            if (vmm_copy_from_user(pml4, a->argbuf, (uint64_t)(uintptr_t)msg->args, msg->args_len) &&
                a->argbuf[msg->args_len - 1] == '\0') {
                a->args = a->argbuf;
                a->args_len = msg->args_len;
            } else {
                bad = 1;
            }
        } else {
            char *str = kmalloc(SPAWN_ARGSTR_MAX);
            if (str && vmm_copy_string_from_user(pml4, str, (uint64_t)(uintptr_t)msg->args,
                                                 SPAWN_ARGSTR_MAX) &&
                elf_argv_from_string(a->path, str, a->argbuf, SPAWN_ARGSTR_MAX + FS_PATH_MAX + 2,
                                     &a->args_len))
                a->args = a->argbuf;
            else
                bad = 1;
            if (str) kfree(str);
        }
    }
    if (bad) {
        klog_printf(KLOG_ERR "syscall: %s() rejected -- bad or oversized arguments\n", who);
        spawn_args_free(a);
        return -EINVAL;
    }
    // AFTER the arguments: the environment gets what they left of the
    // one SPAWN_ARGS_MAX budget. With no arguments the loader still
    // places the path as argv[0], so that is what they took.
    if (msg->env) {
        size_t used = a->args ? a->args_len : k_strlen(a->path) + 1;
        size_t left = used < SPAWN_ARGS_MAX ? SPAWN_ARGS_MAX - used : 0;
        long n = copy_env_from_user(pml4, (uint64_t)(uintptr_t)msg->env, left, &a->envbuf);
        if (n < 0) {
            klog_printf(KLOG_ERR "syscall: %s() rejected -- %s\n", who,
                        n == -E2BIG  ? "arguments and environment over SPAWN_ARGS_MAX" :
                        n == -ENOMEM ? "no memory for the environment" :
                                       "unreadable environment");
            spawn_args_free(a);
            return (int)n;
        }
        a->env = a->envbuf;
    }
    return 0;
}

int sys_spawn(struct syscall_ctx *c) {
    uint64_t pml4 = c->pml4;
    int64_t spawn_rc = -ENOENT;   // replaced by whatever stops it below, or the pid

    // The message struct, copied whole before anything in it is
    // trusted -- see abi/syscall_abi.h for why spawn outgrew three
    // registers.
    struct spawn_msg msg;
    if (!vmm_copy_from_user(pml4, &msg, c->a0, sizeof msg)) {
        klog_write(KLOG_ERR "syscall: spawn() rejected -- invalid message pointer\n");
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
        return 0;
    }
    // `pgid` took the `reserved` field's place -- both are 0 for every
    // caller that predates it, so the "reserved must be zero" check
    // becomes a range check on a real value. THREE-WAY: PGID_NEW (-1)
    // leads a new group, 0 inherits, positive joins. Anything below
    // PGID_NEW is refused rather than clamped -- SYS_KILL uses a negative
    // number to MEAN a group, and accepting one here would be taking a
    // value from the wrong vocabulary.
    if (msg.pgid < PGID_NEW) {
        klog_write(KLOG_ERR "syscall: spawn() rejected -- pgid below PGID_NEW\n");
        c->regs[14] = (uint64_t)(int64_t)-EINVAL;
        return 0;
    }
    // AN UNKNOWN FLAG IS REFUSED, NOT IGNORED. `flags` took the tail of
    // this struct, so every caller that predates it passes 0 -- and a
    // word that silently drops bits it does not recognise can never be
    // extended safely, because an old kernel would accept a new flag and
    // do nothing. Same reasoning as the "reserved must be zero" check
    // `pgid` replaced.
    if (msg.flags & ~(uint32_t)SPAWN_FLAGS_ALL) {
        klog_write(KLOG_ERR "syscall: spawn() rejected -- unknown flag\n");
        c->regs[14] = (uint64_t)(int64_t)-EINVAL;
        return 0;
    }
    // THE RECORD RING, checked before anything is created: a spawn that
    // asked for records and cannot have them must not start the child
    // untraced.
    // A TRACE NEEDS THE RING: the kernel writes records and nothing
    // else, so SPAWN_TRACE alone would trace into nowhere. FOLLOW alone
    // is refused with them.
    int trace_ring = -1;
    if (msg.flags & (SPAWN_TRACE | SPAWN_TRACE_RING | SPAWN_TRACE_FOLLOW)) {
        char ring_name[SHM_NAME_MAX];
        if ((msg.flags & (SPAWN_TRACE | SPAWN_TRACE_RING)) != (SPAWN_TRACE | SPAWN_TRACE_RING) ||
            !vmm_copy_string_from_user(pml4, ring_name, (uint64_t)(uintptr_t)msg.trace_ring,
                                       sizeof ring_name)) {
            c->regs[14] = (uint64_t)(int64_t)-EINVAL;
            return 0;
        }
        trace_ring = strace_ring_check(ring_name, scheduler_current_pid());
        if (trace_ring < 0) {
            c->regs[14] = (uint64_t)(int64_t)trace_ring;
            return 0;
        }
    }

    if ((msg.flags & SPAWN_SANDBOX) && (msg.promises & ~PROMISE_ALL)) {
        c->regs[14] = (uint64_t)(int64_t)-EINVAL;
        return 0;
    }

    // SPAWN_CREDS: only root names who a child is. -EPERM, never -EINVAL,
    // which libsys reads as a kernel from before a flag and retries.
    uint32_t *cr_groups = 0;
    if ((msg.flags & SPAWN_SESSION) && !(msg.flags & SPAWN_CREDS)) {   // a session is named with an identity
        c->regs[14] = (uint64_t)(int64_t)-EPERM;
        return 0;
    }
    if (msg.flags & SPAWN_CREDS) {
        if (cred_euid(cred_current()) != 0) {
            c->regs[14] = (uint64_t)(int64_t)-EPERM;
            return 0;
        }
        if (msg.cred_flags & ~CRED_FLAGS_ALL) {   // a kernel that knows the flag: never "old kernel"
            c->regs[14] = (uint64_t)(int64_t)-EPERM;
            return 0;
        }
        if (msg.ngroups > CRED_GROUPS_MAX) {   // E2BIG: an argument list too long, not an unknown flag
            c->regs[14] = (uint64_t)(int64_t)-E2BIG;
            return 0;
        }
        if (msg.ngroups) {
            cr_groups = kmalloc((size_t)msg.ngroups * sizeof *cr_groups);
            if (!cr_groups) {
                c->regs[14] = (uint64_t)(int64_t)-ENOMEM;
                return 0;
            }
            if (!vmm_copy_from_user(pml4, cr_groups, (uint64_t)(uintptr_t)msg.groups,
                                    (uint64_t)msg.ngroups * sizeof *cr_groups)) {
                kfree(cr_groups);
                c->regs[14] = (uint64_t)(int64_t)-EFAULT;
                return 0;
            }
        }
    }

    struct spawn_args a;
    int rc = spawn_args_collect(pml4, &msg, &a, "spawn");
    // SPAWN_ELEVATED spends privd's grant for exactly this path and
    // vector (kernel/privilege.h) -- after the collect, so what is
    // compared is what the loader will run.
    if (rc >= 0 && (msg.flags & SPAWN_ELEVATED)) {
        char *genv = 0;
        uint64_t genv_len = 0;
        rc = ((msg.flags & SPAWN_CREDS) || !(msg.flags & SPAWN_ARGV)) ? -EPERM
           : priv_grant_take(a.path, a.args, a.args_len, &genv, &genv_len);
        if (rc < 0) {
            spawn_args_free(&a);
        } else {   // the grant's environment, never the caller's
            if (a.envbuf) kfree(a.envbuf);
            a.envbuf = genv;
            a.env = genv;
        }
    }
    if (rc < 0) {
        kfree(cr_groups);
        c->regs[14] = (uint64_t)(int64_t)rc;
        return 0;
    }

    // The child's stdin/stdout overrides, as DESCRIPTION indices
    // rather than pipe indices: the child's fd will simply name the
    // same open file, which is the general mechanism and not a pipe
    // special case. An fd that isn't one of the kinds below is
    // REFUSED rather than quietly ignored -- spawning with console
    // output instead would leave the parent blocked on a pipe
    // nothing will ever write to.
    //
    // THE TEST IS `!= -1`, NOT `>= 0`: -1 is the only value meaning
    // "the console", and every other negative is a sentinel or a
    // mistake. Written as `>= 0` it silently swallowed
    // SPAWN_FD_LOG, so a service spawned onto the log printed to the
    // console with nothing refused and nothing logged.
    int stdout_desc = -1, stdin_desc = -1, stderr_desc = -1;
    int ok = 1;
    if (msg.stdout_fd != -1) {
        stdout_desc = spawn_out_desc(pml4, (int)msg.stdout_fd);
        if (stdout_desc < 0) {
            klog_write(KLOG_ERR "syscall: spawn() rejected -- stdout fd isn't this process's pipe write end or socket\n");
            spawn_rc = -EBADF;
            ok = 0;
        }
    }
    if (ok && msg.stdin_fd != -1) {
        stdin_desc = spawn_in_desc(pml4, (int)msg.stdin_fd);
        if (stdin_desc < 0) {
            klog_write(KLOG_ERR "syscall: spawn() rejected -- stdin fd isn't one this process can read\n");
            spawn_rc = -EBADF;
            ok = 0;
        }
    }
    // SPAWN_DETACH: the serial debug console's terminal is not handed
    // on. A fresh console description stands in for each standard stream
    // that names it and was not named explicitly above.
    int detach_in = -1, detach_out = -1;
    if (ok && (msg.flags & SPAWN_DETACH)) {
        struct open_file *f0 = fd_get(pml4, 0), *f1 = fd_get(pml4, 1);
        if (stdin_desc < 0 && f0 && f0->ops == &tty_fd_ops)
            stdin_desc = detach_in = fd_desc_alloc(&console_fd_ops, -1);
        if (stdout_desc < 0 && f1 && f1->ops == &tty_fd_ops)
            stdout_desc = detach_out = fd_desc_alloc(&console_fd_ops, -1);
    }
    if (ok && (msg.flags & SPAWN_STDERR)) {
        stderr_desc = spawn_err_desc(pml4, (int)msg.stderr_fd);
        if (stderr_desc < 0) {
            klog_write(KLOG_ERR "syscall: spawn() rejected -- stderr fd isn't one this process can write to\n");
            spawn_rc = -EBADF;
            ok = 0;
        }
    }
    if (ok) {
        // No pipe_add_writer() here any more: the child taking a
        // reference to the DESCRIPTION is what makes it a second
        // writer, and fd_set_desc() does that. Doing both counted
        // the child twice, so the pipe never reached EOF.
        // 0 = inherit the caller's group, which is what every
        // spawn that predates process groups passes.
        // TRACING IS ARMED HERE AND CONSUMED BY THE SPAWN ITSELF.
        // The arm records THIS process (kernel/strace.h), so the
        // window between these two lines is not a race: nobody
        // else's spawn can collect it. The disarm covers the spawn
        // having failed before an address space existed.
        // A full arm table is -EBUSY and no child: never one untraced.
        int pid = 0;
        int arm = trace_ring < 0 ? 0
                : strace_arm_for_current(trace_ring, (msg.flags & SPAWN_TRACE_FOLLOW) != 0);
        // SPAWN_SANDBOX is armed the same way, and consumed by the same
        // spawn (kernel/sandbox.h): the child is narrowed before it runs.
        int sb_arm = (arm < 0 || !(msg.flags & SPAWN_SANDBOX)) ? 0
                   : sandbox_arm_spawn(msg.promises);
        // ...and SPAWN_CREDS, the identity built here so the spawn cannot fail on it.
        int cr_arm = (arm < 0 || sb_arm < 0) ? 0
                   : (msg.flags & SPAWN_ELEVATED) ? cred_arm_root()
                   : !(msg.flags & SPAWN_CREDS) ? 0
                   : cred_arm_spawn(msg.uid, msg.gid, cr_groups, msg.ngroups, msg.cred_flags,
                                    (msg.flags & SPAWN_SESSION) ? msg.session
                                                                : cred_session(cred_current()));
        kfree(cr_groups);
        cr_groups = 0;
        // THE CHILD IS HELD UNTIL ITS SESSION, TERMINAL AND FOREGROUND
        // GROUP ARE SET BELOW: it is READY once the spawn returns, and a
        // syscall can be preempted, so it could otherwise run first and
        // find itself in the old session (tests/ctty_test). Held by the
        // SPAWN_STOPPED mechanism, released after them unless that was
        // asked for too.
        int hold = (msg.flags & (SPAWN_SETSID | SPAWN_FOREGROUND)) != 0;
        int stop_arm = (arm < 0 || sb_arm < 0 || cr_arm < 0 ||
                        !((msg.flags & SPAWN_STOPPED) || hold)) ? 0
                     : scheduler_arm_spawn_stopped();
        if (arm < 0)
            spawn_rc = arm;
        else if (sb_arm < 0)
            spawn_rc = sb_arm;
        else if (cr_arm < 0)
            spawn_rc = cr_arm;
        else if (stop_arm < 0)
            spawn_rc = stop_arm;
        else {
            scheduler_set_spawn_sigdefault((msg.flags & SPAWN_SIGDEFAULT) ? msg.sigdefault : 0);
            pid = scheduler_spawn_group(a.path, a.args, a.args_len, stdout_desc,
                                        stdin_desc, stderr_desc, a.env, msg.pgid,
                                        c->pml4);
            scheduler_set_spawn_sigdefault(0);
        }
        strace_disarm();
        sandbox_disarm();
        cred_disarm();
        scheduler_disarm_spawn_stopped();
        if (pid) spawn_rc = pid;   // the child, or why there is none
        // SPAWN_FOREGROUND: the child's group in front of OUR fd 0,
        // before the child can possibly read -- it is held (above)
        // until this is done. Failure is a no-op by contract (not a
        // terminal, not the owner): the after-the-fact tcsetpgrp this
        // replaces behaved the same.
        // BEFORE the foreground line below, which reads the child's
        // group: a session leader leads a group of its own, so the two
        // flags together would otherwise put the OLD group in front.
        if (pid > 0 && (msg.flags & SPAWN_SETSID)) {
            scheduler_make_session_leader(pid);
            // **AND THE TERMINAL BECOMES THE NEW SESSION'S**, which is
            // POSIX acquiring a controlling terminal when a session
            // leader gets one. Ownership is otherwise claimed on the
            // first READ of a pty slave (tty_fd.c) -- fine for a
            // shell that reads before it asks, and wrong for one that
            // asks first: dash calls tcgetpgrp() during startup, got
            // -ENODEV because nobody owned the terminal yet, and
            // printed "can't access tty; job control turned off". It
            // then needed /dev/null for a background job's stdin, which
            // this system does not have -- one cause, two symptoms.
            //
            // **NEVER THE PHYSICAL CONSOLE, and that guard is the whole
            // safety of this.** tty0's owner is whoever READS it and
            // must stay that way: in a graphical boot nothing owns it,
            // so without this the first session leader to come along --
            // a Terminal window's shell, or a telnet login -- takes the
            // console and its foreground group, and the machine's own
            // keyboard stops working while the on-screen one still
            // does. That happened, on hardware, and it does not
            // reproduce under a text boot because tosh already owns
            // tty0 there and the claim is skipped.
            uint64_t child_as = scheduler_pid_pml4(pid);
            struct tty *ct = child_as ? fd_tty(child_as, 0) : 0;
            if (ct && ct != tty_console() && !tty_owner(ct))
                tty_set_owner(ct, pid);
        }
        if (pid > 0 && (msg.flags & SPAWN_FOREGROUND))
            tty_set_fg_pgid(fd_tty(pml4, 0), scheduler_pgid(pid));
        if (pid > 0 && hold && !(msg.flags & SPAWN_STOPPED)) scheduler_continue(pid);
    }
    // A sentinel's description was made for this spawn and its first
    // reference is OURS: the child took its own through fd_set_desc(),
    // so without this every service start leaked one description.
    if (msg.stdout_fd == SPAWN_FD_LOG && stdout_desc >= 0) fd_desc_unref(stdout_desc);
    if ((msg.stderr_fd == SPAWN_FD_LOG || msg.stderr_fd == SPAWN_FD_KMSG) &&
        stderr_desc >= 0)
        fd_desc_unref(stderr_desc);
    if (detach_in >= 0) fd_desc_unref(detach_in);
    if (detach_out >= 0) fd_desc_unref(detach_out);
    kfree(cr_groups);   // NULL unless a stream was refused before the arm
    spawn_args_free(&a);
    c->regs[14] = (uint64_t)(int64_t)spawn_rc;
    return 0;
}

// An exec is a spawn into the caller's own slot, and takes the same
// message so there is one shape (abi/syscall_abi.h). The fields that
// only mean something for a CHILD are refused rather than ignored.
int sys_exec(struct syscall_ctx *c) {
    uint64_t pml4 = c->pml4;
    struct spawn_msg msg;
    if (!vmm_copy_from_user(pml4, &msg, c->a0, sizeof msg)) {
        klog_write(KLOG_ERR "syscall: exec() rejected -- invalid message pointer\n");
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
        return 0;
    }
    if (msg.stdin_fd != -1 || msg.stdout_fd != -1 || msg.pgid != 0 ||
        (msg.flags & ~(uint32_t)SPAWN_ARGV)) {
        klog_write(KLOG_ERR "syscall: exec() rejected -- a stream, group or flag that only a child could take\n");
        c->regs[14] = (uint64_t)(int64_t)-EINVAL;
        return 0;
    }
    struct spawn_args a;
    int rc = spawn_args_collect(pml4, &msg, &a, "exec");
    if (rc == 0) rc = scheduler_exec(a.path, a.args, a.args_len, a.env, c->regs);
    spawn_args_free(&a);
    // On success the trapframe already holds the new image's entry and
    // RAX is one of the registers it clears -- there is nobody to
    // return a value to.
    if (rc < 0) c->regs[14] = (uint64_t)(int64_t)rc;
    return 0;
}

int sys_waitpid(struct syscall_ctx *c) {
    uint64_t pml4 = c->pml4;
    int pid = (int)c->a0;
    // `out` is a USER address (0 = the caller doesn't want the exit
    // code), never dereferenced -- see the copy below.
    uint64_t out = 0;
    int bad = 0;
    if (c->a1) {
        if (!vmm_validate_user_range(pml4, c->a1, sizeof(int))) {
            klog_write(KLOG_ERR "syscall: waitpid() rejected -- invalid out pointer\n");
            bad = 1;
        } else {
            out = c->a1;
        }
    }
    // pid -1 is "any child of mine", the same convention POSIX gives
    // wait(): it cannot collide with a real pid, which is 1-based.
    // Handled before the validity check below, which asks about a
    // specific process and has nothing to say about this.
    // A STOP IS CHECKED BEFORE AN EXIT, for both forms below, and the
    // order is deliberate: a stopped child is still alive, so the poll
    // that follows would report it as "still running" and park the
    // caller on a wake that has already happened. Only a caller that
    // asked (SYS_WUNTRACED) can see one at all.
    if (!bad && (c->a2 & SYS_WUNTRACED)) {
        int stopped_pid = pid, sig = 0;
        if (pid == -1)
            sig = scheduler_stop_report_any(scheduler_current_tgid(), &stopped_pid);
        else if (scheduler_pid_valid(pid))
            sig = scheduler_stop_report(pid);
        if (sig) {
            int code = SIGNAL_STOP_BASE + sig;
            if (out) vmm_copy_to_user(pml4, out, &code, sizeof code);
            c->regs[14] = (uint64_t)(int64_t)stopped_pid;
            return 0;
        }
    }

    if (!bad && pid == -1) {
        int child = 0, code = 0;
        // **ARMED BEFORE THE POLL.** A child that exits between "is one
        // dead?" and the park below wakes a parent that is not blocked
        // yet, and scheduler_wake() only finds one that is -- so the
        // wake is dropped and the parent sleeps with a zombie child it
        // asked about. An interrupt gate hid this by construction:
        // nothing else could run inside the syscall. Measured under a
        // trap gate as `shm_test` in block(child) beside `shm_child` in
        // zombie, which is the whole bug in two lines of `ps`.
        scheduler_wait_arm(scheduler_wait_chan_pid(scheduler_current_tgid()));
        enum sched_poll_result r =
            scheduler_poll_any(scheduler_current_tgid(), &child, &code);
        if (r != SCHED_POLL_RUNNING || (c->a2 & SYS_WNOHANG))
            scheduler_wait_disarm();   // every path that does not park
        if (r == SCHED_POLL_EXITED) {
            if (out) vmm_copy_to_user(pml4, out, &code, sizeof code);
            c->regs[14] = (uint64_t)(int64_t)child;
        } else if (r == SCHED_POLL_INVALID) {
            // No children AT ALL -- a permanent answer, not "not yet",
            // so parking here would be a wait nothing could ever end.
            // ECHILD is what makes that permanence readable: an init
            // loop must not confuse it with "none have exited yet",
            // which is SYS_RETRY.
            c->regs[14] = (uint64_t)(int64_t)-ECHILD;
        } else if (c->a2 & SYS_WNOHANG) {
            c->regs[14] = (uint64_t)(int64_t)SYS_RETRY;
        } else if (!scheduler_block_current(c->regs, scheduler_wait_chan_pid(scheduler_current_tgid()), SCHED_WAIT_CHILD)) {
            c->regs[14] = (uint64_t)(int64_t)-EPERM; // nowhere to park -- not a scheduled process
        } else {
            return 1; // parked -- the wake writes the return value
        }
        return 0;
    }

    if (bad) {
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
    } else if (!scheduler_pid_valid(pid) ||
               !scheduler_is_child_of(pid, scheduler_current_tgid())) {
        // **NOT OURS IS ECHILD, NOT A WAIT.** scheduler_poll() answers
        // about any pid, so without the second test a caller that named
        // something that was never its child was told RUNNING and
        // parked -- on its own channel, while that process's death woke
        // its REAL parent's. That is a sleep nothing ends. Pids recycle
        // here, so it is reachable without anyone doing something odd:
        // the pid you spawned and the process in that slot now are
        // different questions once a machine has started fifty of them.
        c->regs[14] = (uint64_t)(int64_t)-ECHILD;
    } else {
        int code = 0;
        // Armed before the poll -- see the pid == -1 branch above.
        scheduler_wait_arm(scheduler_wait_chan_pid(scheduler_current_tgid()));
        enum sched_poll_result r = scheduler_poll(pid, &code);
        if (r != SCHED_POLL_RUNNING || (c->a2 & SYS_WNOHANG))
            scheduler_wait_disarm();
        if (r == SCHED_POLL_EXITED) {
            if (out) vmm_copy_to_user(pml4, out, &code, sizeof code);
            c->regs[14] = (uint64_t)(int64_t)pid;
        } else if (r == SCHED_POLL_INVALID) {
            c->regs[14] = (uint64_t)(int64_t)-ECHILD;
        } else if (c->a2 & SYS_WNOHANG) {
            // Asked, not waited. SYS_RETRY is the right answer
            // rather than a distinct "still running" code: it
            // already means "no result yet, ask again" everywhere
            // else in this ABI, and reusing it means a caller that
            // loops on SYS_RETRY works unchanged whether or not it
            // passed the flag.
            c->regs[14] = (uint64_t)(int64_t)SYS_RETRY;
        } else {
            // Still running: park. Interrupts are off for the whole
            // handler, so "still running" and "park" are atomic
            // against the exit that would wake us -- the same
            // lost-wakeup argument as SYS_WAIT_EVENT.
            if (!scheduler_block_current(c->regs, scheduler_wait_chan_pid(scheduler_current_tgid()), SCHED_WAIT_CHILD)) {
                c->regs[14] = (uint64_t)(int64_t)-EPERM; // nowhere to park
            } else {
                return 1;
            }
        }
    }
    return 0;
}

// SYS_SLEEP -- park for `ms` milliseconds.
//
// The deadline is computed HERE, from the clock, rather than being
// counted down per tick: a sleeper that is not running cannot decrement
// anything, and a duration counted in ticks drifts with whatever else
// the machine is doing. Same reasoning as uapp's timers computing the
// next firing from now.
//
// A caller with no scheduler slot is REFUSED rather than given an
// instant return. Returning 0 would say "you slept", which is a lie a
// polling loop would then spin on. EPERM names the reason: a context
// with no slot (the kernel's own, a KTEST's legacy loader) has nowhere
// to park.
int sys_sleep(struct syscall_ctx *c) {
    int64_t ms = (int64_t)c->a0;
    if (ms < 0) ms = 0;
    if (ms > SYS_SLEEP_MAX_MS) ms = SYS_SLEEP_MAX_MS;

    uint64_t deadline = clocksource_now_ns() + (uint64_t)ms * 1000000ull;
    if (!scheduler_sleep_current(c->regs, deadline)) {
        c->regs[14] = (uint64_t)(int64_t)-EPERM;
        return 0;
    }
    return 1; // parked -- scheduler_wake_timers() writes the 0 return
}

// The legacy heap's "armed for this pml4" bookkeeping. Not part of the
// address space itself, even though the PAGES it describes are and get
// freed with everything else.
//
// Only the LEGACY slot is cleared. A scheduled process's heap lives in
// its scheduler slot and is reset when that slot is next handed out,
// which is the only moment it could matter -- clearing it here would
// need this function to know which slot died, and the slot already
// knows.
void proc_syscall_release(uint64_t pml4_phys) {
    if (g_heap_pml4 == pml4_phys) {
        g_heap_pml4 = 0;
        g_legacy_mm.brk = 0;
    }
}

// --- nice and the scheduling class ------------------------------------
//
// abi/syscall_abi.h has the rules. INIT HOLDS CAP_SYS_NICE: there are no
// users, so "who may make something more important" has one answer.
#define PRIO_PROCESS 0

static int caller_is_init(void) {
    int me = scheduler_current_pid();
    return me && me == scheduler_init_pid();
}

int sys_setpriority(struct syscall_ctx *c) {
    int which = (int)(int64_t)c->a0;
    int who   = (int)(int64_t)c->a1;
    int value = (int)(int64_t)c->a2;
    int64_t ret;

    if (which != PRIO_PROCESS || value < -20 || value > 19) { ret = -EINVAL; goto out; }
    if (!who) who = scheduler_current_pid();
    int now = 0;
    ret = scheduler_get_priority(who, &now);
    if (ret) goto out;
    if (!caller_is_init() && (who != scheduler_current_pid() || value < now)) {
        ret = -EPERM;
        goto out;
    }
    ret = scheduler_set_priority(who, value);
out:
    c->regs[14] = (uint64_t)ret;
    return 0;
}

int sys_getpriority(struct syscall_ctx *c) {
    int which = (int)(int64_t)c->a0;
    int who   = (int)(int64_t)c->a1;
    int64_t ret;

    if (which != PRIO_PROCESS) { ret = -EINVAL; goto out; }
    if (!who) who = scheduler_current_pid();
    int value = 0;
    ret = scheduler_get_priority(who, &value);
    if (ret == 0) ret = 20 - value;   // syscall_abi.h: never negative
out:
    c->regs[14] = (uint64_t)ret;
    return 0;
}

// abi/syscall_abi.h has the rules: the caller's own limit, and only
// init may raise a hard one -- CAP_SYS_RESOURCE, as init holds
// CAP_SYS_NICE above.
int sys_getrlimit(struct syscall_ctx *c) {
    struct sched_mm *mm = scheduler_current_mm();
    int64_t ret = 0;
    if (!mm) { ret = -EPERM; goto out; }
    if (c->a0 != SYS_RLIMIT_DATA) { ret = -EINVAL; goto out; }
    struct sys_rlimit rl = { mm->data_cur, mm->data_max };
    if (!vmm_copy_to_user(c->pml4, c->a1, &rl, sizeof rl)) ret = -EFAULT;
out:
    c->regs[14] = (uint64_t)ret;
    return 0;
}

int sys_setrlimit(struct syscall_ctx *c) {
    struct sched_mm *mm = scheduler_current_mm();
    struct sys_rlimit rl;
    int64_t ret = 0;
    if (!mm) { ret = -EPERM; goto out; }
    if (c->a0 != SYS_RLIMIT_DATA) { ret = -EINVAL; goto out; }
    if (!vmm_copy_from_user(c->pml4, &rl, c->a1, sizeof rl)) { ret = -EFAULT; goto out; }
    if (rl.cur > rl.max) { ret = -EINVAL; goto out; }
    if (rl.max > mm->data_max && !caller_is_init()) { ret = -EPERM; goto out; }
    mm->data_cur = rl.cur;
    mm->data_max = rl.max;
out:
    c->regs[14] = (uint64_t)ret;
    return 0;
}

// Only the address: the text is read by crash_report_write(), which
// bounds it and validates the range then (abi/syscall_abi.h).
int sys_set_abort_msg(struct syscall_ctx *c) {
    struct sched_mm *mm = scheduler_current_mm();
    int64_t ret = 0;
    if (!mm) ret = -EPERM;
    else if (c->a0 && (c->a1 == 0 || c->a1 > SYS_ABORT_MSG_MAX)) ret = -EINVAL;
    else {
        mm->abort_msg_va = c->a0;
        mm->abort_msg_len = c->a0 ? (uint32_t)c->a1 : 0;
    }
    c->regs[14] = (uint64_t)ret;
    return 0;
}

int sys_sched_setscheduler(struct syscall_ctx *c) {
    int who    = (int)(int64_t)c->a0;
    int policy = (int)(int64_t)c->a1;
    int prio   = (int)(int64_t)c->a2;
    int64_t ret;

    if (!who) who = scheduler_current_pid();
    int was = 0, was_prio = 0;
    ret = scheduler_get_class(who, &was, &was_prio);
    if (ret) goto out;
    // Dropping ITSELF to SCHED_OTHER is the one thing anyone may do.
    if (!caller_is_init() && (who != scheduler_current_pid() || policy != SCHED_OTHER)) {
        ret = policy == SCHED_OTHER || policy == SCHED_FIFO || policy == SCHED_RR
              ? -EPERM : -EINVAL;
        goto out;
    }
    ret = scheduler_set_class(who, policy, prio);
out:
    c->regs[14] = (uint64_t)ret;
    return 0;
}

int sys_sched_getscheduler(struct syscall_ctx *c) {
    int who = (int)(int64_t)c->a0;
    if (!who) who = scheduler_current_pid();
    int policy = 0, prio = 0;
    int64_t ret = scheduler_get_class(who, &policy, &prio);
    if (ret == 0) ret = policy | prio << 8;
    c->regs[14] = (uint64_t)ret;
    return 0;
}
