# The kernel: panics, crashes and debugging

Panics and crash reports, the kernel debugger, watchdogs, KTEST leak checks and trace points.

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

- **A RING-3 CRASH WRITES A REPORT TO `/var/crash`, AND A KERNEL PANIC
  DOES NOT.** `kernel/proc/crash_report.c` runs from the fault handler
  after a caught signal has had its chance and before the process is
  torn down, while its page tables are still live:
  `/var/crash/<program>-<pid>.crash` is a text header (program, pid,
  fault, every register, the memory map, the tail of the kernel log)
  followed by the raw bytes of the user stack from RSP's page to the
  top. `crashlog` lists and prints the header on the machine;
  `tools/lib/panic_resolve.py --crash <file>` on the host finds the ELF from
  the program line and names RIP and every return address on the stack
  against its DWARF -- the scan the kernel refuses to do on a user
  mapping. Three things to know. **It refuses when any filesystem
  operation is in flight** (`scheduler_preempt_depth() != 0`), because
  the fault may be inside a copy helper under an `FS_OP` and writing a
  file from there re-enters the backend's scratch state -- the mmap
  fault-in's rule, and the refusal is logged so a missing report is
  never a mystery. **A kernel panic writes NOTHING
  here**: `/var/crash` is processes that faulted while the kernel
  carried on, and a panic's record is a separate mechanism (a RAM store
  recovered on the next boot, planned in `docs/roadmap/roadmap.md`'s
  crash-reporting milestone), kept apart so a list of crashes never
  conflates the system working with the system failing. The buffers are
  statics, not locals: the writer runs on the faulting process's kernel
  stack. **A core-dumping signal's default action writes one too**
  (`SIGSEGV`/`SIGILL`/`SIGFPE`/`SIGABRT`, `Killed by SIG<name>`, Linux's
  "Core" action in `signal(7)`), and **every crash is noted in
  `QUERY_CRASH`'s ring BEFORE any refusal**, with `report` empty when
  none was written -- the desktop's crash notice reads that, not the
  directory. A process that set `PR_SET_DUMPABLE 0` (below) is noted
  too, flagged `QUERY_CRASH_QUIET`, which the card skips.

