# The kernel: scheduling, waiting and locks

How a call waits, the kernel lock and the per-core run queues, preemption, and which lock may be taken where.

These are the conventions indexed by headline in
`docs/conventions/INDEX.md` but not carried in full there -- the index
holds the rule and this file holds the reasoning and the trap. **The
headline of every entry here also appears in that index**, so a session
can see the warning without loading the body; come here when you are
actually working in this area, or when a headline there tells you
something you did not know. CLAUDE.md itself carries only the
conventions that fire UNANNOUNCED.

Same bar as `docs/decisions.md`: an entry earns its length from the
INVARIANT (what must stay true) and the TRAP (what breaks if you edit
this the obvious way), not from how much history it accumulated.

---

- **The kernel's idle work has ONE owner: `scheduler_idle()`**
  (`api/scheduler.h`). Any loop that is waiting rather than working
  calls it -- the physical shell's key wait, `wm.c`'s event loop, a
  long `cat`. What it owns today is
  `debug_console_poll()`, and it exists because the serial debug console
  had no owner at all: it was polled by whichever loop happened to be
  running, and every GUI tool's checks arrive over that console.
  **Don't add a bare `debug_console_poll()` to a new waiting loop** --
  call `scheduler_idle()`. Two things it deliberately does NOT do: run
  from the timer tick (a dispatched command can be `sh cat big`, which
  blocks on the filesystem; nothing is lost waiting for a normal
  context, since COM1's receive is already interrupt-driven into a ring
  buffer), and touch `vga_cursor_tick()`/`vga_present()` (console upkeep
  belongs to whoever owns the screen, and the desktop owns it while it
  is up). The poll is NOT re-entrant and refuses a nested call:
  `dbg_dispatch()`'s `arg` points into `line_buf`, so a command typed
  during a long `sh` used to overwrite the running one's arguments. See
  `docs/decisions.md`.

- **`SYS_SLEEP` exists, and a caller with no scheduler slot gets -1.**
  RDI is milliseconds; the caller parks on a deadline and the timer tick
  releases it, so the RESOLUTION is one tick and a sleep never returns
  EARLY. The refusal is the part to know: a context with no
  process-table slot (the kernel context, a KTEST's legacy loader)
  cannot sleep, though a program under `run` can. Returning 0 there
  would say "you slept" and a polling loop would spin on it.

- **A BLOCKED PROCESS WAITS ON A CHANNEL, AND A CHANNEL IS AN ADDRESS.**
  `scheduler_block_current(regs, chan, reason)` parks on an address and
  `scheduler_wake(chan, value)` releases exactly the processes parked on
  that one -- so a waker names THE OBJECT that changed (`pipe_wait_chan(i)`,
  `win_input_wait_chan()`, `scheduler_wait_chan_pid(pid)`) and
  nobody else is disturbed. It is FreeBSD's `tsleep`/`wakeup`; the
  `SCHED_WAIT_*` values that used to decide a wake are now LABELS for
  the `kstack` debug surface and are never matched. Four things to know.
  **A channel must outlive the wait, so never park on a stack address.**
  **A channel whose object is freed must have its waiters woken first**,
  or they are parked on an address that means nothing -- the pipe close
  paths are the worked example. **Waking somebody who is not ready is
  still fine**: every waiter re-runs its syscall and re-parks, so a
  spurious wake costs a syscall and never a wrong answer, which is what
  makes one channel per pipe (rather than one per direction) correct.
  And **the assertion that matters is that the OTHER waiter did not
  wake** -- asserting only that A woke passes on the broken version too,
  because it woke everybody. See `docs/decisions.md`.

## A STATE TRANSITION THAT ENDS IN A SWITCH MUST NOT BE PREEMPTIBLE

The rotation rewrites the state of whatever process is CURRENT: it saves
the frame and marks the slot `SCHED_READY`. So any path that sets a
process's state and then switches away has a window in which a tick can
put that state back -- and the last write wins, which is the tick's.

`scheduler_on_exit()` is the worked example, and it cost a whole session.
It marks the slot ZOMBIE at the top and switches at the bottom, with the
teardown in between; a tick in the middle marked it READY over the
ZOMBIE, the process was resumed part-way down the function, `switch_to()`
made it RUNNING on the way in, and the tail set `current_index` to -1 and
left it there. A slot that is RUNNING while somebody else is current is
unschedulable for the rest of the boot -- only the rotation puts a
process back to READY, and only while it is current -- so the process
never ran again, was never reaped, and its parent never heard it exit.

**The guard is `scheduler_preempt_disable()`, not `cli`, wherever the
section does real work.** An exit releases descriptors and can reach the
disk, and a wait there needs the very interrupt a `cli` would hold off.
Interrupts-off is right only for the switch itself -- `sched_switch_begin()`
covers "this process stops being current" to the epilogue, which is a
handful of instructions.

**Only a trap gate makes any of this reachable.** An interrupt gate
clears IF for the whole syscall, so nothing can land inside an exit at
all; that is why this survived for as long as the gate stayed 0xEE.

Two instruments in `scheduler.c` exist because reasoning failed three
times on it: a ring of the last couple of dozen transitions
(`scheduler_trace_dump()`), consecutive duplicates collapsed, and a
LATCHED check of the invariant above at every switch. A missing entry in
that ring is itself evidence -- it is what showed the function being
re-entered in the middle.

## A DRIVER ASKS THE PARK WHETHER IT MAY SLEEP, NEVER `isr_in_progress()`

**`isr_in_progress()` IS TRUE INSIDE EVERY SYSCALL**: one enters
`isr_dispatch()` as vector 128, which raises `isr_depth`. A device wait
that tests it before trying to park never sleeps from a syscall, and
the poll runs holding the kernel lock -- under `smp=run` every other
core's syscalls queue behind it. `nvme.c` did this until 2026-11-30: on
the X99, a `stat` on ramfs `/tmp` waited up to 9 ms behind each NVMe
flush, and only kernel threads ever slept on the disk. So a wait calls
`scheduler_block_kernel_until()` FIRST -- it returns 0 for a caller
with nowhere to park (no slot, the preemption guard up) -- and only
then may `isr_in_progress()` choose between polling and `hlt`, as
`ahci.c`'s `wait_command()` and `ata.c`'s `wait_dma_irq()` do. **A wait
that polls still completes every I/O**, so nothing goes red: the
evidence is `delay_test`'s disk check (the caller's `delay_disk_ns`),
which `nvme_test.py` runs on an NVMe guest.

