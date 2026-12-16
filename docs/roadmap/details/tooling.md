# Roadmap details: Tooling and docs

The long form of the open items in [roadmap.md](../roadmap.md)'s **Tooling and docs**
section, each under a heading that is its item's title. A new item's details go
here too; [roadmap-details.md](../roadmap-details.md) is the index over this folder.

### Kernel test harness

**The gate's guests side by side.** Measured 2026-11-30 on the dev host
(8 cores, TCG), an ordinary `preflight.sh` of ~490 s: `make clean &&
make all` + `make iso` ~50 s, the NOGPL build ~45 s (~5 min only after a
change to a header everything includes), static checks + host checks +
the boot-free gate tools ~45 s, `boot_smoke_test` 10 s, `ktest_run`
121 s, `usertest_run` 222 s. Running `ktest_run` and `usertest_run` at
once would take that stretch from ~340 s to ~222 s. Two things to design
around: `ktest_run` writes its persistent tests to the real `disk.img`
(`ata0p3`) while `usertest_run` boots a COPY of it taken at its start, so
the copy must be taken before `ktest_run` writes; and each needs its own
`--instance` slot. **Tried and dropped the same day: keeping the NOGPL
tree between runs and building it beside the guests** -- 461 s against
~490 s, because the NOGPL build was never on the critical path; and inside
the gate the kept tree still recompiled ~1,900 objects a run (by hand,
after a main clean rebuild, ~8 -- what triggers it was not found).

**Since 2026-12-02** the smoke test and two `usertest_run` shards run side
by side and `ktest_run` alone after (it went red beside them: 3 runs in 7);
since 2026-12-06 the host-only steps run side by side as a host lane
(b30a35a46), and preflight takes ~375 s. `ktest_run` alone is the largest
stage left -- ~130 s, then ~81 s once its three slowest suites were made
fast (82bfca97a, preflight ~341 s); it rejoins the guests once its
load-sensitive tests (`docs/roadmap/test-flakes.md`) are fixed.