- **A TEST CHILD THAT FAULTS ON PURPOSE CALLS `utest_quiet_crash()`
  FIRST.** Its death is otherwise a crash like any other: a
  `/var/crash` report and the desktop's "closed unexpectedly" card,
  which on a machine someone is watching reads as the test crashing.
  The call is `prctl(PR_SET_DUMPABLE, 0)` (SYS_PRCTL, Linux's shape): no
  report file, a QUERY_CRASH record flagged `QUERY_CRASH_QUIET` (no
  card; a test can still read it), one `crash: no report` line in the
  kernel log. The process's own, copied by a fork, reset by an exec --
  and EPERM once it is sandboxed, so a parser the input has taken over
  cannot hide its crashes or violations; set before the pledge, it holds.
  A child whose report FILE is the thing checked stays loud: `crash_test`
  run bare (`faulttest_run.py`); `crash_test quiet` is for a test that
  only wants the death. **A test run on a machine someone is watching
  (`remote.py exec` on the ASUS) puts every loud crash's card on THAT
  desktop.**

- **THE KERNEL DEBUGGER'S STOPPED PATH TAKES NO LOCK, ALLOCATES NOTHING
  AND DOES NOT LOG.** `kernel/debug/` (armed by `kdebug=ttySN`,
  `docs/design/kdebug-design.md`) runs with interrupts off at whatever
  instruction the trap landed on -- inside `kmalloc`, holding a mount
  lock, halfway through a klog line -- so anything it shared with the
  running kernel could be the thing that is broken, or the thing it
  interrupted. Its buffers are static, its port is polled, its memory
  access walks the page tables instead of faulting. Two consequences
  when adding to it: **a new hook into the trap path must be one load
  and a branch while unarmed** (`kdb.armed`), since it sits on every
  `#DB`, NMI, `#BP` and timer tick; and **software breakpoints are
  written only while the kernel RUNS** -- lifted on every stop -- so
  code that reads kernel text while stopped sees the real bytes.

- **A STRETCH THAT HOLDS THE CPU WITH INTERRUPTS OFF ON PURPOSE MUST
  TELL THE WATCHDOGS, OR IT IS REPORTED AS A HANG.** The lockup detector
  panics after 10 s with no interrupt taken (where the CPU has a cycle
  counter) and the hardware watchdog resets an unfed machine
  (`kernel/include/kernel/lockup.h`, `kernel/include/kernel/watchdog.h`). The two that exist say so:
  the kernel debugger's `stop()` brackets itself with
  `watchdog_debugger_hold(1/0)`, which both honour, and `panic_finish()`
  calls `lockup_panic_stop()` before its countdown and feeds the
  watchdog through it (`watchdog_panic_ping()`), so the watchdog's HARD
  reset cannot overtake the WARM one that keeps the panic store. A third
  such path -- a firmware call, a long polled flash -- does the same,
  through the same calls, which take no lock and do not log.

- **A panic NAMES THE FUNCTION**, on screen and in the log:
  `in crash_gp_fault+0xa`, plus the faulting context, the general
  registers, the build id and the uptime. The symbol table is baked into
  the image by `tools/gen/gen_syms.py` into its own `.ksyms` section -- the
  same two-pass trick `.krelocs` uses, and for the same reason:
  `kernel/arch/x86_64/linker.ld` places it after every address it records, so pass 1's
  addresses stay correct in pass 2, and `--verify` fails the build if
  that stops holding. The blob contains NO POINTERS (link-time addresses
  as u32 literals, names in a string table), so it adds nothing to the
  relocations the kernel patches at boot.

- **A kernel panic prints enough to diagnose from a pasted log** -- the
  relocation offset, the LINK-TIME RIP (the kernel relocates itself, so
  a raw RIP is meaningless on its own) and a stack scan, all to the
  SERIAL log. Paste the printed `addr2line -f -e build/kernel.bin 0x...`
  straight in; `tools/lib/panic_resolve.py` names every address at once. The
  backtrace is a STACK SCAN, not a frame-pointer walk (this kernel
  builds at -O2, so an RBP chain would be fiction): it overreports stale
  return addresses, so read it as candidates rather than a call chain.
  Ring 0 only -- a ring-3 RIP belongs to some userland ELF, and
  resolving it against the kernel image would be confidently wrong.

- **A KTEST'S LEAK CHECK COUNTS ITS OWN CONTEXT'S ALLOCATIONS
  (`kernel/include/kernel/heap_track.h`), NEVER `heap_used_bytes()` across a window.**
  The used total is the whole machine's: with processes on every core,
  another context's `kmalloc` inside the window reads as the test's
  leak, and the preemption guard holds only this core.
  `heap_track_begin()`/`heap_track_end()` give the net bytes
  the calling context took (a scheduler slot, or this core's kernel
  context); a free is charged to whoever frees, so assert "did not
  grow", and anything the window does through the filesystem is charged
  its caches too.

## USING A SUBSYSTEM BEFORE ITS init() IS A PANIC, not a soft failure

`kernel/include/kernel/bootstage.h`. `pmm_alloc_frame()`,
`pmm_alloc_contiguous()`, the pmm free calls and `pci_device_count()` /
`pci_device_at()` panic when called before `pmm_init()` / `pci_init()`,
naming the caller:

    PANIC: pmm_alloc_contiguous ran before pmm_init() -- see kernel_main()

It exists because those failures used to point AWAY from the cause --
allocating too early returns 0, which every caller reports as out of
memory, and scanning PCI too early finds nothing, which reads as absent
hardware. Two drivers paid for this before it was guarded.

Two rules if you add a subsystem to it. **Mark it up at the END of its
own init function**, never from `kernel_main()`, so the flag cannot
drift from what it claims. And **do not guard anything in a file that is
compiled twice** (`heap_core.c`, `kfmt.c`, `geom.c`) -- a kernel-only
include there takes the function away from ring 3 silently.

`kernel_main()`'s hand-written order stays, deliberately: the list is
good documentation, and the silent failure was the defect. See
`docs/decisions.md` for why not initcall levels.

## A KERNEL PANIC ENDS IN `panic_finish()`, NEVER IN ITS OWN `cli; hlt`

`kernel/include/kernel/panic.h`. Report first -- to the log, because the
log is what gets kept -- then call `panic_finish()`, which copies the
log ring into the RAM store, counts down `panic=` seconds and resets. A
new panic site that halts by itself keeps the old behaviour: the machine
sits halted, gets power-cycled, and the record is lost. Anything logged
AFTER the call is not in the record. The three sites today are
`idt.c`'s fatal exception path, `__stack_chk_fail()` and
`boot_require()`.

## A TRACER NAMES ITS CHILD AT THE SPAWN; THE KERNEL RECORDS, `/bin/strace` DECODES.

`SPAWN_TRACE` + `SPAWN_TRACE_RING` on `SYS_SPAWN`'s `struct spawn_msg`
(`abi/syscall_abi.h`), `kernel/proc/strace.c` for the records,
`userland/libs/base/utrace.h` for the text, `userland/utils/strace.c` for the
program. FreeBSD's ktrace/kdump split; `docs/design/trace-design.md` is the plan.

**TRACING IS THE KERNEL'S, SO A TRACER ONLY HAS TO NAME A PROCESS.**
Every ring-3 syscall funnels through one dispatcher, so hooks in
`syscall_dispatch()` cover all of them and a syscall added later is
traced the moment its row exists. There is only the question of WHICH
address space, decided when that address space is built.

**A FLAG ON THE SPAWN, NOT AN ARM-THEN-RUN PAIR.** "The next process
created is traced" has a window a preempted spawner's trace falls into.
The arm records WHO asked (`strace_arm_for_current()`), so nobody else's
spawn can collect it -- **nor clear it**: the spawn can SLEEP loading the
ELF, and every other spawn ends in `strace_disarm()`, which therefore
touches only its caller's arm (on the ASUS a tracer started from a
remote session lost its arm this way every time).

