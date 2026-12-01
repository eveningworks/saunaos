# Decisions: Kernel: scheduling, blocking and SMP

The scheduler, how a call blocks, the other cores, and the locks that replaced the kernel lock.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## Blocking I/O waits: hlt when safe, poll when inside a syscall

Any driver that wants to genuinely block (via `hlt`) until an IRQ
fires -- rather than busy-poll a status register -- has to know
whether it's currently running inside an interrupt handler, because
`int 0x80` is wired as an interrupt gate and clears IF for the whole
syscall, so `hlt` there would park forever with nothing able to wake
it, and naively `sti`-then-blocking would reintroduce a real, already-
documented reentrancy bug: `isr_dispatch()`'s epilogue unconditionally
overwrites a single global resume pointer (`g_next_kernel_rsp`) before
every `iretq`, so a nested interrupt firing mid-syscall corrupts the
outer handler's resume point (this is why `SYS_READ_KEY` abandoned
blocking-with-interrupts-on previously). `idt.h`'s
`isr_in_progress()`/`isr_reset_depth()` (a `g_isr_depth` counter,
incremented/decremented around every `isr_dispatch()` call, force-reset
to 0 at the one safe point -- `process_run_ring3()`'s longjmp-style
resume branch) answers "am I inside an interrupt right now?" so a
driver can genuinely `hlt`-block when it's safe (the common case: boot
init and `apps/` code calling `fs_write()`/`fs_read()` directly from
kernel space) and fall back to bounded polling of the *device's own*
status bit when it isn't (the ring-3 `*_test.c` syscall path) -- the
hardware still raises that bit regardless of the CPU's IF state, so
polling it is still real completion detection, just not CPU-interrupt-
driven. `ata.c`'s `wait_dma_irq()` is the first (and, as of this
writing, only) caller, but the mechanism itself is general-purpose --
any future driver wanting to block inside a syscall-reachable code
path (a NIC's TX/RX ring, say) needs this same check, not a
driver-specific reinvention. See `idt.h`'s doc comments and
the commit for build 470 for the full writeup.

## The M16 scheduler is permanently armed now -- an empty process table makes that safe

`scheduler_armed` (`kernel/proc/scheduler.c`) used to be false by
default and only ever set true, briefly, inside `scheduler_demo_run()`
(`schedtest`), set back false before returning even on failure -- see
that function's own build-172-era comment for the original reasoning.
Milestone 1 phase 4b (Terminal async spawn, see the commit that added it) needed a scheduler available OUTSIDE that one demo
call, so `scheduler_init()` now sets `scheduler_armed = 1` once, at
boot, and nothing ever unsets it again.

Why this doesn't reopen the M8-M15 safety argument the disarmed default
existed for: `scheduler_tick()` being armed only matters once something
is actually in the process table. `find_next_ready()` scanning an
all-`SCHED_UNUSED` table always returns -1, so every tick that finds
nothing ready just re-confirms `g_next_kernel_rsp` at whatever
`isr_dispatch`'s default already set it to (`regs`, i.e. resume exactly
what was interrupted) -- byte-for-byte the same outcome the old disarmed
early-return produced. So every legacy `process_run_ring3()` caller
(every M8-M15 test command, the physical shell's own `run`/`ls`) is
still completely unaffected, for the same reason as before, just via a
different mechanism (an empty table instead of a flag check). See
`scheduler.c`'s own top comment for the full writeup, and
`scheduler_poll()`'s `SCHED_ZOMBIE` state for the other real change this
item made (a process holds its exit code until explicitly reaped,
instead of being freed back to `SCHED_UNUSED` the instant it exits).

## The kernel context is a rotation participant, not a kernel thread

Making `wm_run()` keep drawing while a ring-3 process runs sounds like
it needs a kernel thread -- a stack, a context, a slot in the process
table. It doesn't, and deliberately didn't get one.

The kernel context already had everything a scheduler entity needs
except a turn. It needs no address space of its own (kernel code is
correct under any process's CR3, since every PML4 shares kernel entry
0), no FP state (kernel and `apps/` are built `-mno-sse`), and no
kernel stack of its own (ring 0 interrupting ring 0 doesn't switch
stacks, so its trapframe lands on whatever stack it was already using).
`scheduler.c` was already saving its trapframe pointer in
`kernel_saved_rsp`. So it takes a POSITION in the round-robin cycle
(`ROT_KERNEL`, `rotation_pos`) rather than a `struct sched_process`,
and `current_index` keeps meaning exactly what it always did -- -1 when
the kernel is running -- because `syscall.c` depends on that through
`scheduler_current_pid()`.

The one deliberate exception is worth knowing before touching this: the
legacy blocking path (`process_run_ring3()`) runs a ring-3 process
WITHOUT a scheduler slot, so from `scheduler.c`'s point of view that
process's trapframe *is* the kernel context. Rotating away from it and
back would resume it under whatever CR3 and RSP0 the scheduler process
left behind. `kernel_slot_runnable()` therefore drops the kernel
position out of the rotation entirely while one is in flight, keyed on
the pre-existing `process_context_is_armed()` rather than a second flag
that could drift out of agreement with it.

See the commit that added it for the full writeup and how
both directions were verified, `scheduler.c`'s `ROT_KERNEL` comment for
the design, and `docs/roadmap/roadmap.md`'s Milestone 41 for what this unblocks.

**An idle kernel's handover is a yield (2026-11-15).** Linux never has
this problem: its idle task is a class of its own that runs only when
nothing else can, and the polling SaunaOS does in its idle loop (raw
input to the compositor, the network's receive path, the disk's
write-back) is interrupts, softirqs and kernel threads there. Here the
kernel context keeps its turn -- that polling has to run while a busy
process holds the CPU -- but a turn spent idle ends with it moved to the
back of the fair pack (`timer_wants_rotation()`), the same place
`scheduler_yield()` puts a process. Without that, a halt (which does not
advance `kernel_vruntime`) left the kernel the least-run, the picker
chose it again on every hand-over, and with one busy process the timer
fired ~23,000 times a second while the CPU split 50/50 between the
process and the idle loop. Measured under KVM with `timer_bench.py`: a
lone process's work units 49,005 -> 100,867, and two processes' total
unchanged; `delay_test`'s `alone` check holds it (red at 260 ms of 500
waiting for the CPU). It still gets one idle pass per process slice.

## Blocking syscalls deschedule; they never wait in place