**The `[thread]` KTESTs spawn `/tests/thread_test` three times for three
questions about one run.** Measured 2026-12-06 (ktest_run's clock): ~6.5 s
each under TCG, CPU not sleeps, 20 s of the suite. "a ring-3 program can
create, join and share with threads" (its exit code), "a process's threads
are gone when it is" (the process table before and after) and "a thread is
reported as one, with its leader's identity" (a thread seen while it runs)
can all be read from ONE spawn, the three tests keeping their names --
picked 2026-12-06, for its own session. One run also gives the registered
`thread` flake one chance a suite to fail, not three.
**Built 2026-12-06**: `observed_run()` in `kernel/proc/thread_test.c` spawns
once per `ktest` (`ktest_run_id()`, new in `ktest.h`) and all three assert
on what it saw; `[thread]` 20.2 s -> 6.8 s.

**tfs3's crash-state and cut-at-every-write tests rebuild a whole 4 MiB
image for every state.** Measured 2026-12-06: tfs3crash's "every crash state
a reordering disk allows mounts clean and keeps what was synced" 21 s for
1122 states (~19 ms each), and `tfs3_resize_test.c`'s "cut short after any
write" shrink and grow tests ~9.5 s apiece. Picked 2026-12-06: restore only
the blocks a state changed, every state still checked (assert the count is
unchanged).
**Built 2026-12-06**: tfs3crash restores only the 4 KiB chunks the last
state, its mount or the advancing prefix wrote, and every 64th state is
compared with a full rebuild; still 1122 states; 21.2 s -> 7.2 s.
The resize store keeps an undo log (`store_mark()`/`store_rollback()`),
and the cut tests RECORD the resize once and replay its first k writes
for the cut after k, instead of running the resize again per cut -- the
device behaves the same up to the cut. Shrink cut 9.5 -> 3.9 s, the
`..` window's 9.5 -> 2.7 s; `[tfs3]` 44.0 -> 30.6 s.

**exFAT walks a looping cluster chain a whole volume's worth of steps before
giving up.** Measured 2026-12-06: `exfat_test.c`'s "a root whose cluster
chain loops is walked to an end, not forever" 10 s on a 64 MiB test volume.
Picked 2026-12-06: the DRIVER finds the loop sooner (a chain is no longer
than the cluster count; Floyd or a step bound), so a damaged real volume is
refused quickly too -- look at `exfat.c`'s current bound first.
**Built 2026-12-06**: the bound was the cluster count (16K steps a walk
here). `exf_stream_cluster()` now runs Brent's cycle finding on its
cursor -- a mark at each power-of-two index, a loop caught within a few
times its own length, and never a false positive since a legal chain
meets no cluster twice -- and fsck counts the loop as `double_allocated`.
The test counts device reads (< 256; ~15 s and red without the check);
`[exfat]` 11.1 -> 1.3 s.

**Done** (2026-08-13) -- see the commit that added it. Kept
here because the reasoning is still the reference for adding tests.

The problem it solved: `heap_selftest()`, `tfs_selftest()`, the PMM
check and `json_selftest()` were real tests that had each caught real
bugs, but they were hand-called from `kernel_main()`, ran on every boot
whether you wanted them or not (`tfs_selftest()` wrote at a 4.6GB offset
on every disk-backed boot to re-verify something that only breaks when
`tfs.c` changes), couldn't be run individually, and a failure printed a
line and carried on booting -- so nothing failed and CI never noticed.

What exists now:

- `KTEST("suite", "name") { ... }` blocks living next to the code they
  exercise, registering themselves through a `.ktests` linker section --
  no registry to update, and with recursive source discovery no build
  edit either. `kernel/include/kernel/ktest.h` is the reference.
- `ktest` / `ktest <suite>` from the shell or the serial console;
  `make test` boots headless, drives it over serial and **exits
  non-zero**, which the old arrangement could not do at all. CI runs it
  beside `boot_smoke_test.py`, and `tools/runners/preflight.sh` includes it.
- Fault injection (`kernel/include/kernel/fault_inject.h`): fail the
  next N ATA writes, ATA reads or `kmalloc` calls -- what made the
  storage error paths testable from inside rather than only by
  corrupting a disk image from the host.
- Nothing runs tests at boot any more.

Two things worth carrying forward to any test you add: they run inside
the **live** kernel, so don't assume a pristine heap or an empty
filesystem (that exact assumption is what made `heap_selftest()` fail on
its first run under the harness -- it asserted `heap_used_bytes() == 0`,
true only immediately after `heap_init()`); and a test that arms a fault
injector must disarm it, since there's no automatic teardown.

Still open in this area, and deliberately not done: no per-test
isolation or setup/teardown, no way to run tests before the filesystem
exists, and nothing catches a leaked fault injector between tests beyond
`fault_any_armed()` existing.

### Benchmark suite

`stress`, `dmatest` and `steptest` each answer one question well and were
each written for one change. There's no way to ask "is anything slower
than it was" and get an answer.

The specific gap that motivated this: when the DMA/coalescing work
measured read throughput, the number was polluted by `stress`'s own
byte-for-byte verification loop, so the read-side gain (27 -> 30.5 MB/s)
is known less precisely than the write side. A benchmark that measures
one thing at a time would have answered it directly.

Wanted: a `bench` command covering disk, memory, scheduler and rendering;
baselines checked into the repo; and a comparison that flags a regression
past a threshold (the shape the deleted `screenshot_diff.py` had for
pixels, f662b8e3). CI wiring is optional and probably shouldn't gate merges --
emulated timings under a shared CI runner are noisy enough to produce
false alarms, which is worse than no signal.

### Fuzzing & property-based testing

`ktest` (Kernel test harness) checks the cases someone thought of. This checks
the ones nobody did, and it belongs here -- immediately after the
harness it builds on -- because everything below it is easier to trust
once it exists. The syscall layer is the obvious first target: it is the
one place ring-3 code hands the kernel arbitrary numbers, and
`syscall.c` already validates pointers precisely because that's where
the danger is. A fuzzer's job is to find the validation nobody wrote.

Two properties of a good fuzzer that a first attempt usually skips, both
worth building in from the start. **A failure has to be reproducible**:
drive everything from a seeded PRNG and print the seed, or a crash found
once is gone forever. And **a failure has to be small**: the raw input
that broke something is usually 500 random syscalls, of which two
mattered, so shrinking it before reporting is the difference between a
bug report and a haystack. `fault_inject.h` is already most of the
infrastructure -- it fails the Nth allocation or ATA write on command;
letting the same seed choose *which* N turns it into a fuzzing input.

The intended relationship with CI is a time budget, not a pass/fail run:
fuzz for a fixed number of seconds, keep any failing seed as a permanent
regression test in the corpus. That way the suite grows with what's
actually been found rather than what someone predicted.

### AddressSanitizer for ring 3: a shadow per process, and libc's malloc poisoning it as the kernel heap does

`heap_core.c` is ring 3's `malloc` too, and its KASAN hooks are already
the right shape. What ring 3 lacks is the rest: a shadow region in each
process's address space (reserved at exec, demand-paged, zero means
accessible), `mmap`/`munmap` and thread stacks keeping it current, a
signal handler's frames unpoisoned on `sigreturn`, and the checks'
runtime in libc -- compiler-rt's shape rather than the kernel's. The
vendored ports would want it most and would report the most.