**AN UNKNOWN SPAWN FLAG IS -EINVAL, NOT IGNORED**, and so is
`SPAWN_TRACE` without its ring: an old kernel accepting a new flag would
do nothing, the worst available answer.

**THE KERNEL WRITES RECORDS AND NO TEXT.** An entry and an exit record
per call into the ring the tracer created (`abi/trace_abi.h`), with a
path copied to its terminator and a buffer's first bytes copied AT THE
CALL. With no room for both records the call is RE-ISSUED -- RIP back
over `syscall`, a 1 ms sleep on `clocksource_now_ns()` (NOT
`ktime_now_ns()`, which is wall time: a deadline on it never comes), RAX
restored -- so nothing has run and nothing is lost. A parked call's exit
is written when it resumes, with the woken value.

**THE NAMES ARE ONE LIST FOR BOTH RINGS**: `abi/syscall_rows.h`, an
X-macro the kernel expands with each handler and `base/utrace.c` without
it, so dispatch and decoding cannot disagree about what a syscall is.

**THE TRACE GOES TO `/bin/strace`'s STDERR**, as real strace's does:
fd 2 is the terminal whenever there is one, and the kernel log under
`/bin/spawn` (whose stderr is `SPAWN_FD_KMSG`) -- which is how a tool
gets a trace into `dmesg`. `/tests/trace_test` (driven by a KTEST)
checks the text reaches a pty on stderr; `/tests/utrace_test` the
decoder; `/tests/tracering_test` the ring; `/tests/tracefollow_test`
two traces at once and following.

**SEVERAL TRACES AT ONCE, AND A FOLLOWED ONE TAKES THE CHILDREN.**
`strace.c` keeps a small table of traces (ring, owner, `follow`) and of
the address spaces writing into each. With `SPAWN_TRACE_FOLLOW` a
traced process's spawn (`strace_claim()`) and fork (`strace_fork()`)
join its ring, the records told apart by pid. The header's `live` counts
the writers: `strace -f` is done when its child is reaped AND `live` is
0, because a grandchild can outlive it.

**THE CLAIM COMES LAST IN THE LOADER**, past every failure path
(`build_elf_image()`, `elf_run_from_fs()`): a failed load destroys the
address space without the exit hooks, so a claim before it left an entry
for a dead CR3 -- traced again by whichever process reused it, and with
`-f` a `live` that never fell. Nothing has run before the claim, so the
trace still starts at the first syscall.

## A KERNEL TRACE POINT IS `KTRACE()`, ITS ARGUMENTS FREE WHILE DISARMED, AND IT TAKES NO LOCK

The kernel event trace (`kernel/include/kernel/ktrace.h`,
`docs/design/trace-design.md`, "The kernel event ring") is written at fixed
points: `KTRACE(group, event, a0, a1, a2, a3)`. Disarmed, the macro is
one load of `g_ktrace_mask` and a branch, and the four argument
expressions are NOT EVALUATED -- so an argument may read `procs[]` or the
clock without costing the disarmed path anything, and a point that
computes its arguments before the macro has thrown that away.

- **A new event is a row in `abi/ktrace_abi.h`'s `KTRACE_EVENTS`** --
  name, group, and its arguments' names and kinds. The ids are ABI (a
  dump outlives its kernel), so a row is appended, never renumbered. The
  kernel's panic tail, `/bin/trace` and `trace_view.py` all decode from
  that row; nothing else needs teaching.
- **The writer takes no lock and logs nothing**: interrupts off, this
  core's own ring, a TSC read. A point may therefore sit inside a
  spinlock's spin, a switch or an interrupt's entry. A LOG LINE from the
  writer would take klog's lock from all of those; what a writer has to
  report (a full ring) is counted and said at the trace's stop.
- **Never in an NMI path.** An NMI is not stopped by interrupts being
  off, so one landing inside a write on the same core would tear that
  record. The lockup NMI writes none but a contended lock's wait on its
  way to a panic, where one torn record does not matter; keep it so.
- **A ring is replaced only after every core has run a cross-core call
  that moves its own pointer** (`install_everywhere()`): a call never
  lands inside a write, so nobody is still writing the old one -- the
  shape to keep if the rings ever grow while armed.
