#ifndef KERNEL_PROC_SCHED_INTERNAL_H
#define KERNEL_PROC_SCHED_INTERNAL_H

// The process table and the state around it, shared by the files that
// make up the scheduler and by nothing else -- the userland/apps/system/toywm/ pattern
// (docs/decisions.md), as kernel/tty/tty_internal.h does it. Split by
// concern, as Linux splits kernel/sched/core.c from fork.c, exit.c and
// signal.c:
//
//   scheduler.c   the table, picking, switching, blocking and waking
//   sched_rq.c    the run queues: their locks, placement, steal, balance
//   sched_sleepq.c the wait channels' chains
//   sched_fork.c  making a process: spawn, fork, threads, exec, `#!`
//   sched_exit.c  ending one: exit, kill, reaping, reparenting
//   sched_job.c   signal state, process groups, sessions, stop/continue
//   sched_info.c  what it reports: proc_info, the kstack surface, KTEST hooks
//
// **EVERYTHING HERE IS PROTECTED THE WAY IT WAS AS ONE FILE** -- by
// interrupts being off or the preemption guard, never by which file a
// reader lives in. A new reader outside these five uses api/scheduler.h.

#include "percpu.h"   // sched_here(): the per-core current_index
#include "gdt.h"
#include "spinlock.h"
#include "lockstat.h"   // struct sched_rq's row
#include "scheduler.h"
#include "kstack.h"
#include "fpu.h"
#include "fs.h"
#include "signal_abi.h"
#include "context_switch.h"
#include "proc_info.h"
#include <stddef.h>
#include <stdint.h>

// THE SLOT TABLE IS SIZED FROM RAM (g_max_procs, set in scheduler_init())
// and EVERY SCAN STOPS AT g_slot_end, one past the highest slot ever used,
// so a loop over the table costs what is in use rather than the limit. A
// slot at or past g_slot_end is UNUSED and unclaimed by construction.
#define MAX_PROCS        g_slot_end
// Kernel stacks and the heavy per-slot part are allocated this many slots
// at a time, on demand, and kept: peak use stays allocated (at most 1/8 of
// RAM by the limit's construction), and a freed stack never has to have
// its guard page mapped back.
#define SCHED_SLOT_CHUNK 64
// The per-process kernel stacks, one struct kstack each -- guard page,
// canary and poison fill all come from kernel/kstack.h, which the
// legacy loader (process.c) shares so the two cannot drift. It was 8
// KiB with none of it, inside struct sched_process, and the overflow
// that produced all this is in docs/decisions.md.
#define PROC_KSTACK_SIZE  KSTACK_BYTES
#define PROC_KSTACK_GUARD KSTACK_GUARD_BYTES

// isr_common's saved-register block, as an array of 22 uint64_t
// (176 bytes) -- see isr_dispatch's comment in idt.c for the layout.
// Index mapping (derived from isr_common's push order: rax first/pushed
// earliest -> highest address, r15 last/pushed latest -> lowest
// address, i.e. regs[0]):
//   0=r15 1=r14 2=r13 3=r12 4=r11 5=r10 6=r9 7=r8 8=rbp 9=rdi 10=rsi
//   11=rdx 12=rcx 13=rbx 14=rax 15=vector 16=error_code 17=rip 18=cs
//   19=rflags 20=rsp 21=ss
#define TRAPFRAME_WORDS 22
#define TF_RDI     9
#define TF_RSI     10
#define TF_RAX     14
#define TF_VECTOR  15
#define TF_ERRCODE 16
#define TF_RIP     17
#define TF_CS      18
#define TF_RFLAGS  19
#define TF_RSP     20
#define TF_SS      21

// SCHED_ZOMBIE (Milestone 1 phase 4b, docs/roadmap/roadmap.md): a process that
// has exited but hasn't been scheduler_poll()'d yet. Previously
// scheduler_on_exit() freed a slot straight to SCHED_UNUSED and
// discarded the exit code (nothing consumed it -- schedtest's own wait
// loop only ever checked alive_count, never a specific process's
// result). scheduler_spawn()'s callers DO need that result (Terminal
// reporting `ls`'s exit code the same way the physical shell's `run`
// already does), so a zombie now holds its slot -- and its exit_code --
// until scheduler_poll() explicitly reaps it. Same two-step "exit,
// then a separate reap" shape a real OS's wait()/waitpid() has, scaled
// down to this kernel's single-poller-per-process use.
// SCHED_BLOCKED: parked in a syscall, waiting for something to happen,
// and NOT runnable until scheduler_wake() says so. See
// scheduler_block_current() below for why a blocking syscall in this
// kernel has to deschedule rather than wait in place.
enum sched_state { SCHED_UNUSED = 0, SCHED_READY, SCHED_RUNNING, SCHED_ZOMBIE, SCHED_BLOCKED };

