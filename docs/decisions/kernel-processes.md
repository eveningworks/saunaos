# Decisions: Kernel: processes, signals, init and users

The process model, spawn/fork/exec, threads, signals, init and services, sandboxes and accounts.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## cpu_ns is a total, not a percentage

`struct proc_info.cpu_ns` (`kernel/include/abi/proc_info.h`) reports the
cumulative time a process has been the running one for. It does not
report a percentage, and the kernel deliberately does not compute one.

(It was `cpu_ticks`, a count of timer interrupts, until 2026-08-17. The
"total, not a percentage" argument below is unchanged by that; what
changed is that a total of TICKS is not a duration, which is a separate
entry -- see the clocksource one.)

A percentage is a difference between two samples divided by the time
between them, and only the consumer knows how far apart its samples
are. Reporting a percentage would bake the kernel's chosen interval into
the ABI, and any reader refreshing at a different rate would then be
reading a number that means something other than what it says. Linux
makes the same call with `/proc/stat`, which reports totals and leaves
the arithmetic to `top`.

The consequence is that a consumer needs a common clock for the
denominator, which is what `SYS_MONOTONIC_NS` is for -- the SAME
clocksource the scheduler bills against. Dividing a `cpu_ns` delta by a
delta of anything else (the RTC, say, or `SYS_TICKS`) gives a ratio of
two unrelated clocks that happens to look like a percentage.

## SYS_KILL is unprivileged, and killing the WM is the point

**Superseded in part 2026-11-24** by stage B of `docs/design/users-design.md`:
the user model this entry waited for exists, and `SYS_KILL` now follows
Linux's rule (root, or the target's real uid is the caller's). The WM's
own kill is unchanged -- it runs as `user` and so do the clients it
force-quits; an elevated (root) window is ended through privd. What
follows is the reasoning as it stood.

Any process may kill any other, including the window manager once it is
a ring-3 process. There is no permission check, and that is a decision
rather than an omission.

There is nothing to hang a check on. This kernel has no user model, no
capability system and no process groups, so a permission test would have
to invent the very concept it claims to enforce -- and a check that
always passes is worse than no check, because it reads as protection.
The header says so plainly and names `SYS_KILL` as the first syscall a
future privilege model has to gate.

Protecting the window manager specifically was considered and rejected
for a sharper reason: Milestone 41 stage 4's stated exit criterion is
that **killing the WM process must not panic the kernel**. Being able to
do it from Task Manager is a way to exercise the property the milestone
exists to establish, not a hole in it.

The polite counterpart is `WIN_REQ_CLOSE_PID`, which asks the target's
window to close and can be refused -- it runs the same
`wm_request_close()` the X button and Alt+F4 use, so there is no fourth
close path with its own rules. Windows draws the same line between End
Task and End Process.

## Floating point is ring-3 only, and eager -- the same call Linux and Windows made