### Crash reporting & postmortem debugging

**BUILT 2026-09-25**, as planned below except where the record lands:
logd appends it to the DEAD boot's log rather than `/var/crash`, which
the layout reserves for ring-3 reports (`docs/decisions/kernel-debugging.md`, "A
panic keeps its log in RAM at a fixed address, and logd files it").
`tools/tests/sweep/panic_store_test.py` proves it in QEMU with a cold-restart
positive control.

**ON THE ASUS IT DID NOT SURVIVE, 1 panic in 1 (2026-09-25).** The panic,
the countdown and the restart all worked -- the maintainer watched it
count 10 to 0 -- and the next boot said `nothing recovered`. The
machine's FADT asks for `0x6` to port `0xCF9`, a HARD reset that resets
the memory controller, and Broadwell scrambles DRAM with a key a hard
reset can change. Three readings, each leaving a different trace, and the
probe now reports which (zeroes / other bytes / a damaged record with its
magic intact) -- built, NOT yet flashed. Next, one mechanism per flash:
the diagnostic alone; then a WARM reset from the panic path (`0xCF9 = 4`,
or the 8042 pulse) with the BIOS warm-boot flag `0x1234` at physical
`0x472`, which is what Linux's `reboot=warm` writes. To panic the laptop
on purpose its `grub.cfg` needs `faultinject` -- `/boot` is read-only, so
remount it (`umount /boot`, `mount ahci0p2 /boot`), `cp` from `/tmp`, and
restore the original afterwards.

**2026-11-15: THE WARM RESET IS BUILT AND DID NOT SAVE IT, AND THE READING
CHANGES.** `panic_reset=warm` (the default now: bus mastering off, then
`0xCF9 = 4`; the warm-boot word is not written, 0x472 being the null
guard page) restarted the ASUS after a deliberate soft
lockup, and the next boot still said `nothing recovered (other bytes ...)`.
But the diagnostic's first word is `0x9022a9b8` on EVERY ASUS boot --
after a panic, after a TCO reset, after an ordinary `reboot` and after the
update's. DRAM scrambled by a new key would differ each time; a constant
word means something in the boot path (firmware or GRUB, under CSM) writes
that range the same way every boot, and no reset type can help. In QEMU
the same kernel reads zeroes on a cold boot and recovers the record warm
(`tools/tests/sweep/lockup_test.py`), so it is the ASUS's boot path, not
the kernel's own relocation. Next: dump what is at 32 MiB on the ASUS
(the word is a cheap fingerprint to match against GRUB's and the
firmware's images), then a store address there that survives -- Linux's
ramoops takes its range from `memmap=`, chosen per machine; a
`panic_store=<addr>` boot word is that shape. CAVEAT on the measurement:
with `watchdog=40` the ASUS's TCO fired at ~20 s (`docs/reference/boot-flags.md`,
`watchdog=`), the same moment the soft lockup reaches its 20 s, so that run's
restart may have been the watchdog's hard one rather than the panic's
warm one; the constant word says the record would not have survived
either.

**2026-11-21: THE ASUS KEEPS IT, AND THE "OVERWRITTEN AT BOOT" READING
WAS WRONG.** `panic_store=survey` (built that day) stamped fourteen ranges
and, after an ordinary `reboot`, found thirteen intact -- 32 MiB among
them; only 256 MiB had changed, to a PE image's `MZ`. Then two
deliberate `#GP` panics at the default 32 MiB were both recovered and
filed (`crashlog --panics` listed them). The constant `0x9022a9b8` was
what an unwritten range holds: the store's range is reserved, and before
a panic nothing ever writes it, so every boot read the same cold-boot
pattern. What changed since the 2026-11-15 failure was not established;
that run's own caveat (the TCO's hard reset at the same 20 s as the soft
lockup) is the leading candidate.