// The heavy per-slot part, allocated with the slot's kernel stack.
struct sched_slot_ext {
    char exec_path[FS_PATH_MAX];   // see sched_process.ext
    uint64_t exe_ino;              // exec_path's inode at load: proc_info's exe_ino
    // This process's current directory (scheduler.h's struct sched_cwd).
    // Armed at creation from whatever spawned it, so a child starts
    // where its parent was standing -- the property that makes
    // `mkdir docs` typed in a subdirectory mean the same thing to a
    // /bin program as to a shell builtin.
    struct sched_cwd cwd;
    // THE SANDBOX (kernel/sandbox.h), a LEADER's only, like the cwd:
    // threads read their leader's. NULL = unrestricted. A reference this
    // slot owns, taken at spawn or fork and dropped by slot_free().
    struct sandbox *sandbox;
    // WHO IT IS (kernel/cred.h), a LEADER's only, the sandbox's rules:
    // NULL = root, a reference taken at spawn or fork, dropped by slot_free().
    struct cred *cred;
    // umask(2), a LEADER's (scheduler.h's scheduler_umask()).
    uint16_t umask;
    // I/O charged to this process (scheduler.h's struct sched_io). A
    // LEADER's only, like the sandbox: a thread charges its leader.
    struct sched_io io;
    // SYS_PRCTL's PR_SET_DUMPABLE 0, a LEADER's only: a fault that kills
    // the process writes no crash report. Zero (report) for every new
    // program; a fork copies it.
    uint8_t no_crash_report;
    // The last slot_free() of this slot: its caller, the pid it freed,
    // the core and when -- for slot_free_report(), when a thread still
    // runs on a slot that was freed under it (bugs.md, the boot double
    // fault). Survives the free and is overwritten by the next one.
    uintptr_t free_site;
    int       free_pid;
    int       free_core;
    uint64_t  free_ns;
};

struct sched_process {
    enum sched_state state;
    // What this process is parked on while SCHED_BLOCKED. The CHANNEL
    // is what a wake matches -- an address naming the object waited on
    // (see scheduler.h) -- and the REASON is a label carried purely so
    // the `kstack` debug surface can print a word instead of a pointer.
    // Nothing ever matches on the reason. Both meaningless in any other
    // state.
    const void *wait_chan;
    int wait_reason;
    // When this park began, and whether the hung-task check has already
    // reported it (kernel/lockup.h) -- set at every park, like wake_at_ns.
    uint64_t parked_at_ns;
    uint8_t hung_reported;
    uint64_t pml4_phys;
    uint64_t kernel_rsp; // this process's saved trapframe pointer --
                          // valid whenever state != SCHED_UNUSED
    // PARKED INSIDE KERNEL CODE, not at a syscall entry. The switch is
    // the same either way; the WAKE is not. A process parked at an
    // entry is answered by writing SYS_RETRY into its trapframe and
    // letting ring 3 ask again, and one parked mid-call is answered by
    // its own C code carrying on -- there is no ring-3 loop involved
    // and its trapframe is not a return value to be written.
    uint8_t parked_in_kernel;
    // Its last switch-out was a PREEMPTION in ring 0, inside a syscall:
    // its kernel frames are live just as a mid-call park's are. Set by
    // the rotation, cleared when it runs again.
    uint8_t preempted_in_kernel;
    // Open-file descriptions this thread holds for a call in flight
    // (fd_get_held()). Its own fd_put() is the only way each comes back,
    // so a thread holding one counts as mid-call (group_parked()) and is
    // made to unwind rather than freed where it stands.
    uint8_t fd_holds;
    // THE GROUP IS DYING BUT A THREAD IS STILL IN THE KERNEL (leaders
    // only). Set when an exit or a kill finds a sibling parked mid-call;
    // the leader is then a ZOMBIE nobody may reap, the address space
    // lives on, and the LAST thread out runs the real exit with
    // `group_exit_code`. Linux's delay_group_leader().
    uint8_t group_dying;
    int group_exit_code;
    int preempt_depth;    // this context's scheduler_preempt_disable()
                          // nesting -- see struct cpu's preempt_depth
    uint64_t offcpu_tsc;  // TSC ticks spent switched away, summed --
                          // what a syscall timing subtracts, see
                          // scheduler_offcpu_tsc()
    uint64_t left_tsc;    // when it was last switched away; 0 = never
    // DELAY ACCOUNTING, Linux's delayacct: TSC ticks this thread spent
    // parked on a disk transfer, parked on a kernel lock, and READY but
    // not running. `delay_why` says which one the open interval since
    // `delay_mark` is; a wake closes a disk or lock one and opens the
    // runqueue one (sched_delay_woken()), the switch in closes that.
    uint64_t delay_tsc[3];
    uint64_t delay_mark;
    uint8_t  delay_why;   // SCHED_DELAY_*, or SCHED_DELAY_NONE
    // THE IO WATCH (kernel/iowatch.h), this thread's own: on, how many
    // hits it has logged, the call in flight (-1 none), whether its first
    // argument is a path, and that argument (a user address, a number).
    uint8_t  iowatch_on, iowatch_logged, iowatch_is_path;
    int16_t  iowatch_nr;
    uint32_t iowatch_hits;  // mount-lock takes while watched; proc_info's
    uint64_t iowatch_a0;
    // THE MONITOR RING (kernel/pmon.h), the call in flight: its class (0:
    // not recorded), when it began, the strings noted so far (`pmon_buf`,
    // two PMON_STR_MAX halves, allocated on a first note and freed when
    // the slot starts again) and details its handler left.
    uint8_t  pmon_cls, pmon_flags, pmon_image;
    uint16_t pmon_len[2];
    uint16_t pmon_nr;     // the call it began on, and under which start
    uint32_t pmon_gen;
    uint64_t pmon_t0;
    uint64_t pmon_d[3];
    char    *pmon_buf;
    int isr_depth;       // how deep this context is inside
                          // isr_dispatch() -- see idt.h's
                          // isr_depth_get(); travels with kernel_rsp
    int bkl_depth;        // this context's kernel-lock depth (bkl.h),
                          // saved and loaded at every switch
#ifdef SAUNAOS_LOCKDEP
    struct lockdep_task ld; // its held kmutexes and interrupt depth (lockdep.h)
#endif
    struct kernel_context kctx; // WHERE THIS PROCESS IS PARKED. The one
                          // suspend shape: preempted in ring 3 or
                          // blocked mid-syscall, a context is saved and
                          // resumed the same way. A process that has
                          // never run gets a hand-built one -- see
                          // proc_start_context()
    int exit_code;        // valid only once state == SCHED_ZOMBIE

