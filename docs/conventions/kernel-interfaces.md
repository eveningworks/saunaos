# The kernel: system calls, files and queries

The syscall ABI, file descriptors and pipes, shared memory, the kernel log, and the query registry.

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

- **A FAILED SYSCALL RETURNS `-ERRNO`, AND `-1` IS `-EPERM`.**
  `abi/errno.h` -- Linux's numbers, fourteen of them, and a return in
  `[-4094, -1]` means failure. A new handler REPORTS A CODE
  (`c->regs[14] = (uint64_t)(int64_t)-EBADF;`) and **keeps its
  `klog_write()` line**: a person reading `dmesg` wants the sentence, a
  program wants the number. Ring 3 is unchanged at the call site --
  libsys turns the code back into `-1` and stashes it for
  `sys_errno()`/`sys_strerror()`, so every existing `if (fd < 0)` still
  works. Four things to know. **`SYS_RETRY` is -4095**, not -2, because
  -2 is `-ENOENT` -- and it is deliberately NOT `-EAGAIN`, since it
  means the call did not fail at all. **The syscalls whose failure value
  is 0 were left alone** (`unlink`, `kill`, `gettime`, `proc_info`,
  `win_create`): a negative code is TRUTHY, so `if (!sys_unlink(p))`
  would read a failure as success. **`sbrk` keeps a bare `(void *)-1`**,
  because it returns a POINTER and a small negative would be a plausible
  wrong address. And **adding a code needs a handler that genuinely
  distinguishes it** -- not because POSIX has a name for it.
  `/tests/errno_test` is the check. See `docs/design/errno-design.md`.

- **RING 3 ENTERS THROUGH `syscall`, AND AN INLINE STUB CLOBBERS RCX AND
  R11.** The instruction writes the return address into RCX and RFLAGS
  into R11, so a stub that leaves them out of its clobber list corrupts
  whatever the compiler kept there -- and only under optimisation.
  Reach for `rt/sys.c`'s wrappers; the few stubs that cannot
  (`stack_chk.c`, `sigtramp.c`, `ugfx.c`, `ldso.c`) say the same
  clobbers. It is the ONLY entry: `int $0x80` has no gate since
  2026-10-17, and a program still using it faults with a crash report
  that says so (`/tests/int80_test`). The frame `syscall_entry.asm`
  builds is an interrupt's, so everything past the entry treats a
  syscall like any trap. `/tests/syscall_bench` times it.
  `docs/decisions/kernel-interfaces.md`, "System calls enter through SYSCALL".

- **FILE DESCRIPTORS ARE TWO LEVELS, AND 0/1/2 ARE ORDINARY ENTRIES.**
  A DESCRIPTION is what a stream is (file, pipe end, console, kernel
  log) and is refcounted; a DESCRIPTOR is a number one address space
  uses to name one, and `dup`/`dup2` copy the NAME. `sys_read`/
  `sys_write` route through the description's OPS, never on the fd
  number -- which is what makes redirection expressible at all. Four things to
  know. **The table is keyed by CR3, not by pid**: the legacy loader
  has an address space and no scheduler slot, and reading the
  parent from `procs[current_index]` made its children inherit nothing
  (use `vmm_current_pml4()`). **A spawned child INHERITS the whole
  table**, which is why no `fork()` is needed for `>` and `<` -- the
  shell redirects itself around the spawn, exactly what `posix_spawn()`
  exists for. **The console and the kernel log are different kinds** so stdout can be
  redirected without dragging stderr along. And **when a refcount moves
  down a layer, delete the old one**: `SYS_SPAWN` kept its
  `pipe_add_writer()` after the child began taking a reference to the
  description, counted the child twice, and the pipe never reached EOF.
  See `docs/decisions.md`.