**The panic store, planned 2026-09-02.** pstore's ramoops shape: a few
frames at a fixed physical address, left out of the allocator, holding
a signature, a checksum, the panic text and the tail of the kernel
log; the next boot verifies the checksum and writes
`/var/crash/panic-<n>.log`, and a cold boot's garbage simply fails the
check. **It only works across a WARM reset**, so the panic path must
stop halting forever: count down (Linux's `panic=N`, Windows'
automatic restart) and reset through the ACPI reset register, with a
keypress resetting at once. The maintainer's laptop had to be
power-cycled after every panic, which would have lost every record.
Not written to disk from the panic path, because a panic inside the
storage stack cannot use the thing it would write through. Firmware
that scrubs memory (ECC, a memory-test option) defeats it, so the
first boot on hardware measures rather than assumes.

When this kernel panics today it prints a message and stops. When a
ring-3 process faults, it's torn down and the reason is a line in the
log. Both are recoverable situations that currently throw away almost
everything that would explain them -- and the information isn't hard to
get, it's just never collected.

Most of the raw material already exists. `CFLAGS`/`USERLAND_CFLAGS`
carry `-g`, so every binary has real DWARF; the fault handler already
knows the faulting address and has the register state in hand; the
filesystem works. What's missing is walking the frame pointers to
produce a backtrace, a symbol table baked in so those addresses turn
into names, and somewhere to put the result that survives the reboot
that follows. A panic screen you can act on beats one you photograph.

Placed after signals because a core dump is naturally something that
happens *on the way to* killing a process -- the same path that will
deliver SIGSEGV. Worth keeping the two failure classes clearly apart in
whatever gets recorded: "the kernel faulted" is a bug, while "a process
faulted and the kernel tore it down cleanly" is the system working, and
a log that conflates them will train everyone to ignore it. Stack
overflow deserves its own detection (a guard page) for the same reason:
today it presents as an arbitrary fault somewhere unrelated, which is
exactly the confusing shape `text_scrollback`-on-the-stack already
produced once (see `docs/decisions.md`).

### In-OS documentation

SaunaOS has an unusually large amount of written reasoning for a hobby
OS, and none of it is readable *from inside the OS*. `help` lists
commands with a one-line description and that's the whole of it. A `man`
command is a small amount of work that makes everything else
discoverable without a second machine open.

Deliberately not troff. A tiny format a shell can render and a person
can hand-write is the right call for the same reason TFS2 isn't ext4 --
the goal is a working thing that's understandable end to end. The one
design point worth care: **generate the builtin pages from the same
table `help` already uses**, so a new command can't get a help line and
no page, or worse, two descriptions that disagree. The CI check in the
item list exists to enforce exactly that.

Pages get seeded onto the image at build time through
the host writer tools, the same path `/bin` already takes, so no
boot-time install step is needed.

### Observability