    // Who spawned this process, or 0 for "the kernel did" -- the
    // shell's `spawn`, `gui`, a KTEST. There was no parent link at all
    // before this, so there was no process TREE: nothing could ask
    // which processes are a given one's children, which is what an
    // init needs to reap orphans and what a `ps` needs to draw.
    //
    // Set once at spawn and changed only by reparent_children(), which
    // is not tidiness -- see its comment for the stale-pid bug it
    // exists to prevent.
    //
    // A THREAD'S PARENT IS ITS GROUP LEADER, and every walk over a
    // process's children skips threads -- see `tgid` below.
    int ppid;

    int on_core;          // the core this context is live on, or -1 (Linux's on_cpu): the pick skips a live one
    uintptr_t on_site;    // ...and who switched it in, for its report

    // THIS SLOT'S PID, set when the slot is claimed and 0 when it is free.
    // A PID IS NOT A SLOT INDEX: every pid -> slot lookup goes through
    // pid_slot(), and every slot -> pid read is this field.
    int pid;

    // THE RUN QUEUES (sched_rq.c): a READY slot is on ONE list -- its
    // `rq_cpu`'s fair list, or the global RT list when `rq_cpu` is RQ_RT --
    // and a RUNNING one is on none, its core in `rq_cpu`; a BLOCKED or dead
    // one keeps its last core there, the wake's hint. Slot indices, -1 at
    // the ends. Who may write what is sched_rq.c's top comment.
    int rq_next, rq_prev;
    uint8_t rq_on;
    // Only core 0 runs it: a fabricated KTEST slot, whose "frame" is a
    // test's local array (scheduler_test_park()). kthreads are core 0's by
    // being kthreads.
    uint8_t pin_bsp;
    int rq_cpu;
    // THIS SLOT'S LOCK (Linux's p->pi_lock): its way into and out of
    // BLOCKED, its death, and an `rq_cpu` while it is on no list. After
    // the wait-channel chain, before any run-queue lock.
    struct spinlock pi_lock;
    // THE SLEEP QUEUE (sched_sleepq.c): on `sq_chan`'s chain from an arm
    // or a park until a disarm, a wake or leaving BLOCKED. The links, and
    // arm_chan/armed_woken/arm_value below, are written under that
    // chain's lock.
    uint8_t sq_on;
    uint8_t sq_futex;   // `sq_chan` is a user word (scheduler_wait_arm_futex())
    int sq_next, sq_prev;
    const void *sq_chan;

    // --- threads: which group this slot belongs to -------------------
    //
    // The pid of the thread-group LEADER, which for an ordinary process
    // is its own pid. `tgid != pid` IS the definition of "this slot is
    // a thread", Linux's, and it is what every parent/child walk here
    // filters on.
    //
    // What follows the GROUP: the address space, the fd table (keyed by
    // CR3, so shared without anything being written here), the heap and
    // the cwd and the signal disposition table (`actions[]`) -- read
    // through the leader's slot, never copied -- the parent link, and
    // the process group. What stays PER SLOT: the kernel stack, the FP
    // state, the trapframe, the user stack's bounds and the thread
    // pointer below.
    int tgid;

    // FS.base for this thread: what %fs-relative addressing in ring 3
    // resolves against, so a `__thread` variable has somewhere to live.
    // Restored by switch_to(); 0 until SYS_SET_TLS names one.
    uint64_t fs_base;

    // THIS THREAD'S OWN STACK, [lo, hi), when it is not the process's
    // main stack: a pthread stack is a heap block, so the kernel learns
    // its bounds at SYS_THREAD_CREATE and a signal frame is checked
    // against THEM (signal.c's frame_fits()). Both 0 for the main stack.
    uint64_t ustack_lo, ustack_hi;
    // SYS_SET_TID_ADDRESS's word, which this thread's exit zeroes and
    // futex-wakes (Linux's clear_child_tid): how pthread.c learns a
    // DETACHED thread is off its stack and may free it. 0 = none.
    uint64_t clear_tid;