- **A KIND OF STREAM IS A `struct fd_ops`, DEFINED BESIDE ITS OWNER.**
  Linux's `file_operations`: the description carries `ops`, and
  `syscall_fd.c` only dispatches through it -- a file's are in
  `kernel/fs/`, a pipe's in `pipe.c`, a socket's in
  `kernel/net/net_syscalls.c`, a terminal's in `kernel/tty/tty_fd.c`,
  the logs' in `kernel/core/log_fd.c`. So a new kind is a new table and
  no switch anywhere learns about it. **A NULL slot is an answer**: no
  `read`/`write` is EBADF, no `seek` is ESPIPE (and fstat's SEEKABLE),
  no `tty` is isatty() false. **`read`/`write` return 1 when they
  PARKED the caller** and the wake writes RAX -- NT's STATUS_PENDING --
  so each op keeps its own check-and-park; the table adds none. "Which
  kind is this" is asked by identity (`f->ops == &pipe_write_fd_ops`),
  which is what `f_op == &pipefifo_fops` is in Linux.

- **A NEW DEVICE IS A ROW IN `devnodes.c`'S TABLE, NEVER A NAME TESTED
  IN `sys_open()`.** The row is what opens it AND what `ls /dev` and
  `stat()` show (devfs reads the same table), so a name checked anywhere
  else opens but is not there. Give it a mode -- it is the permission
  check too, every device root's -- a `present()` if it can be absent,
  and `FD_OPS_CHARDEV` on its `fd_ops` so `fstat()` says S_IFCHR. An
  opener whose description holds a claim (the watchdog's) fills
  `unopened`, called when no descriptor could take it
  (`docs/decisions/kernel-interfaces.md`, "The devices under /dev").

- **A FULL PIPE BLOCKS ITS WRITER, AND A CHILD INHERITS ONLY 0/1/2.**
  Both were forced by `|`. `pipe_write()` is ALL-OR-NOTHING and parks
  when the buffer is full: taking what fitted and reporting a short
  count is something nothing in ring 3 loops on, so a producer faster
  than its reader silently lost the remainder. Atomicity is affordable
  because `pipe_fd_write()` CLAMPS a pipe write to `PIPE_BUF_SIZE`,
  so a write always fits once drained -- POSIX's `PIPE_BUF` guarantee,
  for the same reason. **An `O_NONBLOCK` pipe does not park either end**: an empty read and a full write are `-EAGAIN` (a full write takes nothing), which is what `hlpbroker`'s answers back to `w16` rely on. **That clamp used to be free and is not any
  more**: it held with nothing enforcing it while `SYS_WRITE_MAX` was
  1024, and raising the cap would have parked writers on requests the
  pipe could never satisfy. `api/pipe.h` carries the full note. Three traps ride with it. **Check-and-park must
  be atomic** (`scheduler_preempt_disable()` around both pipe paths): a
  wake that fires between "it is full" and "park" is LOST, which was a
  delay when only readers slept and is a DEADLOCK now both ends can.
  **The retry re-sends the whole buffer**, which is only correct because
  nothing was taken. And **inheriting the whole descriptor table was
  wrong**: with no fork and no `CLOEXEC`, it hands a child every pipe
  end the shell holds, so a pipeline never sees EOF -- the reading stage
  is itself a writer of the pipe it reads. 0/1/2 is what
  `posix_spawn()` and `STARTUPINFO` pass, and for this reason. See
  `docs/decisions.md` for the shell-side ordering, where builtins
  run LAST and the capture drain sits between them and the waits -- each
  a deadlock, not a preference.

- **Per-process facts exist, and Task Manager is a ring-3 app.**
  `abi/proc_info.h` is what userland sees, reached by `SYS_PROC_INFO`
  (by SLOT, not pid -- an empty slot is a SUCCESSFUL report of pid 0, so
  enumeration skips rather than stops). **CPU time is MEASURED, not
  counted** -- the scheduler asks a clocksource how long each slice
  actually was, so the field is NANOSECONDS and `SYS_MONOTONIC_NS` is
  its denominator; `cpu_ns` is deliberately a TOTAL, not a percentage,
  and `sys_gettime` (RTC wall-clock) cannot serve as the denominator.
  Counting timer interrupts instead was wrong twice: billing from
  `SYS_YIELD` charged a whole tick for microseconds (every polling app
  read a fake 100%), and billing only from the timer made anything
  finishing inside a tick read 0%. **The invariant: every path that
  stops running the current process bills BEFORE changing
  `current_index`** -- missing the kernel-context case charged one
  process 9.51 seconds across a 300ms window. **`SYS_KILL` follows
  Linux's owner rule since stage B** (`kernel/include/kernel/privilege.h`). See
  `docs/decisions.md`.

- **ADDING A SYSCALL IS THREE EDITS, AND ONE OF THEM IS A TABLE ROW.**
  The number in `abi/syscall_abi.h`, a handler in the subsystem that
  owns it (`kernel/proc/syscall_fd.c` for the descriptor calls,
  `kernel/net/net_syscalls.c` for sockets, `kernel/fs/fs_syscalls.c`, `kernel/proc/proc_syscalls.c`,
  `kernel/proc/win_syscalls.c`, `kernel/core/sys_syscalls.c`) with its
  prototype in `kernel/include/kernel/syscalls.h`, and a row in
  `kernel/proc/syscall_table.c`. There is no registry and no init call
  to forget -- `syscall_dispatch()` is a bounds-checked call through
  that table and nothing else. The shape is Linux's `sys_call_table[]`
  and NT's SSDT, deliberately without their generators. Four things to
  know. **The row carries the `strace` description too** (name,
  argument kinds, return kind) -- that is one table where there were
  two, because the second one DRIFTED and fourteen syscalls traced as a
  bare number for months; `kstack syscalls` reads it as well. **A
  handler writes its own return value into `c->regs[14]` and RETURNS
  whether it parked the caller**, because `SYS_SBRK` returns a pointer
  so no 64-bit value is free to be a "blocked" sentinel. **A local
  added to `syscall_dispatch()` is paid for by every syscall** -- that
  is how its frame once reached 4832 bytes; each handler pays for its
  own now. And **`syscall_process_exit_cleanup()` calls one release hook
  per file** (`fd_release_all`, `proc_syscall_release`,
  `win_syscall_release`): kernel-side state keyed by an address space
  is not part of that address space, so tearing it down frees none of
  it. See `docs/decisions.md`.

## A LOG LINE'S LEVEL ARRIVES IN-BAND, AND THE THRESHOLD IS THE CONSOLE'S -- THE RING KEEPS EVERY LEVEL

A level goes on the FRONT of the format string, as Linux's does:

    klog_printf(KLOG_ERR "ata: dma write failed after %d attempts\n", n);

`klog_write()` takes the marker off and never emits it. That shape was
not chosen for elegance -- it is the only one that could arrive at all,
because there are ~940 `klog_printf`/`klog_write` call sites across 117
files and any design needing a per-site edit would have had to change
all of them to add a parameter nobody had a value for. In-band means an
unmarked call is `KLOG_INFO`, which is what the overwhelming majority of
them actually are.

**THE NUMBERS ARE LINUX'S** -- 2 crit, 3 err, 4 warn, 6 info, 7 debug --
so `<3>` means here what it means in `dmesg` anywhere else. 0, 1 and 5
are deliberately undefined: nothing in this kernel is above crit or sits
between info and warn, and a level nothing writes is a filter option
that never matches.

**THE MARKER MUST NOT SURVIVE INTO THE RING**, and `klog_write()` strips
it wherever a write begins rather than only at a line start. A line here
is routinely built from several writes (`ata.c`'s failure line is six),
so a level put on the second fragment is an easy mistake -- and the
stripped-anywhere rule means the worst case is a level that does not
take effect, instead of a raw `\001` byte in the one copy of the
evidence. It only CHANGES the level at a line start, because by the
second fragment the line's console fate has already been decided.

**THE LEVEL IS STORED AS TEXT, IN THE TIMESTAMP** -- `[7.03] <3> `. The
stamp was already ring-only content that never reaches COM1, so this
costs no ABI, leaves `serial.log`'s format untouched, and gives every
reader of the ring the level for free, `grep` included. `dmesg` and
`log` hide the marker unless `--raw` asks for it.

**AND THE THRESHOLD GATES THE CONSOLE, NEVER THE RING.** `loglevel=` and
`system.loglevel` decide what still reaches the serial port and the
boot screen; `klog_buf_putc()` is not gated at all. A level that dropped
bytes from the log would be discarding exactly the evidence an
intermittent fault needs -- this project lost a laptop's entire boot log
to a chatty driver once already, and the fix for that is a level on the
chatter plus a quiet console, not a smaller log.

## KERNEL LOG OUTPUT IS QUEUED, NEVER WAITED ON -- A STALLED COM1 CONSUMER MUST NOT STOP THE MACHINE

`serial_putc()` was `while (!transmit_empty()); outb(COM1, c);` -- an
unbounded wait on a bit the UART sets only while its consumer keeps up.
**QEMU's socket chardev stops setting it when an attached peer stops
draining**, so the kernel spun there indefinitely **with interrupts still
enabled**: ticks advanced, the PIC was clean, and the scheduler went on
picking the compositor while nothing ran. A klog burst inside an
`FS_OP()` spun holding the preemption guard, which is what made it total
rather than merely slow.

**That is why the symptom pointed everywhere except the cause.** It was
filed for two days as "a filesystem write during the desktop's startup
stalls the clock", and four mechanisms were ruled out by measurement --
the timer, the PIC, the scheduler, the WM's frame loop -- because all
four really were healthy. The filesystem write never did anything except
supply the log volume.

So output goes into a ring and is pushed whenever the line will take it:
from `serial_putc()` itself, from `serial_flush()` at the end of each
`serial_write()`, and from the timer tick, so a backlog still moves when
nothing is printing. Only a full ring loses a byte.

**LOSING BYTES IS NOT A FREE CHOICE HERE, WHICH IS WHY THIS IS NOT
LINUX'S SHAPE.** Linux's 8250 console bounds the wait in
`wait_for_xmitr()` and then DROPS, which is right for a console nobody
parses. Five GUI tools here read kernel log lines as their oracle
(`settings`, `screen`, `imgview`, `player`, `files`), and a
bounded-then-drop version of this fix passed the stall repro 6 runs in 6
while turning all five red -- `KeyError` on a layout key that never
arrived. Queue, do not drop.

**`tx_stalled` is a latch, not a timeout policy**: it only stops
`serial_flush()` spinning once per line against a consumer that has gone
away, and it lifts itself the moment the ring drains, so nothing has to
notice the reader coming back.

The regression test is `tools/tests/sweep/serial_backpressure_test.py`, and its
fixture is a client that attaches and never reads. **Do not make it
drain** -- being deaf is the whole experiment, and `-serial file:` never
applies backpressure at all, which is why every `gui_regress` tool that
uses one is blind to this.

## A NAMED SHM OBJECT PICKS ITS MODE: PRIVATE BY DEFAULT, `SHM_USER` FOR WHAT AN ACCOUNT'S PROGRAMS SHARE, `SHM_PUBLIC` ONLY FOR A BEACON

`SYS_SHM_OPEN`'s three modes (`abi/syscall_abi.h`): with no flag an
object is its creator's, plus the pids it grants; `SHM_USER` opens it to
every process with the creator's effective uid, and root's; `SHM_PUBLIC`
to anyone. **Public is for a rendezvous carrying nothing private** -- a
server's beacon, the font atlas. Anything holding a person's data that
their other programs must reach by name (the clipboard page and its
objects) is `SHM_USER`: public would let another account's telnet login
read it. A sandboxed process reaches either kind only through its unveil
list. `lsshm`'s OPEN column says which an object is, and a refused open
is `EPERM` (`docs/decisions/kernel-memory.md`, "An account's shared memory is a
third mode").

## A DEVICE'S LIFECYCLE GOES IN THE EVENT RING, ITS DRIVER'S CHATTER IN THE LOG

`kernel/core/devevent.c`, read as `QUERY_DEVEVENT` by `devctl events`
and the Device Manager's Events section: bound, declined (with the
reason), released, claimed and given back, plugged in, pulled out,
registered (a disk). **Emit one with `devevent_add()` /
`devevent_pci()` where the lifecycle changes** -- the bus, the claim
table, USB enumeration and the block table already do -- under the id
`userland/libs/base/udevice.c` gives the device (`pci:00:1f.2`,
`usb_device_id()`'s `usb:14:2357:0601`, `blk:ahci0`); an id the list
does not use is an event nobody sees. **What a driver says ABOUT a
device stays a `klog_printf()`**: the ring is 128 entries, and filling it
with "HBA 1.30, 32 command slots" would push the lifecycle out. It is
kept, not broadcast -- nothing in ring 3 listens for a device event yet.

## WHAT CROSSES TO RING 3 IS ZEROED FIRST, AND WHAT COMES BACK IS CHECKED AS A USER ADDRESS

Rules from the syscall-boundary audit (`docs/roadmap/roadmap-details.md`, "The
syscall boundary and the sandbox audited"); each fired before it was a
rule.

- **A struct or buffer copied out is `k_memset()` to 0 before it is
  filled.** A field-by-field fill leaves a name's tail, padding and a
  record's unused end holding kernel stack, and `vmm_copy_to_user()`
  sends the whole struct (`tests/leak_test`). `= {0}` zeroes the
  MEMBERS; the standard does not promise the padding.
- **A value the kernel loads into RIP, RSP or FS_BASE passes
  `uaddr_is_user()`** (`kernel/include/kernel/uaddr.h`): a non-canonical
  one faults the `iretq` or the `wrmsr` in ring 0, where the fault belongs
  to no process (`tests/canon_test`).
- **A user page the kernel keeps by its FRAME is pinned**
  (`pmm_frame_pin()`, Linux's `pin_user_pages()`), and the pin dropped
  with the registration -- an `munmap` frees an unpinned frame under the
  kernel's later writes. `pmm_frame_pin()` says whether it took; never
  unpin one that did not.
- **A user message is fetched ONCE**: the check and the act read the same
  kernel copy. A second fetch lets a sibling thread change what was
  checked (`SYS_SETTING`'s op).
- **A size or offset from ring 3 is bounded before any arithmetic on
  it** -- against the arena, the format's largest file, a table's index
  width -- so a value near 2^64 cannot wrap a sum, a page count or a
  32-bit index (`tests/mmlimit_test`, `tests/bigoff_test`).
- **A zero count is answered with 0 at the call**, before an op that
  rounds a buffer up sees it (`tests/zerolen_test`).

## A CALL THAT WAITS HOLDS ITS DESCRIPTION: `fd_get_held()`, NOT `fd_get()`

`fd_get()` returns a description with no reference. A call that then
waits -- the disk, a mount's lock, a preemption at the flag -- can be
outlived by a close from another thread, and the reopen that follows
takes the same slot: the call finishes on another file's path and
position (`tests/readref_test`, red with the flag off too).
**`fd_get_held(pml4, fd, &di)` and `fd_put(di)` around the call** --
Linux's `fdget()`/`fdput()`. The last `fd_put()` runs the release, so a
close during the call takes effect when the call ends, as POSIX says.
Plain `fd_get()` stays right for a call that only reads a field and
never waits.

**A THREAD HOLDING ONE IS MID-CALL TO AN EXIT OR A KILL.** The hold is
counted on the thread (`fd_holds`), and `group_parked()` defers the
death of a thread with one, so it unwinds through its own `fd_put()`.
Freed where it stood -- a read parked at its entry looked safe to free --
the reference stayed for good: telnetd's socket never sent its FIN
(`tests/holdexit_test`, `remote_test.py`). A new kind of per-call
reference goes the same way, or it leaks the same way; `slot_free()`
logs a slot freed with a hold left.

## A SYSCALL'S DURATION IS A STALL EVERYTHING ELSE FEELS, AND `stalls` IS WHAT MEASURES IT -- TIMED WITH THE TSC, BECAUSE THE SYSTEM CLOCK CANNOT SEE ITS OWN WINDOW

The entry above says a handler runs with interrupts off. The consequence
worth having a number for: while it runs, NOTHING ELSE ON THE MACHINE
RUNS. No process is scheduled, no timer tick lands, and a compositor
parked on a frame deadline simply wakes late. `kernel.syscall_stall`
arms a per-syscall histogram of exactly that (`kernel/proc/
syscall_stall.c`, `QUERY_SYSCALL_STALL`, `/bin/stalls`); `gui latency`'s
`wake` distribution counts the same event from the other end, so one
says how late and the other says which syscall spent it. Measured on a
QEMU guest under `diskbench`: `write` held the CPU for **220 ms** in one
call, against 857 us on the same machine idle.

**IT TIMES WITH `rdtsc`, AND A CLOCKSOURCE READ THERE WOULD MEASURE
NOTHING AT ALL.** The default clocksource reads `coarse_ticks()` -- a
counter the timer INTERRUPT increments -- and the interrupt is off for
precisely the window being measured, so both reads return the same value
and every stall comes out as zero. Not coarse: structurally blind, and
indistinguishable in the report from a machine with no stalls. That is
what the first version of this did, and the all-zero table is what found
it. The TSC keeps counting with IF clear, costs a couple of dozen cycles
and no I/O port, which is why ftrace's default trace clock is the same
register. The price is that a non-invariant TSC drifts with the CPU's
frequency; accepted, because refusing every machine without an invariant
TSC would leave the default QEMU boot -- where this work gets debugged
-- with no instrument.

Two things follow for anyone measuring here. **A granularity reported as
0 is the WORST reading, not the best** -- it is measured by keeping the
smallest positive difference between adjacent clock reads, so 0 means
none was ever observed. And **a per-syscall table must be sized against
the syscall table, and asserted**: `SCHED_KSTACK_SYSCALL_MAX` was 64
while the ABI reached 107, so `kstack syscalls` had silently reported
nothing about the top third of it. `kernel/proc/syscall_table.c` now
carries a `_Static_assert` for both tables, which is the only place that
can see both numbers.

## A PROGRAM MUST NOT PRINT ITS OWN VERSION AS THE SYSTEM'S: ASK `QUERY_VERSION`

`version.h` is baked in when a program is COMPILED, so anything printing
`SAUNAOS_VERSION_FULL` is reporting itself. That is correct while kernel
and userland ship as one image and wrong the moment a machine is updated
a piece at a time -- which is what pushing a binary or a kernel over the
network does. `/bin/about` had this bug and misread the bare-metal
laptop by three commits; nothing on the machine could contradict it,
because the kernel named its own build in ONE place and that place was a
**panic** (`kernel/arch/x86_64/idt.c`).

**The running kernel's identity is `QUERY_VERSION`** -- version, build
id, and a build stamp to the second. `kversion_banner()` is the same
thing as one line, and it is the FIRST line of the boot log, so a
captured serial log from a failed boot identifies its build. That is
Linux's `linux_banner`, in the same position and for the same reason.

**Show BOTH and warn when they differ.** Printing only the kernel's is
tidier and hides the case the whole thing exists for: a half-updated
machine looks consistent when one side is shown. `/bin/about` and the
GUI About window both do this, from the same provider, so the two cannot
disagree.

**`build_stamp.h` MAY BE INCLUDED BY EXACTLY ONE FILE.** It is
regenerated on every build, so a second includer turns every build into
a rebuild of whatever includes it -- and if that is a widely included
header, of the whole tree. That is precisely the objection
`tools/build/gen_version.sh` recorded when it made `build_date.h`
day-granular, and isolating the stamp in `kernel/core/kversion.c` is
what answers it rather than overriding it.

**And that object is FORCED to rebuild** (`FORCE` in the Makefile,
Kbuild's trick for `init/version.o`). The header is regenerated by an
order-only prerequisite, which runs AFTER make has decided what is out
of date -- so without the force the stamp compiled in is the PREVIOUS
build's, and `kernel.bin` ends up older than the header, which
`tools/lib/iso_guard.py` correctly reports as a stale image. Both symptoms,
one cause.

## TWO PROCESSES SHARE MEMORY THROUGH A NAME, AND THE NAME IS THE HARD PART

`SYS_SHM_OPEN(name, bytes, flags)` creates or opens a shared-memory
object; `SYS_MMAP` with `MAP_SHARED` maps it. That is the only way two
ring-3 processes share writable memory here -- `MAP_SHARED` over a FILE
is still refused, and every other cross-process mapping in the tree
(the sound ring, a window buffer) is kernel-managed and role-gated.

**The namespace is the rendezvous.** There are no unix sockets, no fd
passing and no connect-by-name, so a name in a kernel-held namespace is
how two processes that never shared a parent agree on anything.
`QUERY_SHM` lists every object -- name, size, reference count, creating
pid -- which is how a server enumerates clients it was never told about.
`/bin/soundd` is the worked example.

**Three things that bite:**

- **A mapping outlives its descriptor**, POSIX's rule, so the object is
  referenced by BOTH and `kernel/mm/shm.c` counts both. Closing the fd
  does not free the frames.
- **An unlinked object keeps working** for everyone already holding it;
  unlink means "no new openers", not "destroy".
- **A shared mapping unmaps whole or not at all.** `munmap` refuses a
  partial trim of one (-EINVAL) where it will trim a private mapping.

**It is NOT `shm_open(3)`.** An object's size is fixed at creation, so
there is no `ftruncate` and POSIX's pair is not yet expressible; the
call is `sys_shm_open()` in `rt/sys.h` rather than a libc function whose
arguments would mean something else.

## A QUERY RECORD OVER `QUERY_RECORD_MAX` IS REFUSED AT EVERY READ, SILENTLY

`QUERY_RECORD_MAX` is 256 bytes (`api/query.h`), and `sys_query_record()`
returns `-EINVAL` for a provider whose `record_size` is larger -- at the
READ, not at `query_register()`, so the class registers, lists and then
never answers. `QUERY_SMBIOS` shipped that way for one build: every
reader saw nothing and fell back as if the firmware had named no
machine. Put `_Static_assert(sizeof(struct query_x) <= QUERY_RECORD_MAX,
...)` beside the provider; a record that needs more is two classes or a
LIST (`QUERY_ACPIDUMP` slices a table).

## THE MACHINE'S NAME IS `QUERY_SMBIOS`, AND SERIAL NUMBERS ARE NEVER READ

`kernel/core/smbios.c` finds the SMBIOS entry point in the BIOS area
(`_SM3_` preferred, then `_SM_`), parses types 0 and 1 into one record,
and drops firmware filler ("To be filled by O.E.M.", "System Product
Name", ...) so an empty string means "not named". It skips type 1's serial
number on purpose: it identifies one machine and nothing here needs it.
An EFI boot would need Multiboot2's EFI system-table tag, which nothing
reads yet, and reports `found` 0.

## A TABLE OF KERNEL OBJECTS ADDRESSED BY INDEX IS A `kslots`, NOT A FIXED ARRAY WITH AN `in_use` FLAG

`kernel/lib/kslots.c` (`kernel/include/kernel/kslots.h`): `kslots_alloc()`
hands back a ZEROED object's index, `kslots_at(i)` the live object or
NULL, `kslots_free(i)` marks it free. Pipes, sockets and TCP blocks use
it; a new table of the same shape does too, rather than a ninth
`static struct x g_xs[X_MAX]`.

Two things to know. **A freed slot's memory stays valid and is reused**
-- code preempted while holding the pointer reads a dead object, never
freed memory -- so clear what a stale holder must not act on (a socket
sets `tcp = -1`) BEFORE `kslots_free()`. **An object never moves**, so
holding a pointer across another `kslots_alloc()` is fine; holding the
INDEX ARRAY is not, which is why there is no accessor for it. Walk with
`for (i = 0; i < kslots_cap(t); i++) if ((x = kslots_at(t, i)))`.
`docs/decisions.md` has why it never frees.

## SIZE IT TO THE DATA: ALLOCATE AND GROW, DON'T INVENT A CAP

**A list or string whose size comes from the user, the disk or the
network is allocated to fit and grown on demand -- never a fixed table
with a number somebody chose.** A chosen cap is a bug with a date on it:
toywm's desktop-entry registry held 32 apps, and the 32nd (Win16
Programs, 2026-10-19) made the next one dropped without a word, while
each entry's Name stopped at 32 bytes and its Comment at 64.

How, in ring 3: `base/ugrow.h`'s `UGROW()` for a list, never a
hand-rolled doubling; ONE allocation per record
sized to its strings (`gui_app_entry`'s `mem`), the whole thing rebuilt
and swapped on reload with the old freed. A directory is listed with
paging (`base/ulistdir.h`, `opendir()`), not into an array of the
size of one `SYS_LISTDIR` batch. Out of memory keeps the old state and
says so in the log.

**A bound is fine when it is not ours to choose**, and then it is
MIRRORED, with an assertion where it is copied: a protocol field
(`WIN_APP_ID_LEN`), an ABI record (`QUERY_PROCPATH_MAX`), a hardware
ring, a file format. A DISPLAY count -- how many rows Recent shows -- is
a UI decision, not a cap on data.

**The kernel keeps fixed tables where allocating is not allowed**:
interrupt context, under a spinlock, the GDB stub's stopped path, before
the heap exists. Say which, in a comment by the table; anywhere else the
kernel allocates too (`kzalloc`).

**A table other code keeps POINTERS into must not move once they are
out.** Grow it while nothing holds one -- `pci_init()` doubles its
records during the scan and never again, since there is no PCI hotplug
-- or, on a bus that hot-plugs, allocate each record on its own and
index a pointer table by an id the hardware bounds: `usb_enum.c` keys
devices by xHCI slot id (one byte), Linux's `xhci->devs[]` shape.

**A cap that has to stay is REPORTED when it is hit** -- a log line or
an error the caller sees -- never a silent drop. Existing fixed tables
are converted as their code is touched (CLAUDE.md, "fix as touched");
the ones kept on purpose are on the roadmap ("The ring-3 tables kept for now").
In the kernel, a table of objects addressed by index -- pipes, sockets,
ttys, ptys, shm objects, modules -- is `kernel/include/kernel/kslots.h`: objects never
move and a freed slot's memory is kept, so a pointer held across a
preemption reads a dead object, not freed memory.

**A kernel table's CEILING is sized from RAM, through `kernel/include/kernel/klimit.h`,
never a constant and never a setting.** `KLIMIT(what, fraction, entry
bytes, floor, hard ceiling)` beside the table: RAM / fraction / entry,
clamped, computed at first use; `klimit_hit()` where a request is
refused logs ONE line per boot (`limits: <what>: ceiling of N
reached`). The floor is what the fixed table used to hold; the hard
ceiling is a cost RAM does not see (a scan on every write, an index
type). A ceiling kept fixed on purpose is `KLIMIT_FIXED` with the
reason by its definition (mmap regions, a linear scan per fault). No
sysctl and no rlimit (docs/decisions/kernel-memory.md, "Kernel limits are sized
from RAM, not settings or rlimits"). A KTEST reaches a ceiling with
`klimit_test_set()` and checks the line with `klimit_test_logged()`,
rather than allocating up to it.

Real systems split the same way: Linux allocates (`kmalloc`, `krealloc`,
`xarray`) and keeps fixed arrays to the paths that cannot sleep; GLib's
and KDE's application lists are heap lists rebuilt when the directory
changes.

## A LOOP THAT WAKES ANYWAY ASKS THE CLOCK PAGE'S COUNTER BEFORE ASKING BY NAME

2026-12-01. `base/uchange.h`: `uchange_shm()` before re-opening
a peer's beacon or walking `QUERY_SHM`, `uchange_settings()` before
re-reading a setting; 0 means the kernel publishes none, so ask. A
service with nothing else to do SLEEPS on its wakeword
(`uchange_settings_watch()`) rather than polling the counter. A new
kind of namespace change in the kernel calls `clock_page_shm_moved()`
AFTER it, or every shortcut calls a dead peer alive. What it costs when
missed: `callbudget_test.py` (docs/decisions/kernel-interfaces.md, "Has
anything changed?" is a counter in the clock page).