- [x] **Idle polling `pmon_watch.py` found: fontd reads settings ~28 times a second (a fifth fail), toywm opens privd's object ~10 a second.** Done 2026-12-01: the clock page carries two change counters (`shm_gen`, `setting_gen`, `abi/clock_abi.h`), read free through `base/uchange.h`; uchan's liveness check and server scan, toywm's generation, logd's caps, privd's and init's scans and soundd's rescan skip their by-name work while the counter is unmoved, fontd sleeps on its wakeword (`SETTING_OP_WATCH`), soundd reads `sound.conf` only while mixing, smbfsd re-reads `/etc/passwd` only when it or the seat changed. QEMU idle 889 -> 84 calls in 10 s, the ASUS 2091 -> 763 (the rest is the 1 Hz network waits and a refresh the capture's own sign-in sets off). `callbudget_test.py`'s idle budget 700 -> 80, with toywm (10) and fontd (0) budgets of their own.

- [ ] **A process-exit watch (pidfd's shape): a wakeword bumped when a named pid exits -- no caller needs it yet.** Considered with the idle-polling fix (2026-12-01) and not built: every loop that checks a peer's liveness already wakes for other reasons, so the clock page's `shm_gen` (a dead creator's names move it) answers it for free. Wanted the day a process must SLEEP until a peer dies -- Linux's pidfd in poll(), Windows' WaitForSingleObject on a process handle. Shape: `futex.c`'s watch bits (`FUTEX_WATCH_*`) with a pid, bumped from the exit path.

- [ ] **inetd, remoted, telnetd and tftpd wake once a second each while idle, on an `accept`/receive with a 1 s timeout.** The ASUS's idle capture after the polling fix (2026-12-01): ~31 `Accept` each from inetd and remoted, ~11 `Read`/`UDP receive` from telnetd and tftpd, per 10 s -- the largest share left. Each is a blocking wait that times out to check something else; a wait with no deadline (or one on the wakeword) ends it.

- [ ] **soundd still wakes every 20 ms with the card released -- no calls now, but it could sleep on its beacon's word.** Its idle pass is free since 2026-12-01 (`rescan()` gated on `uchange_shm()`, `gains_poll()` only while mixing), but `sys_sleep_ms(20)` still runs 50 times a second. A client's first write could bump the beacon's word as uchan's does.

- [ ] **A telnet sign-in (or `pmon` starting) sets off one full toywm settings refresh, ~300 calls -- which watch fires is not known.** On the ASUS (2026-12-01) every toywm call in a 20 s `pmon -p 25 -t 20` landed in its first second: a `Setting count`/`Setting info` per setting and a `Query changed` per settings declaration file and `.desktop` entry -- `wm_watch_poll()`'s worker refresh. Nothing wrote a setting (`pmon -c settings` saw none), so a watched topic moved; which one is not established.

- [ ] **A hand edit of a ring-3 setting's file reaches fontd and logd only at the next settings change -- both wait on the generation.** fontd polled four settings every 250 ms until 2026-12-01; it now sleeps until the generation moves (`SETTING_OP_WATCH`), and logd re-reads `storage.log.max`/`keep` only when it moved. `display.scale` in `desktop.conf` is the one a person is likeliest to edit by hand. Writing through the settings library (System Settings, `usetting_set()`) moves it with `SETTING_OP_TOUCH`; an editor writing the file does not. dconf has the same edge (`dconf update`).

Every debugging tool this project has is either a print statement or an
external debugger. `dmesg` is genuinely good, the `debug` flags are
genuinely useful, and GDB works -- but there's no way to ask the running
system what it's *doing*, only to have anticipated the question in
advance and left a `klog_write()` there.

Four pieces, roughly independent:

- **Panic backtraces.** `CFLAGS` already carries `-g`, so the kernel
  binary has real DWARF. A panic that prints `kernel_main ->
  fs_write -> persist_record` instead of a bare RIP would have saved time
  on more than one bug in this repo's history.
- **A `/proc`-style tree.** Read-only introspection exposed through the
  VFS, so `cat /proc/meminfo` works with no new syscall surface. This
  gets much easier after Real mount points (it's a filesystem backend that
  synthesizes its contents).
- **A sampling profiler.** The timer interrupt already fires 100x/second
  and already has a stack to look at.
- **Counters.** Cache hits, DMA retries, allocation failures -- the
  things currently inferable only by turning on a debug flag and reading
  a wall of text.