    // Nobody will join this thread, so its exit frees the slot outright
    // rather than leaving a zombie for a join that is not coming.
    uint8_t detached;
    // A KERNEL THREAD (kthread.c): ring 0 only, the kernel's page table,
    // no parent, and no signal reaches it -- signal_send() refuses.
    uint8_t kthread;

    // --- signals (abi/signal_abi.h, kernel/signal.h) -----------------
    //
    // `pending` is a BITMASK, not a queue: two SIGINTs before delivery
    // are one SIGINT, which is what ordinary Unix signals do too.
    //
    // **A SET BIT MEANS THIS PROCESS HAS SOMETHING TO DELIVER**, and
    // it used to mean the stronger "must die" -- handlers are what
    // changed it, exactly as api/scheduler.h predicted they would. An
    // ignored signal is still dropped at arrival rather than queued, so
    // a set bit is never a no-op; but whether it terminates the process
    // or calls one of its own functions now needs `actions[]` below.
    //
    // What did NOT change is the one place that leaned on the old
    // reading: scheduler_block_current() still parks whatever it is
    // handed, because delivery happens at the syscall ENTRY a process
    // makes next and it therefore cannot reach that function with
    // anything pending. Its comment says so at length.
    uint32_t pending;

    // Signals blocked from delivery right now. THE ONLY THING THAT SETS
    // A BIT HERE IS ENTERING A HANDLER, and sigreturn is the only thing
    // that clears one -- there is no sigprocmask. POSIX blocks the
    // signal a handler is running for (that is what SA_NODEFER turns
    // off), and it is not politeness: without it, holding Ctrl-C down
    // re-enters the handler on every delivery and walks a 4-page user
    // stack straight into its guard page.
    uint32_t blocked;

    // SPAWN_SIGDEFAULT's mask for a spawn THIS thread is making, else 0
    // (scheduler_set_spawn_sigdefault()).
    uint32_t spawn_sigdefault;

    // What `blocked` was before a sigsuspend swapped it, and whether one
    // is in flight. On the PROCESS rather than on a kernel frame because
    // the wait does not always end where it began: a parked process is
    // woken by somebody else, and the signal that woke it is delivered at
    // a later trap. scheduler_sigsuspend_disarm() is the one restore.
    uint32_t sigsuspend_saved;
    uint8_t  sigsuspend_armed;

    // --- job control: STOPPED, and why it is not a state -------------
    //
    // A FLAG BESIDE THE STATE RATHER THAN A FIFTH `enum sched_state`,
    // and the blocked case is the whole argument. A process suspended
    // while parked on a pipe must come back to that pipe, so a real
    // state would have to remember which state it displaced and what
    // channel that state was waiting on -- bookkeeping for a transition
    // nothing here can even exercise, because this kernel has no
    // interruptible syscalls (docs/roadmap/roadmap.md) to wake a blocked
    // process into a stop. As a flag it composes with all four states
    // for free: find_next_runnable() skips it, a wake still lands and
    // leaves the slot READY-but-stopped, and SIGCONT is one clear.
    //
    // Linux makes it a state (TASK_STOPPED) because it CAN wake an
    // interruptible sleeper to stop it promptly. When interruptible
    // syscalls land here, this is the decision to revisit.
    uint8_t stopped;

    // TWO SCHEDULING CLASSES, Linux's shape: a runnable SCHED_FIFO/RR
    // process always runs before any SCHED_OTHER one, best `rt_prio`
    // (1..99, HIGHER wins) first; SCHED_OTHER shares what is left by
    // weighted vruntime, `nice` (-20..19) being the weight and never a
    // rank. docs/decisions/kernel-processes.md, "Two scheduling classes: realtime
    // above fair, and nice is a share".
    //
    // **RT IS NEVER INHERITED** (SCHED_RESET_ON_FORK, always on), so a
    // realtime compositor cannot start realtime apps; sched_class_reset()
    // is the one place a new slot gets these.
    int8_t   nice;
    uint8_t  policy;     // SCHED_OTHER / SCHED_FIFO / SCHED_RR (abi/syscall_abi.h)
    uint8_t  rt_prio;    // 1..99 under FIFO/RR, 0 under OTHER
    // QUEUE ORDER within one rt_prio: lowest goes first. Stamped from a
    // counter when the process goes to the BACK -- a wake, an RR slice's
    // end, a yield -- and left alone when it is preempted, so a
    // preempted FIFO process resumes at the head, as POSIX requires.
    uint64_t rt_seq;
    // RT time since this process last BLOCKED: the per-process watchdog
    // (RLIMIT_RTTIME's shape) demotes it to SCHED_OTHER past
    // kernel.sched.rt.watchdog_ms. A yield does not reset it.
    uint64_t rt_run_ns;
    // A SYSCALL REWOUND TO BE RE-ISSUED, NOT RUN YET. Set when a signal
    // wakes this process out of a park (its RIP is put back on the
    // `syscall`), cleared when it next enters a syscall. A signal
    // delivered at ANY trap in between -- a tick landing on the one
    // instruction before the re-issue -- must treat the syscall as not
    // run: without this a handler ran there and the read then completed
    // normally, which read as "the interrupted read was not interrupted"
    // in about one full suite in two. See signal.c's push_signal_frame().
    uint8_t syscall_reissue;
    // Has the parent been told about this stop yet? SYS_WUNTRACED
    // reports a stop ONCE, exactly as POSIX does -- otherwise a shell
    // looping on waitpid() would be handed the same suspension forever
    // and could never get back to its prompt.
    uint8_t stop_reported;
    // Which signal stopped it, for SIGNAL_STOP_BASE + sig. Meaningless
    // unless `stopped`.
    int stop_sig;