The obvious way to write a blocking syscall here -- `sti`, then spin or
`hlt` inside the handler until the awaited thing arrives -- is not
merely slow in this kernel, it is broken, and it was tried before being
ruled out. It worked for exactly one keystroke and then hung.
`g_next_kernel_rsp` (`idt.c`) is a single global "where to resume"
pointer: correct for the scheduler's own use, never meant to be
reentrant. A nested IRQ handler overwrites it while the outer
`int 0x80` handler is still on the stack, so that outer handler's
epilogue resumes into a stale frame. `syscall.c`'s `SYS_READ_KEY`
comment is the original autopsy, and is why that syscall is
non-blocking by hard requirement rather than by preference.

`scheduler_block_current()` (`kernel/proc/scheduler.c`) sidesteps the
problem instead of trying to make the global reentrant. The handler
does not wait -- it RETURNS, through the ordinary `isr_common`
epilogue, into a different entity, which is exactly the switch
`scheduler_tick()` and `scheduler_on_exit()` already perform with
already-proven machinery. Nothing nests, and interrupts stay off for
the whole handler as they always were.

`scheduler_wake()` is deliberately limited so it is safe to call from
an interrupt handler: it only flips scheduler state and writes an
already-saved trapframe, and never touches `g_next_kernel_rsp`. An IRQ
handler that tried to switch directly to the woken process would be
re-creating exactly the reentrancy this design exists to avoid. A woken
process that OUTRANKS the running one is switched to on the way out of
the trap, by the same rotation the tick uses; any other waits for the
next tick. See "A wake preempts only from a better level" and "Within
a level, whoever has run least runs next".

Full writeup in the commit that added it.

## A yield is not a tick: SYS_YIELD reschedules without billing

Task Manager and Shapes both showed **100% CPU at the same time**,
which on a single CPU is impossible -- and that impossibility, visible
in a screenshot, was the whole diagnosis. It was an accounting bug, not
a scheduling one.

`SYS_YIELD` rescheduled by calling `scheduler_tick()`, the timer's own
entry point. The reasoning written at the time was that a yield is
"indistinguishable from the timer happening to fire right now", and for
the *rescheduling* that is exactly right -- the trapframe is laid out
identically and reusing one rotation beats maintaining two. It is wrong
for the *billing*, because `scheduler_tick()` also does
`cpu_ticks++`, and a tick is a unit of ELAPSED TIME while a yield
elapses microseconds.

The magnitude came from a detail worth knowing: a yield returns only
when the process is next scheduled, about a tick later. So a polling
app yields roughly 100 times a second and charged itself 100 ticks a
second against a 100Hz clock -- a clean, stable 100%. Every polling app
did, simultaneously. Anything that BLOCKED (`SYS_WAIT_EVENT`) never
yielded and read an honest 0%, which is what made it look like a
polling problem rather than an accounting one.