## Programming on the machine

The full plan is `docs/design/cc-design.md`; this section records only what
decides its scope, so the roadmap item above is readable without opening
it.

**It is NOT self-hosting**, and the out-of-scope note below still stands
unchanged. The goal is `cc hello.c -o hello` (and `c++`) on the machine's own
console, for ordinary `/bin`-shaped programs against tolibc -- not
rebuilding `kernel.bin`.

**The one measurement that picks among the SMALL compilers**: there is
no `as`, no `ld` and no `make` in `/bin`. Most small C compilers emit
assembly text and shell out to an assembler and a linker, so adopting
one of those is three projects rather than one; TCC writes ELF itself.
**GCC with binutils was chosen over TCC** (2026-11-04) because only
GCC gives C++; it brings its own `as` and `ld`, at about twice the work,
a fetched tarball and libstdc++'s demands on tolibc -- the comparison is
`docs/design/cc-design.md`'s "Two paths", the reason `docs/decisions/build.md`.

**The one measurement that rules self-hosting out**: this tree compiles
with `-mcmodel=kernel`, `-mstack-protector-guard=global`,
`-ftls-model=local-exec`, `-mno-direct-extern-access` and
`-fno-tree-loop-distribute-patterns`. No small compiler implements any
of them, so "SaunaOS builds SaunaOS" means porting GCC and Make.

**What is already favourable, measured**: `kernel/proc/elf.c` loads
`ET_EXEC` only, which is exactly what such a compiler emits; tolibc
already has `qsort`, `strtod`, `mmap` and a real assembly
`setjmp`/`longjmp`; `errno` is a function call rather than a `__thread`
variable, so a compiled program needs no TLS; and vendoring at this
scale is routine (mbedtls 203,755 lines against 566 of glue).

**The trap worth knowing before stage 0**: tolibc's POSIX layer is
`static inline` IN THE HEADERS over raw `sys_*` calls -- `lseek`,
`getcwd` and `isatty` have no out-of-line definition and appear in no
archive. An include root staged without `userland/libs/rt/sys.h` does not
compile, and the failure looks like a broken compiler rather than a
broken SDK.

---

### A debugger for ring-3 programs -- `ptrace`'s job, or the kdebug stub's protocol aimed at one pid, gdbserver's shape

`docs/design/kdebug-design.md` keeps user-space debugging out of the kernel
stub and says it belongs with signals and `strace`. On Linux it is
`ptrace(2)` -- attach, stop, read and write memory and registers,
single-step -- and `gdbserver` speaks GDB's remote protocol on top of
it, so the debugger itself can run on another machine. NT does the same
job with debug objects and `DbgUi`.

The kernel stub already speaks the remote protocol and presents
processes as threads. The shape that reuses most: a ring-3 server that
attaches to one pid through a small `ptrace`-shaped syscall set and
speaks the same protocol over TCP or a serial port, so host GDB with the
program's DWARF debugs it. This matters once `/bin/cc` builds programs
on the machine.


## Kernel test harness


## Benchmark suite

**Items, in full.**

- [ ] **Frame time for a full desktop repaint, and for a damage-only one.** A tool that drags a window along a fixed path under KVM (or on the ASUS over `remote.py`) and compares `gui compositor`'s stage times to a baseline stored with the machine description. A REPORT, never a gate: TCG timings mean nothing, and KVM's vary with the host's load.
- [ ] Separate the two questions a benchmark answers -- throughput (MB/s) and latency (worst-case single operation) -- since a desktop cares about the second and `stress` only reports the first


## Fuzzing & property-based testing

*Placed right after the test harness and benchmark suite: it's the third
leg of the same stool, and every milestone below it is easier to trust
once this exists.*


## Crash reporting & postmortem debugging

*After signals, because SIGSEGV delivery is what a core dump hangs off.*

**Items, in full.**

- [x] ~~Stack-overflow detection via a guard page, reported as such rather than as a mystery fault~~ -- done as Memory protection hardening's guard page item; `uaddr_is_stack_guard()` is what names it, and `tools/tests/sweep/faulttest_run.py` asserts the report


## In-OS documentation