    // WHAT EACH SIGNAL DOES TO THIS PROCESS: a table now, indexed by
    // signal number, because a disposition stopped being one bit the
    // moment it could be a function pointer with a restorer and flags
    // beside it. This replaced a `uint32_t ignored` bitmask, which was
    // the right shape while SIG_DFL and SIG_IGN were the only answers.
    //
    // Costs 768 bytes per slot, in the table allocated for the whole
    // process limit. Paid rather than compressed (a handler list keyed by
    // signal, say) because indexing by signal number is what every reader
    // wants.
    struct k_sigaction actions[SIGNAL_MAX + 1];
    // This process's group. Never 0 for a live slot: a child inherits
    // its spawner's, and one the kernel started leads its own.
    int pgid;

    // --- prepare_to_wait, and the lost wakeup it closes --------------
    //
    // **A WAKE ONLY FINDS A PROCESS THAT IS ALREADY BLOCKED.** Between
    // "is there anything to do?" and the park, a process is RUNNING, so
    // scheduler_wake() skips it and the wake is dropped -- the process
    // then parks forever. With interrupts off for the whole syscall
    // that window did not exist, which is why this had to be built
    // before the trap gate could land.
    //
    // Linux's answer is prepare_to_wait(): announce the wait BEFORE
    // testing the condition, so a wake in the window has something to
    // land on. Here that announcement is per PROCESS rather than a
    // wait-queue entry, which needs no allocation: the slot itself is
    // linked on its channel's chain (sched_sleepq.c).
    const void *arm_chan;   // the channel this process is about to wait on
    int64_t     arm_value;  // what a wake in the window carried
    int         armed_woken;// a wake arrived before the park -- do not park
    // THE SESSION, which is what a controlling terminal belongs to.
    // Inherited like `pgid`, and changed only by SYS_SETSID -- so
    // everything a shell starts stays in the shell's session and may
    // take the terminal from it, which is the rule POSIX states and the
    // reason a nested shell works at all. A process the kernel started
    // leads its own. Never 0 for a live slot.
    int sid;

    // SYS_NOTIFY_READY: this process has said it finished starting up.
    // The kernel attaches NO meaning to it and never acts on it -- it
    // is reported through scheduler_proc_info() and init is the only
    // reader (see abi/syscall_abi.h's entry). Reset at spawn like every
    // other per-tenant field, because a slot is reused and inheriting a
    // ready bit would report a service as up before it had run an
    // instruction.
    int ready;

    // When a SCHED_WAIT_TIMER sleeper wants to be woken, in
    // clocksource nanoseconds. Meaningless in any other state.
    uint64_t wake_at_ns;
    // Pipe index this process's stdout goes to, or -1 for the console.
    // Lives here rather than in the fd table because fd 1 has always
    // been a hardcoded console in SYS_WRITE -- see scheduler.h.

    // --- what a task manager needs to show (see api/proc_info.h) ------
    //
    // None of this existed: the table held state, page tables, a kernel
    // stack and FPU state, so "which process is this and what is it
    // costing" had no answer anywhere in the kernel.
    //
    // The program's name, from the spawn path's last component. Stored
    // rather than derived because the path is the caller's buffer and
    // does not outlive the call.
    char name[PROC_NAME_MAX];

    // The FULL spawn path ("/bin/wm/apps/notepad"), not just the last
    // component. `name` above is deliberately short because a task
    // manager column is, and that is the right call for DISPLAY -- but
    // a basename is not an identity: two programs in different
    // directories can share one.
    //
    // This is what the window server keys a window's application
    // identity on (toywm's identity_for_pid(), wm_client.c). The alternative
    // was to trust a string each app declares about itself, and that
    // cannot be made safe: two apps declaring the same one silently
    // raise each other's windows, and no runtime check can tell that
    // apart from the legitimate case of two copies of ONE program,
    // which must share an identity. A path the kernel derives cannot be
    // misdeclared. Windows falls back to the executable for exactly
    // this, and Wayland's app_id is only trustworthy because a
    // compositor matches it against a .desktop FILE.
    //
    // Kept in `ext` with the current directory (struct sched_slot_ext):
    // they are 8 KiB of what a slot was, and the table is allocated for
    // the whole limit.
    struct sched_slot_ext *ext;

    struct kstack *kstack;   // this slot's kernel stack, from its chunk
    uint32_t kstack_peak;    // deepest use seen, for `kstack`
    uint8_t claimed;         // slot_claim()'s, until published or abandoned

