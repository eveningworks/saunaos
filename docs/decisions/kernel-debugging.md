# Decisions: Kernel: crashes, diagnostics and debugging

Crash reports, the panic store, backtraces, lockups, traces and the debug consoles.

Part of **[docs/decisions.md](../decisions.md)**, which indexes every
decision in this project and is GENERATED from these files -- run
`tools/gen/gen_decisions_index.py` after adding an entry here, or
`tools/checks/check_docs.py` will fail.

Write the reasoning HERE, in full: an entry that cannot be understood
without opening something else is not finished.

---

## The panic names the function, from a table baked into the image

A panic used to print a bare address, and the kernel relocates itself to
a random base at boot -- so reading one meant scrolling back to the boot
banner for the relocation offset, subtracting by hand, and running
`addr2line` on another machine. In practice that meant a panic arrived
as a photograph and cost a round trip.

`tools/gen/gen_syms.py` bakes the function symbols into a `.ksyms` section,
and the panic prints `in crash_gp_fault+0xa` plus a named stack scan.

**Three decisions inside that are worth keeping.**

*Placement.* `.ksyms` sits after everything it records, exactly as
`.krelocs` does, so adding the table cannot move a single address in it
and a first link pass's addresses stay valid in the second. `--verify`
re-derives it from the final image and fails the build if that ever
stops being true -- the expensive way to find out is a panic naming the
wrong function, which is worse than no name at all.

*No pointers in the blob.* A table of `const char *` or `&function`
would add one relocation PER SYMBOL to the ~8,000 the kernel already
patches at boot. So addresses are link-time values in u32 literals and
names live in a string table addressed by offset; the resolver subtracts
the relocation delta itself.

*A stack scan, not a frame-pointer walk.* The kernel builds at -O2,
which omits frame pointers, so an RBP chain would be fiction. The scan
overreports -- stale return addresses from earlier calls are still on
the stack -- and the output says so. Overreporting with a caveat beats
nothing.

The register dump earns its place for a specific reason: a #GP has no
CR2, so unlike a page fault there is no address to consult, and the bad
pointer is usually sitting in a register. The first real panic printed
`RAX=deadbeefdeadbeef`, which was exactly the address that faulted.

## Deliberate kernel faults are a table, gated by a boot flag

The panic path is the one path a kernel cannot exercise by accident and
must not get wrong. Validating a panic report used to mean editing a
debug command to dereference a bad pointer, rebuilding, and taking the
change back out -- which is why `kernel/core/crashtest.c` exists. Linux
ships the same idea for the same reason (`lkdtm`, sysrq-c).

**The kernel owns the LIST, not just the triggers.** A GUI app, a test
tool and any future front end enumerate it through `SYS_CRASHTEST`
rather than hardcoding, so a fault kind added in the kernel appears
everywhere with no edit -- the same rule the settings registry and the
`.desktop` entries already follow.

**It is gated on `faultinject`**, off by default, in the same style as
`nokaslr`/`nopat`/`notsc`/`ata nodma`: each of those exists so a path
that is otherwise unreachable can be reached deliberately, and a panic
on demand is exactly that. The refusal is what makes the gate testable
in the ordinary suite -- `tools/tests/gui/crashtest_test.py` runs in
`gui_regress.py` precisely because the dangerous half is closed.

The table covers RING-0 faults only. A ring-3 program needs no help to
dereference NULL; the Crash Test app performs those itself, which is
also what lets it demonstrate the contrast -- a ring-3 button ends the
process and the desktop carries on, a ring-0 button ends the machine.

## A crash report is a text header plus the raw stack, not an ELF core

The maintainer asked for something to read after a process crashed
(2026-09-02). Linux writes an ELF core -- every mapped page with
NT_PRSTATUS notes, loaded by gdb; Windows writes a minidump of the
registers, the stack and the module list; macOS writes a text report
with a symbolised backtrace. SaunaOS writes the last two in one file:
the text macOS writes, then the stack bytes Windows keeps.

Not an ELF core, because the value of a core is a debugger that
understands it, and this OS has none: gdb would need a target
description for the layout, and the work is the writer AND the reader.
What is actually wanted after a crash here is the one thing the kernel
already declines to do -- walk a user stack for return addresses -- and
a few kilobytes of stack plus `addr2line` on the host answers it.
`panic_resolve.py --crash` scans every word of the saved stack for an
address inside the ELF's executable segments, which finds the frames a
frame-pointer walk would and some it would not, in the same shape the
kernel's own panic scan uses.

The text half is there so the file is readable with `cat` on the
machine, which the macOS report has right and a minidump has not: the
first question after a crash is "which program, which fault", and
answering it must not need the host.

**Kept apart from a kernel panic on purpose.** `/var/crash` holds
processes that faulted while the kernel carried on, and the roadmap's
crash-reporting milestone insists the two failure classes never share
a list. A panic's record is a RAM store recovered on the next boot,
pstore's shape, chosen over writing to disk from the panic path because
a panic inside the storage stack cannot use the thing it would write
through -- see "A panic keeps its log in RAM at a fixed address, and
logd files it" below.