Asked whether SSE/SSE2/FPU could be enabled, and whether to do it
kernel-wide "if Linux and Windows have it kernel-wide." They don't.
Linux compiles its own kernel with `-mno-sse -mno-sse2 -mno-mmx
-mno-80387` (the same flags this project's `CFLAGS` already carried) and
makes kernel-side SIMD an explicitly bracketed
`kernel_fpu_begin()`/`kernel_fpu_end()` region used by a handful of
subsystems (AES-NI, RAID6); Windows requires
`KeSaveExtendedProcessorState()`/`KeRestoreExtendedProcessorState()`
around any kernel-mode FP. So here: `userland/`'s ring-3 ELFs are built
without those flags and get real hardware `double`/`float`, while
`kernel/` and `apps/` keep them.

The reason it's the right split rather than merely the conservative one:
with SSE enabled, GCC emits XMM registers in ordinary code -- struct
copies and inlined `memcpy` included, not just code that mentions a
float. An interrupt can land on any instruction, so an FP-enabled kernel
needs an FXSAVE on the interrupt path itself, on every vector. Keeping
the kernel FP-free confines state movement to where the scheduler
actually swaps ring-3 processes, which already exists
(`scheduler.c`'s `switch_to()`).

Note the SaunaOS-specific wrinkle, because it's a real difference from
the systems being copied: `apps/` here is ring 0, compiled into the
kernel image. So "userland only" is narrower than it sounds -- Calculator
and the WM don't get float, only `userland/`'s ELFs do. If a GUI app
ever genuinely needs it, the answer is the `kernel_fpu_begin()` bracket,
not flipping the whole kernel.

Save/restore is **eager**, not the classic lazy `CR0.TS` + `#NM` scheme.
Lazy is what CVE-2018-3665 (Lazy FP State Restore) exploited to read
another task's registers, and Linux removed its lazy path entirely in
4.14; `FXRSTOR` costs on the order of 100 cycles against a 100 Hz tick,
so the trade isn't close. A KTEST asserts `CR0.TS` stays clear so this
can't be quietly undone.

Two things found by testing rather than reasoning, both worth knowing
before touching this code. **FXSAVE does not write all 512 bytes** --
the tail from offset 464 is "available for software" and left as-is,
which is why `fpu_init_state()` copies a full template instead of
FXSAVE-ing into each new area, and why a round-trip test has to zero its
buffers first. And **a freestanding `_start` wants `RSP % 16 == 8` at
entry, not 0**: the SysV process-entry convention describes what a real
crt0 sees, and a real crt0 realigns before calling `main`, but these
`_start`s are plain C functions GCC compiles as if a return address were
pushed. Handing one a 16-aligned RSP puts every aligned local off by
eight; it took a `#GP` in ring 3 to find that. See the git history.

## A futex is keyed on the FRAME, not on the caller's pointer

`SYS_FUTEX_WAIT`/`WAKE` sit straight on the scheduler's existing
address-keyed block -- "a blocked process waits on a channel, and a
channel is just an address" (`api/scheduler.h`) -- so the only real
decision was what address to use.

The caller's own pointer is the obvious answer and is wrong for the case
the futex exists to serve. Two processes sharing an shm page map it
wherever their own arenas happen to land, so a key built from the
pointer parks them on two unrelated channels and a wake reaches nobody.
The physical address is what they agree on, and the page walk already
computes it. Linux keys a shared futex on (inode, offset) for exactly
this; here the physical address IS that pair. The private case falls out
right at no cost, since two processes' private pages are different
frames.

A user frame's physical address cannot collide with the kernel objects
already used as channels: those live in the kernel image and the kernel
heap, whose frames are never handed to a user mapping.

**`scheduler_wake_n()` gained a count in the same change**, because a
futex's wake takes one and the reason is this scheduler's own: releasing
every waiter on a contended lock so that all but one parks again is the
thundering herd the per-object channel mechanism was built to avoid.

The compare-then-park is safe here because a syscall handler holds the
big kernel lock (`smp=run` runs processes on every core, one in the
kernel at a time), so no other core observes the word in between. That
is a property of the lock rather than of the design, and the comment
above `sys_futex_wait()` says so -- splitting the lock (SMP stage 7)
needs a real lock around the pair.

**What the tests could and could not show.** The cross-process round trip
is only testable from ring 3, and the first version of that test passed
with the kernel keying on the VIRTUAL address -- because both halves are
one binary and mapped the page at the same place, so the property under
test never reached the code. It maps a spacer first now and asserts the
two addresses differ before believing the wake. The KTEST beside
`futex_key()` covers the property directly, by mapping one frame twice
in one address space.

## The process entry ABI is SysV, and crt0 owns the stack alignment

A new process starts with the standard SysV layout on its stack --
`argc` at `(%rsp)`, then `argv[]`, a NULL, then `envp` (empty; there is
no environment yet, and no auxv, because nothing consumes one and
inventing entries nobody reads is how an ABI accumulates fiction).
`userland/libs/rt/crt0.asm` reads it and calls `main()`.

It used to arrive in RDI/RSI instead. That was SaunaOS's own convention,
fine while every `_start` was a C function taking two parameters, and a
wall for Milestone 40's "run stock musl binaries". The register path was
deleted rather than kept alongside the stack one: two live conventions
for the same thing is exactly how an ABI rots.

**The alignment inverted with that change, and the direction is
counter-intuitive.** The kernel used to hand over `RSP % 16 == 8` on
purpose. That looked wrong and wasn't: GCC compiles a plain C `_start`
like any other function -- assuming a `call` has just pushed a return
address -- and sizes its prologue from there, so a "correctly"
16-aligned RSP put every aligned stack slot off by 8.

With a hand-written entry point, the standard applies. SysV states the
rule at the CALLEE's entry (`%rsp + 8` is a multiple of 16 there), which
means `%rsp` must be **16-aligned immediately before `call main`**. The
tempting `sub rsp, 8` in crt0 -- reasoning "the old convention was 8, so
restore it" -- produces the opposite and is a real bug: `main()` is then
entered 16-aligned, GCC emits `movaps` against stack slots it believes
are aligned, and those FAULT rather than mis-store.

The failure mode is worth remembering because it disguises itself: every
GUI client took a #GP a few instructions into `main()`, while every
plain non-SSE program worked perfectly. Nothing about that symptom
points at stack alignment until you notice which binaries are affected.

See the commit that added it, `userland/libs/rt/crt0.asm`, and
`kernel/proc/elf_run.c`'s `elf_build_argv_on_stack()`.

## A legacy ring-3 process needs its own RSP0 and must not be descheduled

`process_run_ring3()` (the M8-M15 blocking path, still used by the
physical shell's `run`) runs a ring-3 process with NO `procs[]` entry.
From the scheduler's point of view that process simply IS "the kernel
context": its trapframe lands in `kernel_saved_rsp`, and there is
nowhere to record its CR3 or its RSP0.

Two consequences, both of which were live bugs the moment ring-3 GUI
clients could stay alive across a shell command, and both of which
presented as a bare `RING-3 CRASH: Page fault` **in the client** at a
syscall unrelated to the cause:

1. **It must not be switched away from.** `kernel_slot_runnable()`
   refuses to select the kernel position while one is armed -- but
   `find_next_runnable()`'s fallback returned `ROT_KERNEL` anyway when
   nothing else was runnable, which reintroduced exactly the case the
   guard existed to prevent. `scheduler_tick()` now returns early while
   `process_context_is_armed()`, so the rotation never starts.

2. **It needs its own ring-0 stack.** This path never set RSP0, and got
   away with it while a legacy process could never coexist with a
   scheduled one: RSP0 was still the boot stack. But `switch_to()`
   points RSP0 at the running process's kstack and leaves it there, so
   a later `run` took its traps onto a CLIENT's kernel stack and
   overwrote the trapframe that client was suspended on. It now uses a
   dedicated `g_legacy_kstack` (one is enough -- these calls cannot
   nest, which is what `process_context_is_armed()` guarantees).

The general lesson is worth more than either fix: an execution context
the scheduler does not own an entry for cannot be treated as
schedulable, and "the kernel context" was quietly serving as a
dumping ground for two very different things. Both are covered by a
KTEST in `kernel/proc/sched_test.c` that runs a legacy process
alongside a scheduled one; see the git history.

Since 2026-11-09 `run` no longer uses it; only a KTEST does.

## init idles with SYS_SLEEP, and the alternatives were both worse

Stage 1 of `docs/design/init-design.md` gives SaunaOS an init at pid 1 whose job
is to reap orphans. The plan said it "reaps orphans in a `waitpid(-1)`
loop and otherwise sleeps", and building it found that *there was no
otherwise*: nothing in this ABI could sleep.

`waitpid(-1)` blocks perfectly well while init has children. The problem
is the other state, which at stage 1 is nearly all of the time -- the
desktop is still started by `gui` from the kernel context, so init is
nobody's parent until some process dies leaving children behind. And
"no children at all" is a permanent -1 by design (stage 0 wrote that ABI
comment deliberately: a caller conflating it with "not yet" either spins
forever or stops reaping).

Three ways out, and the cost of each is what decided it:

- **Yield-spin.** No new mechanism, and init then runs flat out forever.
  This repo has already paid for one process reading a fake 100% CPU and
  the confusion it caused; making pid 1 permanently busy would poison
  every CPU figure in Task Manager and every measurement taken from one.
- **Let `waitpid(-1)` park with no children**, woken by any exit --
  which is what `scheduler_wake(SCHED_WAIT_CHILD, ...)` already
  broadcasts, so it is SIGCHLD in all but name and costs zero idle
  wakeups. Rejected because it contradicts the documented answer for
  every OTHER caller: a program asking "do I have children?" would hang
  instead of being told no, and the trap is invisible at the call site.
- **A real sleep.** `SYS_SLEEP` parks on a deadline and the timer tick
  releases it.

The third is what real systems have, even though none of them idles
their init this way: Linux's init blocks in `epoll_wait` and is woken by
SIGCHLD, because it has file descriptors and signals to wait on. SaunaOS
has neither, so the honest primitive is a clock. init blocks in
`waitpid(-1)` when it has children and sleeps when it does not, which is
also the shape stage 2 needs -- a restart rate limit ("N restarts in T
seconds") is a clock, not an event.

**The design points inside it.** The deadline is computed once, from
`clocksource_now_ns()`, rather than counted down per tick: a sleeper is
not running and cannot decrement anything, and a duration counted in
ticks drifts with whatever else the machine is doing. The wake is
deadline-aware and therefore separate from `scheduler_wake()`, which
releases *every* process parked on a reason -- right for "a pipe has
data", wrong for "it is 09:00". The resolution is one timer tick and a
sleep never returns EARLY, because programming a one-shot timer per
sleeper is a real tickless design this kernel does not have; promising
better precision than the clock the wake loop runs on would be a lie.
And a caller with no scheduler slot -- the legacy loader, kernel code --
gets -1 rather than an instant return, because returning 0 would say
"you slept" and a polling loop would spin on it. That is why
`/tests/sleep_test` is excluded from `usertest_run.py`, which drives
everything through `run`.

Since 2026-11-09 `run` has a slot, so that exclusion is a leftover (sleep_test is still registered SPAWNED in the table, unmoved).

## A fire-and-forget spawn is handed to init at the CALL SITE, not in the spawner

Adoption fixes orphans -- children whose parent died. It does nothing
for the other way a zombie becomes permanent: a parent that is alive and
simply never waits.

The kernel context is exactly that parent, permanently. It is not a
process, so it never dies (nothing to trigger adoption) and it can never
call `waitpid` (nothing to trigger a reap). The shell's `spawn` is
fire-and-forget by definition, so before this every `spawn` leaked a
process-table slot the moment its child exited -- silently, until the
table filled up. `tools/tests/sweep/init_test.py` caught it on its first run, as
`{2: (0, 'zombie', 'orphan_test')}` left behind after the four children
it abandoned had all been reaped correctly.

The obvious fix is to have `scheduler_spawn()` give every
kernel-context spawn a ppid of init. That is wrong, and the reason is
worth keeping: **`gui` and the KTESTs spawn and then poll the pid
themselves.** `scheduler_poll_any()` reaps any zombie whose ppid names
init, so init would race those callers for the corpse -- `gui3_main()`
would report a bogus exit code for a desktop that exited cleanly, and
`proctree_test.c`'s assertions on `scheduler_poll(parent)` would fail
intermittently.

So the choice belongs to the call site, which is the only place that
knows whether it intends to wait: `cmd_spawn()` calls
`scheduler_reparent(pid, scheduler_init_pid())` and `gui` does not.
That is what `scheduler_reparent()` was built for -- adoption as a
deliberate act rather than a policy applied to everyone.

## Init is refused by ASKING which pid it holds, not by testing `pid == 1`

`scheduler_kill()` refuses init, as Linux discards SIGKILL to pid 1 and
for the same reason: killing it leaves every orphan unreapable and
nothing supervising anything.

It is written as `pid == g_init_pid`, with `g_init_pid` set once from
`kernel_main()` after the spawn succeeds. Testing `pid == 1` would have
been shorter and would have been wrong on the boot that matters most --
the one where `/bin/init` is missing or fails to spawn. That boot is
supported and deliberately quiet: `scheduler_init_pid()` stays 0, so
orphans are left parentless exactly as they were before init existed,
slot 0 is an ordinary process again, and nothing is mysteriously
unkillable. A hardcoded 1 would have made whatever landed in slot 0 on
such a boot -- the desktop, most likely -- refuse to die, with no
mechanism anywhere naming why.

The same reasoning runs through `reparent_children()` (the heir is
`g_init_pid`, which is 0 when there is no init, which is the old
behaviour exactly) and through `proctree_test.c`, whose adoption check
asks for the heir rather than hardcoding either value -- so one test
covers a normal boot and a boot with no init.

## The boot target is a setting, and the boot flag overrides the LIVE value rather than the file

`system.default_target` (`kernel/lib/target.c`) decides what init
starts. Two things about it were real forks.

**Why a registered setting rather than a word on the kernel command
line.** The command line is where a target override belongs, but not
where the target itself belongs: a machine's purpose survives reboots,
and a flag does not. systemd puts the persistent answer in
`default.target` on disk and lets `systemd.unit=` override it for one
boot; Windows keeps it in the BCD. The setting registry already gives a
persisted value a Control Panel row, a `config` entry and a namespace
for free, so declaring it there cost one `struct setting` and no edit to
anything that displays settings.

**Why the override is not written to the file.** The obvious
implementation of `target=text` is "set the setting" -- and that would
mean booting once with an override silently reconfigures the machine,
so the escape hatch you reached for because the desktop was faulting
also removes your desktop permanently. Instead `target_init()` reads the
file, then applies the command-line word over the top of the in-memory
value only. The registry already models exactly this state: a setting's
live value and its stored value are separate fields in
`struct setting_msg`, `config diff` reports the pair, so an overridden
boot is *visible* rather than mysterious.

The cost, which is real and is why this is written down: `config reload`
re-reads every setting from its file and therefore DISCARDS the
override. That is an explicit user action rather than a surprise, and
the alternative -- teaching reload which values are pinned -- means a
second notion of where a setting's value comes from, which is the thing
the registry exists to prevent.

**The matching rule is stricter than every other boot word here.** The
others are plain substring tests. `target=` cannot be, because
`default_target=` -- the key's own name, and therefore exactly what
somebody will eventually type on the GRUB line -- CONTAINS it. So the
match must begin the line or follow a space. A boot word that silently
matches a longer word is only ever found by the person it bites.

## A service is a FILE, and the give-up matters more than the restart

init reads `/etc/services.d/<name>` -- `Name`/`Exec`/`Target`/`Restart`,
the same `name=value` parser every other config file here uses -- and
starts the ones whose target matches. The alternative was a compiled-in
list of one, and this is the same call the Start menu already made when
it stopped being a C table and became `/usr/wm/applications`: adding a
service is dropping a file.

What is deliberately NOT copied from systemd is everything that needs a
dependency graph -- `After=`, `Wants=`, `Requires=`, socket activation.
There are two services' worth of ordering requirements here (none), and
a unit graph with no edges is a data structure pretending to be a
design. Ordering arrives when a second service actually needs it.

**The give-up is the part worth defending.** `Restart=always` with no
limit turns a binary that faults at its entry point into a machine that
spins forever starting it -- and on a `graphical` target there is no
console left to fix it from, because the desktop owns the screen. So a
service that keeps dying QUICKLY (five consecutive failures inside two
seconds each) is declared a crash loop and left down with a line saying
so, which is systemd's `StartLimitBurst`. The backoff between attempts
doubles from 0 ms to a 2 s cap, so the first restart of a healthy
service the user just killed is immediate and only actual failure pays
the wait.

The threshold is on how long the service RAN, not on how often it has
been restarted. That distinction is what lets a desktop be killed by
hand twenty times without ever being given up on, while a binary that
cannot start at all is abandoned in four seconds.

**A CLEAN EXIT IS A REQUEST TO STOP.** `Restart=on-failure` is the
default: a service that returned 0 stays down, one that crashed or was
killed comes back. `always` restarts either way, `no` never does. This
was not the first design -- `always` was, and it broke a real feature:
the Start menu's *Exit to shell* makes the desktop return 0, so init put
it straight back and the menu item silently did nothing.

Worth recording is WHY the wrong option was chosen. When the two policies
were offered, the note against on-failure said "a kill is exit code 0-ish
here, so `kill` would still restart it" -- which is simply false; a killed
process reports -1. A wrong factual aside made the right option look
useless, and it was only caught by opening the Start menu afterwards.
Check the claim you attach to an option, not just the options.

**Removing a descriptor DISABLES the service rather than stopping it**,
and init notices without a reboot -- it rescans when `fs_generation()`
moves, the same free poll the desktop uses for `.desktop` files. That is
systemd's `disable`/`stop` split, and it is the right way round: killing
a running process because somebody edited a file in `/etc` is a
surprise, while declining to restart it is what removing it means.

**The rescan happens when init WAKES, not immediately** -- it blocks in
`waitpid(-1)` between passes, so a change is seen the next time a child
exits (or within 250 ms with no children). A periodic rescan would mean
init polling forever on an idle machine, which is what `SYS_SLEEP` exists
to avoid. It lands the right way round for the case that matters:
removing a descriptor and then killing the service works, because the
kill IS the wake-up.

This was NOT designed in advance -- it was forced by two test tools, and
the way it was forced is the interesting part. `screen_surface_test.py`
and `compositor_death_test.py` both have to be the only compositor on
the machine, so both kill the desktop first. Under supervision that
stopped working: init restarted it with a zero backoff and the new
desktop claimed the role straight back, so one tool measured a role that
was never free and the other lost the role mid-run and never reached its
own release step. Both had been passing for months.

The lesson generalises past this repo: **making something automatic
removes an interlock somebody was relying on.** `gui` blocking the shell
for the desktop's whole lifetime was never a feature, but two tools and
the physical console's keyboard all depended on it. When you automate a
lifecycle, look for what was previously guaranteed by the manual step.

And the fix's shape is worth copying: the tools now ESTABLISH their
precondition (`rm /etc/services.d/toywm`, then kill) and keep their
original assertions, rather than weakening the assertions to tolerate the
new behaviour. The first attempt did the latter -- replacing "the role is
released" with a check on a log line -- and it was strictly worse
evidence for the same property.

## Why service ordering is `After=`/`Before=` and not a priority number

Services in `/etc/services.d` used to start in whatever order
`sys_listdir()` handed them back. Two candidates for fixing that.

**SysV's shape: a number.** `rc5.d/S20foo` -- a two-digit priority in
the name, a total order, no graph and no cycles possible. It is by far
the smaller change: one integer per descriptor, one sort.

**systemd's shape: names.** `After=`/`Before=` naming other services,
topologically sorted. Chosen, and the deciding argument is this repo's
own rule against facts somebody else has to keep true. A priority
number is exactly that shape: inserting a service between two existing
ones means renumbering them, and every number is only correct while
nobody has looked away. A name does not go stale -- it is the same
reason milestones here are titles rather than numbers, and the same
reason the changelog's build numbers were deleted.

The two keys are one relation written from either end, as in systemd.
That is not redundancy: the two ends are usually owned by different
people, so a service must be able to order itself against one whose
descriptor it has no business editing.

**It is ORDERING, not dependency.** `After=` does not start the named
service and does not stop this one from starting if the named one
failed. systemd separates ordering (`After=`) from requirement
(`Requires=`) for the same reason, and Windows' SCM conflates them in
`DependOnService`. Keeping them apart means each key says exactly one
thing; a `Requires=` can be added later without changing what `After=`
means.

**And ordering is LAUNCH ORDER, not availability -- which is the honest
limit.** A service is "started" the instant `SYS_SPAWN` returns a pid,
because nothing in this system can yet say "I am ready". So `After=`
promises the spawn happened first and nothing more. That is systemd's
`Type=simple`, which is also its default, so the weaker guarantee is
the common case there too. The stronger one (`Type=notify`/`sd_notify`)
needs an IPC path and a timeout policy and is a roadmap item; until it
exists, a service that needs another to be USABLE has to retry rather
than assume. Saying so in `data/etc/services.d/README.md` matters more
than the feature does -- an ordering key that quietly means less than a
reader assumes is worse than no key.

**A malformed graph never fails a boot.** A cycle drops one edge and
logs which service was started anyway; a name matching nothing loaded is
ignored with a line. systemd breaks cycles the same way. The reason here
is harsher than tidiness and is the same one behind the crash-loop
give-up: a machine that starts nothing has no console left to fix itself
from, so a typo in an ordering key must not be able to reach that state.
An unresolved name is not even necessarily a typo -- naming a service
that lives on the *other* boot target reaches that path identically, and
init cannot tell the two apart, so it reports what it saw rather than
guessing which.

**The sort is stable**, ties broken by the order descriptors were read.
Services with no constraints between them keep the behaviour they had
before any of this existed; an unstable sort would let adding a key to
one service reshuffle unrelated ones, which is what makes an ordering
feature untrustworthy.

`tools/tests/sweep/init_test.py` covers it, and the shape of the test is the part
worth keeping: both groups of three demand the REVERSE of the order
their files are created in, expressed from opposite ends of the
relation. An init that ignored the keys would have to be handed a
perfectly reversed directory listing, twice, to pass -- and the control
run (`start_due()` walking `g_svc[]` instead of `g_order[]`) confirmed
listdir order really is creation order, so the assertion is not a
coincidence.

## The current directory belongs to the PROCESS, not to each shell

Until 2026-08-19 there was no cwd in the kernel at all: `kernel/shell/shell.c`
held a `char cwd[]`, `struct tosh` held another, and each resolved a
relative path against its own copy before calling `fs_*`. That works
exactly as long as the only things resolving paths are shells.

It stopped working the moment a filesystem command became a `/bin`
program. `SYS_SPAWN` passes its argument string VERBATIM, so `mkdir
docs` typed in `/tmp` reached `/bin/mkdir` as the bare word `docs`,
which the kernel then treated as `/docs` (`fs.h`: a bare name is
silently root-relative, for callers predating directories). The wrong
directory was created, silently, with an exit code of 0.

**The three ways out, and why this one.** A shell could rewrite its
children's arguments -- but it cannot tell a path argument from a flag
or a plain word, it leaves anything not started by a shell with no
notion of "here", and it is a SECOND path-resolution rule beside
`kpath.c`'s, which is the drift `kpath.c` exists to have fixed once
(`edit ../x` meaning different things in two windows). New programs
could demand absolute paths -- honest, and it makes the ring-3 shell
noticeably worse to use than the kernel one. Or the kernel holds it,
which is what Linux (`chdir`/`getcwd`) and NT (the PEB's current
directory) both do, and for this reason.

So `struct sched_cwd` sits in the process slot beside `struct
sched_heap`, with the same two-owners-one-representation shape: a
scheduler slot holds one, and the kernel context holds a single one of
the same type for the legacy `elf_run.c` loader, reached through the
same accessors so the two cannot drift.

**Every path-taking syscall resolves, including the three that predate
this.** `open`, `unlink` and `listdir` go through the same
`resolve_user_path()` as the six new ones -- otherwise `cat notes.txt`
would still mean a different file depending on who typed it. An
absolute path is unchanged by resolution and a process that never calls
`SYS_CHDIR` starts at `/`, so nothing that already worked behaves
differently.

**It is INHERITED across a spawn**, unlike the name and the CPU time in
the same slot, which are reset. That is the whole point: a child starts
where its parent was standing. The kernel shell's `cd` sets the kernel
context's copy for the same reason, so `cd /docs` followed by `spawn
/bin/mkdir notes` does not create `/notes`.

**The check that proves it is two-sided.** `userland/tests/cwd_test.c`
chdirs into a subdirectory, spawns `/bin/mkdir` with a bare name, and
asserts both that the directory appeared where the cwd pointed AND that
nothing of that name appeared at the root. Only the first would stay
green if the kernel resolved against `/` and the check happened to look
there too; only the second cannot tell a correct spawn from one that
failed outright. A positive control that pins a child's cwd to `/`
reddens exactly those two and nothing else.

It is a KTEST that spawns the ELF (`kernel/fs/cwd_test.c`) rather than
a `tools/tests/gate/usertest_run.py` entry, for the reason `fd_test` and
`pipe_test` are the same: under the shell's `run` the legacy loader has
no scheduler slot, so the test's own `waitpid` cannot park and it looks
for the child's work before the child has done any.

---

Since 2026-11-09 `run` spawns, so that reason no longer holds; the KTEST stays as the covering test.

## Boot order is a hand-written list, and a violation of it PANICS

**The defect was never the list.** `kernel_main()` is a sequence of
init calls in a deliberate order, and reading it top to bottom is the
clearest description of this kernel's boot that exists. What made
ordering mistakes expensive is that they failed SOFTLY and pointed
somewhere else: a driver probing before `pmm_init()` got "queue 0 needs
3 contiguous frames and none were free", which reads as a broken device;
a PCI scan before `pci_init()` finds no devices, which reads as absent
hardware. Both were paid for -- the first is why virtio-blk's init call
carries a comment about its position, and virtio-gpu hit the same wall
from the display side.

So the fix is loudness, not structure. `kernel/include/kernel/bootstage.h`
records which subsystems are up, and `pmm_alloc_frame()`,
`pmm_alloc_contiguous()`, the pmm free calls and `pci_device_count()` /
`pci_device_at()` panic when used before theirs. The panic names the
calling function and the init it needed:

    PANIC: pmm_alloc_contiguous ran before pmm_init() -- see kernel_main()

**A BITMASK, not a stage number.** An ascending "boot stage" would
encode a total order that is not a fact -- PCI before PMM before the
heap is what the sequence happens to be, not something anything depends
on. The question a caller has is "is the thing I am about to use up?",
which is one bit per subsystem and claims no ordering.

**A subsystem marks ITSELF up**, at the end of its own init function,
never from `kernel_main()`. A flag set from the caller can drift from
the thing it describes; that is the failure mode of every
"remember to update the other file" convention this repo has deleted.

**Why not initcall levels** (Linux's shape: linker sections collecting
`DRIVER_INIT(core, foo)`, which this repo already has the machinery for
in `.ktests`): they would replace a readable list with an order derived
from link order, and -- the part that matters -- they do not make a
violation loud on their own. Linux needs them because it has hundreds of
drivers and a real dependency graph; it also needs `-EPROBE_DEFER` on
top, because levels alone do not express dependencies. This kernel has
had exactly one ordering edge that ever mattered. Levels stay on the
roadmap for when a third driver needs a slot rather than being built on
speculation.

**REVISITED 2026-09-02: the levels are built, and the bitmask stays.**
The bar above was met the way it said it would be -- not by a third
driver but by the fiftieth: `kernel_main()` had grown to ~50 `*_init()`
lines (a dozen drivers, twenty-two query providers, seven `/etc`
readers), each one an edit to a file that is not the subsystem's own,
and the maintainer asked for the list to go. `INITCALL(fn, LEVEL)`
(`kernel/include/kernel/initcall.h`) is Linux's `module_init()` shape
on the `.ktests`/`.drivers` mechanism this repo already had: six levels
in dependency order (core, bus, device, fs, config, query), link order
within a level, walked by `initcalls_run()` one level at a time from
`kernel_main()`, which keeps only the genuinely sequential bring-up by
hand. What the paragraph above got right is kept: the levels do NOT
make a violation loud, `BOOT_REQUIRE()` still does, and the two are
complementary rather than alternatives. What it got wrong was the
forecast that a readable list beats a derived order -- the list stopped
being readable at fifty lines, and the order it encoded was mostly "any
time after the heap". The three real edges (a class core before its
registrants, virtio after the heap, the /etc readers after the mount)
are now levels, which is the honest way to say "this is the order and
nothing else is". `tools/checks/check_initcalls.py` fails the build on an init
that is both declared and hand-called (it would run twice) or declared
at a level nothing walks (it would never run); the `initcall` KTEST
checks at boot that every declared one ran.

**No BOOT_SUB_HEAP, and the reason is a trap worth restating.**
`kernel/lib/heap_core.c` is compiled twice -- kernel and `libuapp.a` --
so a kernel-only include there would silently take `malloc()` away from
ring 3, exactly as `kfmt.c` would. It would also buy nothing: the heap's
state is zero-initialised BSS, so an early `kmalloc()` does not
misbehave, it grows the heap through `pmm_alloc_frame()`, which is
already guarded. The useful assertion is on the path either way.

**The panic itself cannot be unit-tested** -- it halts the machine,
which is what it is for. The KTEST covers the half that rots silently
(an init that stopped marking itself up); the failing case is verified
by a positive control at the source, where the boot smoke test catches
the panic line.

## The kernel does not store an environment, and inheritance is tolibc's job

`SYS_SPAWN` carries the child's environment EXPLICITLY, as a blob it
copies onto that child's initial stack, and keeps nothing afterwards.
There is no per-process environment in the kernel and no inheritance in
the syscall.

**This looked like a fork and is not one.** The question posed was
whether a child should inherit its parent's environment automatically
(what most code expects) or be handed one explicitly (what
`posix_spawn` does). Unix answers both at once by LAYERING: `execve()`
is the primitive and takes `envp` explicitly, while `execv()` -- no
`e` -- is the C library function that passes the global `environ` for
you. The kernel never inherits anything; the library does it on your
behalf. `posix_spawn` has the same shape. Windows is the outlier, where
`CreateProcess` takes an environment block and NULL means "inherit from
me".

SaunaOS copies the Unix split, and it fits a process model that was
already `posix_spawn`-shaped rather than `fork`-shaped. `sys_spawn()`
is `execv` and `sys_spawn_env()` is `execve`.

**Why not let the kernel inherit.** It would need to store an
environment per process and copy it at every spawn -- and the thing
every caller actually wants, "like my parent's but with one change",
would then need a second syscall to express, because the inherited copy
is the kernel's rather than the caller's. Passing it explicitly makes
that case free: the library edits `environ` and hands over the result.

**`environ` lives in libsys, not tolibc.** crt0 IS libsys, and argc,
argv and envp arrive together on the initial stack -- the startup vector
is one thing and one layer should own it. Putting it there is also what
made inheritance free for every existing caller: `sys_spawn()` passes
`environ` itself, so tosh, init and the WM inherit without a line
changing. Had it lived in tolibc, libsys could not have reached it and
every caller would have needed updating by hand.

**One blob, not a `char **`.** The environment crosses as
`"K=V\0K=V\0\0"`, so the kernel copies a single validated run of bytes.
A pointer array would mean walking user memory entry by entry,
validating each pointer and each string separately -- and `args` is
already one string for exactly this reason. Oversized is refused with
`E2BIG` rather than truncated, because a child silently missing half its
variables is a bug that surfaces somewhere else entirely.

**`SYS_SPAWN` became a message struct rather than gaining a second
syscall number.** Its three argument registers were full. A
`SYS_SPAWN_ENV` beside it would have left two syscalls doing one job
forever, and the next argument would have had to pick one -- which is
how a syscall table grows a shape per feature instead of a row per
capability. The struct is the shape `SYS_SETTING` and `SYS_WIN_REQUEST`
already use, and it has a `reserved` field that must be zero so a
caller built against a later struct is REJECTED rather than silently
having its extra request dropped.

**A consequence worth stating: a program started by the ring-0 shell's
`run` has no environment at all.** Inheritance is a library convention,
so a process gets one only if its parent had one to pass, and the kernel
shell is not a ring-3 process. That is correct rather than a gap, and it
disappears when the ring-0 shell does.

## Signals deliver on the way back to ring 3, and there are exactly two such places

**Why not act at send time.** A signal can be raised from another
process's syscall, from a fault handler, or from the keyboard IRQ.
Acting on one means tearing the target down: freeing its page tables and
the kernel-side bookkeeping keyed to its address space, which calls the
heap. From an interrupt that landed inside somebody else's `kmalloc`
that is corruption, not a race. And writing another process's register
state from inside a syscall the SENDER made is the shape of bug this
project has already paid for once, with a compositor's mapping revoked
underneath a live process.

So sending only sets a bit. Acting happens at a point where the kernel
provably holds nothing: **when the trap being handled came from ring 3.**
If the CPU was executing ring-3 code when the trap arrived, no kernel
work was in flight and the process about to be resumed is the one whose
state may be thrown away. Unix delivers at the same point, from the same
constraint.

**Two places, and BOTH are needed.** This was found by building one and
discovering the other by positive control:

- **At syscall entry**, before the handler runs. Without it, a process
  woken out of a blocking call by `-EINTR` resumes in ring 3 a few
  instructions from its next syscall -- and whether it died of the
  signal or reached `exit()` first was a race. Losing that race is
  permanent: the exit path zombies the slot, so the pending bit can
  never be acted on. It passed most of the time, which is the worst way
  for a race to behave. Linux reaches the same rule from the other side:
  a fatal signal pending means the syscall returns without doing
  anything.
- **At the end of the trap**, which is the only thing that reaches a
  process making no syscalls at all -- a compute loop, interrupted by
  the timer.

Delivery at the TOP of `isr_dispatch` was considered and is wrong for
hardware IRQs: an IRQ must reach its handler to be acknowledged to the
PIC, so returning early from one stops interrupts for the rest of the
boot.

**A pending bit means "must die", with no policy lookup.** An ignored
signal is dropped at arrival rather than queued -- POSIX's rule for
`SIG_IGN` -- and with no user-space handlers every other disposition
terminates. That is what lets a single `if (pending)` in the trap path
be the whole delivery test. Handlers break the invariant, and
`api/scheduler.h` says so beside the field.

**`SIGKILL` deliberately bypasses all of it.** It terminates from the
sender, ignoring dispositions, which is what makes Force Quit
trustworthy against a process wedged in its own loop -- the one case the
pending mechanism cannot reach, because such a process never returns to
ring 3. It is also why the INTR key sends `SIGINT` rather than
`SIGKILL`: the immediate teardown is not safe from an interrupt handler.

**A guard that was written, tested and removed.** `scheduler_block_
current()` briefly refused to park a process with a signal pending, to
stop a woken process re-entering the same blocking call forever. A
positive control showed it reddened nothing: the syscall-entry delivery
above means such a process never reaches that function. Keeping it would
have been an untestable guard with a comment claiming a mechanism that
was not the one doing the work. It comes back if syscalls ever become
preemptible -- every gate is an interrupt gate today, so nothing can
raise a signal against a process part-way through one.

## "Not the running process" and "not the loaded address space" are different questions

Terminating a signalled process that the scheduler had already switched
away from leaked its entire address space -- ELF pages, stack, heap,
window buffer -- once per signal, silently, with only a log line saying
the cleanup had been refused.

`switch_to_kernel()` hands the CPU back to the kernel context **without
changing CR3**, because every address space shares the kernel's mappings
and the kernel context does not care which one it is standing in. So a
victim that is no longer `current_index` can still be what CR3 points
at. `syscall_process_kill_cleanup()` guards on "is this the CURRENT
address space?", which is the only question it can ask, and refused.

The fix is for the caller to ask the first question and then make the
second one false: if CR3 is the victim's, move it to the kernel's before
killing. That is safe for exactly the reason the tick did not bother --
nothing is executing there. It is NOT safe when a process is running in
that address space, which is the separate branch.

The general lesson: a guard phrased in terms of what a function can
observe is not the same as the invariant it was meant to enforce, and
the gap shows up as a refusal that looks like a safety net working.

## `SYS_SPAWN` carries the process group, because there is no fork to close the window

POSIX has both the parent and the child call `setpgid()` after `fork()`,
because neither can be sure which runs first and a `Ctrl-C` arriving in
between would signal the wrong group. It is a documented race that
POSIX papers over with a redundant call from each side.

SaunaOS has no fork. `SYS_SPAWN` returns a process that is already
running, so there is no second side to make the redundant call from --
the window would be genuinely unfixable rather than merely awkward. So
the group is an argument to the spawn: `PGID_NEW` leads a new group, a
positive value joins one, 0 inherits the caller's. `posix_spawn` reached
the same answer with `POSIX_SPAWN_SETPGROUP`, for the same reason.

`SYS_SETPGID` still exists, for the one thing spawn cannot express: a
process naming its own group. `/bin/tosh` calls it so that a shell
started by init does not leave init's group in front of the console,
which would point every `Ctrl-C` at pid 1.

The field it occupies was `reserved`, which had to be zero -- so every
caller that predates process groups passes "inherit" without an edit,
and the "reserved must be zero" check became a range check on a real
value.

## `Ctrl-C` was recognised in the keyboard driver, and that WAS temporary

On Unix, `Ctrl-C` is not a kernel feature at all: a terminal's line
discipline recognises the INTR character and signals the terminal's
foreground process group. Every piece of that sentence is a separate
mechanism, and it is why `Ctrl-C` is the last thing a system gets rather
than the first.

SaunaOS had no line discipline -- fd 0 was raw, with no echo control and
no cooked mode. The recognition therefore lived in `keyboard.c`, which
is the one place a key arrives, and `kernel/include/kernel/tty.h` said plainly that it
belonged somewhere else. Putting it in the driver first and moving it
later is the right order; discovering it later as a layering mistake
would not be.

**IT MOVED ON 2026-08-22, AND THE PLAN HELD.** `kernel/tty/ldisc.c` is
the discipline, the driver just produces keystrokes, and the payoff was
the one this entry predicted: a Terminal window gets the SAME `Ctrl-C`
rather than a second answer to the same question -- disabling
`signal_char()` reddens the checks for both, and `Ctrl-Z` was later
added to that one function and worked in a window with no further work. `docs/design/tty-design.md` has the whole staging;
this entry is kept because the ORDER was the decision, and it was
right.

**The two outcomes of `signal_char()` are the two states a shell is
in**,
and keeping both is what makes the feature additive rather than a
replacement. With a job in front, the group is signalled and the byte is
DISCARDED, which is what a line discipline does with INTR -- delivering
it as well would leave a stray `0x03` for whoever reads next, and the
shell is exactly who that is. With no job, nothing is signalled and the
byte goes through, so `Ctrl-C` at a prompt still abandons the line
through the same `KLINE_CANCEL` both shells have always had.

The consequence worth stating: **the shell has to print the `^C`
itself**, because with a job running the editor never sees the key.
`bash` prints it from the same place and for the same reason.

## A stopped process is a FLAG beside its state, and stop/continue never reach the pending set

Job control needed two things the signal design did not have: a process
that exists but is not scheduled, and a way to say so that did not break
the invariant everything else rests on. Both had an obvious answer that
was wrong here.

**The obvious answer to the first is a fifth `enum sched_state`, which
is what Linux does** (`TASK_STOPPED`). It is wrong for this kernel
because of the BLOCKED case. A process suspended while parked on a pipe
has to come back to that pipe, so a real state has to remember which
state it displaced and what channel that state was waiting on — and
then `SIGCONT` has to put it back, correctly, into a state the test
suite cannot reach. It cannot be reached because this kernel has no
interruptible syscalls (`docs/roadmap/roadmap.md`): there is no way to wake a
blocked process in order to stop it, which is exactly the mechanism
Linux's state transition exists to serve. Building the bookkeeping for a
transition nothing can exercise is how a subtle bug gets a permanent
home.

As a flag it composes with all four existing states for nothing. **One
line in `find_next_runnable()`** honours it; a wake still lands and
writes the parked trapframe, leaving the slot READY-but-stopped so the
syscall completes the moment somebody continues it; `SIGCONT` is one
clear. Userland is unaffected either way — `PROC_STATE_STOPPED` is
reported ahead of whatever the process was doing underneath, because
once it is suspended the block is no longer why it is not running.

When interruptible syscalls land, this is the decision to revisit: at
that point the Linux shape becomes buildable AND testable, and the flag
stops being the cheaper of the two.

**The second decision is that `SIGSTOP`/`SIGTSTP`/`SIGCONT` are applied
at SEND time**, by the sender, rather than queued in `pending` and acted
on at the return to ring 3 like every other signal. The invariant `a
pending bit means this process must die` is what lets `pending` be read
with no policy lookup at all, and suspending is not a kind of dying — so
routing a stop through it would cost every reader a lookup, for nothing.

It is also *safe* to do at send time in a way a termination is not. A
stop flips one byte of scheduler state: it allocates nothing, frees
nothing and unmaps nothing, which is the same restraint
`scheduler_wake()` keeps and the reason both are callable from the
keyboard IRQ. `Ctrl-Z` arrives there, so this is not a theoretical
property.

Two consequences worth stating, because each surprises somebody:

- **A stop reaches a process wedged inside a kernel path**, exactly as
  reliably as a running one — more than `SIGTERM` can say, and the same
  guarantee `SIGKILL` gets by the same route.
- **A `SIGTERM` to a STOPPED process does nothing until it is
  continued.** The bit is set and delivery waits for a return to ring 3
  that a suspended process does not make. POSIX behaves identically and
  `SIGKILL` is the exception here as there, but it looks like `kill`
  being broken, so it is written down in three places including
  `docs/commands/kill.md`.

**And the testing lesson, which generalises past signals.** Five of the
six KTESTs written for this assert on `scheduler_test_state()` — the
flag. Deleting the one line in the picker, so a "stopped" process
carries on running, left all five GREEN. The sixth spawns
`/tests/spin_test`, suspends it, and asserts its `cpu_ns` does not
advance across twenty ticks; that one failed on the right assertion.
**Anything the scheduler DECIDES has to be tested by measuring progress,
not by reading the bookkeeping the decision is made from.**

## The signal restorer is ring 3's code, not a kernel-mapped trampoline page

A handler has to get back into the kernel when it returns, and there are
exactly three places the two instructions that do it can live.

**The one that is dead everywhere:** write them into the signal frame
itself, on the user stack, and point the return address at the stack.
i386 Linux did this until NX made an executable stack unacceptable, and
it is not a candidate here for the same reason -- `nx_test` exists
precisely because this kernel enforces NX on ring-3 data pages.

**The one taken:** ring 3 supplies the address. `struct sigaction`
carries a `restorer`, the kernel pushes it as the handler's return
address, and `userland/libs/rt/sigtramp.c` is the two instructions every
program in this tree links. This is x86-64 Linux exactly -- the kernel
*requires* `SA_RESTORER` there and glibc supplies `__restore_rt`.

**The one not taken:** a kernel-owned read-only executable page mapped
into every address space, holding the same two instructions. That is
i386 Linux's vDSO (`__kernel_sigreturn`), and it is the more defensible
design in the abstract: the kernel never trusts a userland pointer for
control flow, and a binary that linked no C runtime still gets a working
handler.

It was not taken because the second half of that argument is worth
nothing here and the first half is affordable. Every ring-3 program in
this tree starts through `crt0.o` and links `libsys` -- that is what
`docs/conventions/build.md`'s "every ring-3 program is just a `main()`"
means, and there is no dynamic linker, no foreign toolchain and no
third-party binary for the "linked no C runtime" case to describe. So
the vDSO would buy a guarantee against a hazard that cannot arise, and
charge a page of address space, a slot in `kernel/include/kernel/uaddr.h`'s map, and a
kernel-owned executable mapping in every process for it.

**What is actually given up, stated rather than glossed:** the kernel
takes an address from ring 3 and makes it a return address. Three things
bound it. The restorer is only ever *pushed as data onto the user
stack*, never jumped to by the kernel -- the ring-3 `ret` is what
transfers to it, in ring 3, with ring-3 privileges. `SYS_SIGACTION`
refuses a handler with a null restorer outright rather than substituting
one, so the failure mode is an error at install time and not a fault on
the way out of something that otherwise worked. And a program that
supplies a *bad* restorer faults in ring 3, which is where a program's
own mistakes belong. There is no privilege to gain: the process could
already jump anywhere in its own address space.

## A signal wakes a blocked syscall by REWINDING it, not by failing it

Stage 1 woke a process parked in a blocking syscall by writing `-EINTR`
into its saved RAX and letting the call return. That is correct as far
as it goes -- the process reaches a delivery point, which is all the
wake was for -- and it makes user-space handlers impossible to get
right.

The problem is ORDER. With `-EINTR` the sequence is: the call fails,
ring 3 sees the failure, and the handler runs at whatever trap comes
next. POSIX's sequence is the other way round: the handler runs, and
*then* the call reports what happened. Every program that has ever been
written against signals depends on the second one, because the first
leaves nothing to restart -- by the time the handler runs, control has
already left the syscall and gone somewhere the kernel cannot see.

So the wake rewinds RIP over the two bytes of `int $0x80` instead
(`SYSCALL_INSN_LEN`), leaving RAX and the argument registers exactly as
the caller passed them -- nothing has written a return value into that
frame. The process resumes, immediately re-enters the kernel at the same
syscall, and `idt.c`'s syscall-entry check delivers there. That is the
one instant at which both answers are still available: rewind the SAVED
frame once more and the call is made again after the handler returns
(`SA_RESTART`), or write `-EINTR` into it and the call fails after the
handler returns. Either way the handler goes first.

Linux arrives at the same place from the other end: its blocking
primitives return `-ERESTARTSYS` and the signal-delivery code turns that
into a restart or an `EINTR` depending on the action's flags. The
difference is only where the state lives -- Linux keeps it in the
in-flight kernel frame, which this kernel does not have, because
blocking here saves a trapframe and unwinds rather than parking a kernel
stack.

**The cost, stated: a syscall can now run twice.** Once as the attempt
that was interrupted before it did anything, and once after the handler.
That is safe *because* the rewind only happens where the call has not
run -- the vector must say 0x80 and the frame must be one the wake
rewound. A signal that becomes pending while a syscall is mid-flight is
delivered on the way out with the call's real result intact, and nothing
is rewound. Getting that distinction wrong would silently double every
write a signalled process made, which is why the two call sites pass an
explicit `at_syscall_entry` rather than working it out locally.

## Delivering a signal at syscall entry means the syscall must be able to run anyway

`idt.c` checks for a pending signal at `int 0x80` and delivers it
INSTEAD of dispatching the syscall. That is deliberate and stage 1
explains why: it makes the process's own next syscall the delivery
point, which it always reaches, rather than depending on a timer tick.

Handlers made the "instead" load-bearing in a way it had not been. The
check asked `scheduler_signal_pending()`, and `pending` counts signals
that a running handler has BLOCKED. So a handler's own `SYS_SIGRETURN`
matched the check, delivered nothing (the only pending signal was
blocked), and was never dispatched -- the restorer returned from an
`int $0x80` that had done nothing at all and ran into its own `ud2`.
It presented as an Invalid Opcode crash in ring 3 with `RAX=43`, which
is 0x43, which is 67, which is `SYS_SIGRETURN`.

Two changes, and the second is the one worth keeping in mind. Asking
`scheduler_signal_deliverable()` -- which accounts for the mask -- fixes
this bug. Making `signal_deliver_pending()` RETURN whether it acted, and
falling through to the syscall when it did not, makes the whole class
unreachable: any future reason for delivery to decline (an action that
turns out to be SIG_IGN, a process that is no longer current, a frame
that will not fit) now runs the syscall instead of swallowing it.

The general shape is worth naming because it is not specific to signals:
**when a check decides to do A INSTEAD OF B, the check and the doing
must agree about when A is possible.** Two predicates that are nearly
the same -- "something is pending" and "something can be delivered
now" -- were close enough to look interchangeable and differed in
exactly the case that mattered.

## SIGCHLD is sent on exit only, from one helper both deaths call

`SIGCHLD` had a number, a name and a documented default of "ignore" for
a day before anything sent one. Wiring it up is three lines; the two
decisions worth recording are where the send lives and what it is sent
FOR.

**Where: `notify_parent()` in `kernel/proc/sched_exit.c`, called by both
`scheduler_on_exit()` and `scheduler_kill()`.** The tempting spellings
were the two obvious ones and both are worse. Putting it in the CALLERS
-- `sys_exit`, the signal-termination path, Task Manager's force quit --
spreads one fact over three files and makes a fourth kind of death
silently miss it. Putting it in `scheduler_on_exit()` alone is the
mistake this file has already made once: killing a process freed none of
its memory for months, because the teardown lived only in the exit path
and nobody noticed the kill path was a second one. So the rule is the
one that survives a future edit rather than the one that is shortest
today: **the notification is one function and every death calls it.**
Linux funnels identically, through `exit_notify()` ->
`do_notify_parent()`; the difference is that Linux has one `do_exit()`
and SaunaOS has two entry points, which is exactly why the helper is
worth its name.

The helper does two things that look like one and are not. The **wake**
releases a parent parked in `SYS_WAITPID` on that child's channel --
the synchronous half, and what every waiter in this tree has used since
blocking landed. The **signal** reaches a parent that is not in
`waitpid` at all, which is the case a shell sitting at an idle prompt is
in. Neither substitutes for the other.

**What for: exactly one consumer, and it is `/bin/tosh`.** A shell
reports `[1]+ Done` at a prompt and nowhere else -- bash does the same,
because a report landing mid-command or halfway through a typed line is
worse than a late one. What that leaves is the idle case: the only thing
that produced a prompt was a KEYSTROKE, so a background job that
finished while nobody was typing sat unreported and unreaped until the
next Enter. `SIGCHLD` without `SA_RESTART` makes the shell's blocking
read fail with `EINTR`, and that is the whole feature. It is also why
the flag is tested BEFORE the read as well as after it -- and why that
test-then-block is not the race `pselect()` exists to close on Unix:
this kernel delivers at SYSCALL ENTRY, so a signal arriving in the
window comes straight back as `EINTR` instead of being swallowed by a
read that already parked.

**NOT sent for a stop or a continue, which is a deliberate difference
from POSIX** (which sends `SIGCHLD` for those too, absent
`SA_NOCLDSTOP`). A stop is already reported to a waiter that asked, as
`SIGNAL_STOP_BASE + sig` through `SYS_WUNTRACED`, and that waiter is the
only consumer there is. The asynchronous route would have to raise a
pending bit from the keyboard IRQ that delivers `Ctrl-Z` -- safe, since
raising only flips state, but real machinery for a fact nothing reads.
The bar this project sets is a second REAL caller, not a plausible one,
and there is not one. Revisit if something ever needs to hear about a
suspension without asking for it.

**AND THE BUG THIS EXPOSED IS THE GENERAL LESSON.**
`signal_send()`'s branch for "the default action is ignore" tested
`!scheduler_signal_ignored(pid, sig)` -- the exact inverse of what it
meant. It dropped the signal for a process that had installed a HANDLER
and let one through for a process that had explicitly set `SIG_IGN`
(where `scheduler_signal_raise()` dropped it anyway, so that half was
merely wasted work). `SIGCHLD` is the ONLY signal that can reach that
branch: stop and continue return above it and everything else
terminates. With nothing sending a `SIGCHLD`, the branch had no callers
at all -- so it read as tested code, sat inside a file with KTESTs
either side of it, and was wrong. **A branch only one caller can reach,
with no caller, is untested code that looks tested.** The first check
that asked a handler to run found it in one run; the fix is to ask
whether there is a HANDLER (`SIG_IS_HANDLER` on the action) rather than
whether the signal is ignored.

## Readiness is a syscall the kernel does nothing with, and the barrier always expires

`After=` in `/etc/services.d` ordered SPAWNS: a service was "started"
the instant `sys_spawn()` returned a pid. That is systemd's
`Type=simple`, and it is an honest description of a fire-and-forget
spawn -- but it is not what the key usually wants to mean. The desktop
is spawned in about a millisecond and is not usable for another three
hundred; in between it takes the framebuffer grant, initialises the
font, loads the cursor theme, decodes a wallpaper and reads fourteen
desktop entries. Nothing ordered after it could tell that window from a
working desktop.

**The transport, and why the two obvious ones do not port.** systemd's
`Type=notify` has the service send `READY=1` to an `AF_UNIX` datagram
socket named in `$NOTIFY_SOCKET`, and attributes it to a sender with
`SO_PASSCRED`. s6 strips that to a byte written to an inherited fd
(`notification-fd`). Neither works here. There are no unix sockets, so
`$NOTIFY_SOCKET` has nothing to name. And a pipe is worse than it looks:
`PIPE_MAX` is 8 kernel-wide and shared with every shell pipeline, so one
held open for a whole boot is an eighth of the supply -- and a pipe
carries no credentials, so with one shared channel the child would have
to declare its own pid and be believed. Passing a per-service pipe would
also mean extending `SYS_SPAWN` to hand a child a third descriptor,
which today inherits only 0/1/2.

So the service calls the manager instead, which is Windows' shape:
`SetServiceStatus(SERVICE_RUNNING)`, with the SCM making services listed
in `lpDependencies` wait for RUNNING. `SYS_NOTIFY_READY` takes no
arguments, because **the caller's identity is the entire message** --
and having the kernel supply it is exactly what a pipe could not do.

**What the kernel does with it: nothing.** It sets a bit in the process
slot, reports it through `SYS_PROC_INFO`, and never reads it again.
Nothing waits on it, wakes on it, or schedules differently because of
it. That is the line that keeps a service-manager concept out of the
scheduler: init decides what readiness is worth, and the kernel stores
an announcement the way it already stores a name and a group. The cost
is that init POLLS rather than being woken -- bounded twice, since it
polls only while a notify service is outstanding and each one resolves
within its own `ReadyTimeout=`. An idle machine never reaches that code.

**One bit, and the trade is real.** `sd_notify` also carries `STATUS=`,
`RELOADING=`, `MAINPID=` and a watchdog ping. None has a consumer here,
and this project's bar is a second real caller -- but a richer protocol
later means a different channel, not a longer message. Said plainly
rather than left to be discovered.

**The barrier always expires, and that matters more than the barrier.**
`ReadyTimeout=` defaults to five seconds; when it runs out init logs a
line naming the service and starts the dependents anyway. systemd waits
90 s (`TimeoutStartSec`) and then KILLS the unit, failing its
dependents. Both differ here deliberately. Ninety seconds of a black
screen is not a diagnosis anybody waits for on a machine with one
console; and killing a service that is merely slow removes the thing the
timeout exists to protect. This is the same rule that makes an ordering
cycle drop an edge, an unknown `Restart=` keep the default and a crash
loop give up rather than spin: **no key in a descriptor may be able to
leave the machine with nothing started**, because there is no rescue
target and no journal to read afterwards. systemd can afford the strict
answer; this cannot.

Every "it can never answer now" case releases the barrier for the same
reason -- a service given up on as a crash loop, one whose descriptor
was deleted, one that exited cleanly, and a `Restart=no` service past
its single run. Waiting for any of those is waiting for something that
cannot happen.

**Where the call goes is the service's decision, and is the whole
design.** The kernel cannot know when a process became useful. `toywm`
announces at its first COMPOSITED FRAME rather than at the compositor
claim, and `tosh` at its first prompt rather than at `main()`; both have
an easy wrong answer that looks perfectly reasonable. Calling it from a
program init does not supervise is a no-op, deliberately, so a program
need not know how it was started in order to be correct -- the same
property `sd_notify()` has in a process launched from a shell.

**One implementation note that bit during the build.** init computed
"how many services am I still waiting on" BEFORE starting the services
in that pass, so a service started on the pass got counted as
not-waited-on, init blocked in `waitpid(-1)`, and nothing could ever
wake it -- a readiness bit sets no channel and produces no event. The
desktop came up perfectly and init never noticed. The count is taken
after `start_due()` now. The general shape: when a new state is entered
by an action in the same pass, anything derived from that state has to
be recomputed after the action, not before it.

## A thread is a slot with a `tgid`, not a second kind of object

The two shapes are both real. Windows NT has `KTHREAD` inside
`EPROCESS`: the process is a container and the thread is what the
scheduler runs, two object types from the first release. Linux has one
`task_struct`, and `clone(CLONE_VM | CLONE_FILES | CLONE_SIGHAND)`
produces another one that happens to share everything — the kernel has
no concept named "thread" at all, and `tgid != pid` is the only thing
that distinguishes one.

SaunaOS took Linux's. The argument is not elegance, it is the existing
code: `procs[]` is indexed everywhere, a pid was a slot index plus one, a
wait channel is `&procs[i]`, a kernel stack is `kstacks[i]`, and
`SCHED_MAX_PROCS` sizes four unrelated tables (`win_server.c`,
`win_events.c`, `mm_audit.c`, `kstack_query.c`). A separate thread
object would have had to be threaded through every one of those, and
each of them would then need to answer "and what about threads?"
separately. As a slot with one extra field, a thread is schedulable, has
a kernel stack, can be traced and shows up in `ps` with no work at all.

What it costs is honest and worth stating: **a thread consumes a process
slot**, so the process limit is the total across all programs (64 when
written; computed from RAM since 2026-10-02), and a program that creates
a thread per connection would exhaust it. The per-slot cost is a 16 KiB kernel stack plus 512 bytes
of FP state plus a 768-byte signal table.

**The fd table needed no change**, which is the best evidence the shape
was right. It is keyed by CR3 (`syscall_fd.c`), not by pid, so two slots
sharing an address space share their descriptors without a line being
written. That keying was chosen for the legacy loader, which has no pid;
it happened to be the threading-correct answer years early.

**`scheduler_current_pid()` kept its meaning and a second call was
added.** It answers the THREAD, which is what every existing caller
wanted (a wait channel, a kill target, a kernel stack, a trace);
`scheduler_current_tgid()` answers the PROCESS, and the handful of
callers that meant that — a window's owner, a terminal's owner, a
child's parent, `getpid`, `setpgid(0, …)` — were moved one at a time.
The alternative, redefining the old call to mean the process, would have
been a silent change to every one of those call sites in the direction
that fails quietly.

## A process exits as a whole, whichever thread calls exit()

POSIX has two calls: `exit_group(2)` ends every thread, `exit(2)` ends
one. SaunaOS has the same pair (`SYS_EXIT`, `SYS_THREAD_EXIT`) and the
same default, and here it is not a choice. `syscall_process_exit_cleanup()`
destroys the address space, and a surviving thread would be resumed into
unmapped memory a few instructions later. So `SYS_EXIT` releases the
group; a fault does too (the same path); and `SYS_KILL` naming any tid
redirects to the leader rather than tearing down an address space its
siblings are standing in. A `tkill(2)` — signal one thread specifically —
is the call that would behave differently, and there is none.

**The leader calling `pthread_exit()` exits the process**, where POSIX
keeps the process alive until the last thread leaves. Honouring that
means a zombie leader holding the tgid while its siblings run, and
nothing in this kernel can wait for "the group is empty" — the leader's
slot is what `waitpid()` names and what `scheduler_poll()` reaps. The
divergence is documented in `<pthread.h>` and in the ABI, because it is
the kind of thing a ported program discovers at the worst moment.

**Threads are excluded from every child walk.** `waitpid()` handing a
process one of its own threads would be a corpse the program never
created; Linux spells the exclusion `__WNOTHREAD`. A thread's `ppid`
still names its leader, so `ps --tree` nests it — a display fact, never a
wait one, and the three walks that had to learn the difference are
`scheduler_poll_any()`, `reparent_children()` and
`scheduler_stop_report_any()`.

## The kernel does not allocate thread stacks

`SYS_THREAD_CREATE` takes an entry point and a stack top and allocates
nothing. That is `clone(2)`'s shape; `pthread_create()`'s — where the
library picks a size, maps a region and installs a guard page — lives in
`userland/libs/libc/pthread.c`.

The reason is that none of that work needs a privilege ring 3 lacks. A
thread stack is ordinary process memory, `malloc` already exists in ring
3 (the kernel's own allocator, compiled twice), and the heap is
demand-paged, so a 64 KiB stack costs only the pages actually touched.
Putting the allocation in the kernel would mean a second address-space
region with its own layout rules in `uaddr.h`, a policy about default
sizes, and a way to express "I want a bigger one" through the ABI —
three decisions bought for nothing.

Two consequences that are real limitations rather than tidy trade-offs,
and both are named in `<pthread.h>` rather than left to be discovered:

**A thread stack has ONE guard page, since 2026-11-19.** It is its own
anonymous mapping with a `PROT_NONE` page below it (glibc's default
guardsize), so an overrun faults and the crash report says which thread
ran off which stack; a malloc'd stack's overrun walked into the next
allocation. A frame bigger than a page can still step over it, as on
Linux.

**A detached thread's stack is freed by the next `pthread_create()`,
since 2026-11-19.** Nothing can safely free memory a dying thread is
still standing on: between "I am about to exit" and the syscall that
ends it, the thread is still pushing. Linux's answer is copied:
`SYS_SET_TID_ADDRESS` names a word, and the kernel zeroes it and
futex-wakes it at the thread's exit, *after* the stack is no longer in
use (`clear_child_tid`). pthread.c keeps detached threads on a list and
frees each whose word reads 0 at the next create, glibc's shape. Until
then every detached thread leaked its stack. Once each stack became two
mappings, a busy process ran out of its 1024 at ~500 threads.

## errno became thread-local before anything could see it be wrong

`userland/libs/rt/sys.c`'s errno had carried a comment for months saying it
was the variable that would need TLS once two threads could be in a
syscall at once. Making it `__thread` in the same change as threads was
deliberate rather than tidy: a shared errno is invisible to every test
that does not deliberately fail a call in two threads and compare, so it
would have shipped working-looking and broken. The thread test asserts
exactly that pair, and it is the only check in the file that a shared
errno fails.

Doing it required the whole TLS mechanism — a PT_TLS segment, a linker
script that keeps `.tdata`/`.tbss`, a block installed before `main()`,
and a kernel that reloads FS.base on every switch — which is why TLS is
not a separate later milestone. There is no half of it that is useful
alone: `%fs` with nothing behind it is a fault, and a thread with a
shared errno is a bug generator.

**The layout is the psABI's variant II**, with the thread pointer at the
END of the block and variables at negative offsets. The size the runtime
allocates must be `memsz` rounded up to the SEGMENT's own alignment,
because that is the number the linker subtracted when it resolved every
`%fs:offset`; rounding to a convenient 16 instead shifts the whole block
under the offsets reading it, and nothing fails loudly.

**GCC does not believe a linker symbol's address is data.** The address
of a declared object cannot be null, so `for (i = 0; i < (size_t)__tls_filesz; i++)`
compiles bottom-tested and a `filesz` of 0 counts to 2^64. It was a page
fault in every ring-3 program, a few thousand bytes past the buffer, on
the first build that had TLS in it. `linker_value()` laundered the number
through an empty `asm` and emitted no instruction -- until dynlink
Stage 1 (2026-08-28) retired the whole mechanism: `-fpie` cannot reach
an *ABS* symbol RIP-relatively at all, so the geometry became three
QUADs `link.ld` writes into `.rodata` (`__rt_tlsdesc`), read as an
ordinary struct. A bound loaded from memory is data GCC believes, so
the laundering went with the symbols.

## A service is controlled by a file and a doorbell, and init cannot be killed by a signal it has not caught

Two things landed together because neither works without the other: a
`service start|stop|status|list` command, and the discovery -- made
while triaging why `tools/tests/sweep/init_test.py` failed 12 of its 27 checks --
that `kill 1` had been killing init since signals landed.

### The control channel

**What real systems do.** `systemctl` talks to pid 1 over D-Bus, or its
private `AF_UNIX` socket at `/run/systemd/private`. SysV `telinit`
writes a fixed-size record into the `/run/initctl` FIFO. runit's `sv`
and s6's `s6-svc` write a command byte into a FIFO inside the service's
own supervise directory. Windows' SCM is reached by RPC.

**None of the transports port, and the same two facts kill all four.**
There are no unix sockets here, and no named pipes: `PIPE_MAX` is 8
kernel-wide and a pipe has to be inherited, so there is nothing an
unrelated program started minutes later could open. What is left is the
filesystem and signals -- so the request is a FILE and the signal is a
DOORBELL, which is runit's object plus SysV's `kill -HUP 1`.

`/bin/service` appends `<verb> <name>` to `/run/init.ctl` and sends
`SIGHUP`; init reads every line on its next pass, acts, and deletes the
file. **The signal cannot be the message** -- it carries no payload, and
a handler may do nothing but set a flag -- and the file cannot be the
signal, because with a service running init BLOCKS in `waitpid(-1)` and
would not read it until something died. Each half is doing the thing the
other cannot.

**The answer comes back the same way, as `/run/init.status`** -- one line
per service. init is the only thing that knows a service is down on
purpose: the process table shows an absence, and an absence cannot tell
`stopped` from `crash-loop` from "never declared". runit writes the same
file per service. This one is text rather than runit's packed binary, so
`cat /run/init.status` works on a machine whose `/bin` is damaged, which
is exactly when somebody wants it.

**It is published ON DEMAND and only when the machine is SETTLED, which
is two gates and both earn their place.** Nothing is written until a
doorbell has arrived, because there is no tmpfs here and every write is
a real disk transaction -- so `/bin/service`'s read half rings the bell
itself when it finds no file, and every later read finds one already
current. And nothing is written on a pass with a service in a restart
backoff or yet to announce itself, which is the honest description of a
file that says where things CAME TO REST.

The second gate was also forced. init writing one ~120-byte file at
0.8 s WEDGED THE COMPOSITOR -- it presented nothing at all, cursor
included, while `ps` still showed the desktop ready and accruing CPU
(3 runs in 3; a write at 1.5 s is harmless). That is a compositor bug
and it is filed with its measurement in `docs/roadmap/bugs.md`; deferring past
the startup is not a fix for it, and the entry says so. What made the
deferral the right call anyway is that it is what the file MEANS: the
same gate covers a desktop restarted with `service start`, which lands
in the same window.

**Both live in `/tmp` because that is the only runtime directory here.**
On a real system they would be under `/run`, whose one relevant property
-- it is a tmpfs, so it is empty at boot -- `/tmp` does not have
(`docs/reference/filesystem-layout.md` says it is not emptied). So init deletes
the control file at startup: a request left behind by a machine that
lost power is not a request, and obeying it would be a service stopping
itself on the next boot for no visible reason.

**An admin stop is its own flag, not the existing `stopped`.** A stopped
service is `SIGTERM`ed and therefore exits with `128 + SIGTERM`, which
`Restart=on-failure` and `Restart=always` both read as a failure to
recover from -- so reusing the "exited cleanly, stay down" flag would
have put the desktop straight back. The stop outranks `Restart=`
entirely, which is systemd's behaviour and the only one that makes
`service stop` mean anything.

**`sys_waitpid()` had to gain an interruptible sibling.** The wrapper
retries `-EINTR` on purpose -- a shell woken by its own child's SIGCHLD
must not have its wait fail underneath it -- which meant init went
straight back to sleep with the flag its handler had just set unread,
and `service stop` did nothing at all with no error anywhere.
`sys_waitpid_intr()` is a separate entry point rather than a flag, for
the reason `sys_waitpid_untraced()` is one: it returns something the
existing callers are written not to expect.

### Why `kill 1` worked, and what fixes it

`scheduler_kill()` has refused pid 1 since init existed. Signals then
added a SECOND way to terminate a process, and it does not go through
that function: when the victim is the process about to be resumed,
`do_default_action()` takes SYS_EXIT's path --
`syscall_process_exit_cleanup()` then `scheduler_on_exit()` -- which
never asks whose pid it is. So `/bin/kill 1` sent a SIGTERM that init
had no handler for, and init died. The desktop was reparented to the
kernel, orphans stopped being reaped, and nothing said anything.

The guard goes in `do_default_action()`, which is the one place the
default action is decided and therefore covers both branches. That is
Linux's `SIGNAL_UNKILLABLE`, and it keeps Linux's split: init still
CATCHES what it has installed a handler for -- which is what the
doorbell depends on -- and simply cannot die of what it has not. A fault
in init is unaffected, because a fault reaches ring 3 through
`signal_deliver_fault()` and never through the default action, which is
also what `force_sig()` arranges on Linux and for the same reason: a
pid 1 that segfaults should die and say so, not loop.

**The lesson is the one this tree keeps relearning**: when a subsystem
gains a second implementation, re-read every guard named after the
first. The invariant was tested -- `tools/tests/sweep/init_test.py` had a `kill 1`
check -- but it asserted `1 in ps`, and a zombie passes that.

## The argv vector is a flag on `SYS_SPAWN` and is sized by a length, not a terminator

`tosh` gained quoting on 2026-09-10, and quoting is worthless if the
kernel re-splits the result: `spawn_msg.args` was a space-joined string
the loader tokenised, so `echo "a b"` could parse perfectly in the shell
and still arrive as two arguments. Three ways to fix that were on the
table.

**Escape the string** -- backslash spaces, have the kernel unescape.
Smallest change, and the design `CreateProcess` has: a command LINE, with
every program (and `CommandLineToArgvW`) re-parsing it by rules nobody
quite agrees on. Every future spawner would have to learn the escape.
Rejected.

**A new field, or a new syscall.** `spawn_msg` grew a `flags` word
precisely so a capability of the act of starting a process could be
added without a second spawn; the file's own comment says the next
thing goes in the struct. A FLAG (`SPAWN_ARGV`) reinterpreting the
existing `args` pointer, plus one length field read only when it is
set, leaves every caller that predates it byte-for-byte unchanged --
and an old kernel refuses the unknown flag rather than silently
splitting the vector, which is what the "unknown bits are -EINVAL" rule
was for. Chosen.

**A vector, execve's shape,** was never in doubt; what its ENCODING
should be was got wrong once. The first version copied `env`'s
"a\0b\0\0" run, and the test's empty argument silently ended the
vector: `"a b", "", "c"` arrived as `"a b"`. The empty string is the
terminator, so the format cannot express it -- a known ambiguity of
Linux's `/proc/<pid>/cmdline`. `args_len` replaced the terminator; the
environment keeps its shape because an environment entry is never
empty. The vector includes argv[0], as execve's does, so a shell can
one day set it to what was typed rather than the path.

The kernel-internal representation became the vector as well, rather
than threading an "is this a string?" flag down to the loader: the
string form is split at the two edges it enters (`sys_spawn()` and the
kernel-side `scheduler_spawn_env()`/`elf_run_from_fs()` wrappers), and
`spawn_from_fs()`, `scheduler_spawn_group()` and
`elf_build_argv_on_stack()` know only vectors. Splitting once at the
edge is the same call as `elf_argv_from_string()` being one function:
two tokenisers would be two places to disagree about what a space is.

## An exec builds the new image before it touches the old one

POSIX says a failed `exec` returns -1 with the process unchanged, and
Linux honours it up to `flush_old_exec()` -- the point of no return is
as late as the checks can be pushed. SaunaOS pushes it later still: the
whole new address space, interpreter and stack are built by
`build_image()` (the half `spawn_from_fs()` already had) into a FRESH
PML4 while the caller's is untouched, and only a fully loaded image is
swapped in. A missing file, an unreadable ELF or an absent interpreter
all return `-errno` to a caller still running its old code; the
`fork_test` check "exec of a missing path returns -1/ENOENT to a live
process" is the positive statement of it.

**Why a fresh PML4 rather than reloading into the caller's:** the fd
table, the strace arm, shm maps, the futex wakeword and the accounting
are all keyed by the PML4's physical address, and every one of them
already has a "process gone" hook. Keeping the CR3 value would have
avoided `fd_rekey()` and `strace_rekey()` -- two small functions --
at the price of tearing down first, which is the failure mode above.

**`SYS_EXEC` takes `struct spawn_msg`.** An exec is a spawn into the
caller's own slot, and giving it a second message shape would have
been a second copy of the argv/env carriage and its refusals. The
fields only a child can take -- a stream, a group, `SPAWN_FOREGROUND`,
`SPAWN_TRACE` -- are refused with `-EINVAL` rather than ignored, the
same rule the flags word has always had.

**And no `CLOEXEC`.** A fork copies the whole descriptor table, an
exec keeps it, and nothing can mark one to close. The decision that
capped `spawn`'s inheritance at 0/1/2 already said a future fork would
copy everything; `fcntl(F_DUPFD, FD_CLOEXEC)` is on the ported-shell
list and the flag is one bit in `struct fd_space` when a program needs
it. A shell written against fork closes what it must in the child, as
every shell does.

## sigsuspend is the one wait that is never restarted

Every blocking syscall here is woken the same way: `scheduler_signal_raise()`
finds the parked process, rewinds RIP back over the two bytes of `int
$0x80`, and lets it re-enter the kernel at the same call with its
arguments untouched. That is what makes `SA_RESTART` possible at all,
and it is right for `read`, `waitpid` and every other call whose job is
unfinished when a signal interrupts it.

It is wrong for `sigsuspend`, whose job is finished the moment a signal
arrives. Restarted, it re-installs the same mask and parks again, and
the caller never reaches the line that reads what its handler set. A
shell's wait loop is exactly that shape -- `while (!gotsigchld)
sigsuspend(&oldmask);` -- so the symptom is a shell that hangs after its
first background job, with nothing in the log and the process sitting in
a legitimate-looking `block(signal)`.

So the wait REASON carries the exception: `SCHED_WAIT_SIGNAL` is woken
by writing `-EINTR` into the saved trapframe instead of rewinding.
Linux spells the same thing `ERESTARTNOHAND`, decided per syscall rather
than per wait; a reason is the cheaper carrier here because this kernel
has exactly one call that needs it and the reason is already stored.

**Three things had to be true besides, and each was found by a test
rather than by reading:**

- **The mask is unwound in TWO steps, not one.** POSIX runs the handler
  under the mask `sigsuspend` installed and restores the previous one
  when the handler returns. Restoring it before building the signal
  frame is the obvious implementation and it deadlocks the common case:
  a shell suspends with everything blocked, so the restored mask blocks
  the very signal that ended the wait and the handler never runs. The
  pre-suspend mask is therefore installed just long enough for
  `push_signal_frame()` to record it as the sigreturn mask, and the
  suspend mask is put back for the handler's duration. That is Linux's
  `saved_sigmask`.
- **The unwind must not happen while the process is still parked.** The
  trap that parks a process runs its own tail afterwards, where "armed"
  and "current" are both true and nothing has happened yet. Unwinding
  there put the old mask straight back and left the process asleep under
  it forever. `scheduler_sigsuspend_take()` refuses while the slot is
  `SCHED_BLOCKED`.
- **The wait channel cannot be the process slot's own address.**
  `scheduler_wait_chan_pid()` already returns it, and that is the channel
  a child's exit wakes with `SYS_RETRY` -- so a `sigsuspend` parked there
  returned -4095 the moment any child died, which reads exactly like the
  syscall being wrong rather than like a collision. It parks on the
  address of a field inside the slot instead.

**Why a syscall at all**, rather than `sigprocmask()` plus a `pause()`:
a signal arriving between the two is lost, and the process sleeps
forever. One syscall, with interrupts off across both the check and the
park, is what closes that window -- the same argument that makes
`scheduler_block_current()` safe against an IRQ pushing an event.

## The spawn's string form splits with quotes, because its caller has no lexer

`SYS_SPAWN` takes arguments two ways: a VECTOR (`SPAWN_ARGV`), which a
ring-3 shell builds after its own lexer has run, and a STRING, which
`elf_argv_from_string()` splits into a vector at the edge. The string
form split on spaces and nothing else, which made a quoted argument
impossible to express through it -- `tosh -c 'echo hi'` typed at a `#`
prompt arrived as `'echo` and `hi'`, was rejoined by tosh into one word
and looked up as a program named `echo hi`.

Linux has no such decision to make: `execve` takes a vector, the kernel
splits nothing, and every quoting rule lives in the shell. Windows does
the opposite -- `CreateProcess` takes a command LINE, and the callee's
runtime splits it (`CommandLineToArgvW`), which is why quoting rules on
Windows are a property of the C runtime rather than of `cmd.exe`.

SaunaOS keeps both forms, so it had to pick where the string form's
quoting lives, and there are only two answers:

- **Give the ring-0 shell a lexer** and always spawn a vector. It is the
  POSIX shape and it puts the rule in one place -- but the ring-0 shell
  is the `rescue` target, deliberately shrinking, and this would grow it
  by the one piece of code the ring-3 shell exists to own.
- **Split with quotes at the edge**, Windows' shape. One function, no
  new state, and it fixes every string-form caller at once: `rm "my
  file"` at `#` now means what it says.

The second, with the cost stated rather than hidden: there are now TWO
implementations of one set of rules, and this project's usual answer to
that is a shared case table (`kfmt_cases.h`, `klineedit_cases.h`). A
table is not workable here -- tosh's lexer also produces operators and a
word array, and the kernel's produces a NUL-separated vector -- so what
keeps them equal is that both answer the same CASES:
`userland/tests/argv_test.c` drives the string form and the vector form
through one probe, and `kernel/proc/elf_test.c` checks the splitter
directly, with the same inputs.

An unterminated quote is REFUSED rather than guessed at, so the spawn
fails and nothing runs -- the same rule every other parser here follows.
The caller sees a failed spawn, which is what the `#` shell reports.

## A slot being built is claimed by a flag, not a new process state

A spawn picks a free slot, then reads the ELF from disk -- which sleeps
since disk waits park -- and only marks the slot READY at the end. The
slot stayed `SCHED_UNUSED` in between, so a second spawn in that window
took the same slot: both filled it, and the first child never existed.
Its descriptor table was never released, so a parent reading the
child's stdout pipe waited forever (`argv_test` in `block(pipe)`, about
1 full-suite run in 5), and a parent in `waitpid()` could lose its
child outright. Proven with a probe: the orphaned table had been opened
by the parent's spawn and was owned by no process.

Linux gets the same guarantee from `TASK_NEW`: the task is in the table
from the start, in a state nothing schedules, kills or reaps, and
`wake_up_new_task()` publishes it. **SaunaOS uses a flag instead**
(`g_slot_claimed[]`, `slot_claim()`), which only the four allocators
consult -- spawn, fork, thread create and the test fabricator. Every
other scan of the table still sees `SCHED_UNUSED`, "not a process",
which is exactly what a half-built slot is. A new state would have been
correct too, but `scheduler.c` compares against the states in about
sixty places, and any one that treated the new state as live would
have made a half-built slot killable, waitable or schedulable. The flag
changes four call sites and nothing else can observe it.

Measured: 0 pipe hangs and 0 vanished children in 20 full-suite runs
after it, against 4 pipe hangs in 25 before.

## A process with a thread parked mid-call dies when that thread leaves the kernel

A single-threaded process killed while parked inside kernel code already
died on its way out rather than where it slept -- Linux's D state -- so
that its C frames could release the locks they held. Its THREADS were not
covered: `group_release_threads()` freed every sibling where it stood,
and a sibling parked in a disk wait holds the disk lock (`g_ata_lock`)
and often a mount's lock. System Update hashes files on a pthread from
the moment it opens; killing it mid-check left `g_ata_lock` owned by a
pid that no longer existed, toywm blocked on it while holding the root
mount's lock, and the whole desktop froze for good (reproduced 1 in 1,
the owner read with gdb).

**What Linux does.** `exit_group()` does not free sibling threads; it
sends each one SIGKILL (`zap_other_threads()`) and lets each leave the
kernel at a safe point. The `mm` is refcounted (`mm_users`), so the
address space lives until the last thread drops it, and the group leader
stays an unreapable zombie until its thread group is empty
(`delay_group_leader()`).

**SaunaOS copies that shape without the refcount.** Whoever ends a process
-- `scheduler_kill()` for a victim, `scheduler_exit_group()` for the
running thread's exit, fault or fatal signal -- first asks whether any
OTHER thread of the group is parked mid-call. If none is, nothing changes.
If one is, the death is deferred: every other thread gets a pending
SIGKILL (a mid-call one keeps it until its call completes, which is
`scheduler_signal_raise()`'s existing rule), the address space and fds
are left alone, the leader's slot becomes a ZOMBIE that `scheduler_poll()`
refuses to reap (`group_dying`), and the first death's exit code is kept.
The last thread out sees no parked sibling and runs the ordinary exit --
cleanup, zombie, parent notified -- with that code.

**Why "is a sibling parked" instead of a count of live threads**: a
thread in ring 3 or parked at a syscall ENTRY holds nothing, and freeing
it outright is what the code always did and is still correct; only a
context with live kernel frames can be holding a lock. Asking the one
question that matters keeps the common exit exactly as fast and as
simple as it was.

**The one shape that must not come back**: the pair
`syscall_process_exit_cleanup()` + `scheduler_on_exit()` at an exit call
site. It destroys the address space before anything can ask about
siblings, so every whole-process exit goes through
`scheduler_exit_group()`. Measured after the fix: ten kills of System
Update at delays from 0.5 to 10 s, seven of them landing mid-call and
deferred, the desktop alive after all ten and nothing left unreaped.

## Pids cycle, and a pid is a field of its slot

A pid was its slot's index plus one, so a reaped pid went to the very
next spawn -- every launch of one app was pid 4 -- and anything still
holding the old number (a parent, a terminal's owner, a test's "missing"
pid) named a stranger. It also meant the process table could never be
anything but a fixed array: the identity was arithmetic in some eighty
places, and the first pass at changing it found code that indexed
`procs[]` with a pid, and the kernel mutex handing a lock to `pick + 1`.

**What Linux does.** Pids are allocated past the last one handed out, up
to `pid_max` (32768 by default), wrapping to `RESERVED_PIDS` (300) so
low pids stay with early daemons; a `struct pid` lives on while a process
group or session names it, so a group's number is never reissued to a
stranger; and a pid is looked up through an IDR, never derived.

**SaunaOS copies that shape.** `procs[i].pid` is set in `slot_claim()` and
cleared in `slot_free()`; `pid_slot()` maps a pid through a flat 64 KiB
table (at 32k pids a flat array is the IDR's job without the tree) and
checks the slot still holds it, so a racing lookup misses rather than
misnames. Allocation skips pids in use -- zombies included, since a
zombie keeps its map entry until reaped -- and pids still named as a
pgid or sid by any slot, the field compare that stands in for
`struct pid`'s refcount. init stays pid 1 by being spawned first, as on
Linux. The kernel debugger's thread for the kernel context moved from
1000 to `SCHED_PID_MAX`, the first number no pid can be.

This is the step that lets the process TABLE become RAM-sized (a later
entry): with no code deriving one from the other, the table's size and
the pid space are independent.

## The process table is sized from RAM, and kernel stacks come 64 at a time

The process table was a static array of 64 slots, each embedding its
exec path and current directory (8 KiB of the 9.8 a slot was), beside a
static array of 64 guarded 20 KiB kernel stacks. 64 was a number, not a
property of the machine: a laptop with 8 GiB stopped launching at the
same count as a 512 MiB VM, and a leak of 36 zombies was enough to stop
the desktop opening anything.

**What real systems do.** Linux computes `threads-max` at boot so that
task structures and stacks may use at most an eighth of RAM
(`set_max_threads()`, floor 20) and allocates each task as it is created.
Windows has no fixed count at all: kernel memory is the limit.

**SaunaOS takes Linux's limit and allocates in between.** The limit is
`RAM / 8 / (slot + stack + ext)`, floored at one chunk (64, what the
table always had) and capped at `SCHED_PROCS_CEILING` (8192, so the pid
space always has room for each slot's pid, group and session): 2212 at
512 MiB, 8192 at 2 GiB. Then, the choice the maintainer made between
three shapes:

- **The slot table is allocated whole at boot, but slim**: the exec path
  and current directory moved into a per-slot `ext`, so a slot is 1.6 KiB
  and the whole table 13 MiB at the cap. Eager, so every scan can index
  `procs[]` with no lookup and nothing can find a slot half-allocated.
- **Kernel stacks and `ext` come in chunks of 64**, allocated the first
  time a slot past the last chunk is claimed (`slot_grow()`, under the
  preemption guard -- the frame allocator and the page split sleep on
  nothing). Each stack's guard page is unmapped as its chunk arrives;
  past the boot pool of four page tables, the split takes a table from
  the frame allocator.
- **A chunk is kept once used.** Freeing one would mean mapping its guard
  pages back before handing the frames on, a primitive nothing else
  needs; peak use stays allocated, and is at most an eighth of RAM by
  the limit's construction. The rejected alternatives were everything
  eager (236 MiB pinned at 2 GiB for slots most boots never use) and
  everything freed on demand (that missing primitive).

**Every scan stops at `g_slot_end`**, one past the highest slot ever
used, so a loop over the table costs what has been used rather than the
limit -- the timer tick walks the table, and 8192 slots per tick would
have been the cost of a feature nobody uses. It only rises, which keeps
it race-free; a machine that once ran 200 processes scans 200.

**Three things that scaled with the table had to change shape**, and
each would have failed only at a size no test reached: fork's list of
pinned frames was a stack array of the whole table (64 KiB at the cap,
past the 16 KiB stack) and is counted and allocated; futex's wakeword
table is allocated at the first registration; the fd-space table grows
by doubling like the descriptor table beside it.

## A reboot asks init; SYS_POWEROFF stays a plain stop

`reboot` and the desktop's Restart used to call `SYS_POWEROFF`, which
stops the machine at once: every service vanished mid-write. Real
systems put PID 1 in the middle -- `systemctl reboot` asks systemd,
which stops units in reverse dependency order before `reboot(2)`;
sysvinit runs its `K` scripts and `killall5` -- and keep the syscall
itself immediate, with `reboot -f` as the way around the manager.

SaunaOS does the same. The callers ask init over its channel
(`INITCTL_REBOOT`/`INITCTL_POWEROFF`, through `uinitctl_shutdown()`),
init stops the services in the reverse of its start order and then
everything else, and only init calls `SYS_POWEROFF`.

**Rejected: the kernel redirecting `SYS_POWEROFF` to init** for every
caller but pid 1. It would catch a future caller that forgot the helper,
but it puts a policy in the kernel, and the paths that must NOT wait on
ring 3 -- the kernel shell's and the debug console's -- would need a
flag to get past it. One helper with four callers is cheaper than that.

**The request is answered before anything stops**, because its sender
is among what gets stopped. When init does not answer (no channel, no
reply in 2 s) the helper stops the machine directly, and `reboot
--force` does so on purpose: a wedged init must not make a machine
impossible to restart. init serves the channel while services are still
starting too, or a `reboot` typed during boot would always take that
fallback.

**One service at a time, five seconds each by default** (`StopTimeout=`).
systemd stops independent units in parallel; with about ten services
that saves nothing worth a dependency graph walk, and a sequence is
what the console can report line by line. Five seconds, not systemd's
90 or launchd's 20, for the readiness timeout's reason: on a machine
with one console a long silent pause reads as a hang.

## Two scheduling classes: realtime above fair, and nice is a share

Until 2026-10-10 a process had one number, nice -20..19, and the picker
treated it as a STRICT RANK: any runnable process at a better level ran
before everything below it, with fair sharing (`vruntime`) only inside
one level. That was built for one measured reason -- a ring-3 audio
driver woken by its device had to beat the rotation (above, "A wake
preempts only from a better level") -- and it left three things wrong.
The compositor and a busy app were peers, so an actively working app
degraded the desktop. A nice value meant something no port expects:
nice 19 never ran while anything at 0 wanted the CPU, and nice -1
starved the machine if it spun. And any process could set any pid to
-20, since nothing checked.

**What real systems do.** Linux has scheduling CLASSES, compiled in and
queried in a fixed order -- stop, deadline, RT (`SCHED_FIFO`/`SCHED_RR`,
1..99), fair (CFS, EEVDF since 6.6), idle -- and nice is only a WEIGHT
within fair (`sched_prio_to_weight[]`, ~1.25x a step). RT is guarded
twice: `sched_rt_runtime_us` caps all RT at 950 ms of each second, and
`RLIMIT_RTTIME` signals one task that runs too long without blocking.
Raising either needs `CAP_SYS_NICE`, or asking rtkit, which grants RT
within limits. KWin runs its main thread `SCHED_RR` (the binary carries
`CAP_SYS_NICE`) with `SCHED_RESET_ON_FORK`, so what it starts is
ordinary; Mutter can ask rtkit for the same. PipeWire's data thread is `SCHED_FIFO`. Windows
uses one number but in two bands -- 16..31 realtime, 1..15 dynamic --
and MMCSS raises audio threads into the realtime band, then drops them
back when they overrun their reserved share. Pluggable schedulers were
proposed for Linux for years and refused; `sched_ext` (6.12) is BPF
experimentation, not how Linux schedules.

**What SaunaOS does: Linux's shape, two classes, sized down.**
- **`SCHED_FIFO`/`SCHED_RR` at 1..99 run before every `SCHED_OTHER`
  process**, highest priority first. Within one priority, FIFO order:
  a stamp (`rt_seq`) taken when a process goes to the BACK -- a wake,
  an RR slice's end, a yield -- and kept when it is preempted, so a
  preempted FIFO process resumes at the head as POSIX requires. No
  queues: the picker already scans the table, so a stamp is the whole
  data structure.
- **`SCHED_OTHER` is the old least-`vruntime` rule with nice as CFS's
  weight**: run time is added divided by the weight. The kernel context
  takes part at nice 0.
- **Only init may make anything more important** -- RT, a lower nice,
  or any change to another process; anyone may make itself less
  important (`-EPERM` otherwise). There are no users here, so
  `CAP_SYS_NICE` has one holder, and a service asks through systemd's
  `CPUSchedulingPolicy=`/`CPUSchedulingPriority=`/`Nice=`
  (`data/etc/services.d/README.md`). The obvious alternative, a
  self-raise like the driver's old `setpriority(-10)`, is exactly the
  any-process-can-take-the-machine hole this closes.
- **RT is never inherited** -- `SCHED_RESET_ON_FORK`, always on, for all
  three ways a slot is made. A realtime compositor spawns every app; an
  inheriting class would have made the whole desktop realtime.
- **Two guards, because a spinning RT process owns the machine.** A
  WATCHDOG: one that runs `kernel.sched.rt.watchdog_ms` (1000) without
  BLOCKING -- a yield does not count -- is moved to `SCHED_OTHER` and
  logged, MMCSS's demotion rather than `RLIMIT_RTTIME`'s SIGKILL, since
  the processes this protects (the compositor, the sound driver) are
  ones nobody wants killed. And a THROTTLE: all RT together gets
  `kernel.sched.rt.runtime_ms` (950) of each second while an ordinary
  process wants the CPU. Unlike Linux's it is WORK-CONSERVING -- a
  throttled RT process still runs when nothing ordinary is READY, since
  idling then helps nobody -- and the kernel context does not count as
  wanting the CPU, being the idle loop far more often than the shell.
  The watchdog is the one that ends the episode; the throttle keeps a
  shell alive for the second before it does.
- **A `SCHED_FIFO` process has no slice, only the guards**, so the
  timer still comes round every `kernel.timeslice_ms` to check them --
  without that a FIFO process is never billed and the watchdog never
  fires.

**Measured 2026-10-10**, KVM with a TSC clocksource,
`latency_under_io.py --load cpu` (four busy ordinary `spin_test`s, 15 s),
one build, toywm's descriptor with and without its two CPU lines: the
compositor's frame-wake lateness was 65 us average and 975 us worst as
an ordinary process, against 8-9 us average and 30-34 us worst as
`SCHED_RR 1` (two runs). And a `SCHED_FIFO 50` service that never
blocks was throttled at 950 ms and demoted at 1003 ms, while init's own
"started" line waited for the throttle -- which is the class doing what
it says.

**Not done, deliberately.** No deadline class, no idle class, no per-process
`RLIMIT_RTTIME` (one machine-wide figure until a second caller wants a
different one). And no plugin interface -- a seam with one
implementation behind it is unvalidated (`struct win_transport`); two
concrete classes with two real users is the honest version of the same
idea.

## Realtime for a program started by hand: init checks the PROGRAM

Until 2026-10-16 only a service could be realtime, through its
descriptor; a `snddrv` started by hand for a USB DAC A/B ran ordinary
whatever it wanted. Now a program ASKS init (`INITCTL_REALTIME` on its
control channel; `uinitctl_realtime()`, `chrt`), and init grants it
when the target pid's program is listed.

**What real systems do.** Linux has three routes past `CAP_SYS_NICE`:
`RLIMIT_RTPRIO` from `limits.conf` (the "audio group"), file
capabilities (`setcap cap_sys_nice+ep`, recomputed at every `exec`), and
rtkit -- a privileged D-Bus daemon PipeWire asks with
`MakeThreadRealtime`, which caps the priority, wants `RLIMIT_RTTIME`
set first, rate-limits per user and demotes everyone if its canary
starves. Windows' MMCSS raises a thread that names a task CATEGORY
(`AvSetMmThreadCharacteristics("Pro Audio")`), bounded by the category,
not by which program asked.

**What SaunaOS does: rtkit's shape, keyed on the program.**
- **The PROGRAM is checked, never the asker's say-so**: init reads the
  target pid's exec path (`QUERY_PROCPATH`, the kernel's record of what
  it was spawned or exec'd from) and matches it exactly. Matching the
  24-byte name would let any copy called `snddrv` qualify. There are no
  users, so this keeps a program from going realtime by ACCIDENT; it is
  not a security boundary, since anything may write `/bin`.
- **Two lists, one vocabulary.** A loaded service whose `Exec=` is the
  program and whose `CPUSchedulingPolicy=` is realtime lists it at that
  class -- so the service and the same binary by hand cannot disagree,
  and nothing needs a second file. `/etc/realtime.d` lists a program
  that is no service, with the same three keys. Both are read per
  request: an edit counts at once.
- **The listed priority is a CEILING, and above it is REFUSED**, not
  lowered -- a parser rejects rather than guesses.
- **AN EXEC ENDS RT** (`scheduler_exec()` resets the class, keeping
  nice). The grant was for a program; kept, a listed program could exec
  an unlisted one into RT. Linux keeps the class across exec, but its
  equivalent right -- a file capability -- is recomputed there, which is
  the same rule seen from the other end.
- **`SPAWN_STOPPED`**, Windows' `CREATE_SUSPENDED`: `chrt PRIO PROGRAM`
  spawns the program stopped, asks, then continues it or kills it, so a
  refused program never runs (Linux's `chrt` fails before its exec). A
  stop sent after an ordinary spawn could lose the race to the child's
  first slice. Armed and consumed like `SPAWN_SANDBOX`.

**The case against, recorded.** The roadmap said to wait for a second
hand-started program; the maintainer asked for it now. What it costs is
a verb, two small lists and a spawn flag, and the kernel's two RT guards
already bound what a mistaken grant can do.

## A sandbox is a promise set and a path list

Chosen 2026-10-16, for the Web Browser's content process (the roadmap's
"a sandboxed content process"): stage 5 had split NetSurf into a process
per tab, which isolated a crash and nothing else -- a page that took the
engine over could open sockets, spawn, write anywhere and read `/home`.
SaunaOS had no per-process restriction of any kind and no users.

**What real systems do.** OpenBSD's `pledge(2)` drops named GROUPS of
syscalls (`"stdio rpath inet"`) and kills a process that steps outside
them; `unveil(2)` hides every path not listed and answers ENOENT for
it; both only shrink, and a program unveils its few paths and locks.
Linux's seccomp-bpf filters syscall NUMBERS and register arguments but
cannot see a path behind a pointer, which is why Chrome's Linux renderer
sends every open to a BROKER process and adds namespaces (and Landlock
exists now) for the filesystem. FreeBSD's Capsicum `cap_enter()` removes
every global namespace -- nothing can be opened by name, only used
through descriptors already held. Windows runs Chrome's renderer with a
restricted token at Untrusted integrity, in a job object that forbids
child processes, with win32k syscalls disabled. Every browser keeps
`file:` away from the renderer: the browser or network process reads
local files, and only for a navigation the user made.

**What SaunaOS does: OpenBSD's shape, plus a parent's word.**
- **One `PROMISE_*` bit per group, in every row of
  `abi/syscall_rows.h`.** The dispatcher tests the row's bit, so the
  check is one pointer test for an unsandboxed process and needs nothing
  per handler; a call that does two things asks for its second bit by
  argument (`open` for writing, a setting write, `kill` of another pid,
  creating a beacon). seccomp's numbers were rejected because they would
  need a broker for every file the engine reads -- its fonts on every
  page; Capsicum's because NetSurf opens by name and SaunaOS has no
  `openat` family.
- **An unveil list, grown as paths are added, checked in
  `resolve_user_path()`**, which every path-taking syscall already
  called -- so a new one cannot skip it. On the resolved STRING: sound
  while no symlink is followed (`tfs3.c` follows none); one that is
  must be checked again at its target, as OpenBSD's `namei` does.
- **Shared memory is in the list too, as `shm:<name>`.** A public
  object is how a process reaches a SERVICE (a beacon), so once
  anything is unveiled a sandboxed process opens only the beacons it
  names. An object it created, or one GRANTED to it, needs nothing --
  a grant already names this process. Creating a public object is its
  own promise (`publish`): a page must not squat a service's name.
- **`SPAWN_SANDBOX` narrows a child before its first instruction.**
  pledge is self-applied on OpenBSD; here the spawner can apply it as
  well, so a child that forgets, or is not the program the parent
  thinks, still starts without a socket -- Chrome's renderers start
  sandboxed for the same reason. Armed and consumed like the strace arm,
  since a spawn sleeps loading its ELF.
- **`query` is asked by CLASS: the wall clock is `stdio`'s, every other
  record `query`'s** (2026-10-16). `clock_gettime(CLOCK_REALTIME)` reads
  the `QUERY_CLOCK` record, and "time" is in `stdio` by the ABI's own
  definition -- OpenBSD's too, where `sysctl` under pledge is allowed
  for a short list of MIBs and refused for the rest. So the row is
  `stdio` and `sys_query()` asks for `query` unless the record is the
  clock. Found when Duktape's `Date` killed the engine; `time()` had
  never noticed, as it reads the RTC call.
- **A broken promise KILLS (SIGSYS, with a crash report naming the call
  and the promise); a hidden path is ENOENT.** OpenBSD's split: an
  exploit gets no second try, while an engine asking for a file that is
  not there is ordinary and must not cost the page.
- **`file:` pages are read by the APP (`uui_webview`), and only for a
  process started for a local page the app navigated to** (`--files`) --
  any `file:` page, the engine's own start page included, whose links
  lead to local pages.
  A web page's request is refused (403), so is a web page opening a
  local file in a new tab, and a local page leaving for the web goes to
  a fresh process (`WV_SWAP`, Chrome's process swap) -- file access
  never meets a web page. The engine reads its own stylesheets and start
  page itself (`WEBVIEW_ENGINE_FILES`), through NetSurf's own fetcher
  behind a `--wrap=fetcher_add` dispatcher.
- **Channels are checked both ways.** `SHM_FROM` opens an object only
  if a given pid created it: a `uchan` client refuses a beacon whose
  `server_pid` is not its creator, the engine accepts only its own app
  as server, and a server adopts a ring only from the pid in its name.
  `shm_unlink` became the creator's alone -- before, any process could
  unlink a running server's beacon and publish its own.

**What it does not buy.** Without KPTI a ring-3 process on a
Meltdown-affected CPU (the ASUS's Broadwell) can read kernel memory, so
there the sandbox stops a compromised page from USING the system, not
from reading it (the roadmap's KPTI line). The engine still asks the app
and webnet for whatever they give any page. And it is the sandbox of a
system with no users: when users arrive, a uid sits beside it the way
Linux has both permissions and seccomp.

## A sandboxed program that must start another asks a broker started before the sandbox

Chosen 2026-10-21 for `WinHelp()`. `w16` runs an untrusted Windows program
without a `proc` promise, because the program is code on an emulated CPU
and nothing it does should be able to start anything. But F1 has to open a
window.

Granting `proc` hands a compromised emulator every program it can name.
Pledging a launcher does not work, which was found rather than argued: a
child inherits its parent's promises AND its unveiled paths
(`abi/sandbox_abi.h`), so a broker that pledged `stdio rpath proc` and
unveiled only the viewer started a viewer that could not open a window --
the viewer's own `unveil("/", "r")` failed and it exited before drawing.

So `w16` starts `/bin/hlpbroker` BEFORE its own sandbox closes and keeps the
write end of the pipe that is its standard input; `WinHelp()` writes one
tab-separated line, `OPEN` and its options and the file's path, or `QUIT`.
The broker is not sandboxed and is harmless by how little it does: one
fixed program, options checked one at a time, an absolute path, a bounded
line. It is OpenBSD's privilege separation, `ssh` beside `ssh-agent`,
rather than a sandbox with a hole in it. Lines are tab-separated because
`sys_spawn()` splits at spaces and a keyword may hold one; the argv goes
to `sys_spawn_argv()` as a vector. It exits when the pipe closes and
leaves the window open, as closing it is the user's, as with Windows Help.

## `run` spawns a real process; the legacy loader is a KTEST's only

The shell's `run <name>` used to load the program with `elf_run_from_fs()`
and `process_run_ring3()`: ring-3 code on the kernel's OWN context -- pid
0, no scheduler slot, interrupts off and rotation frozen while it ran.
Every sleeping lock its system calls took (a file descriptor's, the ATA
driver's, `seek`, the query registry) was therefore taken from a context
that can neither sleep nor be rotated away, and behind a holder asleep in
a disk wait that spins forever. `kmutex_lock()` reports such a take on
entry; `usertest_run.py` logged 8 per run, and the one recorded gate
wedge (`usetting_test`) was exactly that.

`run` now does what a bare name does: `scheduler_spawn_attached()` and
the scheduler_poll/hlt wait loop, then prints the same `Process finished.
Exit code: N` banner -- 139 for a segfault, since a fault with no handler
reports 128 + its signal (2026-11-10); `CRASHED` is the legacy loader's. Two forms still differ in reporting only.
What it gained for free: a pid and a slot (SYS_SLEEP, waitpid, children,
SYS_DEV_CLAIM, strace, live modes, a font mapping, a crash report),
dynamic executables and `#!` scripts (it goes through `build_image()`),
and no filesystem lock held for the whole run.

`elf_run_from_fs()` remains, with one caller: the `[sched]` KTEST that
runs a scheduled process beside a legacy one, which is the only thing
still exercising `process_run_ring3()`. `usertest_run.py` fails on any
"taken from atomic context" line (its `atomic_context` result), so the
class cannot come back unnoticed.

**What real systems do.** Linux runs no user program on a kernel context:
even PID 1 is an ordinary task, and `execve` replaces the image of a
task that already has a stack, an mm and a scheduler entity, so
`might_sleep()` is valid in every syscall path. SaunaOS now follows.
The legacy path predates the scheduler and survived only as
the "explicit, demonstrative" form of `run`.

## An exec's arguments are sized to the call, up to 256 KiB, and a fault reports its signal

**The arguments.** A spawn's or exec's argument vector was capped at
1024 bytes (`SPAWN_ARGS_MAX`), and every buffer on the way -- libsys's
flattening, the syscall's copy, the kernel's split of the string form --
was that size, with the strings laid into the ONE top stack page. A
native toolchain found it within minutes (`docs/design/cc-design.md`, stage 5):
a `cc` or link line, or make's `sh -c` recipe, past 1 KiB failed to start
and said nothing. The cap is 256 KiB now, and nothing is that size: the
kernel allocates what the call carried, maps as many top stack pages as
the strings need (at least the usual working set) and lays them across
the frames, and libsys keeps its small static buffer for the common case
and maps an anonymous one above it, released after the call. Linux allows
2 MiB, a quarter of the stack rlimit; `elf_argv_stack_pages()` keeps that
quarter rule against `UADDR_STACK_MAX_PAGES` for a vector of many tiny
strings, whose pointers cost more than its bytes. 256 KiB rather than 2
MiB because the kernel copies the whole vector into its heap before the
image exists, and that is the largest single allocation a spawn makes.
An oversized vector is `E2BIG`, never `EINVAL`: libsys reads `EINVAL` on
a vector as "a kernel from before `SPAWN_ARGV`" and retried with the
string form -- which cut the line at 1 KiB, so the child ran with part
of its arguments. That fallback now refuses a line it cannot carry whole.

**The environment** (2026-11-18) is sized the same way and shares the
one budget: argv and the environment together are at most
`SPAWN_ARGS_MAX`, and past it is `E2BIG` whichever part tipped it. It had
a fixed 2 KiB of its own (`SYS_ENV_MAX`), refused past that. POSIX's
`ARG_MAX` counts both, and Linux charges both against one quarter of the
stack rlimit, so `sysconf(_SC_ARG_MAX)` now answers the POSIX question.
Separate ceilings were the alternative, and were declined: they double
the kernel's largest spawn allocation -- the reason the ceiling is 256
KiB rather than Linux's 2 MiB -- and leave `_SC_ARG_MAX` answering half
the question. The kernel measures the blob in chunks that never cross a
page, allocates exactly that and re-checks the terminator after the
copy (another thread may rewrite it in between). The environment is
copied AFTER the arguments, so it is charged what they left, including
the string form's split vector, which libsys cannot count, and with no
arguments the path the loader still places as argv[0]. An unreadable
environment is `EFAULT`, never `EINVAL`, which libsys would take for a
kernel without `SPAWN_ARGV` and retry with the arguments joined. A caller
packing arguments up to the budget leaves room for the environment it
passes: `uargbatch()` subtracts what `environ` takes, as GNU xargs
subtracts the environment from `ARG_MAX`.

**The fault.** A ring-3 fault with no handler ended the process with
exit code -1, which no `WIF*` macro decodes: `waitpid()` succeeded and
the status said neither "exited" nor "signalled", so a shell or make
could not tell a crash from anything else. It reports 128 + SIGSEGV,
SIGILL or SIGFPE now -- the code a signalled child reports everywhere
else (`signal_abi.h`) -- with SIGSEGV for a vector that maps to none.
Linux reports the same signal; the desktop's crash hold already counts a
core-dumping signal as a crash (`win_role.c`).

## An administrator at the machine may choose Allow alone, and a remembered password still shows the prompt

Maintainer's picks, 2026-11-26. With a password set, every elevation
(Disks, Software, the clock) asked for it, and the person asked for UAC's
consent prompt as an option. Real systems split three ways: Windows asks
an administrator Yes/No by default and a standard user for credentials
(the UAC slider); macOS always asks for the password; sudo and polkit
ask for it and then keep it for about five minutes, after which nothing
is asked at all. SaunaOS takes both of the first and third shapes as one
machine setting, `login.admin_prompt`: the password every time (the
default), the password then 5 or 15 minutes of Allow alone, or Allow
alone.

**Consent is safe only because no program can press the prompt**: the
compositor draws it, and the kernel lets one program inject input
(`SYS_INPUT_INJECT` checks for `remoted`), as UAC's secure desktop keeps
a program off its own prompt. So it covers the desktop's prompt alone:
`sudo` reads a terminal any program in the session can write to, and a
remote session is not the person at the machine -- both still need the
password.

**Inside the remembered minutes the prompt is still shown**, saying when
the password was given. sudo's timestamp and polkit's `auth_admin_keep`
grant silently, which would give root to any program run in those
minutes without anyone seeing it ask. The remembered password lives in
privd's memory only, per account, and is forgotten on a lock, a return
from the saver or a dark screen, a sign-out and a boot.

**Asking less is asked; asking more is free.** Changing the setting is a
privd action (the file is root's): to a choice that asks less it needs
the password even under `consent` -- otherwise one click would turn the
password off for good, which is why changing the UAC slider asks too --
and to one that asks more it is the seat's, like turning automatic
sign-in off.

## A Standard account's change is signed by an administrator, refused when none has a password, and never remembered

Maintainer's picks, 2026-11-27 (users D3b2b), from a mockup canvas of
three shapes. Until then privd refused a Standard account outright.
polkit's `auth_admin` has its agent authenticate one of the
administrator identities (`wheel`), and KDE's agent puts them in a
drop-down; Windows' UAC credential prompt shows one administrator's tile
and "More choices"; macOS asks for a typed name. SaunaOS takes KDE's
drop-down: one extra row in the prompt it already has, and any number of
administrators. privd sends who may sign in the prompt record's `admins`
field and checks the one the verdict names: listed, still in `wheel`,
still with a password.

**An administrator with no password cannot sign.** Allow alone would let
anyone at a Standard account approve their own change, so the Standard
type would mean nothing on the default image, whose `user` has no
password. Such a machine's prompt says why and offers only Close.

**A signature is never remembered.** `login.admin_prompt`'s minutes are
kept per account for the administrator's OWN prompts. Extending them to
a Standard account (polkit's `auth_admin_keep`) would let anything that
account runs in those minutes be allowed with no password at all; UAC
asks for credentials every time.

**Never on a terminal.** `sudo` and `upriv_action_tty()` refuse a
Standard account before asking: a terminal is writable by any program in
the session, and the desktop's prompt is the one surface no program can
answer for the person.

## File permissions are asked at the syscall boundary, and `/etc` stays the desktop's behind a sticky group bit until stage D

Picked 2026-11-24 (`docs/design/users-design.md`, stage C; `kernel/fs/fsperm.c`,
`kernel/fs/fs_syscalls.c`'s `resolve_user_path()`, `data/etc/owners.conf`).

**The check is a parameter of `resolve_user_path()`, not a call inside
`vfs.c`.** The plan said "one check in `vfs.c`", as Linux's
`inode_permission()` sits under its path walk. Here the VFS is also the
kernel's own file API -- the ELF loader reads a program's libraries
through it, init's `/run` files and the panic store's dump go through
it -- and a check there would refuse the kernel on behalf of whichever
process happened to be on the CPU. Linux avoids that by giving kernel
threads root's credentials; this kernel has no per-thread credential
for its own work, so the honest place is the one boundary every path
from ring 3 already crosses: the call that copies the path in and asks
the sandbox. Making the question a PARAMETER there (search, read, write,
exec, create, delete, own) means no new path syscall can forget it,
which is the same reason the sandbox's question is one.

**A new file's mode is the default less the umask, and open()'s mode is
not honoured yet.** POSIX would create `cat > f` at 0666 & ~022 = 0644.
Every tool that writes a program here -- a shell redirect, System Update,
`remote.py sync` -- writes it and never chmods it, and 0644 binaries are
what made dash unable to run anything on the ASUS once
(`T3_MODE_DEFAULT`'s measurement). So the mode argument waits until
those writers set their exec bit; the roadmap carries it.

**`/etc` is root's, group `user`, mode 3775, and what is in it is the
desktop's but for a list.** The desktop runs as `user` and writes some
forty files in `/etc` -- every setting's `File=`, every app's
preferences, files absent until first saved -- and stage D's settings
split has not happened. The alternatives: make `/etc` the user's
outright (the accounts and the service list would be the desktop's to
rewrite, so stage C would protect nothing there), or route every
settings write through privd (a broker round trip for each save, and
plumbing stage D throws away). The sticky group bit gives the middle:
the desktop creates and rewrites its own files, and cannot remove or
replace root's -- `/etc/passwd`, `group`, `services.d`, `settings.d`,
the shipped data. A file a root service makes in `/etc` would be stuck
root's, so the `owners` pass re-applies the list at every boot.
**Since users D3b2a (2026-11-27) `/etc`, `/var` and `/var/lib` are root's,
0755**, as the middle ground above always meant to end: stage D split
the settings (the person's in `~/.config`), D3b1 routed the machine's
through privd, and D3b2a moved or routed every file the desktop still
wrote there -- the person's things into their home, the seat's through a
privd action granted without a prompt, the machine's asked of an
administrator (`docs/design/users-design.md`, D3b2a).

**Who owns what is a data file both the image seeder and the boot read**
(`/etc/owners.conf`, systemd-tmpfiles' `z`/`Z` in shape) rather than a
table in C: an old disk is root's throughout, a fresh one is seeded
right, and the same rules decide both. Its `once` rules (`/home`) walk
only when the file changes, so a boot costs a stat per `/etc` file, not
one per file the person owns.

**It ships PERMISSIVE, and is flipped the way `syscall_irq` was.**
SELinux's permissive mode is what made its policies writable: run
everything, read what would have been refused, fix the policy. The first
run of the whole GUI suite under enforcement failed 48 tools, and the
list read two ways: real gaps (/var/lib, root's files in /etc, the cwd
of what the desktop starts, an installer that did not elevate), fixed;
and the harness itself, which builds every fixture as root through the
debug console and then has an app run as `user` change it -- a test
artifact, but one that needs every such test touched. Enforcing by
default before that is done would leave the gate red or the tests
weakened; permissive keeps every question asked and every refusal
logged, `CRED_PERM_ENFORCE` lets one process tree (the test) be
enforced meanwhile, and the flip is one default.

**The fixtures moved on 2026-11-25, MADE as the account, not chowned.**
The debug console grew `as <account> <line>` (`/bin/runuser -u`,
util-linux's, root only) and the harness's writers use it by default, as
Android's `run-as` makes an app's files under its uid: a place the
account may not write then fails the test as it would fail the app. Two
other shapes were weighed and dropped. Making the console itself run as
the desktop's account (`adb shell`'s) is more honest but would sort every
one of several hundred `sh` calls into root and not. Chowning a root-made
fixture afterwards is the smallest, but it can put a file where the
account could not have made it, hiding exactly the refusal enforcement
exists to show. With that, the GUI suite and the usertests pass under
`fileperm=enforce`, and the default flipped on 2026-11-26 after sixteen
boots of daily use on the ASUS with the word, whose only refusals were
correct ones.

## A person's pointer, keyboard and fonts are an APPLY that writes nothing, and init puts the machine's back

**The kernel holds one live value per setting** -- one pointer, one
keyboard, one console font -- so with several people (users D3) the
question was where each person's value lives and who puts it live.
Windows keeps them in HKCU and applies them at logon through
`SystemParametersInfo`, whose `SPIF_UPDATEINIFILE` flag is the difference
between "apply" and "apply and persist"; the logon screen runs on
`.DEFAULT`. GNOME's settings daemons apply the person's dconf values in
their session; GDM's greeter and the VT console use the machine's
(localed, vconsole.conf).

**Picked 2026-11-27: `SETTING_OP_APPLY`** -- validated and applied as a
SET is, written nowhere, the person's copy in their own
`~/.config/saunaos.conf` that libbase writes and `usetting_session_apply()`
reads back at sign-in; the registry keeps the machine's value the first
time, and init's `SETTING_OP_REVERT` puts every one back as a session
begins and ends. A SET of a person's setting became the machine's
default, root's.

**Considered and dropped:**

- **The kernel keeps a session overlay and drops it by itself** when the
  session's processes are gone. Nothing would need to re-apply after a
  crashed compositor -- but it meant a notion of "session" inside the
  registry, and the session already has an owner, init, which knows
  exactly when one begins and ends. The overlay the registry does keep
  (the machine's value per changed setting) is the smallest one REVERT
  needs.
- **The kernel writes the person's file itself.** It would have to know
  whose session is on and write into a home -- a ring-0 writer of a file
  the person controls, which no system does.
- **init applies the person's file at sign-in.** init is root, and root
  reads no person's file (`base/uconf.h`'s rule: nothing a person writes
  steers a root process); the session's own compositor, running as the
  person, does it, and `/bin/login` runs `config session` as the account
  for a text sign-in.

**The trap the shape has:** each setting's `apply` persists as it
applies. Rather than rewrite every apply, an APPLY holds back the
setting's own key in its own file FOR THE CALLING TASK
(`etc_config_hold_begin()`), so another task's write made while an apply
sleeps still lands. An `apply` that persisted through anything else would
leak a person's value into `/etc`.

## Root starts a program in the person's desktop by asking the desktop, and the desktop asks who is asking

**The problem (2026-12-10):** a root session -- `remote.py`'s telnet --
had no way to start a GUI program as the signed-in person. `runuser -u`
gave the account but no login session, no seat and root's environment,
so the program read and wrote the wrong files and Sign out did not end
it. Linux's `runuser` has the same gap (no logind session, no
`WAYLAND_DISPLAY`); `machinectl shell user@` opens a NEW session, not
the desktop's; `systemd-run --user --machine=user@` has the person's own
service manager start it, so it inherits that manager's environment.
Windows starts a task "only when the user is logged on" with the user's
interactive token in their session (`WTSQueryUserToken` +
`CreateProcessAsUser`, SYSTEM's alone).

**Picked: the desktop starts it** -- `runuser --desktop`, through the
compositor's existing `gui spawn`. The child is the compositor's, so it
has the account, session, seat, environment and folder a Start-menu
launch has, with nothing to keep in step.

**And the compositor checks the asker.** `gui spawn`, `key` and `click`
were open to every account, so anyone signed in over telnet could start
programs as the desktop's account with its seat -- X11's `xhost +`.
The kernel now stamps the asker's euid on the diagnostic message
(`diag_msg.uid`, SO_PEERCRED's answer), and toywm gives another
account its `REPORT` rows and refuses every `RUN` row.

**Considered and dropped:**

- **`runuser --session`: root builds the session's identity** --
  the compositor's uid and session id and `CRED_SEAT` through
  `SPAWN_CREDS`, the environment from the account's login -- Windows'
  `CreateProcessAsUser` shape. It would return output and an exit
  status to the terminal, but the environment would be the login's, not
  the desktop's (`UGFX_SIMD`, what the compositor set), and every later
  change to a session's identity would need copying in a second place.
- **Read-only `RUN` rows open to every account too** (`widgets`,
  `probe`, `compositor`): a second per-row flag kept right by hand. A
  `REPORT` row is read-only by construction, so the table already draws
  the line.

## A network daemon runs as its own account, holding one named right, inside a sandbox its service file declares

Decided 2026-12-11, after users stages A-D left every system service
root: `netd`, `ntpd`, `smbfsd`'s workers and `remoted` parse what
strangers on the network send, and a bug in any of them was a bug in
root. Four choices were made, each from a pair of real shapes; the first
three moved, `remoted` did not (below).

**A right, not root, for the one admin call a daemon needs.** `ntpd`
needs `SYS_SETTIME`, `netd` the network's configuration rows, `smbfsd`'s
workers a userfs mount; every one is a `PROMISE_ADMIN` row, which needed
euid 0. Linux splits root into capabilities and systemd hands a service
the ones it names (`AmbientCapabilities=CAP_SYS_TIME` for
systemd-timesyncd). OpenBSD instead splits each daemon into a small root
parent and an unprivileged child over a pipe (OpenNTPD's `_ntp`), and
the polkit shape would have each daemon ask `privd` per call. Rights
won: the kernel already had one bundle of exactly this kind -- `CRED_SEAT`
opens a few admin rows to the person at the machine -- so three more
bits in the same `flags` word (`CRED_RIGHT_TIME`, `_NET`, `_MOUNT`),
armed only through `SPAWN_CREDS` (root's), and a table in
`privilege.c` from right to rows, cost one function. Privsep would have
doubled the processes and added a protocol per daemon; a broker an IPC
round trip per call. **`mount` is confined to the seat's points**
(`/media/`, `/net/`), as the seat's own mounts are: Linux's
`CAP_SYS_ADMIN` would let a worker mount over `/etc`, which is root.
The SHAPE is copied, not the size: three rights for the calls a daemon
here makes, not Linux's forty.

**One static account per daemon, added at boot by `owners`.** The
alternatives were systemd's `DynamicUser=` (a uid per start, so state
kept across boots needs re-chowning) and the old shared `daemon`
account (every daemon could then signal and read every other's files).
`/etc/passwd` is seeded only on a fresh disk -- the machine adds people
to it -- so a new account would never reach a machine that updates, and
init refuses an unknown `User=` (a typo must not become root): `netd`
would not start, and with it no network to update again. Linux's answer
is systemd-sysusers, declarative files that create missing system
accounts at boot. `owners` is already systemd-tmpfiles' counterpart and
runs before every service, so `/etc/sysusers.conf` is read there, first,
since `owners.conf` names the accounts it adds. Each account's home is
its state directory, made by `owners` too -- System Update cannot ship
an empty folder (`docs/roadmap/bugs.md`).

**The sandbox is in the service file, as a ceiling.** systemd puts
`SystemCallFilter=` in the unit; OpenBSD puts `pledge()` in the
program's `main()`, as `fontd` does here. The descriptor won because it
applies before the program's first instruction (`SPAWN_SANDBOX`), holds
for a program that forgets or is not the one expected, and puts every
service's sandbox in one place `ps --sandbox` can be checked against.
A daemon may still narrow it in code. `unveil` stays in code: paths are
the program's knowledge, not the unit's.

**What did not move, and why.** `remoted` moved a round later, by a
different shape (the entry below). `soundd` opens every client's private
audio ring, which only root can (PipeWire's answer is a sound server per
session, a different design); `logd` clears `kernel.panic_record`, a
root setting; `netheal` reboots the machine. `snddrv`, `automountd` and
`kdfiled` need a device and a mount right of their own and parse
nothing from the network. `telnetd`'s `/bin/login` must become any
account, as sshd must. `init`, `privd` and `owners` are root by what
they are. `smbfsd`'s SUPERVISOR stays root too: it reads each person's
private `~/.config/mounts.d`, and parses nothing from the network -- its
workers, which do, start as the share's own account (udisks2 and gvfs'
split).

## remoted runs as its own account, and the compositor brokers the person's clipboard for it

`remoted` parses everything a stranger on the network sends, so it was
the daemon that most needed to leave root, and the one the first round
(above) could not move: as an account of its own it could not save
"Always allow" (the trusted list was in root's `/etc/remote.conf`) or
share the signed-in person's clipboard (clipboardd serves its own
account and root, `SHM_USER`).

**Why not krfb's shape.** KDE's krfb, wayvnc and GNOME's per-user
"Desktop Sharing" run as the person, in their session; the roadmap had
the listener as `remoted` and each session spawned as the person. It
cannot work here: `SPAWN_CREDS` needs an effective uid of 0, so a
`remoted` listener cannot start anything as anyone, and a session
running as the person could not read the machine's VNC password or TLS
key -- nor should a person's process hold them. A root launcher
(smbfsd's split) would keep root in the path; a privilege-separated
session (OpenSSH's monitor) would copy every frame once more through a
pipe and still need a root launcher.

**What it does instead -- Wayland's shape.** Of a session's needs, only
the clipboard is the person's: the screen and input already go through
the compositor and the kernel (`SYS_INPUT_INJECT` is gated on the
program's path). On Wayland a VNC server reaches the clipboard through
the compositor (`ext-data-control-v1`), not by being the same uid; and
Windows' RDP clipboard is `rdpclip.exe`, a process in the user's
session. Here the compositor IS the person's process, so
`WIN_REQ_CLIPBOARD` asks it to read or set their clipboard, text only,
through an object the session makes and grants (never the capture
buffer, which a caster keeps as its screen mirror); `WIN_CAST_CLIPBOARD`
says it changed. Both the listener and every session run as `remoted`,
with no right.

**The capture rule came with it.** A capture -- and now the clipboard --
is given only to the person's own processes, root and the `remoted`
account; anyone else gets -EPERM, and the compositor logs the first few.
Before, any process could capture the screen (the X11 hole Wayland
closed), which mattered little with one person and no daemon accounts.
A caster passes once, at its first capture, and is not looked up again.

**Where the files went.** The key, certificate, fingerprint and trusted
list are `remoted`'s, in its home `/var/lib/remoted` (GNOME's system
mode keeps its own in `/var/lib/gnome-remote-desktop`). The password
stays in `/etc/remote.secret`, root's to write and `remoted`'s group's
to read, 0640 -- `/etc/shadow`'s `root:shadow` pattern -- so an
administrator still sets it through privd, and a machine kept its
password across the move. A trusted list written as root (privd, the
first address) is given to the folder's owner, or remoted could never
add to it. Nothing migrates the old trusted list or key: the key is
re-made, and a viewer is asked once more.