    // Timer ticks this process has been the RUNNING one for. Cumulative
    // and monotonic; a percentage is the DIFFERENCE between two reads
    // divided by the ticks elapsed between them, which is the consumer's
    // job -- storing a percentage here would bake in a sampling interval
    // the kernel has no business choosing.
    uint64_t cpu_ns;   // measured, not counted -- see bill_current()
    // CPU consumed, for PICKING -- see find_next_runnable(). cpu_ns is the
    // report; this one is moved forward on a wake (vr_place_on()) so a long
    // sleeper cannot come back owed a monopoly.
    uint64_t vruntime;

    // This process's SYS_SBRK state: the break it can see, and how far
    // physical pages have actually been mapped behind it (separate,
    // because sbrk only maps on first crossing into a page).
    //
    // PER PROCESS rather than the file-global pair syscall.c used to
    // hold, and that was not a tidy-up: those globals are armed only by
    // syscall_reset_mm(), which only elf_run.c's legacy blocking
    // loader calls -- so a SCHEDULER-spawned process, which is every GUI
    // app and everything `gui spawn` starts, had no heap armed and
    // SYS_SBRK returned -1 for it unconditionally. Nothing noticed
    // because nothing spawned had ever asked for memory. A ring-3
    // compositor asks for a whole screen of back buffer on its first
    // line (M41 stage 4b), which is how this surfaced.
    struct sched_mm mm;
    // This process's x87/SSE registers while it isn't the one running.
    // 16-byte aligned because FXSAVE/FXRSTOR #GP otherwise -- see fpu.h,
    // including why only ring-3 processes need one of these at all.
    uint8_t fpu[FPU_STATE_SIZE] __attribute__((aligned(FPU_STATE_ALIGN)));
};

// ---- shared state -----------------------------------------------------

// scheduler.c
extern struct sched_process *procs;   // g_max_procs of them
extern int g_max_procs;    // the limit, from RAM
extern int g_slot_end;     // one past the highest slot ever used
extern int g_slots_ready;  // slots that have a kernel stack (whole chunks)
extern int g_init_pid;
extern volatile int alive_count;

// **WHAT RUNS IS PER CORE** (docs/design/smp-design.md, stage 5): these three
// are this core's struct cpu fields, so 140 uses read the right core's
// without each asking. Everything else in procs[] is shared and read
// under the kernel lock.
//
// **EACH READ AND WRITE IS ONE %gs-RELATIVE INSTRUCTION**, Linux's
// this_cpu_read(). The kernel is preemptible and the kernel lock moves
// with a process, so "fetch this core's struct cpu, then load the field"
// can be split by a migration: the thread resumes on another core and
// reads the OLD core's sched_cur -- another process's pid. kmutex_lock()
// then failed to recognise its own lock and parked on it (smp=run hung
// in listrace_test). Before GS.base is set the BSP's is gdt_boot_cpu().
// sched_here() is two steps: only with interrupts off.
static inline struct cpu *sched_here(void) {
    return spin_cpu_index() ? this_cpu() : gdt_boot_cpu();
}
#define SCHED_HERE_GET(f) __extension__ ({                                    \
    int v_;                                                                   \
    if (__builtin_expect(g_percpu_ready, 1)) v_ = this_cpu_read(f);           \
    else v_ = gdt_boot_cpu()->f;                                              \
    v_; })
#define SCHED_HERE_SET(f, val) do {                                           \
    int v_ = (val);                                                           \
    if (__builtin_expect(g_percpu_ready, 1)) this_cpu_write(f, v_);           \
    else gdt_boot_cpu()->f = v_;                                              \
} while (0)
#define current_index           SCHED_HERE_GET(sched_cur)
#define rotation_pos            SCHED_HERE_GET(sched_rot)
#define g_need_resched          SCHED_HERE_GET(sched_resched)
#define set_current_index(v)    SCHED_HERE_SET(sched_cur, (v))
#define set_rotation_pos(v)     SCHED_HERE_SET(sched_rot, (v))
#define set_need_resched(v)     SCHED_HERE_SET(sched_resched, (v))

// ---- the run queues (sched_rq.c; docs/design/smp-design.md, stage 7, 2b) -----
//
// **ONE QUEUE PER CORE, Linux's struct rq**: a lock, the fair READY list,
// its count, the floor its wakes are placed against. Realtime slots are on
// ONE global list under `rt_lock` (RQ_RT), so the best RT process on the
// machine is what some core runs. kthreads, KTEST slots and the kernel
// context are core 0's alone.
//
// **THE LOCK ORDER**: kernel lock -> one wait-channel chain -> one slot's
// pi_lock -> run-queue locks (two only for a move, the lower core first or
// the other one TRYLOCKED) -> rt_lock. Every one with interrupts off.
// **A SWITCH IS ENTERED HOLDING THIS CORE'S QUEUE LOCK AND RETURNS WITHOUT
// IT** -- switch_to() and switch_to_kernel() let it go before the incoming
// context runs (`sched_lock_depth` in struct cpu says it is held).
#define RQ_RT (-3)   // the queue a READY realtime slot is on