## A BOUNDED WAIT USES A DEADLINE WHERE THE CLOCK ADVANCES WITH INTERRUPTS OFF, AND A POLL COUNT WHERE IT DOES NOT

**A POLL COUNT IS NOT A TIMEOUT.** `XHCI_POLL_BACKSTOP` spins take
however long they take on the CPU running them, and on a 2.2 GHz
Broadwell laptop that expired before a webcam and a USB hub had
answered -- every failure reporting exactly `2000001 polls`, which is
the ceiling rather than a device saying no. The same devices enumerated
on a slower boot, which is what an intermittent enumeration failure
looks like from outside.

`clocksource_deadline_capable()` is the question to ask, and it is a
property of the source rather than its name: `struct clocksource` now
carries `irq_independent`. The TSC sets it -- a free-running CPU
counter, and `clocksource_tsc.c` already refuses to register a
non-invariant one. The PIT source does NOT: its `read()` is
`coarse_ticks()`, a count the timer INTERRUPT increments, so with IF clear
it stands still however long the caller waits and a deadline off it
never expires. That was the original objection to deadlines in the xHCI
driver and it was correct; what it lacked was a way to ask.

So `xhci_wait_start()`/`xhci_wait_over()` take a deadline when one can
be trusted and the poll count when it cannot, and the poll count stays
as a much higher ceiling on the deadline path -- a clocksource that lies
still has to terminate the loop somehow.

**NVMe had it the other way round** (d21688453): a 10 s deadline inside a
20M-spin count that ended first, ~0.5 s on the X99 -- a boot's flush was
cut off, the controller disabled and an update's swap left half done.
`nvme.c`'s `poll_over()` is the shape: deadline first, the count as the
far ceiling.

**THE GAP THIS EXPOSES: there is no free-running FALLBACK.** A machine
without an invariant TSC has only the tick counter, so nothing there can
bound a wait by time. Linux has HPET and the ACPI PM timer between its
TSC and `jiffies`; `docs/roadmap/roadmap.md` carries the PM timer, which is the
cheap one because the FADT already gives the address.

## EVERY ROUTE TO RING 3 SWAPS GS, AND A PARKED CORE TOUCHES NOTHING SHARED

Since SMP stage 3 (`docs/design/smp-design.md`) GS.base is the kernel's
per-core pointer (`kernel/include/kernel/percpu.h`, `this_cpu()`), and
`swapgs` trades it for ring 3's at each crossing. Three things follow:

- **A NEW WAY INTO RING 3 DOES `cli; swapgs` BEFORE ITS `iretq`/`sysret`.**
  `isr_resume_frame` (and so `isr_return_to`) does it for any frame going
  to ring 3, `syscall_entry` before `sysret`; the two hand-rolled `iretq`s
  in `process.c` and `ring3_test.c` do it themselves. One that forgets
  runs ring 3 on the kernel's GS, and the next syscall's `swapgs` loads
  0: a double fault in `syscall_entry` with a garbage RSP. IF must be
  clear between the two, or an interrupt there sees ring 0 holding
  ring 3's GS.
- **RING 3's GS.base IS ALWAYS 0, AND THE PARANOID ENTRY DEPENDS ON IT.**
  NMI, #DB, #BP, #DF and #MC (`isr.asm`'s `isr_paranoid`) tell whose GS
  is live from GS.base being non-zero, because they can land in ring 0
  before `syscall_entry`'s `swapgs`. Giving programs a GS.base
  (`ARCH_SET_GS`, CR4.FSGSBASE) breaks that test -- it would need
  Linux's compare against this core's own value.