## A panic keeps its log in RAM at a fixed address, and logd files it

Built 2026-09-25. When the kernel panics it copies the log ring into
32 KiB of RAM at physical 32 MiB, counts down (`panic=`, default 10 s)
and resets; the next boot checks the record's CRC and logd appends it to
the end of the DEAD boot's own log file, then clears it.

**Why RAM and not the disk.** Windows writes its dump through a separate,
minimal storage stack prepared at boot for exactly this; SaunaOS has one
storage stack and a panic may be inside it, so the panic path touches no
filesystem, lock or heap. Linux's pstore/ramoops is the shape copied: a
reserved range, a header with a checksum, recovered on the next boot. It
only survives a WARM reset, which is why a panic now restarts the machine
instead of halting -- a halted machine gets power-cycled and the record
goes with it.

**Why the address comes from the boot line.** The range has to be known
before anything could look it up, because KASLR copies the kernel
somewhere random before `kernel_main()` and pmm hands out frames right
after -- so it is a default (32 MiB: above the kernel image, below where
GRUB's heap grows DOWN from the top of RAM) or `panic_store=<addr>`,
parsed from the boot line by a pure function both can call. That is
ramoops' own shape (its range is a boot parameter, `memmap=` beside it),
for a machine whose boot path does write over its range. `panic_store=survey`
is how a machine's range is found -- it stamps fourteen candidate ranges
and the next boot says which came back intact -- because a panic per
guess costs a deliberate crash and a restart each. Its first run, on the
ASUS (2026-11-21), kept 13 of 14 ranges, 32 MiB among them (256 MiB held
a PE image's `MZ` after the restart); two deliberate panics there were
both kept at the default. `panic_store_probe()`
refuses the range with a reason in the log -- not RAM, the image grew
into it, GRUB put something there -- rather than trusting it, and a
record that did not survive fails its CRC, so the failure is "no
record", never a wrong one.

**Why the dead boot's file and not a file of its own.** The record is the
tail that boot's log LOST: logd died with the machine, so its last lines
never reached the disk. Appending them where they belong -- minus the
lines logd did persist, found by the file's last kernel line -- means
`log -p 1` simply ends with the panic. systemd-pstore archives to a
directory of its own; that would be a second place to look for the end
of one boot.

**Why a keypress ends the countdown but a serial byte does not.** A test
harness's resync bytes arrive on COM1 unasked, and ended the countdown
after two seconds. Only a make code on the PS/2 keyboard counts, after
draining what was already buffered -- otherwise the release of the Enter
that ran the fatal command restarts the machine at once.

## `ring3test` still requires a reboot after its fault, on purpose

Once process exit/teardown existed (the commit for build 173) so a
crashed *scheduled* ring-3 process doesn't halt the kernel, `ring3test`
kept requiring a reboot anyway -- not because teardown didn't reach it,
but because it intentionally drops to ring 3 via its own raw `iretq`
instead of `process_run_ring3()`, so there's nowhere for the kernel to
recover it *to*. See `process.h` and `docs/roadmap/roadmap.md`.

`elftest` used to be this file's other example (same raw-`iretq`
mechanism, via `hello.elf`) until the ELF64-to-`/bin` migration folded
it into the generic `run hello` path (see this file's entry on that
migration, and the git history), at the cost of losing
test coverage for the raw `iretq` entry path specifically. `ring3test`
is the one remaining place that path gets exercised. `hello.elf` no
longer faults at all -- it's a plain greet-and-exit program now; see
[hello.c stopped faulting on purpose and started faulting by
accident](#helloc-stopped-faulting-on-purpose-and-started-faulting-by-accident)
for what happened in between.

## `hello.c` stopped faulting on purpose and started faulting by accident

`run hello` page-faulted (`CR2=0x8000100000`, `RIP=0x800000000a`) for
some time before anyone chased it, and it read like a broken or stale
binary. It wasn't: `hello.c` predated syscalls, so with no way to
print, it proved it had run by writing a marker to a fixed address the
kernel would read back (`USERLAND_MARKER_ADDR`) and then executing
`hlt` to fault deliberately. The `elftest` command mapped a page at
that address specially. When the ELF64-to-`/bin` migration folded
`elftest` into the generic `run hello` path, the harness went away and
the assumption didn't -- so the binary faulted on the marker write, one
instruction *before* the `hlt` it existed to demonstrate. A deliberate
fault had quietly become an accidental one, at a different address, for
a different reason, while still looking like the expected outcome.

Fixed by making `hello.c` a real program (greet via `SYS_WRITE`, exit
0) rather than restoring the harness: `ring3test` still covers the
raw-`iretq` entry path, `crash_test`/`nx_test` still cover deliberate
faults and their recovery, and the binary named `hello` now does what
its name says. `USERLAND_MARKER_ADDR` was deleted along with it -- it
had no other user, and it aliased `ELF_RUN_HEAP_VADDR` (`elf_run.c`)
exactly, two constants picked independently at the same address, so a
future read-back test wanting the mechanism back needs its own address
clear of the heap and stack rather than that one.

Worth generalising: **a test binary whose harness is removed doesn't
report that it lost its harness -- it reports whatever failure the
missing harness causes.** The migration's own writeup listed exactly
what coverage was being traded away and still missed this, because the
lost piece wasn't the test, it was a page mapping the test depended on.
see the git history.

## Diagnostics are a NAMED REGISTRY in the kernel, not a window-server relay

The `gui` command channel was built into `win_server.c` when the
compositor was the only ring-3 thing anybody wanted to interrogate. By
2026-09-09 it was not: `/bin/soundd`, `/bin/netd`, `/bin/clipboardd` and
init are all services with state worth reading, and a font daemon was
about to be a fifth. Every one of them would have needed its own relay.

So the endpoint became a NAME. `kernel/core/diag.c` holds a table of
providers, a service claims one (`DIAG_CLAIM`), and `diag <name> <cmd>`
at the serial console or `sys_diag()` from ring 3 reaches any of them.
The compositor is the provider `gui`, and `/bin/guictl` is its front end
rather than a special case. `win_server.c` lost 315 lines and the window
protocol lost four request types, two event types and a message struct.

**Why the table is the KERNEL's, when the obvious answer is a channel.**
`uchan` already carries `/bin/service`'s conversation with init, and a
diagnostic is the same shape. It cannot serve this one, because the
caller that matters most is the kernel's own serial debug console: ring
0 has no channel client, and reaching a wedged service when no shell is
available is the entire reason a kernel-side path exists. A channel
would serve the ring-3 half and leave the kernel half needing a second
mechanism, which is two paths doing one job.

**Why the wakeword rather than an event.** The old relay posted
`WIN_EV_CLIENT_DEBUG` to the compositor's event queue -- a door only a
windowing client has. `futex_note_ready()` bumps any process's wakeword,
so a service with no window is reachable identically. That queue was the
wrong door for a second reason recorded at the time: it is 32 deep and
sheds the OLDEST, so a client presenting every frame could flood the
diagnostic out of it, and the console timed out forever while the
desktop drew perfectly. The compositor therefore POLLS once per frame
instead, which cannot be starved and costs one refused request.

**What was NOT done, and why.** The relay was not moved to ring 3, and
the ring-3 half was not split onto a channel while the kernel kept its
own. Both were considered. The first cannot serve the serial console;
the second leaves two implementations of one conversation, which is the
shape this repo keeps deleting. Generalising the endpoint gets the
window-specific code out of ring 0 -- which was the actual goal -- while
leaving in the kernel the one capability only the kernel has.

## `gui` output goes to a caller-supplied sink, not through a klog redirect

`userland/apps/system/toywm/wm_debug.c` wrote its answers with 143 `klog_write()` /
`klog_printf()` calls, straight to whatever the serial console was
connected to. Stage 3 needs that output to become a PAYLOAD, since the
console now reaches the WM over the transport and a message carries
bytes rather than side effects on a serial port.

The cheap way was a global capture: `klog_set_capture(buf, cap)` for the
duration of a command, leaving all 143 sites untouched. It was rejected,
and the reason is the interesting part -- a redirect is GLOBAL, so
kernel log lines emitted *during* a command get swallowed too. That is
not hypothetical: `gui spawn` provokes ELF-loader logging, `gui open`
provokes the WM's, and `gui damage verify on` provokes the damage
reports. Every one of those is something a test reads back through
`DebugConsole.logs()` or `damage_bugs()`, so the capture would have
quietly moved them out of the serial log and into a reply nobody parses
for them. A green suite would have stayed green while the diagnostics it
depends on went missing.

With an explicit `struct dbg_out` (`userland/apps/system/toywm/wm_debug.h`) only this
file's own output is captured and the kernel log is untouched. The cost
is a mechanical 143-site diff and a sink parameter threaded through
~14 functions, which is a one-time price for a property that holds by
construction afterwards.

Note the sink deliberately breaks `kernel/lib`'s formatter rule (a value
that does not fit writes NOTHING rather than a truncated one): it
truncates and sets `overflow`. The difference is what the value IS -- a
half-written number is wrong, whereas a transcript that stops early is
merely shorter, and the flag is what keeps that visible instead of
silent.

## The diagnostic channel carries its own payload struct, so presents stay cheap

`WIN_REQ_DEBUG_CMD`'s command and its reply ride `struct win_debug_msg`
rather than the two structs every other message uses. This looks like a
second mechanism and is worth explaining, because the staging note for
stage 3 explicitly rejected a side channel.

It is not one: these are ordinary `WIN_REQ_*`/`WIN_EV_*` types going
through the one transport and the one entry point, so a ring-3 window
server inherits the diagnostic path with nothing to re-plumb. What is
separate is only the PAYLOAD, and it has to be. A reply is text and runs
to kilobytes -- `gui help` measured 1699 bytes and `gui windows --json`
grows with the window count -- while `struct win_event` is a fixed 24
bytes and `struct win_request_msg` carries `text[32]`. Neither can hold
one.

The alternative was widening those, and that is the trap: `WIN_REQ_PRESENT`
is sent once per client frame, and the syscall path copies the whole
message in and back out on every request. Widening the shared struct to
hold a diagnostic reply would put a kilobyte-sized copy on the hot path
to serve a channel used only by test tooling. So the hot path keeps its
56-byte message and the diagnostic pays for its own size.

## A stale ISO passes every test, so the launchers refuse to boot one

Every headless test here boots `saunaos.iso`, and `make all` does not
rebuild it. So `make all` alone -- or a `make iso` that FAILED on a
compile error -- leaves the whole suite running against the previous
build and reporting a clean PASS. It does not fail loudly; it fails as a
success, which is the worst available direction, and it is what makes a
positive control come back green and send a session auditing the test
instead of the build. This has cost time in many sessions, twice in the
one that finally fixed it.

`tools/lib/iso_guard.py` refuses to launch a stale image, called from
`vm.py` and `qmp_test.py`'s `launch_qemu_cmd()` -- the only two places
anything in this repo starts a guest, so one check covers all 23 GUI
tools plus `ktest_run.py` and `boot_smoke_test.py`.

Two design points, both learned by getting them wrong first:

- **Each source tree is paired with the artifact IT actually feeds**
  (`kernel/` and `apps/` -> `build/kernel.bin`, `userland/` ->
  `build/userland`). The first version compared everything against
  `kernel.bin` and cried wolf on the first userland-only edit, which
  correctly rebuilds `build/userland/` and correctly does not touch
  `kernel.bin`. A guard that false-alarms is a guard people switch off.
- **The userland side is witnessed by `build/.seeded`, a stamp the
  Makefile's `seed` target touches, not by `disk.img`'s mtime.** Seeding
  is content-hash based, so a rebuild producing byte-identical ELFs
  correctly rewrites nothing and leaves the image untouched -- using the
  image would report a no-op rebuild as staleness.

`SAUNAOS_ALLOW_STALE_ISO=1` bypasses it, for deliberately testing an older
image (bisecting, or building an earlier commit to prove a failure
predates your work -- which is what it was first used for). It prints
that it is bypassing, so a stale export in a shell cannot quietly become
the old behaviour.

## The `rammeter` overlay was REMOVED, and what it was for still matters

It drew a live physical-frame and kernel-heap readout in the top-right
corner, once a second, behind a `rammeter` GRUB flag. Deleted 2026-08-20
at the maintainer's request.

**Why it was built:** those are the two pools that actually run out on
this machine, and they fail in unrelated ways -- the frame allocator is
what a leaking compositor or an unreaped process exhausts (window
buffers are contiguous frames), while the heap is what fragments under
kmalloc churn. A meter showing one would routinely point at the wrong
subsystem.

**Why it went:** it only ever ticked from `wm_render_frame()`, so it
appeared on the desktop and nowhere else -- never at the physical
console, which has no repaint loop to hang it off. The two obvious hooks
were both worse than the gap: drawing from the PIT IRQ can interleave
with a compositor mid-blit, and hooking `keyboard_getchar()`'s wait
would have a driver calling into gfx. Then the desktop became a ring-3
process, and an overlay painted straight at the framebuffer by the
KERNEL became a second writer to a surface the compositor believes it
owns. A debug instrument that works in one of the two places you want it
and fights the compositor in that one is not worth the seam.

**What went with it:** `gfx_overlay_fill/char/string` and their
`raw_put()` helper, which existed only for this. They bypassed the back
buffer, the clip rect AND the dirty-rect box, which is exactly what
`gui damage verify on` correctly calls a violation -- so leaving an
unused API whose whole purpose is to evade the damage system would have
been a footgun with no user.

**If it is ever wanted again:** it should be a normal widget the ring-3
compositor draws, with its damage declared like anything else, reading
the numbers through `SYS_QUERY` -- not a second hand reaching into the
framebuffer. Task Manager is the natural home. `git log` has the
original.

## The serial debug console is poll-based from existing idle loops, not a new kernel thread

`debug_console_poll()` is called from `keyboard_getchar()`'s hlt-wait
loop and `wm_run()`'s main event loop -- both already wake on every
interrupt and already have a "cheap thing to do while otherwise idle"
convention (`vga_cursor_tick()`). Piggybacking there means a serial
debug session over COM1 works without any new scheduling or
kernel-thread machinery, matching this kernel's existing
single-threaded-cooperative-with-interrupts model. The honest
limitation: it does NOT get polled while a blocking command, a
ring-3 process, or anything else that isn't one of those two loops is
running -- accepted rather than solved, since fixing it properly would
mean either real kernel threads or polling from many more places for
a debug-only feature. See the commit that added it.

Getting serial RX working at all needed two things past "unmask the
PIC": `serial_irq_init()`'s IRQ registration/unmask has to run *after*
`idt_init()`, not from `serial_init()` itself, since `serial_init()`
deliberately runs first in `kernel_main()` (so `klog_write()` has
somewhere to send its very first byte) -- before `idt_init()`'s own
"mask everything, then unmask only what's wired up" pass, which would
otherwise immediately undo an earlier unmask. And unmasking the PIC
line isn't sufficient by itself: the UART's own Interrupt Enable
Register also has to be set (`serial_init()`'s original `outb(COM1+1,
0x00)` leaves it at 0, since nothing needed RX before this). Found
live -- a fully-correct-looking IRQ handler + PIC unmask produced zero
bytes, not even local echo, until the IER bit was added.

## A caught fault is not a crash, and the report says so

A ring-3 exception used to have one outcome: `idt.c` printed a
panic-grade report -- registers, faulting address, symbol name, stack
scan -- and tore the process down. That report is genuinely good and
several bugs in this tree were diagnosed from a pasted copy of it, so
the question when faults became catchable was what to do with it.

The answer is that it depends on whether anybody is listening. A process
with no handler for the signal a fault maps to gets exactly the report
it always did, on exactly the same path -- which is every process in
this tree, since catching `SIGSEGV` is a deliberate act. A process WITH
a handler gets one line naming the signal, the faulting RIP and the
handler, and then runs its handler.

The alternative -- print the full report either way -- was rejected
because a program that catches faults on purpose is not crashing, and a
page of registers per occurrence would make the report useless for the
case it exists to serve. Being able to find the one real crash in a log
is worth more than being able to see every deliberate one.

**Three properties that make this safe rather than merely tidy.** A
fault is delivered SYNCHRONOUSLY, not through the pending set -- the
process is standing on the instruction that caused it and there is
nowhere to defer it to. It is NOT restartable, so a handler that returns
without fixing the cause re-executes the faulting instruction and faults
again, which is correct and is what every Unix does. And a fault INSIDE
its own handler falls through to the teardown, detected by the blocked
mask that entering the handler set -- Linux's `force_sig`, arrived at
for free rather than as a separate counter.

**What a `SIGSEGV` handler still cannot catch here is a stack
overflow**, because there is no `sigaltstack`: the frame is built on the
faulting stack, so a stack that has run out has no room for one and
`frame_fits()` refuses. The process gets the default action, which is
the honest outcome and the same one it had before.

## The syscall stall histogram times with `rdtsc`, not with the clocksource

The interruptible-syscall work in `docs/roadmap/roadmap.md` needs a number for
"the desktop feels slow under disk I/O". The compositor already reports
the EFFECT (`gui latency`'s `wake` overshoot); what was missing was the
attribution -- which syscall spent the time -- and the obvious way to
get it is to bracket the handler in `syscall_dispatch()` with
`clocksource_now_ns()`, the kernel's one monotonic clock.

That measures nothing, on every default boot. The clocksource is the
PIT, and its `read` is `coarse_ticks()` -- a counter the timer INTERRUPT
increments. A syscall handler runs with interrupts off for its whole
duration, so both reads return the same value and every stall is zero.
It is not a precision problem that a better source would improve; it is
the instrument being blind to exactly the window it is pointed at, and
the failure is silent: a full table of syscalls, every one reporting no
time, reads as a machine with nothing wrong. The all-zero first run is
what found it.

So this one subsystem keeps a clock of its own: `arch_rdtsc()`,
converted with the TSC frequency `cpu_info` already calibrates against
the PIT at boot. The TSC counts with IF clear, costs a couple of dozen
cycles, needs no I/O port, and is the same register ftrace uses for its
default trace clock.

**The cost is accepted rather than fixed.** Without an *invariant* TSC
the counter's rate changes as the CPU throttles, which is the exact
hazard `clocksource_tsc.c` refuses to register for -- and refusing here
on the same grounds would leave the default QEMU boot, where this work
actually gets debugged, with no instrument at all. The difference is
what the number is FOR: the clocksource's durations feed deadlines and
accounting that must stay correct over hours, while this measures a
single millisecond-scale interval and is read as a comparison between
two runs on one machine. A rate that is wrong by a few percent does not
change the answer to "did this stall get shorter".

The refusal that IS kept is a machine with no calibrated frequency at
all: arming returns 0 and `config set kernel.syscall_stall on` fails,
because converting ticks to microseconds with a guessed divisor would
produce plausible numbers rather than no numbers.

**And the two halves stay separate on purpose.** The compositor's
distribution could have been extended with a syscall breakdown, or the
kernel's table given its own overshoot figure, and either would make one
report instead of two. They are independent implementations measuring
opposite ends of the same event, which is what let the first real run
corroborate itself: `wake` max 207 ms and `ping` max 209 ms against
`write`'s 220 ms worst handler, on a guest where neither instrument can
see the other's numbers.

## The kernel log and the debug console are two serial ports

Every harness here drove the guest over ONE serial line that carried
two streams: the debug console's commands and replies, and the kernel
log, written asynchronously from any context. A reply had no framing,
so a log line could land inside it -- measured: `wrap_test: ` + two log
lines + `all checks passed`, a passing test reported failed 4 full
suite runs in 25. `readfile` framed the one reply that mattered most;
this separates the streams for every tool.

**The split.** COM1 carries the kernel log alone; COM2 the debug console
(`serial_dbg_*` in `serial.h`). The kernel probes for a second UART
with the scratch register and keeps everything on COM1 when there is
none -- most real machines have one port or none, and every tool that
builds its own one-port QEMU line keeps working untouched. Linux's
`console=ttyS0` plus a getty on ttyS1 is the shape; QEMU's guest agent,
on its own virtio-serial channel with framed JSON, is the same idea
taken further.

**The console's replies stopped being log lines.** It printed through
`klog_write()`, so every reply also landed in `dmesg` -- the reason the
two shared a stream at all. A reply is not an event; it goes to the
console's port only. The console coming up IS an event, so that one
line goes to both.

**The harness absorbs it.** `vm.py` gives a guest both ports and keeps
the debug console on the socket name every tool already uses
(`.vm.N.serial`), with the log on `.vm.N.log`. About forty GUI tools
wait for APP log lines (`settings: layout ...`, `uidemo: press`), which
are kernel log now, so `DebugConsole` reads the log socket on a thread
into the buffer `logs()`/`events()` have always read -- the tools did
not change.

**And the console is opt-in** (`debugcon`, docs/reference/boot-flags.md). It is an
unauthenticated root shell on a serial port. Linux listens on a serial
line only when configured to (`kgdboc=`, a getty) and Windows' Special
Administration Console only after `bcdedit /ems on`. `make iso` bakes
the word in, because every test needs it; release media are built with
`PROFILE=release`, whose `configs/release.conf` sets `debugcon = no`.

**The console's port is a real TERMINAL** (`kernel/tty/serial_tty.c`,
a `tty_driver` on the debug port). A second port alone left `sh cat`
running a program whose stdio was THE CONSOLE -- output reached COM2
only through a global sink swapped for the command, so any other
program printing to the physical console in that window landed in the
reply, and nothing typed on COM2 could reach the program or stop it.
Now the port's RX IRQ feeds the line discipline; the console reads
whole lines from it; and a command's program gets the terminal as
0/1/2 (`fd_set_kernel_tty()`, a `tty_fd_ops` descriptor) and leads a
session on it (`tty_attach_kernel_session()`). So it can read the line,
Ctrl-C and Ctrl-D work -- in the IRQ, while the command runs -- and it
can ask the terminal's size or go raw. The sink swap stays for the
kernel shell's own `vga_write()` output.

**ONE COMMAND, ONE SESSION, and a leftover job is hung up -- onto the
machine console.** `sh spawn` goes through `/bin/spawn`, a foreground
command, so its child inherits the terminal; a dozen tools start
long-running programs that way, and their later output would land in
the middle of later replies. So the console hangs the terminal up when
each command returns (`tty_hangup()`, a new session GENERATION that
every `tty_fd_ops` descriptor carries). A descriptor from an old
session then behaves as a CONSOLE one: writes go to the machine
console, reads come from its keyboard, and termios and job control name
tty0 -- what a leftover job had before this terminal existed. Linux's
`vhangup()` fails those calls with EIO instead; that was the other
option, declined because `tools/tests/sweep/ansi_cursor_test.py` and its kind
screenshot a spawned program's VGA output. Reads were first to end the
way Linux's do, at end of file, and a shell started with `sh spawn` then
exited the moment its command returned -- falling back in both
directions is the consistent answer. What a job prints BEFORE the
command returns still reaches the reply, as on any terminal.

**AND `sh spawn` DETACHES outright** (`SPAWN_DETACH`, which /bin/spawn
passes): where the caller's fd 0 or 1 is this terminal, the child gets
the machine console there instead, so a background job never touches
the port at all -- `tools/tests/sweep/ansi_cursor_test.py` screenshots a spawned
program's drawing, and its first rows went into the reply. A pty or
the console is inherited as before, so `spawn` in a Terminal window
still prints into that window.

**TYPE-AHEAD IS THE RUNNING COMMAND'S**, as on any terminal: the
console reads its line one byte at a time, so what is typed after it
stays queued for the program the command starts. A harness therefore
sends a command only once the previous one's prompt is back
(`tools/lib/serial_console.py`'s `send()`; `vm.py` and `DebugConsole`
always did) -- `ktest_run.py` sent `ktest` while `sh fsck repair` was
still running and the console received `nt`.

**Why the kernel leads the session.** The console's "shell" is kernel
code with no process, so the command's program is made the terminal's
owner, and the discipline delivers Ctrl-C to that owner's own group
(`kernel_session`) -- a pty holds it back from the owner's group,
because there the owner is a shell reading its own terminal.

## A crash's backtrace is recovered ON the machine, by a stack scan that checks for a call

The maintainer asked for a report viewer that shows what matters rather
than a file Notepad opens as text followed by binary (2026-10-02).
macOS names its crash frames on the machine; Linux's coredumpctl
unwinds with elfutils; Windows' Reliability Monitor shows a module and
an offset and leaves the rest to WinDbg. SaunaOS's executables carried no
unwind tables then (`.eh_frame` was in the libraries only; every program
carries libc's since `docs/design/cc-design.md` stage 2, 2026-11-08 -- the
rest of the tree's C still compiles without -- so a CFI unwind would
reach libc frames only; not done) and no frame
pointers, so the frames come from SCANNING the saved stack -- Google
Breakpad's fallback when CFI is missing, which it labels "found by
stack scanning". Two filters make the scan worth reading: only the
words from RSP up (the kernel copies from RSP's page, and below RSP is
dead frames), and only an address whose preceding bytes are a `call`
(E8, or FF /2 in its four lengths) -- the host scan in
`panic_resolve.py --crash` keeps every code address, and on a real
report that let three stale ones in. Names come from each binary's own
`.symtab`, which every shipped binary keeps; a binary replaced after the
crash is flagged rather than trusted. DWARF line numbers stay on the
host for now: the binaries carry `.debug_line`, and reading it is a
line-program interpreter, a project of its own.

## A program's last words are an address, read at the crash

Chosen 2026-10-19, for w16, whose crashes were all "Killed by SIGABRT"
in the interpreter while the reason -- a 16-bit fault, a Windows call
not implemented -- was one line on a stderr nobody saw.
`set_abort_message()` (libc, `<stdlib.h>`) registers a buffer in the
process's own memory with `SYS_SET_ABORT_MSG`; the kernel reads it only
when it writes a crash report, as `message:` lines, and the crash notice
and Crash Reports lead with the first one. `assert()` and UBSAN's fatal
path set it too.

**What real systems do.** Android's `android_set_abort_message()` is
this shape: bionic maps the message, and debuggerd reads it into the
tombstone as "Abort message:". glibc keeps `__abort_msg` for a core
dump's reader. Windows Error Reporting lets a process add data to its
own report (`WerRegisterMemoryBlock`) -- memory registered up front,
read when the report is made.

**Why an address and not a copy.** A copy into the kernel at set time
would cost every process a buffer in its process-table slot (the table
is sized from RAM, thousands of slots) for a message almost none ever
set, and a syscall per message. The address costs twelve bytes in
`struct sched_mm` and a store per message. **Its memory is not trusted
at the crash**: the range is validated, the copy bounded to
`SYS_ABORT_MSG_MAX`, and a control byte becomes a space, so a corrupt
buffer costs a line of noise, never the report
(`tools/tests/sweep/faulttest_run.py`'s `abortmsg_test`). Exec forgets it.

## A hung machine is caught three ways: the lockup detector, a warm panic, and init feeding the watchdog

Chosen 2026-11-15 so a test laptop that hangs comes back by itself and
says why, instead of waiting for someone at the power button. Each part
copies a real system's shape:

**The hardware watchdog is fed by INIT, through `/dev/watchdog`** --
systemd's `RuntimeWatchdogSec=` and Linux's device contract (the open
starts it, a write feeds it, a close stops it only after a `V`). The
obvious alternative, the kernel feeding it from the timer tick, resets
only a machine whose interrupts stopped: a kernel that takes interrupts
but no longer schedules (a deadlock, a spin with preemption off) keeps
the tick and would never reset. A feeder in ring 3 needs the scheduler,
the syscall path and init all working. What it does NOT catch is a hung
service -- init feeds as long as init runs; a service watchdog
(`WatchdogSec=`) is on the roadmap. The driver HALTS the timer at probe,
as `iTCO_wdt` does, so the machine is unwatched from probe until init
opens it (about half a second); the kernel debugger's stop and a
`panic=0` halt stop it too, and a clean shutdown stops it before the
flush.

**A lockup panics by default** (`lockup=panic`), where Linux only warns
unless `softlockup_panic=1`: a warning on a machine nobody is watching is
read after the power cycle, if at all, while a panic puts the report in
the panic store and restarts. Hard lockups use the CPU's cycle counter
as an NMI source, Linux's perf watchdog; TCG has no counter, so there
only the hardware watchdog catches an interrupts-off spin.

**A hung task warns and never panics**, as Linux's default
(`hung_task_panic=0`): a process parked on a mount lock behind a
legitimate long hold -- a whole-disk check under `fs_exclusive_begin()`
-- is indistinguishable from one behind a deadlock.

**A panic restarts WARM** (`panic_reset=warm`): the ASUS's FADT asks for
`0xCF9 = 6`, a hard reset, and its panic record did not survive one (the
panic store's roadmap entry). A soft reset (INIT# alone) keeps RAM and
the memory controller; bus mastering goes off on every PCI device first,
because INIT# resets the CPU and nothing else, and a controller still
running its DMA rings would write into RAM the firmware boots from.
Linux's `reboot=warm` also writes the BIOS warm-boot word (0x1234 at
0x472), which here is the unmapped null page, so it is not written. The
hard reset follows after half a second if the machine is
still up. On the ASUS the 2026-11-15 run lost the record, but reading
that as the boot path overwriting the range was wrong: 32 MiB survives a
restart there, and two deliberate panics were kept on 2026-11-21
(`docs/roadmap/roadmap-details.md`, "THE ASUS KEEPS IT"); that run's leading
suspect is the TCO watchdog's hard reset landing at the same 20 s as the
soft lockup. The warm reset stays the default because it costs nothing
where it does not help and is what keeps RAM where nothing overwrites it.

## A kernel fault on any core panics the machine, and the panic stops the other cores by NMI first

**Decided 2026-11-20 (the SMP debug aids, overnight, the roadmap's
recommended shape).** An exception in ring 0 on an application processor
is reported by the same `isr_dispatch_body()` the boot core uses -- the
banner, registers, `on core N`, the symbol, the stack scan -- and ends in
`panic_finish()`, so the panic store keeps it and the countdown restarts
the machine.

**Not "halt that core and carry on".** That was the stage 3 behaviour,
and under `smp=run` it took a running process down with no word: the
symptom surfaced much later as a process that never exited. A kernel
fault means kernel state is already wrong, which is why the boot core's
has always been fatal; a second core does not make the same bug safer.
Linux reaches the same place through an oops in a context that cannot
be killed, and `panic_on_oops` for everything else.

**The report takes no kernel lock, on any core.** Its holder may be the
very core waiting on this one -- the sender of a cross-core call or a
shootdown, which waits holding it -- and a parked core holds none at
all. A ring-0 exception goes straight to the body, which for ring 0 only
reports.

**`panic_begin()` stops the others before the first line**, with an NMI
to each (Linux's `smp_send_stop()` by NMI, NT's freeze IPI): an NMI
reaches a core spinning with interrupts off for the lock the panicking
core holds, where a call would not. A stopped core marks itself
`CPU_STOPPED` and halts inside the NMI handler, which never returns, so
no further NMI arrives. Stopping first means the report is written with
nothing else touching the log or the screen (the klog ring has no lock
of its own), and nothing runs on past the record during the countdown --
before this, the boot core logged a lockup after an AP's panic. The
first core to call it owns the panic; a second faulting at the same
moment halts rather than racing it to the store.

## The kernel event trace writes per-core rings with no lock, and is read over a query after the fact

Picked 2026-11-21 (`docs/design/trace-design.md`, "The kernel event ring";
`kernel/proc/ktrace.c`).

**A ring PER CORE, not one shared buffer.** FreeBSD's KTR is one
circular array with an atomic index, which is simple and makes every
writer on every core fight over one cache line; Linux's ftrace ring
buffer and Windows ETW's buffers are per CPU so that a writer touches
only its own core's memory. The writer here runs inside a spinlock's
spin, a context switch and an interrupt's entry, so it must take no lock
at all: its own core's ring, found in one `%gs` load with interrupts
off, needs none. The price is that a reader merges the cores by
timestamp, which assumes their TSCs agree -- true under QEMU and on any
invariant-TSC machine.

**Overwrite the oldest, not stop the writer, and say how much was
lost.** A full ring overwriting its oldest record is ftrace's overwrite
mode; the alternative -- refuse new records once full -- keeps the start
of a trace, which is rarely the interesting end, and the panic tail
wants the newest above all. The loss is counted per core and logged at
the stop, never from the writer, which may not take klog's lock.

**Read over SYS_QUERY, not an shm grant.** A trace is read after the
stretch it covers, so throughput does not matter, while an shm grant of
the rings would need the kernel's own heap memory mapped into a
process, and a reader racing the writers on live pages. The query costs a syscall per five records and
inherits the grow-append-only rule every query record has. Linux's
`trace_pipe_raw` splices whole pages instead -- the shape to copy if a
live consumer ever needs one.

**Off by default, and nearly free while off**: one load and a predicted
branch per point, its arguments unevaluated. Linux patches the branch
out entirely (static keys); measured, the branch alone was inside the
run-to-run spread of a getpid and a pipe round trip, so the patching is
left on the roadmap.