struct rq_list { int head, tail, count; };
struct sched_rq {
    struct spinlock lock;
    struct rq_list fair;
    int nr_running;      // RUNNING slots on this core: 0 or 1
    int nr_movable;      // of `fair`, those a steal or the balancer may move
    uint64_t min_vruntime;   // this queue's floor; never goes back
    uint64_t steals, pulls;  // slots this core stole, and the balancer moved here
    struct lockstat stat;    // `lockstat`'s "rq<N>" row
    char name[8];
};
extern struct sched_rq *g_rqs;
extern int g_nrq;
extern struct rq_list g_rt_list;
void sched_rq_init(void);
struct sched_rq *rq_of(int core);
struct rq_list *rq_list_of(int q);   // a core's fair list, or RQ_RT's

// Locks, interrupts ALREADY OFF. rq_lock() takes a core's queue or RQ_RT.
void rq_lock(int q);
void rq_unlock(int q);
void rq_lock2(int core);          // a second core's queue, holding one: subclass 1
int  rq_trylock2(int core);
void rq_lock_here(void);          // this core's, for a pick and the switch after it
void rq_unlock_here(void);        // ...when no switch follows
void pi_lock(int slot);
void pi_unlock(int slot);
int  rq_lock_slot(int slot);      // pi_lock held: the slot's queue, locked and re-checked
// Its wait-channel chain if it is on one, then its pi_lock, re-checked:
// what leaving BLOCKED or dying needs. Returns the chain held, or NULL.
const void *slot_lock_chained(int slot);
void slot_unlock_chained(int slot, const void *chan);

// The list operations, under that list's lock.
void rq_enqueue(int slot, int q);   // onto q's list; `rq_cpu` = q
void rq_dequeue(int slot);          // off the list `rq_cpu` names
void slot_set_stopped(int slot, int on);   // pi_lock + its queue: keeps nr_movable

// THE WRITERS OF A SLOT'S `state`, keeping the lists and counts in step:
//   sched_state_locked()  BLOCKED/ZOMBIE/UNUSED/RUNNING, with the locks the
//                         move needs held (RUNNING: this core's queue);
//   sched_make_ready()    READY onto q, its lock held (and the chain, from
//                         BLOCKED);
//   sched_set_state()     the cold paths' ZOMBIE/UNUSED/BLOCKED: takes the
//                         slot's chain, pi_lock and queue itself.
void sched_state_locked(int slot, enum sched_state s);
void sched_make_ready(int slot, int q);
void sched_set_state(int slot, enum sched_state s);
void sched_publish(int slot);       // a claimed, built slot becomes READY (and counted)

// Where a waking or new fair slot goes: its live core, else `hint` if idle,
// else an idle core, else `hint`; core 0 for a kthread or a pinned slot.
int  sched_place(int slot, int hint);
int  sched_core_usable(int core);
int  sched_core_idle(int core);
void sched_vr_migrate(int slot, int from, int to);   // the floors' difference
int  sched_steal(int me);           // this core's queue held: one slot moved here, or -1
int  sched_steal_hint(int me);      // another queue has a slot to move (no lock)
void sched_balance_tick(uint64_t now);   // the BSP's tick
int  sched_freeze_slot(int slot);   // `stopped` under its locks; the core it RUNS on, or -1
int  sched_running_core(int slot);  // the same question, under its locks, changing nothing
void sched_unfreeze_slot(int slot);
void sched_rq_check(const char *where, int incoming);   // the debug build's invariants
void sched_kick_wake(int slot, int core);   // a READY slot moved onto `core`: wake it if idle
void sched_kick_idle_ap(int busy);         // an idle AP but `busy` and this core: kicked to steal
extern int g_sched_force_core;      // a KTEST's: every placement here (-1: none)

// sched_sleepq.c -- the wait channels, hashed onto chains, a lock each
// (FreeBSD's sleepqueue chains). **A CHAIN COMES BEFORE ANY SLOT'S OR
// QUEUE'S LOCK, AND NEVER TWO**, so a wake walks its chain and wakes
// while it holds it.
// Several channels share a chain, so a walk checks `sq_chan`.
void     sleepq_init(void);
uint64_t sq_lock(const void *chan);            // interrupts off, then the chain's lock
void     sq_unlock(const void *chan, uint64_t flags);
void     sq_lock_raw(const void *chan);        // interrupts already off
void     sq_unlock_raw(const void *chan);
int      sq_first(const void *chan);           // the chain's first slot, or -1
void     sq_link(int slot, const void *chan);  // chan's chain lock held; slot not linked
void     sq_unlink(int slot);                  // its chain's lock held
void     sq_unlink_any(int slot);              // takes its chain's lock; clears its arm
int  sq_park_begin(int slot, const void *chan, uint64_t *q);   // 1 = woken already
void sq_park_commit(int slot, const void *chan);
void sq_park_cancel(int slot, const void *chan, uint64_t q);
void sq_park_abandon(const void *chan, uint64_t q);
#define SQ_FOR_EACH(i, nx, chan) \
    for (int i = sq_first(chan), nx; i >= 0 && ((nx = procs[i].sq_next), 1); i = nx)