So the rotation is now `scheduler_rotate(regs, bill)`, with
`scheduler_tick()` passing 1 and `scheduler_yield()` passing 0. That
makes accounting **sampled**: whoever is current when the timer lands
pays for the whole tick. The known bias is that a process yielding
constantly is undercharged, and it is the honest direction to be wrong
in -- the sum can no longer exceed 100%, where before every polling
process independently claimed all of it. Measured after: a CPU-bound
`spin_test` reads ~50% (the WM's kernel context takes the rest) while
timer-paced clients read 0%, so the column discriminates. The upgrade,
if precision is ever wanted, is a TSC delta per switch; it is in
`docs/roadmap/roadmap.md` rather than built.

**The test lesson is the reusable part.** The obvious assertion --
billed must not EXCEED elapsed -- does not catch this, and the positive
control is what proved it: the bug produces `billed == elapsed`
exactly, so a `>` comparison stayed green against a kernel that was
actively wrong. The real assertion is that a process doing nothing but
yielding must be billed SUBSTANTIALLY LESS than the whole window
(`userland/tests/cputime_test.c`). Ask what value the bug actually
produces, not merely which direction it errs in.

It also cannot be driven by `usertest_run.py`: `run` is the legacy
`process_run_ring3()` path with no `procs[]` slot, so the test can find
neither itself nor any billing. `kernel/proc/cputime_test.c` spawns it
properly, the same arrangement `pipe_test` already needed.

## A wait channel is an ADDRESS, not a category

`scheduler_wake(chan, value)` releases the processes parked on one
address. A waiter names the object it is waiting for -- this pipe, this
client's event queue, this process's own slot -- and nobody else is
disturbed.

It used to be a category. `wait_reason` was a small enum
(`SCHED_WAIT_EVENT`, `SCHED_WAIT_PIPE`, ...) and a wake released
everything in it, with the header arguing the case in as many words:
"it names the EVENT that happened and every process parked on it
wakes." That is correct -- every woken process re-runs its syscall and
re-parks if it is still not ready, so a spurious wake costs a syscall
and never a wrong answer -- and it is O(waiters) per event on the two
busiest paths in the system. `win_events_push()` queues an event for ONE
pid and then woke every process blocked in `SYS_WAIT_EVENT`, so with N
windows open every keystroke and every mouse MOVE woke all N clients,
each to pop an empty queue and park again. Pipes had the same shape: a
write to one pipe woke the readers of every other.

**Why an address rather than a wait queue.** The three real designs:

- **Linux** embeds a `wait_queue_head_t` in the object (pipe, inode,
  socket) and `wake_up()` walks that object's list. It also carries
  `WQ_FLAG_EXCLUSIVE`, which exists precisely to stop thundering herds
  on `accept()`.
- **Windows NT** gives every waitable thing a dispatcher header with its
  own wait list, and `KeWaitForSingleObject` queues onto it.
- **FreeBSD** has no per-object structure at all: `tsleep(chan)` /
  `wakeup(chan)` take an arbitrary address and hash it into sleepqueues.

FreeBSD's is the shape taken, because this scheduler already walks a
fixed `procs[]` array on every wake. Per-object wakeups therefore cost
one POINTER compare where the enum cost one INT compare -- there is
nothing to allocate, nothing to initialise in each waitable object, and
nothing to tear down when one is freed. Linux's and NT's designs buy
ordering and exclusive wakeups, and neither is needed by a kernel whose waker already holds every slot in one array under one lock. Copy the
shape, not the size.

**The two rules a channel must obey**, both consequences of it being a
bare address. It must OUTLIVE the wait, so a stack address is never a
channel -- the frame is gone by the time anyone wakes it. And a channel
whose object is freed must have its waiters woken first, or they are
parked on an address that no longer means anything; the per-object wake
sites sit next to the teardown that frees them for this reason
(`pipe_close_reader()`/`pipe_close_writer()` are the worked example).

**`wait_reason` still exists, and is never matched.** It is a label, so
the `kstack` debug surface can print "pipe" instead of a pointer. Keeping
it is not the rejected "encode the fact twice" option: nothing decides a
wake from it, and it is free to be wrong without affecting behaviour.

**What made the change testable** is `scheduler_test_park()`, which
fabricates a blocked slot. The property is selectivity, and it needs two
processes blocked on different channels at one instant -- a race to
arrange with real processes. Two rules make fabricating safe, and both
were learned by getting them wrong first: hold `scheduler_preempt_disable()`
across the window (a woken fabricated slot is READY, so the scheduler
would otherwise switch to it and `iretq` through a stack local), and
RELEASE BEFORE ASSERTING (a `KTEST_ASSERT` returns from the body, so an
assertion made while a slot is fabricated leaks exactly the READY slot
the first rule exists to prevent). The first version instead refused
unless the process table was empty, which was safe and useless: the
default boot is graphical, so the one test that matters skipped on every
ordinary run.

## `FS_OP()` is a preemption guard and NOT a sleeping lock, because syscalls run with interrupts OFF

The recurring proposal is to replace `vfs.c`'s
`scheduler_preempt_disable()`/`_enable()` pair with a real mutex, so the
machine keeps running during disk I/O. `docs/roadmap/roadmap.md` carries it as
an item. It does not work, and the reason is worth writing down because
the argument for it is superficially very strong.

**`int 0x80` goes through an INTERRUPT gate** -- `idt_set_gate(128,
isr128, 0, 0xEE)`, type `0xE` -- so the CPU clears IF on entry and
interrupts are off for the whole syscall. `kernel/drivers/ata.c`'s
`wait_dma_irq()` is built around this: it polls the Bus-Master status
register rather than blocking, because `hlt` there would park forever
with not even the timer able to tick, and `sti`-then-block is the
`g_next_kernel_rsp` reentrancy bug this kernel has already been bitten
by.

Three consequences, in order of how badly they break the idea:

1. **A spin lock would HANG.** A contender inside a syscall cannot be
   preempted -- no tick -- so the holder never runs and the wait never
   ends. Not slow: deadlocked.
2. **A sleeping lock cannot live where the guard lives.** Parking a
   caller needs the syscall's saved trapframe, and no `fs_*` entry point
   takes one; this kernel blocks by descheduling and RE-RUNNING the
   syscall, not by switching kernel stacks the way Linux's
   `mutex_lock()` → `schedule()` does. Twenty-five files call the
   filesystem -- `elf.c`, `scheduler.c`, `tz.c`, `keyboard_layout.c`,
   `etc_config.c`, ATA code, KTESTs -- and most have neither a trapframe
   nor a scheduler slot.
3. **The benefit was misattributed.** "Every disk read freezes the
   machine" is true, and the guard is not what causes it: a ring-3
   syscall is already atomic because IF is 0. The guard only adds
   serialization for KERNEL-CONTEXT callers, which run with interrupts
   on and are genuinely preemptible -- and that is exactly the
   interleaving its own comment describes, the WM and an app both
   reading files. Swapping it for a lock would change nothing for the
   syscall path.

**So the real item is INTERRUPTIBLE SYSCALLS** -- a trap gate (`0xEF`)
plus retiring `g_next_kernel_rsp` as a single global -- and a sleeping
lock is a consequence of that, not an alternative to it. The guard stays
until then. Recorded because the lock is an obvious-looking change that
survives every argument except reading the gate type.

**MEASURED 2026-09-15, AND THE ORDERING NEEDS A THIRD LINK.** The trap
gate was flipped and `tools/tests/sweep/latency_under_io.py` run under KVM, two runs
a gate: the compositor's loaded `wake` goes from ~14 ms average to
**0.3-0.4 s, with a 1.2-1.4 s worst case**, and it gets a FIFTH of the
frames. The syscall stall table barely moves, so it is not a handler
getting slower -- it is the compositor not being RUN, because `FS_OP()`
still holds preemption off for the whole backend call. **The gate alone
is a regression a user would feel, not an improvement awaiting polish.**

So "the gate first, the lock after" is right about the order and wrong
about it being enough, and the reason is point 2 above rather than
anything new: **blocking here abandons the kernel stack.**
`block_common()` takes the ring-3 trapframe, stores it as
`procs[idx].kernel_rsp`, and resumes with `iretq` back to ring 3 -- so a
parked caller RE-RUNS its syscall. That is fine at a syscall entry point
and impossible for a mutex deep inside `tfs3`'s block walk, whose
position lives on the kernel stack being thrown away.

**The machinery to suspend a kernel stack DOES exist now**, and that is
what changed since this entry was written: a timer tick preempting a
syscall under the trap gate saves and restores exactly that
(`isr_context_outer()`/`_defer()` beside `kernel_rsp`), which is why
ktest is clean at `0xEF`. What is missing is a VOLUNTARY door to it -- a
`schedule()` that suspends the current kernel context and resumes it
mid-call, which is what Linux's `mutex_lock()` reaches. Until that
exists a sleeping lock cannot be written, and until the lock exists the
gate costs more than it buys.

## A wake preempts only from a better level

A ring-3 driver is woken by its device and has to refill before its
buffer drains. Before this, `scheduler_wake_n()` only marked it READY,
and it ran when the rotation reached it. With four busy processes at a
10 ms slice, that meant waiting 40 ms against a 20 ms USB audio buffer.
Measured on the ASUS with a Sound BlasterX G6: the driver ran dry
**exactly every 40 ms** while a few telnet sessions were busy, and was
clean while they were idle. The in-kernel driver played the same file
clean through the same disturbance, because it refills inside its
interrupt handler.

**What real systems do.** Linux marks the woken task (`check_preempt_curr`
setting `TIF_NEED_RESCHED`) and switches on the way out of the interrupt
or syscall. PipeWire's data thread runs `SCHED_FIFO` so that it wins that
check. Windows boosts a thread whose wait completes and gives audio
threads a priority band through MMCSS. Both have **wake preemption plus
a better level**, and neither works without the other: preemption alone
only reorders equals, and a better level alone still waits for the tick.

**What SaunaOS does.** `scheduler_wake_n()` raises a flag when the woken
process's level is strictly better than the running one's.
`scheduler_trap_exit()`, at the bottom of `isr_dispatch_body()`, rotates
when that flag is set. It uses the same rotation and the same refusals
(`g_preempt_depth`, the legacy loader) as `scheduler_tick()`, which
already rotates from an interrupt, so it adds no new place a switch can
happen. `snddrv` asked for nice -10 then; since 2026-10-10 its service
runs it `SCHED_FIFO` ("Two scheduling classes", below). Strictly better
only: a wake at the same level preempting would rotate the CPU on every
interrupt.

**The preempted process has to run first when its level comes back**,
Windows' rule for a preempted thread. Without it the round-robin
restarted just past the driver's slot on every wake, 250 times a second,
so the slots after the driver's always won and one scanned late
(soundd, as pid 9 behind a driver at pid 15) went **762 ms** without a
turn -- half-second dropouts with the driver reporting 0 dry; the same
build with soundd at pid 15 gave 33 ms. A per-level head
(`g_preempted[]`) did this until 2026-09-26; it is now a consequence of
"Within a level, whoever has run least runs next", since a preempted
process has run less than whoever kept going.

**This explains the older measurement** that raising `snddrv`'s priority
"starved the fillers" (docs/decisions/workflow.md, "Audio is judged by
RECORDING it"). A driver at a better level cut in on every wake and reset
the rotation each time, with or without preemption. The 2026-09-21 wedge
at -10 is NOT explained; it did not recur in about ten runs at -10 on the
ASUS and in QEMU. And **priority is still strict with no ageing**: a
process at a better level that spins takes the machine -- true of the
realtime class today, which is why it has a watchdog and a throttle
("Two scheduling classes", below).

Measured 2026-09-23 on the ASUS, same script each time (an MP3 with a
disturbance 20 s in), `--prio 0` against the new default: full speed
227 dry against 0; high speed 161-216 against 0 over three pairs; kernel
underruns 0 with the fix. By ear: the first of each pair crackled and
stuttered, and the fixed one was clean at both speeds.

## A disk wait sleeps, and the three things that made it pay

`ata.c`'s DMA and cache-flush waits park the caller on IRQ14 instead of
polling with interrupts off (2026-09-23), which is stage 2 of
`docs/design/blocking-design.md`. The obvious version -- swap the poll for
`scheduler_block_kernel()` and stop -- made the compositor WORSE:
0.6-1.7 s frames under a disk benchmark, against 5-22 ms before. Each
of these is why it now pays, and each is the obvious thing done
differently:

**An unlock hands the lock to a parked waiter rather than dropping it.**
Dropped, a releaser still running and about to make its next file call
can re-take it before the woken waiter is scheduled, and a waiter can
lose that race indefinitely -- the starvation Linux's mutex handoff
(4.10) exists for. `kmutex_unlock()` names the owner itself
(`scheduler_wake_one()`, best priority first) and the waiter claims it
on resume. Measured honestly: the probes after it showed every WM wait
was ONE holder operation (~17 ms), which is what handoff guarantees; how
much worse it was without handoff was not measured separately.

**A context woken MID-CALL cuts in within its level -- while it has run
less than what it would preempt.** An IRQ wake only made the waiter
READY, so every DMA completion cost it up to a whole slice behind a busy
peer -- and it was usually holding the filesystem lock the whole time,
so everybody behind it waited too. CFS's wakeup preemption, and 4.4BSD's
PRIBIO for the same reason. Never across classes, so the realtime audio
driver still wins. This is the one exception to "a wake preempts only from
a better level" above. It was UNCONDITIONAL until 2026-09-26 (a
`g_wake_next` naming the next process), which is the half of CFS's rule
that was copied without the other half; see the next-but-one entry.

**The cache FLUSH sleeps as well as the DMA.** Probed per syscall, the
DMA waits totalled 1-2 ms per hundred commands; the stalls were CACHE
FLUSH (0xE7), a host fsync under QEMU, 25-225 ms polled with interrupts
off. It completes with the same IRQ14 and the bus-master IRQ bit reports
it the same way, so it takes the same wait. The obvious reading of
"make the disk wait sleep" was the DMA alone, and the DMA was never
where the time was.

What it did NOT fix is the convoy behind one global lock: a caller of
the filesystem still waits one holder operation per call, which is why
the compositor's config reads came off its frame path (next entry) and
why `docs/design/fslock-design.md` exists.

## Within a level, whoever has run least runs next

Each process carries a `vruntime`, the CPU it has consumed as the picker
counts it, and so does the kernel context. `find_next_runnable()` keeps
the strict levels and, within the best one, runs the lowest `vruntime`;
the old rotation order only breaks ties. A wake at the same level may
cut in only when the woken context is behind what runs by more than
`WAKE_GRAN_NS`. That is CFS's rule (EEVDF's since 6.6), minus weights,
because the levels already are the weights here. (Since 2026-10-10 the
"level" is the fair class, and nice IS a weight on `vruntime` -- "Two
scheduling classes", below.)

**What it replaced was two tie-breaks with no bound between them.** A
context woken MID-CALL ran next (`g_wake_next`), and a context a wake
preempted resumed first (`g_preempted[]`). Each was measured to fix a
real starvation (the entries above). Together, a thread doing
back-to-back synchronous disk I/O and the kernel context handed the CPU
to each other on every IRQ, and the ordinary scan that would reach
everyone else never ran. Caught on a live guest through QEMU's gdbstub
(2026-09-26): 15 minutes into a 20-second `fsrace_test`, EVERY other
process was READY with its CPU time frozen -- the test's main thread,
toywm, init, the daemons -- and the debug console was dead, because the
kernel context serves it. `fsrace_test` alone failed 7 runs in 10 on
`2daae758`; with this, 0 in 10. The desktop saw the same thing in
milder form: under `diskbench`, `latency_under_io.py` measured the
compositor's `wake` at 22.9 ms average and 378 ms worst before, and
0.04 ms and 0.37 ms after (KVM, one run each).

**Both old behaviours fall out of the one rule**, which is why they are
gone rather than bounded: a preempted process has run less than the one
that kept going, and a disk waiter that sleeps most of the time has run
less than a busy peer -- until it has not, which is exactly when it
should stop cutting in.

**Four details that are the difference between this and a starvation
of its own:**
- **A wake PLACES the woken context** no further back than one slice
  behind the pack's floor (`vr_place()`, CFS's `place_entity()`). A
  process asleep for an hour is otherwise owed an hour.