- **A PARKED AP TOUCHES NO SHARED KERNEL STATE** (under `smp=run` a
  scheduling one does, holding the kernel lock like any entry) --
  no log line, no heap, no preemption guard (`smp.c`'s `ap_entry()`,
  and every `smp_call()` function). The first version logged through
  `syscall_insn_init()`: the log interleaved, the racing preemption
  count stayed raised, and the boot locked up behind every kmutex. An
  AP's work is registers, its own `struct cpu`, its own LAPIC and what
  the caller of `smp_call()` arranged; the BSP reports what it did.
  `isr_dispatch()` sends an AP's interrupt to `smp_ap_interrupt()`
  before its first global.
- **AN `smp_call()` FUNCTION NEVER WAITS ON ANOTHER CORE** -- not for a
  flag, not for a stop. The kernel lock's waiter answers calls
  (`smp_poll_ipis()` in `take()`), so the function may run nested inside
  that core's own wait for the kernel lock, holding its ticket; one that
  waits for the caller deadlocks the moment the caller queues for that
  lock behind it. Bound it in time and have the caller re-issue it
  (`fd_lock_test.c`'s `seek_hammer()`). Linux's rule for an
  `smp_call_function()` callback is the same. **NO OTHER SPINLOCK'S WAIT
  ANSWERS A CALL** -- only a shootdown (`tlb_service()`): its waiter may
  hold locks, and a call run inside it ran under them (a run-queue holder ran
  a KTEST hammer that took the fd table, a cycle with `fd_close()`'s
  wake). A call that outlasts its core's ticket leaves the kernel lock
  held with no holder; the lockup report names that core and its call.
  The senders' own waits (`wait_done()`, `shoot()`'s acknowledgements)
  still answer calls, so a sender never waits holding a lock a call
  function takes.

## THE KERNEL LOCK IS TAKEN ON EVERY ENTRY BUT AN MPSAFE SYSCALL'S, AND A NEW ROUTE TO RING 3 DROPS IT