int  sched_core_of(int slot);        // the core running it, or -1
int  sched_on_other_core(int slot);  // RUNNING, and not here: in ring 3 on another core
void sched_kick_core(int core);      // reschedule there now (an IPI unless it is here)
extern uint64_t kernel_vruntime;

void proc_name_from_path(char *dst, int cap, const char *path);
int slot_claim(void);
void slot_unclaim(int slot);
void slot_free(int slot);
void slot_free_report(int slot, const char *why);   // what the last slot_free() recorded
int is_thread(int idx);
int leader_index(int idx);
// The slot holding `pid`, or -1 -- whatever state the slot is in, so a
// caller still checks UNUSED/ZOMBIE as it needs to.
int pid_slot(int pid);
uint64_t kernel_stack_top(int idx);
uint64_t kernel_stack_base(int idx);
void kstack_arm_slot(int idx);
void vr_place_on(int rot, int core);   // no further back than a slice behind core's floor
// A new slot's class: `nice` from `parent` (a slot, or -1 for the
// kernel context), SCHED_OTHER regardless -- see `policy` above.
void sched_class_reset(int slot, int parent);
void sched_spawn_stop_if_armed(int slot);   // sched_job.c, SPAWN_STOPPED
void sched_spawn_inherit_ignored(int slot); // sched_job.c, the spawner's SIG_IGNs
int find_next_runnable(int start);         // this core's queue held: picked and claimed
int scheduler_test_pick_locked(int start); // ...picked only
void trace_sched(const char *what, int idx);
void proc_start_context(int slot, const uint64_t *tf);
void switch_to(int from, int idx);
void switch_to_kernel(int from);
void bill_current(void);

// sched_fork.c
int spawn_from_fs(const char *path, const char *argvec, size_t argvec_len,
                  int stdout_desc, int stdin_desc, int stderr_desc,
                  const char *env, int want_pgid, uint64_t parent_pml4, int *out_pid);
// For a KTEST: `path`'s image built as a spawn or an exec builds it, into
// *out_as (0 or a negative errno). sched_test_drop_image() throws it away.
int sched_test_build_image(const char *path, uint64_t *out_as);
void sched_test_drop_image(uint64_t as);
// Runs `fn` after each file of an image is read and before the check that
// it did not change meanwhile; 0 takes it out.
void sched_test_load_hook(void (*fn)(void));

// sched_exit.c
void group_release_threads(int leader);
void group_release_threads_but(int leader, int keep);
void group_wait_off_cores(int leader, int keep);   // exec, smp=run: none left on another core
// Delay accounting's buckets (struct sched_process.delay_tsc).
#define SCHED_DELAY_DISK 0
#define SCHED_DELAY_LOCK 1
#define SCHED_DELAY_RUNQ 2
#define SCHED_DELAY_NONE 0xFF   // an idle wait by choice, or nothing open
// A BLOCKED slot became READY: closes its disk or lock interval and opens
// the runqueue one. Every wake site calls it.
void sched_delay_woken(int slot);

// A BLOCKED slot woken for a signal: its chain (if any) and pi_lock held,
// no queue lock (scheduler.c's wake_locked()).
void sched_wake_signalled(int slot);
#define SIGNAL_NO_QUEUE (-100)   // raise_locked()'s "the queue is let go"

// sched_job.c: a syscall-entry wait ended for a signal (rewound, or -EINTR).
void sched_signal_answer_park(struct sched_process *p, uint64_t *tf, int reason);
void reparent_children(int dead_pid);
void scheduler_on_kthread_exit(void) __attribute__((noreturn));

// sched_job.c
void signal_state_reset(int slot);

// The kernel context's place in the rotation -- see scheduler.c, "THE
// KERNEL CONTEXT AS A ROTATION PARTICIPANT". A constant, not "the slot past
// the end": the end moves.
#define ROT_KERNEL (-2)

// **THE SWITCH CRITICAL SECTION RUNS WITH INTERRUPTS OFF, AND NOTHING
// TURNS THEM BACK ON** -- the `iretq` that completes the handover
// restores the INCOMING context's RFLAGS, so IF returns with the
// process it belongs to.
//
// The section runs from "this process stops being current" to the
// process_context_restore_noirq() that moves the CPU. It used to be
// far longer and far worse: a switch only NOMINATED the incoming
// trapframe, so the outgoing context then walked all the way back out
// to isr.asm's epilogue while `current_index` already named the
// incoming one -- and a tick landing in that gap had scheduler_tick()
// write the OUTGOING trapframe into the INCOMING slot, leaving the
// incoming process resumed at somebody else's frame for as long as it
// lived (runnable, making no progress). The gap is a few instructions
// now, but it is still a gap.
//
// An interrupt gate hid this: IF is clear for the whole syscall, so
// nothing could land there. A trap gate does not, which is what made it
// visible. Linux holds the runqueue lock with IRQs off across
// __schedule() for exactly this window.
static inline void sched_switch_begin(void) {
    __asm__ volatile ("cli" ::: "memory");
}

#endif