- **The kernel context's idle halt is not running**
  (`scheduler_idle_halt()` bills around it). Linux's idle task is not a
  CFS entity at all; here the kernel context also runs the shell and
  the debug console, so it has to compete, but only for what it
  actually used.
- **A new process starts at the floor**, not at 0, or every spawn would
  be owed the whole uptime.
- **`SYS_YIELD` goes to the back**: the yielder's `vruntime` is raised
  to the most any peer at its level has run, CFS's old compat-yield.
  Without it a process that only yields has run nothing and is handed
  straight back the CPU it gave up -- `cputime_test` caught exactly
  that, billing 50% of a window to a pure yield loop.

**And one bug it exposed rather than caused.** `scheduler_kill()`
deferred a kill for a context BLOCKED mid-call (the D state) but tore
down one that had been WOKEN mid-call and not yet resumed -- READY, still
inside its kernel frames, possibly holding the mount lock. Under the old
rules that window was a few instructions, because a mid-call wake always
ran next; under this one it is up to a slice, and the desktop killing
its screensaver landed in it: the root mount's lock owned by a pid that
no longer existed, and every file call in the machine waiting on it. The
kill now defers on `parked_in_kernel` whatever the state.

**Not done, deliberately:** no weights within a level (nice values are
levels here, strict, and ageing across them is still absent -- a
better-level spinner still takes the machine; both changed with "Two
scheduling classes", below); and the same-level
cut-in stays limited to MID-CALL wakes, as before, rather than every
wake as in CFS, so ordinary interrupts still do not rotate the CPU.

## The other cores start at every boot, one at a time, and park until the scheduler can use them

SMP stage 3 (2026-11-19, `docs/design/smp-design.md`): every core the MADT
marks enabled is started with INIT-SIPI-SIPI through a trampoline below
1 MiB, given its own GDT, TSS and stacks in a `struct cpu`, made to
replay the BSP's CR0, CR4, EFER, SYSCALL MSRs, PAT and MTRRs, and
parked in `cli; hlt`. The scheduler still runs on the BSP alone.

**On by default, with `nosmp` and `maxcpus=N`**, Linux's words, rather
than an opt-in flag until a hardware soak (the `syscall_irq` precedent).
A parked core runs nothing, so the only new risk is the start-up itself,
and a core that does not call in within a second is sent back to INIT
and the boot carries on. Linux has started every core by default since
2.0.

**One core at a time**, as Linux did before 6.5's parallel bring-up: the
trampoline's data page then holds one core's stack, and no core has to
find its own by APIC id. It costs about 1 ms for three cores under TCG.
The 10 ms INIT wait is skipped on Intel family 6+ and AMD family 0Fh+,
as Linux's `smp_quirk_init_udelay()` does.

**`swapgs` on every entry from this stage, not stage 5**, so the
per-CPU pointer is exercised by every syscall on one core before any
second core runs code on it. The entry rule is Linux's: the saved CS
decides on an ordinary entry, and NMI, #DB, #BP, #DF and #MC take a
paranoid entry that reads GS.base -- possible because ring 3's GS.base
is always 0 here (`docs/conventions/kernel.md`).

**The kernel debugger's NMI roundup waits for stage 5.** A parked core
executes nothing while the debugger clears CR0.WP and writes a
breakpoint, so stopping it buys nothing yet; it lands with the stage
that runs code there (`docs/design/kdebug-design.md`).

**The memory types are copied once, at bring-up.** A write-combining
change after that reached the BSP alone -- harmless while the others
touch no memory; stage 4 replays it on every core through the call IPI.

## The kernel lock belongs to a core, and its depth travels with the context

SMP stage 4 (2026-11-19, `docs/design/smp-design.md`): one big kernel lock
(`kernel/proc/bkl.c`) taken on every entry, a ticket spinlock under it,
and a call IPI to hand a parked core work.

**Owned by a CORE and recursive, Linux 2.0's `kernel_flag`, not by a
task.** An interrupt landing on the holding core nests instead of
deadlocking; a task-owned lock would make every interrupt handler a
second owner to reconcile. The depth lives in `struct cpu`.

**The depth is saved and loaded at every switch, as `isr_depth` and the
preemption depth already were**, and the core keeps the lock across
the switch. So no sleeping path drops it by hand -- the obvious reading
of "drop the BKL across a sleep", and a site-by-site change to every
park, wake and `kmutex` wait. A sleeping context simply holds nothing,
and whoever resumes it is already in the kernel. The consequence, and
the reason the shape is safe: the lock reaches another core only where,
on one core, another context could already run. Kernel code that
survives preemption on one core survives the BKL on many, so the 73
preemption-guard and 93 `irq_save()` sections are not converted.

**Every entry from ring 3 takes it; from ring 0 the paranoid vectors do
not.** An NMI inside `take()` on the holding core would wait behind its
own ticket. Linux's rule, that NMI handlers touch nothing shared,
covers them, and stage 5's debugger roundup stops the other cores.

**Work reaches a parked core by a call IPI, not an NMI.** The NMI would
have woken a `cli; hlt` core without changing the park loop, but it
cannot be masked and shares the vector with the watchdog and perf. A
fixed vector (0xFB, Linux's `CALL_FUNCTION_VECTOR`) and `sti; hlt` give
stage 6's shootdown its mechanism already.

**A spinlock that spins past a second logs once and keeps spinning**
rather than panicking: a slow TCG holder is legitimate, and the line
names the holder's core and site. A recursive acquire is certain and
panics.

## The TLB shootdown came before the per-core scheduler, and each core records its own CR3

*Decided 2026-11-19 (SMP stage 6), the maintainer's pick of the order.*

**Stage 6 was built before stage 5, unflagged.** The design said the two
ship together, because per-core scheduling without a shootdown lets two
threads of one program free a frame another core still maps. Built
first, the shootdown is safe on every boot: every AP is parked on the
kernel's CR3, so a user change has no target and costs one pass over
the cores, while a kernel-map change reaches them through the real
IPI. Stage 5 then lands on a mechanism already proven, and the
`smp=run` flag never runs without it.

**The set of cores holding a space is kept per core (`struct
cpu->cr3`), not per space.** Linux's `mm_cpumask` is a bitmap in every
`mm_struct`; here it would be a per-space allocation sized to the core
count, set and cleared at every switch. The transposed form is one
word each core writes when it loads CR3, and choosing targets is one
pass over the cores, which a whole-space flush does anyway. A core
idling on the kernel context keeps the last CR3 it loaded (lazy TLB),
so it stays a target, and teardown moves it off first (Linux's
`leave_mm()`).

**The sender holds the kernel lock, and a spinning core answers.** One
mailbox per core is then enough. The sender waits with interrupts off,
and a core queued for the kernel lock has interrupts off too, so it
could take neither the IPI nor the lock. Linux 2.0 met the same thing
in `lock_kernel()`'s loop, which checked `smp_invalidate_needed`; here
every ticket-lock spin calls `tlb_service()`.

**The target reloads CR3, and that is the whole TLB**: no page is
mapped global. Per-page ranges (`invlpg` on the target, Linux's
`flush_tlb_func()` ceiling) wait for a measurement that shows the
refill costing anything.

## Processes on every core come behind `smp=run`, with what runs kept per core and the per-context globals left global

*Decided 2026-11-19 (SMP stage 5); the flag, its default and the split of
work were the maintainer's picks before building. The default flipped to
`smp=run` on 2026-11-20, after the soak the pick asked for (KVM, then
the ASUS) found and fixed three bugs; `smp=park` stays as the way back.*

**A long call yields the kernel lock by being preempted, never by
dropping it in place** (2026-11-20, after the flip). fsck's whole-volume
check, one call on an AP, held the lock past a second under load: a call
that had parked once ran the rest of itself with interrupts off, so it
never ticked. Restoring the flag on resume (Linux's `schedule()` leaves
it as it found it) brought the ticks back, and an AP's tick that finds
the lock contended under a call now switches to its idle context, whose
interrupt exit releases the lock -- Linux's `cond_resched()`, which is
`schedule()`. Releasing the lock at the tick WITHOUT a switch was tried
and panicked (a GP fault on the boot core's kernel stack): the other core
ran with per-context state the interrupted call still owned. Turning the
flag back on exposed the real bug it had been hiding: `shoot()` and
`smp_call()` read "which core am I" before turning interrupts off, so a
call moved by a preemption targeted its own new core and waited for
itself; the 1 s timeout then marked that core wedged, which removed it
from later shootdowns while it ran processes and halted it at its next
page fault. Decisions on the core's identity are made with interrupts
off, and a scheduling core is never written off -- Linux's CSD-lock
timeout only warns.

**What runs is three fields of `struct cpu`, reached through macros.**
`current_index`, `rotation_pos` and `g_need_resched` had 140 uses; a
rename to an accessor at each would have been the same change spread
over eight files, and Linux's `current` is the same shape -- a per-CPU
read that looks like a variable. The slice and the billing start went
with them, and an AP's idle context lives beside them.

**Each of the three is ONE `%gs`-relative load or store** (fixed
2026-11-20). The first version read `sched_here()->sched_cur`: fetch
this core's `struct cpu`, then the field. The kernel is preemptible and
the kernel lock travels with a process, so a thread could be preempted
between the two steps, resume on another core and read the core it
left -- another process's pid. `kmutex_lock()` then did not recognise
the lock it owned, parked on it, and the machine wedged behind it
(`listrace_test` under KVM, 4 cores, within two runs). Linux reads
`current` the same way, one instruction, for this reason. Wrapping each
read in `irq_save()` would also be correct, and costs a flags
round-trip at 140 sites for nothing the single load does not already
give.

**The per-context globals stayed global.** `g_isr_depth` and the
preemption depth describe the context in the kernel, and only the
kernel-lock holder is in the kernel. Each is 0 whenever the lock is free
-- the lock is released only on the way to ring 3 or into an idle halt
-- so the next holder finds them as an entry from ring 3 should. Making
them per core would have meant reconciling two copies at every switch
for no reader that could see a difference.

**A thread running on another core is treated as one parked mid-call.**
The kernel already had the shape for a thread it may not free where it
stands -- a pending SIGKILL, the death deferred until the thread leaves
on its own -- so group exit and kill reuse it, and exec, which has no
deferred form, waits (Linux's `de_thread()`). The cost is that a kill
returns before the death more often, which callers already had to
allow for.

**The BSP's kernel context lets queued cores in at a preemptible tick.**
It holds the kernel lock whenever it runs, which on one core is fine --
a tick preempts it -- but with the other process on another core a
busy-waiting kernel context starved it for good. Releasing the lock
where a preemption could have happened is the same event bkl.h's
argument already allows, so no kernel-context code needed changing.

**An AP's tick is one-shot.** Periodic was the first version and the
simpler one; three cores' periodic LAPIC timers hung QEMU's TCG main
loop (every vCPU starved, the guest frozen at boot), and Linux's
per-CPU ticks are one-shot clockevents anyway.

## Syscalls skip the kernel lock by a flag on their row, and the clock is a latched page every process shares

Picked 2026-11-21 (`docs/design/smp-design.md`, stage 7; `kernel/proc/syscall.c`'s
`syscall_try_lockless()`, `abi/clock_abi.h`).

**A flag on the row, not the lock pushed down into every handler.**
Linux 2.2 to 2.6 moved `lock_kernel()` from the entry into each handler
that still needed it, until 2.6.39 removed the last; FreeBSD 5 to 7 kept
Giant at the entry and let a `sysent` row marked `SYF_MPSAFE` skip it.
Pushing down touches all of the table at once; the flag is opt-in per
row, so each row that goes lock-free is a change on its own with its own
proof, and the table says which rows they are. The fast path DECLINES
whenever the locked path has work around the call (strace on anywhere, a
sandboxed process, a signal, a re-issue, a reschedule) rather than doing
that work lock-free, so nothing at entry or exit had to change. A
sandboxed process declines because its `struct sandbox` is swapped by a
sibling's pledge and freed under the lock: only the pointer may be looked
at without it.

**A flagged handler runs with interrupts off and may not sleep.** The
first five take nanoseconds. Interrupts on would let a tick take the
kernel lock inside a lock-free context and switch away, which the
lock's depth rules were never written for; that is for when a longer
call earns it.

**The clock is a latch, not a seqlock and not a spinlock.** Every read
used to fold its delta into one global total: a write per read, safe
only under the kernel lock. A spinlock around that would have made every
clock read on every core queue on one cache line. A seqlock lets readers
write nothing, but a reader that interrupts the writer on its own core
(the tick, an NMI) spins forever on an odd count. The latch keeps two
copies (Linux's `raw_write_seqcount_latch()`), so a reader always has a
whole one and only retries. Its remainder below a nanosecond is kept,
since truncating each retake would lose time, and a reader just before a
retake could see a later time than one just after it.

**One frame at a fixed address, behind a PML4 slot every address space
shares.** Linux maps its vDSO data page per process at exec and says where
in the auxiliary vector; this kernel passes an auxv only to dynamic
programs. Sharing a PML4 slot the way entry 0 is shared costs no page
table per process and nothing at fork or exec. The free, fork and audit
walks skip the slot as they skip entry 0 and KASAN's. A fixed address is
NT's `KUSER_SHARED_DATA` shape and gives nothing away: the page holds
only the clock. Ring 3 still ASKS where it is (`SYS_CLOCK_PAGE`) rather
than assuming, because a rescue boot runs the previous kernel under the
current `/bin`, and a program reading a page that kernel never mapped
would fault, where the ask gets `-ENOSYS` and falls back to the syscall.

## The run queue has one lock beside the kernel lock, and a lock-free switch enters only a context that holds none of it

Picked 2026-11-21 (`docs/design/smp-design.md`, stage 7;
`kernel/proc/scheduler.c`'s `sched_lock()` and
`scheduler_ap_event_lockless()`).

**One global lock, not a run queue per core.** Linux's `rq->lock` and
FreeBSD ULE's `tdq` are the end state, and each brings load balancing,
migration and affinity with it -- three problems this system does not
have while one global queue serves four cores. FreeBSD 5 to 7 split
Giant first into one `sched_lock` beside it, and NT kept one dispatcher
lock until Windows 7; that is the step this is. It is RECURSIVE per
core, as FreeBSD's was, so the wakes and signals that a kill or an exit
already makes nest instead of deadlocking, and it comes AFTER the
kernel lock: a lock-free path that finds it needs the kernel lock
declines rather than waiting for it holding the run queue.

**Only an AP, only a context in ring 3 or the idle loop.** The boot core
takes every device interrupt and runs the kernel context, its clock
event wakes sleepers and feeds the watchdog, and all of that is the
kernel lock's. An AP's event has none of it. A process inside a call
holds the kernel lock already, and an RT one keeps its guards on the
ordinary path. "Nothing to do" -- idle with nothing ready, or a slice
not over -- is decided with no lock at all, as Linux's idle loop reads
`need_resched`: a wake after the read kicks the core, under the lock.
Most of an idle AP's events were exactly that (KVM, four vCPUs: 3655 of
the kernel lock's 6282 takes in five idle seconds).

**A lock-free switch goes only INTO a context saved by this path**
(kernel-lock depth 0), or this core's idle loop saved by it; anything
else declines to the ordinary path. The obvious completion -- switch in
anyway and take the kernel lock at the end of the switch, after the run
queue lock is let go -- was built and measured: every AP event then went
lock-free (from about 38% with spinners and the boot core sharing them),
and the KTEST suite panicked 2 runs in 2 (`bkl: return to ring 3 still
holding it`, then a jump to 0 on an AP), 0 in 2 without it. That switch
waits for the kernel lock ON THE OUTGOING CONTEXT'S STACK, milliseconds
rather than instructions, with the incoming one already published
RUNNING; which reader that breaks was not established. The roadmap keeps
it as its own item, to come back to with a widened window and a test.

**The shootdown is ordered against a switch by fences now, not the
lock.** A sender used to know no core was switching while it read each
core's recorded CR3, because both held the kernel lock. A lock-free
switch records the new CR3 before loading it and keeps the old one in a
second word until the load is done; the sender fences before reading
both (Linux's `switch_mm()` against its flush). Neither half alone is
enough: without the record first, a sender can miss a core that already
walks the tables it changed.

## The descriptor tables each have a lock beside one pool lock, and a lock-free `lseek` moves the position without taking its mutex

Picked 2026-11-22 (`docs/design/smp-design.md`, stage 7;
`kernel/proc/syscall_fd.c`, `fd_seek_lockless()`).

**A lock per descriptor table, not one for all of them.** Linux's
`file_lock` lives in each process's `files_struct`; one global lock was
built first here, as the smaller change, and measured wrong: four
processes seeking at once on KVM's four vCPUs waited on 99.9% of its
takes, 780-805 ns a seek against 87 for one process alone. With the
table's own lock it is 118-134 ns. The description POOL keeps a global
lock -- a description can be named from several processes' tables, and
a claim scans the whole pool -- taken before a table's when both are
needed. Anything that does not claim or count references never touches
it.

**The lock-free path holds no reference.** It holds its table's lock
from the lookup to the move instead: a descriptor's reference is dropped
only after a write under that lock, so a held table lock pins what a slot
names. A reference would cost two more pool-lock takes a call, and its
last drop could have to run a `release()` that sleeps.

**The position moves under the mutex's own spinlock, while the mutex is
free** (`kmutex_unheld_begin()`), not by taking the mutex. A take would
mean an unlock, and an unlock with a waiter wakes it through
`scheduler_wake_one()`, which still scans the process table under the
kernel lock. While the spinlock is held nobody can take the mutex, so a
reader or writer mid-call (which holds it) makes the seek decline to the
locked path instead -- as `SEEK_END` does, since a file's size is the
filesystem's, behind a sleeping lock.

**A row's handler says when it needs the lock after all**
(`SYSCALL_DECLINE`), rather than the table carrying a second, try-first
handler: the decision needs what the handler has just looked up, and one
function keeps the two paths' answers from drifting.

## A pipe is read and written without the kernel lock, and a lock-free park takes that lock first when the context it switches into holds it

Picked 2026-11-22 (`docs/design/smp-design.md`, stage 7; `kernel/proc/pipe.c`,
`kernel/proc/syscall_fd.c`'s `rw_lockless()`,
`scheduler_block_current_lockless()`).

**A spinlock per pipe, not a sleeping mutex.** Linux's `pipe->mutex`
sleeps; FreeBSD's pipe mutex spins. A pipe's buffer is 4 KiB and the
work under its lock is a copy of at most that, and a sleeping lock would
need a lock-free handler that can sleep MID-call -- the harder half of
this stage, which ramfs needs anyway and pipes do not: a pipe parks at
its syscall's ENTRY and ring 3 asks again on `SYS_RETRY`. The waiter
ARMS on the pipe's channel under the pipe's lock and the waker wakes
after letting it go; both scans of a wake, and a park's last test, are
under the scheduler lock, so a wake with no kernel lock on either side
finds the arm or the BLOCKED process.

**A lock-free park takes the kernel lock FIRST when the context it would
switch into holds it**, on its own stack, before anything is picked or
marked, then picks again and switches; the parker is saved at depth 0
and `bkl_load_depth()` hands the lock to the incoming context. The first
build declined instead -- the rule a lock-free scheduler event keeps --
and never parked once in 32768 tries on KVM's four vCPUs: every context a
locked park saves, and every AP's idle loop, is at depth 1, so declining
kept it that way. Taking it first, 29760 of 32768 parks went lock-free
and 56 needed the lock. This is NOT the shape that panicked the KTEST
suite (the entry above): that one took the lock at the switch's END,
waiting on the outgoing stack with the incoming context already
RUNNING. Here the wait comes before any of it, kernel lock before
scheduler lock, the order every other path keeps.

**The user copy never faults, and its safety is the interrupts-off
window, not a lock** (x86 Linux's `get_user_pages_fast()`): a frame of a
running address space is freed only after a TLB shootdown that every
core with that space loaded has answered, and this core answers nothing
with interrupts off. A spinlock's wait answers IPIs, so no lock may be
taken between the range check and the copy -- a read checks the
destination and copies out under the pipe's lock, before a byte would
otherwise be lost to a decline. The address space's mutex could not do
the job: window surfaces, sound and shm unmap pages without it.

**A last reference is put under the kernel lock.** A sibling's `close`
during the call leaves this one holding the description's last
reference, and its `release()` (a pipe end's wake, a file's settle) is
written for the kernel lock; the lock-free path takes it for that put
alone, as Linux defers a final `fput()` out of atomic context.

## A ramfs file's read and write trylock every sleeping lock and decline when one is busy, and the mount table is read inside a sequence count

Picked 2026-11-22 (`docs/design/smp-design.md`, stage 7; `kernel/fs/fs_syscalls.c`'s
`file_fd_read_lockless()`/`file_fd_write_lockless()`, `kernel/fs/vfs.c`'s
`fs_read_range_lockless()`/`fs_write_range_lockless()`,
`mount_resolve_lockless()`).

**A busy kmutex is TRYLOCKED, and the call declines to the locked path**
-- Linux's RCU path walk handing over to ref-walk (`-ECHILD`) -- rather
than sleeping for it. A file's read and write wait mid-call on two
kmutexes, the description's position lock and the mount's, and the
obvious first shape was to take the kernel lock for that sleep, as the
lock-free park takes it for a switch. Both locks are taken before
anything changes, so a decline costs only the attempt, and it needs no
mid-call park at depth 0 -- a third kind of saved context the scheduler
would have to learn, and the shape a disk filesystem (tfs3 sleeps in its
disk waits) will need when its turn comes. Measured: 4999 of
`lockless_rw_test`'s 5000 `/tmp` reads on KVM's four vCPUs went lock-free,
and under three copies of `syscall_bench` 2.05 M reads did while 15 k,
of every kind of descriptor, took the kernel lock.

**Nothing declines once the backend has written.** A failed ramfs write
may be partial (out of budget mid-way), and the locked path running it
again would append it twice; such a write is answered `-EIO`, as the
locked path answers it. So an `fs_ops.mpsafe` backend promises never to
ask `FS_OP()` to re-run an op, and the write's every decline -- a
read-only mount, a mount with a device to settle, a path the image cache
may hold, the cache simulator on, the backend's own veto of a write whose
cost is not bounded by its length (`fs_ops.lockless_write_ok`: ramfs's
chunk table growing past 128 KiB, a doubling that copies and zeroes all
of it with interrupts off) -- comes before it.

**The mount table is walked inside a sequence count** (Linux's
`mount_lock` seqlock): a slot's writer, who holds the kernel lock, bumps
it around `record()`, `slot_clear()` and a gone disk's flags, and a
lock-free resolve declines on an odd or moved count. The table was
already built for locked readers with no lock (published `used` last,
replaced never reallocated), but `slot_clear()`'s memset gives no order a
reader could rely on, and what the kernel lock had been doing was keep
that memset and a walk apart. A spinlock over the table was the other
choice; it puts every core's file call on one lock, which is what the
first lock-free `lseek` measured wrong.

**An fswatch note is owed, and sent under the kernel lock.** A write a
watch covers must reach the compositor, through the window server's
broadcast, which is the kernel lock's; the lock-free write checks for a
watch without writing anything (`fswatch_watching()`) and takes the lock
for the note alone (`fs_note_watchers()`), as a last put takes it for a
release.

## A disk file's cached read takes its mount's lock shared and reads only from memory, declining on a miss

Picked 2026-11-30 (`docs/design/smp-design.md`, stage 7; `kernel/fs/vfs.c`'s
`read_nowait()`, `kernel/fs/mount.c`'s `mount_read_trylock()`,
`kernel/fs/tfs3.c`'s `tfs3_read_range_nowait()`, `fs_ops.read_range_nowait`).

**A read that would block declines instead of sleeping** -- Linux's
`IOCB_NOWAIT` (`RWF_NOWAIT`, io_uring's inline try), which returns
`-EAGAIN` rather than wait and lets a path that may sleep run it. A disk
filesystem sleeps in its disk waits, and a lock-free call cannot: its
sleep needs the kernel lock, and a real mid-call park without it (FreeBSD's
Giant removal, the block layer and every driver off the lock) is several
changes away. Served from the disk cache, a tfs3 read never waits, so a
miss in the cache, an inode a writer holds, or more device reads than a
bound (`T3_NOWAIT_READS`) answers -1 and the locked path reads.

**The mount's lock is taken SHARED for it** (FreeBSD's shared vnode lock;
Linux takes no filesystem lock for a cached read at all). The first build
trylocked the lock exclusive, as ramfs's lock-free read does: one reader
was 22-34% faster, but with four readers on one volume 3.23 M of 3.5 M
lock-free tries failed the trylock and fell into a convoy on it -- a
contended `kmutex` hands the lock to a SLEEPING waiter, so it stays held
across a wakeup and more trylocks fail. A reader count beside the mutex,
taken only while the mutex is free and drained by every exclusive take,
lets readers on every core in at once. **So a nowait read writes nothing
of the volume's**: its scratch is per core (`struct cpu`'s `fs_nowait`),
it inserts into none of the path, name, inode and table caches, and it
records no inode hold -- it only checks that no writer holds one.

**The locked `fs_read_range()` tries the shared read first**, up to the
lock-free read's 64 KiB. Without it, every read that declined took the
lock exclusive and shut the shared readers out: 38% of four readers'
calls kept declining. With it the kernel lock went from 80% held to under
1% under four cached readers.

**A shared holder runs with interrupts off from the count to its release,
and `mount_read_trylock()` refuses otherwise.** Built first with the
locked path calling it with interrupts on, a reader was switched out
while counted, and an exclusive taker drained for it holding the kernel
lock -- which the reader needed to run again: a hard lockup, within
four runs of a four-reader load under KVM, both times it was tried.

The alternatives: an adaptive spin on the exclusive lock (Linux's mutex
optimistic spinning) stops the convoy but still runs one reader per
volume at a time; a seqcount over tfs3's state with retries (Linux's
RCU-walk) needs every cache write to bump it.