(And an AP's scheduler event that needs none of it -- the second bullet.)

Since SMP stage 4 (`docs/design/smp-design.md`) one core at a time is in the
kernel: `isr_dispatch()` takes the big kernel lock (`bkl.h`) on entry
and releases it when its depth reaches 0, which is the return to ring 3.
The core owns it and it nests; the DEPTH travels with the context
through `switch_to()`.

- **A ROW MARKED `SYSCALL_ROW_MPSAFE` NEVER TAKES IT** (since stage 7,
  `syscall_try_lockless()`): its handler runs with interrupts off and
  READS NOTHING IT GUARDS -- only the calling thread's own fields, the
  per-core ones, and what has a lock of its own or needs none (the clock,
  which a read never writes). It may decline (`SYSCALL_DECLINE`) having
  changed nothing; it PARKS only through
  `scheduler_block_current_lockless()`, at the syscall's entry, never
  mid-call; and it takes the kernel lock only where the code says so (a
  description's last put, `put_lockless()`). A row is marked only once
  its handler is shown to need nothing else; a handler that later grows a
  call into locked state must lose the mark in the same change.
  `kernel.lockless_syscalls off` is the A/B, and `lockstat -e`'s
  `LOCKLESS` column shows which path ran.
- **EVERY CALL TAKES THE LOCKED PATH WHILE `strace` OR A MONITOR RING
  RUNS** (`strace_any()`, `pmon_any()` in `syscall_try_lockless()`'s
  decline): both record around the handler in `syscall_dispatch()` alone,
  reading descriptors and allocating as they go. A new lock-free route
  into a handler declines on the same words, or those calls vanish from
  the trace and from Process Monitor.
- **A LOCK-FREE HANDLER COPIES USER MEMORY ONLY WITH THE `_nofault`
  COPIES, AND TAKES NO LOCK BETWEEN A CHECK AND ITS COPY**
  (`vmm_copy_to_user_nofault()`): they refuse rather than fault a page in
  or un-share one, and they are safe only because a frame is freed after
  a shootdown this core cannot answer with interrupts off. Every
  spinlock's wait answers shootdowns (`tlb_service()`), so a lock taken in
  between lets the frame go. A check that passed is then a copy that
  cannot fail -- which is what lets a pipe read check the destination
  before a byte leaves the pipe.

- **AN AP'S SCHEDULER EVENT, OR A YIELD, THAT NEEDS NONE OF IT TAKES
  NONE** (since stage 7, `scheduler_ap_event_lockless()`,
  `scheduler_yield_lockless()`): nothing to do, or a switch between two
  contexts that hold none of it, under the scheduler lock alone (below).
  A context it switches out is saved at depth 0, and its frame releases
  nothing: switching back INTO one, a core that holds the lock lets it go
  (`bkl_load_depth(0)`). `kernel.lockless_sched off` is the A/B.

- **A HAND-ROLLED ROUTE TO RING 3 CALLS `bkl_drop_all()` FIRST**, as the
  two `iretq`s in `process.c` and `ring3_test.c` do, and a longjmp back
  from ring 3 restores the depth it dropped (`bkl_load_depth()`). One
  that forgets runs ring 3 holding the lock: every other core stopped
  under `smp=run` (harmless only with `smp=park` or `nosmp`). `bkl_faults()` counts it and
  the `smp` KTESTs assert 0.
- **A NEW WAY TO START A CONTEXT GOES THROUGH `proc_start_context()`**,
  whose `isr_start_frame` starts it at depth 1 and drops the lock for a
  ring-3 frame. A context resumed at depth 0 is counted as a fault.
- **A SPINLOCK IS NEVER HELD ACROSS A SLEEP OR A SWITCH** (`spinlock.h`):
  `spin_lock()` raises the preemption guard so a tick cannot switch a
  holder away, and a sleep with one held is a certain deadlock. A lock
  an interrupt handler also takes is taken `spin_lock_irqsave()`. Only
  the kernel lock takes its spinlock raw. A `kmutex` holds its own for a
  few stores only.
- **NMI, #DB, #BP, #DF AND #MC FROM RING 0 DO NOT TAKE THE KERNEL LOCK**
  -- an NMI inside `take()` on the holding core waits behind its own
  ticket -- so their handlers touch nothing shared. From ring 3 they
  do take it.
- **A KTEST THAT ASSERTS THIS CORE KEEPS THE LOCK RAISES THE
  PREEMPTION GUARD**: a tick may switch it away, and the context
  switched to releases the lock on its way to ring 3. That is the lock
  working, not leaking.

## RUN STATE IS WRITTEN UNDER A CORE'S QUEUE LOCK AND THE SLOT'S OWN, AFTER THE KERNEL LOCK

There is no global scheduler lock (since stage 7's 2b, `docs/design/smp-design.md`):
each core has a run queue (`struct sched_rq`, `kernel/proc/sched_rq.c`) with
a lock, the realtime class one global list under `rt_lock`, and each slot a
`pi_lock` -- Linux's rq lock, `p->pi_lock` and `task_rq_lock()`.

- **THE ORDER: kernel lock -> one wait-channel chain -> one slot's
  `pi_lock` -> queue locks (two only for a move: the lower core first, or
  the other one TRYLOCKED) -> `rt_lock`.** All with interrupts off, none
  raising the preemption guard (`spin_lock_noguard()`). A second queue is
  `rq_lock2()`, lockdep subclass 1.
- **WHO MAY WRITE WHAT** is `sched_rq.c`'s top comment: READY <-> RUNNING
  on a core under that core's queue alone; a READY slot onto another queue
  under BOTH queues; into or out of BLOCKED, ZOMBIE or UNUSED under the
  slot's `pi_lock` and its queue, AND ITS CHAIN FIRST when it leaves
  BLOCKED or dies on one (`slot_lock_chained()`); `stopped`, the class,
  `nice` and `pending` under `pi_lock` + its queue (`rq_lock_slot()`,
  which re-checks `rq_cpu` and follows a move). The cold paths call
  `sched_set_state()`, which takes all three itself.
- **A CHECK-THEN-ACT ON A THREAD GROUP FREEZES IT FIRST**: each member gets
  `stopped`, which no pick passes, under its own locks
  (`sched_freeze_slot()`), and only then is "running elsewhere, parked
  mid-call" counted -- `group_defer_death()`, `group_release_threads_but()`,
  `group_wait_off_cores()`. Nothing holds one lock across the group.
  **"IS IT RUNNING" IS ASKED UNDER THE SLOT'S LOCKS** (`sched_running_core()`),
  never as a hint: a rotation puts the running slot back READY under its
  queue lock and, declining, makes it RUNNING again, and a lock-free
  count that saw the gap freed a thread still running (the full KTEST
  suite hung 2 runs in 3). One that IS still running is let go again,
  never left frozen: frozen, it switched out mid-call holding the disk's
  lock and nothing ran it again.
- **A LOCK-FREE PATH THAT NEEDS THE KERNEL LOCK DECLINES**, or lets every
  scheduler lock go and takes the kernel lock first
  (`bkl_take_for_switch()`); it never waits for the kernel lock holding one.
- **A WAKE HOLDS ITS CHAIN WHILE IT WAKES** (`kernel/proc/sched_sleepq.c`,
  FreeBSD's sleepqueue chains): an arm takes the chain alone; a park holds
  it from "was I woken?" until BLOCKED, then its `pi_lock` and its queue; a
  wake stamps arms and wakes the parked under it, each sleeper's `pi_lock`
  then its target queue. BLOCKED is entered and left only with the chain
  held, so under it "parked on this channel" is the truth.
- **A WAKE GOES BACK TO A CORE STILL ON THE SLOT'S STACK** (`on_core >= 0`):
  that core finds it after its switch. Placed anywhere else the pick skips
  a live slot, and that core halts beside it.
- **THE CHAINS ARE EMPTY FROM THE FIRST INSTRUCTION**, not from an init
  call: kmutexes are unlocked, and so woken, before `scheduler_init()`
  (USB's port scans), and a zeroed head names a slot of a table that
  does not exist yet.
- **A SWITCH IS ENTERED HOLDING THIS CORE'S QUEUE LOCK AND RETURNS WITHOUT
  IT**: `switch_to()` and `switch_to_kernel()` let it go before the restore,
  so a caller follows one with `irq_restore()` alone. A switch without it
  is logged (`scheduler_lock_faults()`, asserted 0 by the `smp` KTESTs).
- **AN RT PICK RETURNS WITH `rt_lock` HELD** until it is claimed
  (`pick_claim()`) or dropped (`pick_drop()`): the RT list is every core's,
  and another could take the slot between the pick and the switch.
- **A READY CONTEXT MAY STILL BE LIVE ON A CORE**: the switch lets the
  lock go before it leaves the outgoing stack, and the context's
  `on_core` clears only after (`process_context_restore_release()`). The
  pick, a steal and `slot_claim()` skip a live one; anything else that
  would use a READY context's stack or slot asks the same (`live_elsewhere()`).
- **A LOCK-FREE PATH THAT DECLINES HAS CHANGED NOTHING** the pick reads
  -- `pick_next()` writes nothing, and a queue's `min_vruntime` moves only
  when a switch commits. A declined pick that moved it placed every later
  wake against a pick never made (a KTEST failed 1 run in 2). An idle
  pick's STEAL is the exception, and harmless: the slot stays on this
  core's queue for the ordinary path.
- **A FABRICATED KTEST SLOT IS PINNED TO CORE 0** (`pin_bsp`, as a kthread
  is): its frame is a test's local array, and only core 0's pick is the one
  the test asks about.
- **NO PROCESS IS PLACED ON CORE 0 WHILE AN AP SCHEDULES** (`sched_place()`,
  the steal and the balancer): core 0's kernel context holds the kernel
  lock whenever it runs, so every return to it from a process there
  retakes the lock -- placed there whenever it idled, the lock's waits
  went up 4-8x under `syscall_bench`. kthreads, KTEST slots and a slot
  still on core 0's stack are the exceptions.
- **The debug build checks every switch** (`option lockdep` or
  `debug_preempt`, `sched_rq_check()`): this core's list names it, no slot
  is on it unlisted, and the counts agree.

## A LOCK INSIDE A STRUCT IS NAMED WHERE IT IS SET UP, AND TWO OF ONE CLASS NEST ONLY ANNOTATED

Lock-order checking (`option lockdep`, `docs/design/lockdep-design.md`) gives
every spinlock and kmutex a CLASS and learns the order classes are taken
in. A file-scope static is its own class and needs nothing.

- **A LOCK EMBEDDED IN A STRUCT -- heap-allocated or in a static array --
  IS NAMED BEFORE ITS FIRST TAKE**: `kmutex_name(&d->lock, "ahci drive")`,
  `spin_lock_name()`, with a string literal. Every lock given one name is
  one class. An unnamed one outside the image is not checked and its
  first take is reported (`lockstat order`: "an unnamed lock"); an
  unnamed array element would silently be a class per element. Both are
  empty inlines without the option, so name freely.
- **TWO LOCKS OF ONE CLASS HELD TOGETHER ARE A REPORT** unless the order
  between them is stated: `kmutex_lock_nested(m, subclass)` for a fixed
  order (the mount locks take their depth: parent before child), or
  `kmutex_lock_nest_lock(m, &outer)` when one outer lock serialises
  everyone taking many of them (`fs_exclusive_begin()` under `g_excl`).
  Every take of such a lock uses the same annotation, a re-take after a
  dropped stretch included (`mount.c`'s `lock_slot()`).
- **A REPORT IS A FINDING, NOT A FALSE ALARM TO SILENCE**: an inversion
  names both classes and where each order was first seen. Fix the order,
  or, if two classes really are one lock's halves, say so with a
  subclass -- never by taking the lock unnamed.

## WHAT RUNS IS PER CORE, AND A PROCESS MAY BE RUNNING SOMEWHERE ELSE

Since SMP stage 5 (`smp=run`, the default since 2026-11-20; `docs/design/smp-design.md`)
another core may be running a process while this one is in the kernel.

- **`current_index`, `rotation_pos` AND `g_need_resched` ARE THIS
  CORE'S** (`sched_internal.h`'s macros over `struct cpu`). A new
  per-core scheduler fact goes in `struct cpu` the same way; a new
  per-CONTEXT one is saved and loaded by `switch_to()`, and may stay a
  global only if it is 0 whenever the kernel lock is free.
- **A PER-CORE FIELD READ WITH INTERRUPTS ON IS ONE `%gs` INSTRUCTION**
  -- `this_cpu_read(field)`/`this_cpu_write(field, v)` (`percpu.h`,
  Linux's names), which `SCHED_HERE_GET`/`_SET` and `spin_cpu_index()`
  are built on; a new per-core field is read through them, never through
  a hand-written `%gs` load. The kernel is preemptible and the kernel lock moves
  with a process, so "take `this_cpu()`, then load the field" can be
  split by a migration and read the core it LEFT -- another process's
  pid. A pointer from `this_cpu()` or `sched_here()` is used with
  interrupts off only. Writes go through the `set_*()` macros. **A
  DECISION ON "WHICH CORE AM I" IS MADE WITH INTERRUPTS ALREADY OFF**,
  not merely read in one instruction: `shoot()` read `me`, was moved,
  and sent its own new core a shootdown it waited for forever
  (`smp_call()` the same).
- **`make DEBUG_PREEMPT=1` REPORTS EVERY ONE THAT IS NOT** -- Linux's
  `CONFIG_DEBUG_PREEMPT`: `this_cpu()` and `spin_cpu_index()` log each
  call site that reads with interrupts on, the guard down, a process
  running and the APs scheduling (`kernel/proc/preempt_debug.c`, once per
  site). Its first boot named nine; the real ones are fixed (2026-11-20).
  A read that is right on either core takes `this_cpu_raw()` /
  `spin_cpu_index_raw()` with the reason beside it. Run the KTESTs and
  the ring-3 suite on a 4-core guest with it after touching per-core
  code; a report is a candidate, not yet a bug.
- **A SCHEDULING CORE IS NEVER WRITTEN OFF FOR A SLOW ANSWER** -- a
  shootdown waits for it however long, a call warns. Marking one
  `CPU_WEDGED` dropped it from later shootdowns while it went on running
  processes, and halted it at its next page fault. Only a core that is
  not scheduling (parked, half-started) is given no more.
- **A RESUMED CALL GETS ITS INTERRUPT FLAG BACK** (both park paths), so a
  long call ticks; **a call that holds the kernel lock past a tick on an
  AP, with a core queued for it, is preempted to the AP's idle context**
  (`rotate(regs, 1)`, Linux's `cond_resched()`), never handed the lock in
  place -- dropping it without a switch left per-context state for the
  other core to trample.
- **A CROSS-CORE CALL NEVER TAKES THE KERNEL LOCK**: a core waiting for
  it answers calls from inside that wait, so the call would run
  unlocked; `bkl_enter()` reports it (`bkl_faults()`), Linux's rule for
  an IPI handler.
- **RUNNING NO LONGER MEANS "HERE"**: `sched_on_other_core()` says it is
  in ring 3 on another core. Such a slot is NEVER freed in place -- a
  death is deferred (it takes its SIGKILL there) and exec waits for it;
  anything new that frees a slot or its space asks first. **Until that
  SIGKILL lands the thread RUNS, and may fault**: a lookup of the
  address space accepts a dying group's ZOMBIE leader
  (`scheduler_mm_for_pml4()`), and a fault in a thread with SIGKILL
  pending ends in that SIGKILL, never a crash report
  (`scheduler_current_killed()`, Linux's `fatal_signal_pending()`).
- **A NOT-PRESENT FAULT MAY FIND THE PAGE PRESENT** -- another thread
  faulted it in on another core while this one waited for the kernel
  lock. `vmm_fault_in()` answers it (retry) when the entry now allows
  the access; anything that judges a fault by the page table's state
  asks the same question, or kills a thread on a mapped page
  (`samepage_test`).
- **A KILL MAY RETURN BEFORE THE DEATH**: `scheduler_kill()` of a
  process running on another core (or parked mid-call) is deferred, so
  a caller -- a KTEST above all -- that needs it gone polls for it,
  bounded, rather than asking once.
- **STATE THE KERNEL CONTEXT TOUCHES IS NOT EXCLUSIVE ACROSS A TICK**: at
  a tick where it could be preempted it lets a queued core in. A test
  that needs a quiet window raises the preemption guard; a fault
  injector is consumed on the BSP only (`fault_inject.c`).
- **AN AP's TICK IS ONE-SHOT, RE-ARMED BY EACH EVENT** -- periodic LAPIC
  timers on three cores hung QEMU's TCG main loop.

## A GUEST SPIN-WAIT NEEDS `cpu_relax()`, AND UNDER KVM THAT IS NOT AN OPTIMISATION

`barrier.h`'s `cpu_relax()` is `pause`. KVM's Pause-Loop Exiting is how
a hypervisor notices a spinning guest and schedules something else, and
it triggers on that instruction -- so a spin WITHOUT one is
indistinguishable from useful work, keeps its whole timeslice, and
**starves the host thread it is waiting for**.

That hung virtio-blk's first `FLUSH` of every run on a KVM guest with an
SDL display, while reads and writes went through: a flush is the one
request whose completion waits on the host's own fsync, run by the same
QEMU thread the spinning vCPU was starving.

**Only the VIRTQUEUE is exposed to this.** `chain_done()` reads
`vq->used->idx`, which is plain guest RAM, so the loop never exits to
the host. Every other polled path here -- `ata.c`, `ahci.c` -- reads
MMIO or a port, which always traps and therefore yields for free.

It helps twice: PLE can deschedule the vCPU, and each iteration costs
tens of cycles rather than a few, so a loop bounded by an ITERATION
COUNT is worth roughly an order of magnitude more wall-clock time.

**BUT IT MUST BE EARNED, NOT UNCONDITIONAL.** Pausing from the first
iteration is free on an idle host and costs a THIRD of write throughput
on a busy one -- yielding means waiting for a real reschedule. Spin
tight for `VIRTQ_SPIN_TIGHT` iterations first, which covers any
completion the host already has in hand, and back off only once the wait
is clearly long. The property that makes `pause` necessary is the same
one that makes it expensive.

**A TCG-only suite is structurally blind to this class** -- the emulated
vCPU yields constantly and the host is never starved. That is what
`tools/tests/manual/kvm_soak.py` is for.

## A SYSCALL HANDLER MAY RUN WITH INTERRUPTS OFF, AND A WAIT ON `coarse_ticks()` THERE NEVER ENDS

Interrupts are on inside a syscall by default since 2026-11-14, but
`syscall_irq=off` turns them off for the whole call, and so does any
region a handler runs under `cli` -- so every handler, and everything a
handler calls, which includes every `sound_device.start()`/`stop()`,
every setting's `apply`, every fd release, must still work with IF
clear. A
tick deadline in that context is not a deadline wherever the clocksource
is the tick itself (the PIT source: `clocksource=pit`, or a machine with
neither an invariant TSC nor an ACPI PM timer) -- `coarse_ticks()` stands
still, the loop exits only when the hardware condition comes true, and
if it never does the machine is dead with no panic and no log -- the
keyboard, the mouse and the network all stop at once, which reads as a
hardware failure. It has hung the test laptop twice, once from
`sound_usb.c`'s teardown and once from a `kernel.hda_tone` that slept
three seconds inside `config set`.

Two rules. **Bound a hardware wait by a SPIN COUNT** (`hda.c`'s
`HDA_SPIN_MAX`, xhci's `XHCI_POLL_BACKSTOP`) when the caller can be a
syscall, never by ticks. **Anything that must take real time in a
syscall is done by the INTERRUPT HANDLER counting it down**, the way the
diagnostic tone now stops itself after N completions -- a syscall
returns at once and the hardware keeps the time. `kernel_main()` is
the one place a tick wait is honest, and only because it runs before
the first process.

## A POOL SLOT IS CLAIMED UNDER THE PREEMPTION GUARD: FINDING IT FREE AND TAKING IT ARE ONE STEP

A table of reusable slots (open-file descriptions, and anything shaped
like them) is claimed by finding a slot marked free and marking it used.
A thread can be preempted inside a syscall (the default since
2026-11-14; not at `syscall_irq=off`), so a
test and a later store are two steps: a second caller scanning from the
same hint takes the same slot. In `fd_desc_alloc()` that put two
descriptors on one description -- each open's path and mode overwriting
the other's, and the first close freeing it under the second
(`tests/fdrace_test`).

Two rules. **Test, clear and mark under `scheduler_preempt_disable()`**,
through an inner function so no early return skips the enable (the
heap's own lock is the same guard, so an allocation inside nests).
**A slot is not free until its teardown has finished**: a release that
reads the slot, or may sleep, keeps it in a third state -- neither live
nor claimable (`FD_DESC_CLOSING`) -- and marks it free last. Linux
allocates a `struct file` per open and installs it only when built;
a pool here keeps the slot and so owes the state.

**The natural rate is too low to test against.** The window is a few
microseconds per open: one hit in 20 s of four threads opening in a
loop, none in another 60 s. Prove such a fix with a temporary spin in
the window on the UNFIXED code (red 3 runs in 3), then the same spin
with the fix (green), and remove it.

## A WAIT ARMS BEFORE IT TESTS, AND AN ARM NEVER OUTLIVES ITS CALL

A ring-3 wait tests its condition and parks. With interrupts on inside
a syscall (the default) a waker can run between the two -- another thread after a preemption, or an
interrupt -- and its wake finds nobody parked and is dropped
(`tests/parkrace_test`: a futex turn and a thread join, both hung).

**Call `scheduler_wait_arm(chan)` before the test**, on the channel the
park will use; a wake that finds the arm is kept, and the park declines.
The preemption guard is an alternative ONLY where every waker is a
process (the pipe, pty-output and `flock()` waits hold it across test and
park); it does not hold off an interrupt, so a wait woken from an IRQ --
a key, a frame -- arms. **Do not disarm on each early return**: the
dispatcher drops whatever a call leaves (`syscall_dispatch()`), which
matters because a stale arm counts as woken and would take a
`futex_wake(1)` meant for a real waiter. A pending unblocked signal
needs no arm: `block_common()` answers it under the same interrupts-off
test. Linux sets the task state before the last test for the same reason.

## A WAIT CAN CARRY A DEADLINE, AND READINESS IS NOT DELIVERY.

`SYS_WAIT_READY(ms)` parks the caller until its event queue is
non-empty or `ms` has passed, whichever is first, and **consumes
nothing**. 1 means an event was already queued (it did not block), 0
means neither -- and 0 deliberately does not distinguish "timed out"
from "woken by an event", because the caller drains and re-checks
either way.

**Use it when you own the queue; use `SYS_WAIT_EVENT` when you want an
event.** This is `poll()` beside `read()`. The compositor is the caller
that needed the first: `wm_rawin.c` drains and dispatches every event
type itself, so a wait that RETURNED one would hide it from the drain --
one lost per wait, and only ever while the desktop was idle, which is
the one state no test drives.

**THE TRAP IS THE RETURN VALUE, NOT THE WAIT.** The kernel half
(`scheduler_block_current_until()`) is shared with the blocking socket
receive, and `scheduler_wake_timers()` writes 0 for a deadline wake only
on `SCHED_CHAN_TIMER` -- everything else gets `SYS_RETRY`, so a socket
handler re-runs and looks again. `SYS_WAIT_READY` parks on the EVENT
channel and therefore times out with `SYS_RETRY`, which is outside the
errno range and so survives `err()` untouched: ring 3 saw `-4095` where
the ABI said 0. `sys_wait_ready()` folds it, and must NOT loop on it --
looping on "call again" makes a bounded wait unbounded. **Adding a
third kind of timed wait means asking which of those two the wake
writes.**

## A KMUTEX IS NEVER TAKEN FROM A CONTEXT THAT CAN NEITHER SLEEP NOR BE ROTATED AWAY

The filesystem lock's holder can sleep in a disk wait (`ata.c`), so a
contender that cannot sleep and cannot be preempted -- the preemption
guard raised, or interrupts off with no scheduler slot -- spins behind
it for the rest of the boot. The race is rare and the call site is not,
so `kmutex_lock()` reports such a take on ENTRY, contended or not:
`kmutex: ... taken from atomic context ... at <addr>`, once per site. `usertest_run.py` fails on any
such line (its `atomic_context` result), because the take only HANGS
when the holder happens to be asleep.
That is Linux's `might_sleep()` under `CONFIG_DEBUG_ATOMIC_SLEEP`.

The fix is always to make the path stop being atomic, never to make the
lock spin smarter: read the file BEFORE raising a guard (`sys_modload`),
give a registry its own sleeping lock rather than the guard (the query
registry), or hold the filesystem lock itself with
`fs_exclusive_begin()`/`_end()` where the guard was standing in for it
(the partition syscalls, a tfs3 KTEST, the legacy loader's whole run).
`kmutex_trylock()` is for a caller with somewhere better to be (the idle
write-back) and never blocks; a lock taken both ways with a lockdep
subclass (a mount's) uses `kmutex_trylock_nested()` on the try path too.

## A DRIVER WHOSE WAIT SLEEPS SERIALISES ITS OWN HARDWARE WITH ITS OWN LOCK

Once a command wait parks the caller, something else runs while the
command is on the wire, and the filesystem lock does not stop it
reaching the drive -- the idle write-back, a raw partition write and a
diagnostic all come in BELOW it. So the driver takes a kmutex at every
public entry that touches the device (`g_ata_lock`, `g_ahci_lock`,
virtio-blk's `g_blk_lock`), held across the sleep. Linux's old IDE layer
did the same per channel (`hwgroup->busy`). A busy FLAG that fails the
second caller is not this: it turns a wait into an I/O error.

## A CONTEXT PARKED MID-CALL DIES ON ITS WAY OUT, NOT WHERE IT SLEEPS

`scheduler_kill()` of a process parked inside kernel code (a disk wait,
a kmutex) raises a pending SIGKILL instead of zombifying it -- Linux's
D state. Its C frames may hold the filesystem lock, and abandoning them
leaks it: every later file call in the machine waits forever. The
signal is delivered on the return to ring 3 once the call completes, so
the process finishes its I/O and then dies. **AND SO DOES A GROUP WITH
ANY THREAD PARKED MID-CALL**, whether it is killed or exits
(`group_defer_death()`, Linux's `exit_group()`): every other thread gets
a pending SIGKILL, the address space stays, the leader waits as a zombie
nobody may reap (`group_dying`), and the LAST thread out runs the real
exit. So a whole-process exit is `scheduler_exit_group()`, never the pair
`syscall_process_exit_cleanup()` + `scheduler_on_exit()` -- that pair
tears the address space down under a sibling still inside the kernel.