*No hard prerequisites; placed by the shell cluster because that's what
it serves. Small, and it makes everything above it discoverable.*


## Convention drift: rules that live only in prose

### A compact capability table in README, since `check_docs.py` checks structure and its claims drift

The README's known-gaps paragraph said no TLS, no fork and no TCP
reassembly on 2026-09-11 while the tree had all three, and the doc
check passed because it verifies links, pages and indexes, never a
claim. A short table of what is BUILT, each row naming the convention
or decision entry that carries it, is the shape that stays true:
history goes to `docs/decisions/`, and the same split applies to long
source comments.

An audit on 2026-09-03 looked for places where two ways of doing one
thing coexist in live, non-test code, such that a new session could
pick either. The finding that organises the rest: every rule with a
checker behind it (`check_widget_ops.py`'s hit-rule, `check_initcalls.py`,
`check_drivers.py`, the syscall table) had converged completely, and
every rule stated only in prose had not. Counts below are snapshots
from that day, kept so the direction of travel can be measured later.

**Kernel**

- `fs_read()` vs `fs_read_into()`. CLAUDE.md and `fs.h` both prefer the
  latter in kernel context. Live `fs_read()`: `kernel/lib/keyboard_layout.c`,
  `kernel/lib/tz.c`, `kernel/proc/scheduler.c` (two sites),
  `kernel/proc/elf_run.c`, `kernel/shell/shell.c`, `kernel/shell/shell_fs.c`.
  Live `fs_read_into()`: `kernel/drivers/font_face.c`,
  `kernel/lib/etc_config_file.c`. The scheduler and ELF runner are the
  two that parse in a context where a ring-3 syscall can preempt them.
- `etc_config_get()` vs `etc_config_load()` + `etc_config_buf_get()`.
  The per-key form re-reads the whole file per key; 42 kernel callers
  use it and none use the load form (only `userland/` does).
  `kernel/lib/mouse_config.c` reads one file four times.
- `k_strcpy()` vs `k_strlcpy()`, 161 vs 21. `string.h` declares the
  unbounded one with no comment and gives the bounded one the "chosen
  deliberately" paragraph. No doc names a rule; decide one first.
- `*_printf` vs `write` + `write_dec`/`write_hex` chains. `klog_printf`
  415 vs 31 chain sites (`tfs3.c` 14, `ata.c` 10); `vga_printf` 41 vs 82
  chains, 59 of them in `kernel/shell/shell_sys.c`. `kfmt.h` shows the chain
  as what it replaced and nothing marks it retired.
- Validate-then-copy vs copy-and-check. `vmm.h` says the copy helpers
  subsume `vmm_validate_user_range()` wherever something is copied. 23
  validator sites remain, most followed by a copy whose result is
  discarded; 26 copy calls ignore their return under a "validated
  above" comment (`sys_syscalls.c`, `win_syscalls.c`, `fs_syscalls.c`).
- The legacy loader `elf_run_from_fs()` (blocking, no scheduler slot,
  refuses `PT_INTERP`) has one caller left, the `[sched]` KTEST that
  runs it beside a scheduled process; `run` and a bare name both spawn
  now. Retiring it means giving that KTEST another way to hold a
  no-slot process.

**Userland**

- Menu bar routing. Terminal and Files use `uui_menubar_ops` through
  the router. Notepad and Mines hand-route and declare no `.widgets`,
  which is legitimate. Image Viewer and Player hand-route AND declare
  `.widgets`, the combination CLAUDE.md forbids. `check_key_routing.py`
  exempts menubar, so it cannot catch this; a new app copying either
  inherits it.
- `.layout` vs `.widgets` in `uapp_desc`. `.layout` measures and draws,
  `.widgets` alone builds the router. Four apps set both; six set
  `.widgets` only; Calculator sets `.layout` only and gets input through
  the legacy `uui_button_group`. A layout-only app draws widgets that
  cannot be clicked, silently. `uapp.h` documents each field and not
  the pairing.
- `uapp_log_layout()` vs hand-written layout logs. Two apps (Disk Mark,
  Font Demo) use the helper; seven hand-roll about sixty lines
  (`apps/apps/files/fm_view.c`, `player.c`, `imgview.c`, `mines.c`, `notepad.c`,
  `terminal.c`, `uidemo.c`). The helper walks only `.widgets`, so it
  cannot serve a layout-only app or non-widget geometry, which is why
  the hand-rolled side keeps winning. Fix the helper first.
- `ugfx_draw_string()` vs `_clipped()`, 36 vs 65. Two fixed-box sites
  still unclipped: the WM's file picker, since deleted (truncated a row label
  by character count, then draws it unclipped) and
  `userland/apps/system/toywm/wm_tray.c`. The same tray file sizes an item's hit box
  as `k_strlen() * ugfx_char_w()`, the multiplication CLAUDE.md's
  "measure, never multiply" rule forbids; `confirm_dialog.c` carries a
  comment warning against exactly that. The other ~50 multiplications
  in the tree are minimum-width reservations and are fine.
- `ulog()`/`ulogf()` vs a local wrapper over `sys_eprint()`: 125 vs two
  holdouts, `notepad.c`'s `emit` and `uidemo.c`'s `logline`.

**Tools and docs**

- `--qmp-port` (default 4445) vs `--instance`. 51 tools take only the
  port; 8 take `--instance` and derive port and socket from
  `port_guard.find_free_instance()`. `port_guard` fires at launch, and
  a port-only tool does not launch, so it connects to whoever holds
  4445 and the clash surfaces minutes later as a `BrokenPipeError` in
  some other tool.
- Raw screendump byte-compare vs `stable_pixels()`: ~24 tools vs 8.
  `QMPSession.screenshot()` only sleeps a fixed 0.3 s. Documented as
  the top flake cause; nothing checks it.
- `enter_gui()` vs `send_text("gui")` plus a sleep: 48 importers vs
  three hand-rolled with three different sleeps (`damage_sweep.py`
  2.0 s, `kvm_soak.py` 2.5 s, `serial_capture.py` 4 s). The hand-rolled
  path skips the already-up check (queued keys leak into the first
  client window) and never turns on `desktop.layout_log`.
- `vm.started_ok(out)` vs `"ready" in out`: 10 vs 2 (`fat32_test.py`,
  `kvm_soak.py`). The substring matches `vm: already running`, which is
  the bug the helper was written to kill.
- `launch_qemu_cmd()` vs a hand-built argv: 12 vs 7 (`ahci_test.py`,
  `partition_test.py`, `poweroff_test.py`, `virtio_boot_test.py`,
  `multidisk_test.py` twice, `net_test.py`). None of the seven reach
  `iso_guard` or `port_guard`. `docs/guides/testing.md` says not to hand-roll
  in one place and partly blesses it for own-image tools in another;
  resolve the doc before the tools.
- Sparse `cp` vs `shutil.copyfile`: `qemu_matrix.py` copies `disk.img`
  with `shutil.copyfile` twice, and `fs_switch_test.py` uses
  `--reflink=auto` without `--sparse=always`. `gui_regress.py`'s comment
  records `damage_hunt.py` already losing this once.
- `Milestone N` in prose. `check_milestones_are_named` rejects numbered
  headings in the two roadmap files only. About 50 numbered references
  survive: `docs/decisions.md` (16), `kernel.md` (13),
  `storage.md` (8), `docs/reference/filesystem-layout.md` (6), `docs/guides/testing.md`.
  Either extend the check to prose across `docs/` or convert them
  through the legend at the end of this file.

**Checked and not split**, so nobody re-audits them: widget `hit`
booleans (rule 5 of `check_widget_ops.py`), `INITCALL`, `DRIVER_DECLARE`,
the syscall table, `-1` vs `-errno` handler returns, the
slider/scale/spinbox split, `sys_*` vs libc names (a clean
per-directory boundary, `base/tosh.c` and `services/ntpd/ntpd.c` the only mixes),
`gui move` vs `hover_frames()` (the five raw `gui move` sites all
deliberately want the one-iteration semantics), `gui_flow.py`'s pixel
constants, the single `run` target, and the single version source.
