# Roadmap details: Unfiled

Long-form blocks whose title names no open roadmap item or section: the old
`Layer N` introductions from before the roadmap was ordered by phase, and bug
write-ups and ideas from before [bugs.md](../bugs.md) was one line an entry.
Records, kept whole; a block that becomes an item's long form moves to the file
for that item's group. [roadmap-details.md](../roadmap-details.md) is the index
over this folder.

### A DEVICE SWITCH MID-STREAM LEAVES THE NEW CARD ALMOST NOTHING TO PLAY

`python3 tools/tests/sweep/usb_audio_test.py`, phase 4: `/tests/tone` plays two
seconds, `config set audio_device ac97` lands 1.2 s in, and the AC97's
wav recording should hold the rest. `activate()` restarts the new card
at ring offset 0 (`hw_pos = 0`), so it first plays the chunks the old
card already consumed -- zeroed, so silence -- and only reaches the
unplayed audio after up to a ring (341 ms), by which time the app has
finished and stopped the stream. Starting the new card at the old one's
position is the obvious fix and not tried.

### `animation_test`'s "glide pacing: the app's maximized frame is not held back by the glide" fails on a slow guest

On the Xeon runner (`local_info.txt`, `ssh xeon`), from the mirror
`gui_remote.py` keeps there, after any `--remote` run:

    ssh xeon 'cd saunaos-runner && python3 tools/runners/gui_regress.py --remote none \
        -k anim --disk ../saunaos-runner-work/fresh.img -j 1'

`glide pacing: the app's maximized frame is not held back by the glide`
reports `present ms on [...] vs off [...]`: ~300 against ~180 there,
~110 against ~100 on the dev host. `maximize_ms.present` is timed inside
the WM (click to the app's present at the new size). The next step is a
trace of the glide's frames against the app's run time on that guest.

# Detail moved out of the roadmap (2026-08-18)

The roadmap became one line per item, ordered by what has to be built
first. Everything it used to carry inline is below, under the same
milestone headings -- the reasoning, the measurements, the
reproductions, and any item whose full text did not fit on one line.


## Layer 2 -- Core kernel services (syscalls, processes, IPC)

The contract userland is written against. Changing it later means
changing every program that uses it, which is why these come before
anything that would.

**Items, in full.**

- [ ] A real spinlock primitive, plus an audit of everything currently assuming single-threaded: `tfs.c`'s static scratch buffers, `heap_core.c`'s free list, `vga.c`'s cursor state


## Layer 3 -- Storage

The filesystem is real and journalled already; what is left is
durability and structure -- integrity checking, snapshots, mount points
-- none of which the layers above can add for it.


## Layer 4 -- Devices and drivers

Each of these is one file behind an existing registry (`display_driver`,
`block_device`) rather than new architecture. They are here because
everything above can be built and tested without them.


## USB audio on real hardware

What getting USB audio clean on real hardware taught, for the next
fault on this path. Facts that are still true, in the order they cost
something to learn.

**WHICH PATH A RUN EXERCISED DECIDES WHAT IT SAYS.** One device binds
differently per speed: the G6 (`041e:3256`) is UAC2 at HIGH speed
(`6 frame(s) every 125 us`, 8000 packets/s, the rate set through a Clock
Source) and UAC1 at FULL speed (1000 packets/s). The two are materially
different code -- UAC2 walks a clock entity and runs the s16->24-bit
conversion eight times as often -- so a clean full-speed run says nothing
about the high-speed one.

**THE SPEED IS DECIDED BY HOT-PLUG, NOT BY THE MACHINE.** On the ASUS the
G6 comes up at full speed when present at boot (2 boots in 3; a warm
reboot once kept high speed, so it is a rate, not a rule) and at high
speed when plugged in after boot (3 replugs in 3). `config set usb_reset
2` re-enumerates it at FULL speed, so a software port reset is not a
substitute: every high-speed test needs a hand on the cable, and every
flash drops the device back to full speed.

**MOST OF THE CRACKLE THROUGH PASSTHROUGH IS THE EMULATOR'S.** Through
`vm.py --usb-host` at high speed: 0.35-0.45 clicks/s on the loopback rig
after the buffer fix, 35/s before it. On bare metal at high speed the
maintainer's words were "almost gone" -- a little crackling mostly at the
start and very small dropouts after it -- on three playbacks, so one
earlier "clean" run was never enough to say clean.

**ELIMINATED, each separately**: the source file; the MP3 decoder
(`usnd_hostcheck.py` matches ffmpeg to 1/32768); the 44.1->48 resampler;
the decoder's CPU cost; the clock source (both selector pins, 15 and 16,
crackle alike and play in the same wall-clock time); and priming from an
unwritten ring (the `start` line's map shows the mixer had written it).

**TWO FAULTS THAT WERE OURS AND ARE FIXED.** The second-playback fault
(stale completions counted as the new stream's) and soundd committing
silence ahead of a client that had not filled its ring (a 21-128 ms hole
inside 7 playbacks in 8 on the emulated AC97). `docs/decisions/drivers.md`
has both. The first was confirmed at high speed on 2026-09-23: `5 stale
group(s) drained` at every restart, `0 refused` at close. The AC97 capture once cited as proof that "the whole chain
above the driver is spotless" measured a first playback, which is the one
case where the second fault does not occur.

**THE DRY RUNS WERE SCHEDULING, AND ARE FIXED** (2026-09-23): a wake
of a better-level process now preempts, the preempted process resumes
first, and `snddrv` runs at -10 (docs/decisions/kernel-scheduling.md, "A wake
preempts only from a better level, and the preempted process resumes
first"). 0 dry and clean by ear at both speeds, against 161-227 dry at
`--prio 0` under the same disturbance.

**HOW TO MEASURE ONE OF THESE.** Run `snddrv` in the foreground of a
long-lived `remote.py exec` (tosh has no `2>`, and `spawn` loses stderr)
and read three lines: `usbaudio: stop` (dry count and when), the
kernel's `isoch ep ... closing` (underruns, refused), and soundd's
`released the card` (its longest gap between passes, and chunks a client
left empty). A half-second DROPOUT with 0 dry is soundd starved; a
crackle with dry events is the driver. **YOUR OWN PROBES ARE LOAD**: a
`remote.py` session spawns a tosh, and three in a row made a driver at
the default level run dry every 40 ms. That is the disturbance the A/B
above used on purpose, and it read as "crackle throughout" before
anyone noticed it lined up with the harness.

**UNDER DISK I/O, THE GAP IS ONE SYSCALL** (2026-09-23): MP3 through the
ring-3 driver at its default -10, `diskbench --size N` started 10 s in.
The driver's `longest wait` matched `stalls`' single `unlink` to the
millisecond, 60 ms at 256 MiB and 109 ms at 512 MiB, and nothing else
in the benchmark left a gap. 85% of it was TRIM, one command per freed
run (313 at 512 MiB); batched, the same deletes take 12.6 and 21.7 ms
and the driver's longest wait 19 and 24 ms. The script is the three lines above plus
`stalls track on`/`stalls reset` before and `stalls` after. In 2 runs
of 6 soundd also reported chunks aplay had left empty; that one is a
client starved, not the driver.


## Layer 5 -- System services and policy

The first layer that is POLICY rather than mechanism, and the first that
needs processes to outlive the thing that started them.


## Layer 6 -- Userland runtime

What a ring-3 program can assume exists. Every item above the GUI layer
that wants an allocator, a FILE, or a shared library is waiting on this
one.


## The shell is dash, and the list above was re-measured against it

**Decided 2026-09-12.** `fork()` landed on 2026-09-11, which removed the
one stated reason the analysis above rejected `dash` -- so the choice was
re-opened and `dash` won: BSD-licensed (no GPL into an MIT tree, unlike
the Doom precedent), no Kconfig or applet framework to vendor around,
and it IS the Almquist shell that BusyBox's `ash` was re-synced from.
Debian and Ubuntu ship it as `/bin/sh`; Alpine ships BusyBox ash.

**The requirement list was then re-measured against dash's own source
rather than inherited from the ash estimate, and three of its entries
were wrong:**

- **`sigsetjmp` is not used.** dash's exception mechanism is plain
  `setjmp`/`longjmp` over a `struct jmploc`, which `<setjmp.h>` already
  has.
- **`glob`/`fnmatch` are not needed.** Both are `#ifdef HAVE_GLOB` /
  `HAVE_FNMATCH` in `expand.c`, with dash's own pattern matching as the
  fallback. Configure them off.
- **`INTOFF`/`INTON` are NOT built on `sigprocmask`.** They are a
  software counter (`suppressint++`, `error.h`), in BusyBox ash as well
  -- the signal handler records `intpending` and `INTON` acts on it. The
  attribution above is wrong.

**What `sigprocmask`/`sigsuspend` are actually for** is the race-free
wait in `jobs.c`'s `waitproc()`: block everything, re-check the job
table, then `sigsuspend(&oldmask)` -- which is the textbook pattern and
the reason the pair cannot be a mask swap around a `pause()`. BUILT
2026-09-12.

Also missing from the original list: `getrlimit`/`setrlimit` (the
`ulimit` builtin) and `getpwnam` (`~user` expansion only -- bare `~`
uses `$HOME`). And `stat` is wanted by the `test` builtin
(`bltin/test.c`, which uses `struct stat64` throughout), not by command
hashing.

**Line editing is the one thing dash does not bring.** Debian builds it
without libedit, so interactively it has no arrow keys and no history --
a downgrade from `tosh`. The port therefore wires `kernel/lib/
klineedit.c` into dash's read-a-line seam, which is what CLAUDE.md's
"THERE IS ONE LINE EDITOR AND IT IS COMPILED TWICE" already requires and
means the keys do not change with the shell.


## The port is vendored, and two more of its requirements were wrong

**Measured 2026-09-13**, against `userland/third_party/dash/upstream/` (v0.5.13.5,
vendored that day) rather than against the entry above, which had
inherited both items from the ash estimate without checking them.

**`SIGTTOU` does not need to exist as a signal -- only as a NUMBER.**
dash names it in exactly two places, `jobs.c`'s `setjobctl()` and its
`forkchild()`, and both are `setsignal(SIGTTOU)`, which under `mflag`
resolves to `SIG_IGN` (`trap.c`'s switch on `signo`). It installs no
handler for it, never sends it, and never waits on it: a shell ignores
`SIGTTOU` so that its own `tcsetpgrp()` cannot stop it, which is the
opposite of wanting it delivered. So the requirement is a `#define` in
`abi/signal_abi.h` and nothing else -- `SIGNAL_VALID()` is a RANGE
check, so `sigaction()` already accepts any number up to 31, and a
signal with no sender never reaches its default action.

That also settles the apparent conflict with `signal_abi.h`'s "THERE IS
NO SIGTTOU, and that is a decision rather than an omission". The
decision is about DELIVERY -- no `TOSTOP`, so no sender -- and it
survives intact. Defining the number contradicts none of it.

**`SIGQUIT` needs to be IGNORABLE, not catchable.** dash's uses are
`setsignal(SIGQUIT)` (S_IGN when interactive), `ignoresig(SIGQUIT)` for
a background job, and `signal(SIGQUIT, SIG_IGN)` in `redir.c`. Catching
it is only ever a user's `trap ... QUIT`. Today `SIGNAL_UNIGNORABLE()`
covers `SIGQUIT`, so `sigaction()` answers `-EPERM` -- and the
interesting part is what dash does with that: nothing. `ignoresig()`
does not check `signal()`'s return and records `S_IGN` in its own
`sigmode` table regardless, so the shell would BELIEVE it had ignored a
signal it had not. That is a silent divergence rather than a failure to
build, which is the argument for fixing it rather than living with it.

`signal_abi.h` ends that entry with "Revisit if a program ever has a
real reason to catch it." dash is close to being it, and asks for less:
it wants to IGNORE `SIGQUIT`, never to catch it. Dropping it from
`SIGNAL_UNIGNORABLE()` would surrender the second escape hatch that
entry is defending; permitting `SIG_IGN` while still refusing a handler
would not, and is the narrower change to weigh when this is built.

**And the licence premise was half wrong.** "BSD-licensed, no GPL into
an MIT tree" is true of dash's shell and not of its build:
`src/mksignames.c` is GPL-2-or-later, taken from GNU Bash, and dash's
own `COPYING` says so -- *"This file is not directly linked with dash.
However, its output is."* It is the generator for the signal-name table
`kill -l` and `trap` print. SaunaOS needs its own anyway, because the
table has to name OUR signal numbers, so the fix and the necessity are
the same work; `LICENSE` and the port's `README.md` disclose the file
until it lands.


## The gap is compiled now, not listed -- and TFS3 grows a mode field

**Measured 2026-09-13 by `tools/tests/sweep/dash_gap.py`**, which runs dash's six
build-time generators and then compiles all 32 sources against tolibc.
The list above had been DERIVED twice and was wrong in both directions
both times; this replaces it with what the compiler actually refuses,
and re-measures itself as tolibc grows.

**All six generators already run clean** (`mktokens`, `mkbuiltins`,
`mkinit`, `mknodes`, `mksyntax`, `mksignames`, plus a `cpp` pass over
`builtins.def.in`) against a hand-written `config.h`. That half of the
port costs nothing but a Makefile rule.

**`-nostdinc` is the finding that outranks the rest.** `USERLAND_CFLAGS`
carries `-ffreestanding`, which does NOT stop `#include <sys/ioctl.h>`
finding `/usr/include`. Measured without it, 17 of 32 sources appeared
to compile and two tolibc "bugs" appeared that were glibc's declarations
colliding with tolibc's. With it, 31 of 32 failed on missing headers.
Every port built here needs the flag, and the absence of it is a trap
with no symptom until the target behaves differently from the host.

**What the roadmap over-scoped**: `getrlimit`, `getpwnam`, `sysconf`,
`times`, `fnmatch` and `glob` are all `AC_CHECK_FUNCS` probes with a
dash fallback behind them. None is a requirement. **What it missed**:
ten headers, `SIGPIPE`, `NSIG`, `uid_t`/`gid_t`, `DT_LNK`, three errno
constants, `stpncpy`, `alloca`, `htonl`, and eight wide-character
functions. It also attributed `stat` to the `test` builtin alone, when
`exec.c`'s PATH search, `cd.c`'s CDPATH, `main.c`'s profile read and
`var.c` all call it.

**One item is not a build gap at all.** `pipe_write()` returns 0 when a
pipe has no readers (`kernel/proc/pipe.c`) -- no `-EPIPE`, no `SIGPIPE`.

**The consequence was first written up here as a hang, and that was
wrong.** `sys_write()` breaks out of its short-write loop on a zero
return (`userland/libs/rt/sys.c`), so nothing blocks and the kernel never
spins. What actually happens is worse to diagnose and easier to miss: a
write to a dead pipe reports ZERO BYTES WRITTEN, which is exactly what a
legitimate short write reports, so a producer cannot tell the two apart.
POSIX raises `SIGPIPE`, or fails with `-EPIPE` where it is ignored,
precisely so the producer can stop; here it keeps offering the same
bytes and burns a core. That is still the one entry in this section that
is a kernel behaviour change rather than a header.

**`struct stat` REPORTS REAL FIELDS, AND TFS3 GREW A MODE. Decided and
BUILT 2026-09-13.**

**No format revision was needed, which was the surprise.** The inode's
checksum has always covered bytes 0..87 AND 92..127, and every version
wrote 92..127 as zero -- so a mode at offset 92 is an extension rather
than a new version: an older kernel still validates the checksum because
it already folds those bytes in, and reads mode 0, which it answers with
its own default. `T3_VERSION_MIN` is untouched and no disk needs
migrating.

**THE SEEDER-ONLY EXEC BIT WAS A REGRESSION, FOUND ON HARDWARE.**
The original default was 0644 for files, and the exec bit came only from
`tools/build/tfs3_writer.py` -- so a file written through the KERNEL got 0644.
On the laptop, whose filesystem is populated by `remote.py sync` rather
than by the seeder, that meant `/bin/cat` was 0644 and **dash could not
run a single external command**: its exec path stats a candidate and
refuses one with no execute bit (EACCES). `tosh` was unaffected because
it never checks. QEMU never showed it, since there the seeder sets
`/bin` to 0755.

Fixed 2026-09-13 two ways at once: `SYS_CHMOD` so a mode can CHANGE at
all, and a default of **0755 for everything**. A single-user system with
no login has nobody to withhold execute from, and the alternative -- a
default under which half a machine's binaries are unrunnable depending
on how they arrived -- is the "wrong answer is worse than an absent one"
failure the field was added to avoid. The seeder still marks data files
0644 where it knows better.

**The original note, kept because the reasoning was right and the
conclusion was not:** the exec bit could only come from the seeder,
because there was no `chmod`. `tools/build/tfs3_writer.py` marks `/bin` and `/tests` 0755 and
everything else 0644 -- named directories rather than guessed from
content, since "does this look like an ELF" is not a question a seeder
should ask. Without that, `test -x /bin/ls` would answer NO, which is a
wrong answer rather than an absent one and worse than having no mode.

**`ramfs` and FAT32 report a default rather than zero**, and do not
claim `FS_CAP_MODE`. FAT32 does honour its READ-ONLY attribute, because
it genuinely has one -- the same shape Linux's vfat driver takes with
`fmask`/`dmask`. `sys/stat.h` refuses to have `stat()` at all,
on the grounds that "a struct of invented zeroes lets ported code
compile and then take wrong branches on `st_mode`". The objection is
right about zeroes and wrong about invention: Linux's FAT driver
synthesizes `st_uid`/`st_gid`/`st_mode` from `fmask`/`dmask` mount
options and NTFS-3g does the same, because a CONSISTENT documented
value is usable and a zero is not.

Most of the struct is not invented here anyway. TFS3's inode already
carries `type`, `links`, `size`, `created` and `modified`, so
`st_mode`'s type bits, `st_nlink`, `st_size`, `st_mtime`, `st_ctime`
and `st_ino` are all REAL. Only the permission bits and `st_uid`/
`st_gid` would be made up.

So rather than synthesize them mount-wide, **TFS3 grows a mode field**.
The inode has 36 spare checksum-covered bytes at offsets 92..127, so
real permission bits fit without breaking the format. That buys an
honest `test -x` -- which is the one `test` operator a synthesized
0755 would answer wrongly for every file on the disk, exactly as it
does on a Linux FAT mount. The costs are a format revision, the write
path, and `tools/build/tfs3_writer.py` having to match; `st_uid`/`st_gid`
stay 0, which is not invention but a fact about a single-user system.


## Layer 7 -- The GUI

Sits highest deliberately: the desktop is a ring-3 process now, so
everything here is an ordinary program's problem rather than the
kernel's.


## Layer 8 -- Tooling, observability and docs

Cross-cutting, and cheap relative to what they save. They are listed
last because they gate nothing -- not because they matter least; this
repo's test tooling has repeatedly been what turned a mystery into a
measurement.

**Items, in full.**

- [ ] Real RING-3 filesystem API surface (list/stat/create/delete/ seek -- the KERNEL-side fs API grew stat-with-ino, hardlinks and capability queries at TFS3: an inode layer, but the syscall surface is still `SYS_OPEN`/`SYS_READ`/`SYS_CLOSE` sequential-read-only; no `SYS_SEEK`/lseek-equivalent exists at all)

- [x] ~~Control panel with pluggable applets~~ -- done, see the commit that added it (icon-grid chooser + drill-in, with Date & Time and System Info applets)


## Known issues and papercuts (unscheduled)

### The desktop died once at 1.15 s while a `/bin` program ran through the legacy loader -- cause unestablished

Seen exactly once, in a `tools/tests/sweep/init_test.py` run on 2026-08-18: init
logged `toywm (pid 2) exited with code -1 after 1150 ms` at t=1.57 s and
restarted it correctly. Nothing in the test had killed it. The tool's
first actions after boot include `config get system.default_target`,
which runs `/bin/config` through `elf_run.c`'s LEGACY loader while the
desktop is a live scheduled process -- and that combination is a known
hazard with an existing roadmap item (`g_next_kernel_rsp` reentrancy: a
legacy `run` inherits a client's RSP0 and can overwrite its saved
trapframe).

**That is a suspicion, not a diagnosis, and the difference matters.**
What was actually established: six fresh boots with no serial commands
showed zero spontaneous exits, and a deliberate `config get` against a
live desktop did not reproduce it once. So the rate is at most low and
the mechanism is unconfirmed.

Why it is worth writing down anyway: init starting the desktop makes
this class of interaction the DEFAULT rather than something you had to
set up. Until 2026-11-09 every `python3 tools/lib/vm.py exec "<some /bin program>"` ran
the legacy loader alongside a live desktop. If the reentrancy item is
ever picked up, this is the observation to try to reproduce first.

To hunt it: `python3 tools/runners/flake_hunt.py` has no init entry, so loop
`init_test.py` directly and grep for a `toywm ... exited` line that no
`kill` explains. The check that catches it is scoped to the kill now, so
a spurious exit no longer makes the restart check pass for the wrong
reason -- but it does not fail either, so grep rather than trusting the
exit code.

Since 2026-11-09 no `/bin` program runs through the legacy loader (`run` spawns), so the suspected interaction can no longer arise outside one KTEST; the cause is still unestablished.

### `sum` on the bare-metal laptop disagrees with zlib's crc32 on a 5 MB file

Measured 2026-09-02 on the bare-metal laptop. `sum /tmp/version.txt` (10
bytes) printed the same crc32 as `zlib.crc32` on the host; `sum
/boot/boot/kernel.bin` and `sum /tmp/k.bin` (the same 5,034,216-byte
file on FAT32 and on TFS3) both printed 788600261 against the host's
434594168 -- the same wrong number twice, so deterministic. The bytes
are NOT the problem: `remote.py get` pulled the file back and `cmp`
found zero differing bytes. So either `/bin/sum`'s crc32 streaming
past the first read buffer or the stdio read path is wrong for a large
file. `tools/hostchecks/hash_hostcheck.py` is the oracle to reproduce it against;
a positive control is a file just over one read buffer. Until fixed,
`remote.py sync` re-sends every large file on every run (42 files on
2026-09-02), and a flashed kernel is verified by `get` and a host-side
compare rather than by `sum`.

### `tools/tests/gate/ktest_run.py` reports the debug console never came up

Symptom: either `ktest_run: FAIL -- the serial debug console never came
up` or a bare `ConnectionResetError: [Errno 104] Connection reset by
peer` from the socket read. The run measures NOTHING either way, and
passes on re-run.

**Measured 5 boots in 9 on 2026-08-18**, against the previous commit
with that session's work stashed: 5 connection resets, 4 clean passes,
zero assertion failures. So it was not the desktop starting at boot and
not the guest being slower -- it was the harness or the QEMU serial
socket.

**Measured again 2026-08-20: 0 in 29** (9 runs, then 20 more on a
`make clean-disk` image), zero errors. Nothing in between targeted it.
A true rate of 5-in-9 would produce 29 clean runs about once in ten
billion, so the rate genuinely changed; 29 clean runs bound it below
roughly 10% at 95% confidence, which is not the same as zero. **The
cause was never established**, so this stays here rather than being
deleted. One contributing cause WAS found and fixed on the way (init
used to be spawned before `debug_console_init()`, so the desktop was
loading its font, cursor theme and nine desktop entries off the disk
while the console was still coming up); on the current evidence that may
have been more of the story than it looked at the time.

**What changed on 2026-08-20 is that the next occurrence will be
diagnosable in one run instead of another nine-boot measurement.** The
harness now reports the failure as facts rather than a verdict --
elapsed time, bytes received on the wire, whether QEMU is still alive
and with what exit code, the tail of QEMU's own log, and the last thing
the guest said (`tools/lib/serial_console.py`'s `diagnostics()`). A dead
socket is CAUGHT and reported rather than raised, so the
`ConnectionResetError` symptom becomes a report instead of a traceback,
and the two symptoms above stop looking like unrelated problems. The
value was demonstrated accidentally during the same session: a run
launched beside the batch failed, and instead of "the debug console
never came up" it said `Failed to get "write" lock -- Is another
process using the image [disk.img]?`.

`python3 tools/runners/flake_hunt.py ktest -n 10` is the loop for measuring any
change to it, and it scores these runs as `error` rather than `pass`.

### `heap-debug`'s use-after-free check fails about 1 run in 15

`mm_test.c`'s "a write through a freed pointer is caught by
heap_check()" intermittently reports `FAIL: heap_check() == 1` -- i.e.
the scan found no violation, so the block it deliberately damaged was no
longer a damaged free block by the time the scan ran.

**PRE-EXISTING**: reproduced 1 in 15 on the previous commit, in-guest
(`ktest heap-debug` repeated in one boot, no desktop running). Still
live on 2026-08-20 and at about that rate: it failed 2 of ~8 full
`preflight.sh` runs in one session while every standalone `ktest_run.py`
in between passed, which is what the rate predicts and is also why it
reads as a flaky GATE rather than a flaky test. Three
SIBLING tests in the same suite had a related fragility that WAS fixed --
they compared `heap_used_bytes()` against a pre-test snapshot, which any
concurrent kernel allocation breaks, and they now hold
`scheduler_preempt_disable()` across the measured section.

That fix does not extend to this one, and the reason is the interesting
part: the window here is between `kfree(b)` and `heap_check()`, and
`heap_check()` walks the WHOLE heap -- so the test is not asserting about
its own block in isolation, it is asserting that nothing else in the
system tidied that block away first. Making it robust means either
asking `heap_check()` about one address (a narrower API that does not
exist) or accepting a tolerance, and a tolerance on "did the corruption
detector fire" is worse than an occasional red.

### One `etc_config_set()` write failed on a graphical boot, and did not reproduce

Seen once, in a full `ktest_run.py` on 2026-08-18:
`FAIL: etc_config_set(SCRATCH, "colour", "amber") expected 1, got 0`, a
write to `/tmp/ktest_etc.conf` reporting failure. The two runs after it
failed `fsck`'s `r.leaked == 0` with 2 leaked blocks -- which is the
DOCUMENTED dirty-fixture cascade, not a second bug: `make iso` re-seeds
`disk.img` by sync and never reformats, so blocks leaked by one run are
still leaked for the next. `make clean-disk && make iso` cleared it.

**Not reproduced**: 12 consecutive in-guest `ktest etc_config` runs with
the desktop up were clean, and `fsck` was clean afterwards. So there is
one observation of a failed write and no mechanism.

Why it is worth recording anyway: since init starts the desktop, EVERY
ktest run now has a compositing process doing its own file I/O
concurrently, and `etc_config_set()` bumping `fs_generation()` is exactly
what makes the desktop re-read `/usr/wm/applications`. That is a legitimate
thing for an OS to support -- it is what Notepad saving a file does --
but it is newly the default during the test suite. If a write failure
recurs, this is the interaction to instrument first, and
`kernel/fs/vfs.c`'s `FS_OP()` preemption guard is where to look.


## Idea: make heap debug reachable from boot (2026-08-17)

`heap debug on` is a RUNTIME toggle, so allocations made before someone
types it are not red-zoned -- and the desktop, the WM's window table and
every driver's buffers are all allocated before that point. Catching a
corruption whose victim was allocated at boot therefore needs luck.

A `heapdebug` boot word would close that, in the same style as
`nokaslr`/`nopat`/`notsc`/`faultinject`: every allocation from the first
one gets a red zone. Not built. The cost is memory and speed on a boot
nobody asked for it, which is exactly why it would be a flag.

Raised after a corruption hunt where the runtime toggle DID find the
culprit -- so this is an improvement, not a gap that blocked anything.


## DIAGNOSED and fixed: GP fault in the heap after repeated setting changes (2026-08-17)

Kept as a worked example, because the shape recurs.

**Symptom**: switching a setting in Control Panel a few times panicked
with a General protection fault, and merely HOVERING the choice list
froze the desktop for seconds.

**Three defects, found by `heap debug on`:**

1. `cpanel`'s `on_widget()` discarded `reason`, so every routed event --
   including plain `UUI_REASON_MOTION` -- was treated as a commit.
   Hovering applied a setting per motion event.
2. `setting_set()` wrote the file and bumped `fs_generation()` even when
   the value was unchanged, and everything watching that counter does
   real work (the desktop re-reads every `.desktop` file).
3. **The actual corruption**: `fs_read()` was not re-entrant. Both
   backends free one shared staging buffer, allocate a new one, then do
   a BLOCKING read into it. The kernel context is a scheduler
   participant, so the WM was preempted mid-read; a ring-3 syscall then
   read a file, freed that buffer and allocated a 96-byte one, and the
   suspended read resumed writing `.desktop` bytes past its end.

The red-zone report named it exactly: a 96-byte block whose right
red-zone held `ame=Calc` -- the tail of `Name=Calculator`.

**The reusable part**: (1) and (2) were amplifiers, not the bug. Hundreds
of small writes SHOULD be survivable; they only weren't because a latent
kernel bug was waiting. Fixing only the UI would have hidden (3) again.
And `heap debug on` is what turned "something corrupted the heap" into a
named block in one run, after three scripted reproductions had failed.


## Where else the `block_device`/`fs_ops` layering approach fits (design, unscheduled)

A survey of where this repo's registry-and-interface pattern (one
`display_driver`, one `fs_ops` backend, one `block_device`) is missing
and would pay. **Not a commitment to build any of it** -- the standing
bar is a second REAL caller, not a plausible one, and most of these do
not clear it yet. What is worth doing now is keeping each seam SHAPED
so it can appear later without a rewrite: no `inb`/`outb` leaking
upward, no caller naming the hardware.

      **The 2026-08-17 CPU-accounting bug is evidence for this**, and it
      is the concrete argument to make when this comes up again:
      `SYS_YIELD` billed a whole tick because the code incremented a
      tick counter rather than asking a clock how much time had passed.
      An interface that answers "how much time elapsed" makes that bug
      harder to write. Its own follow-up -- billing by TSC delta per
      context switch, so sub-tick work stops reading 0% -- would be the
      second real caller.

      Two cautions. The wall clock is WALL CLOCK
      and does not belong behind the same interface; Linux keeps
      clocksource and RTC separate deliberately, and merging them here
      would be the mistake this entry is meant to prevent. And
      `cpuinfo.h` already warns that a lazy calibration deadlocks inside
      a syscall -- calibration ORDERING is the hard part, not the
      interface.


## ~~Poweroff on the bare-metal laptop restarted the machine instead of stopping it~~

FIXED 2026-08-31, confirmed on the machine that showed it -- both from
`reboot --poweroff` at the shell and from the desktop's Start menu, which
was the reported repro. Kept because the shape is worth remembering.

**The symptom.** Selecting Shutdown rebooted the laptop, repeatedly.
Linux Mint shut the same machine down, so the hardware reached S5 fine.

**Two defects were fixed together, and the GPE one is what bit** --
measured with `nogpe`, which skips the GPE disable and keeps the
`PM1_STS` clear: with it the machine reboots, without it the machine
stops. Neither defect was reachable by any test here, because a QEMU
guest has no pending wake event to come back up on:

1. Nothing cleared `PM1_STS` before the `SLP_EN` write --
   `PM1a_EVT_BLK` was never parsed, only `PM1a_CNT_BLK`.
2. Nothing cleared the GPE blocks, which were never parsed either. The
   laptop's `GPE0_BLK` is 32 bytes: **128 general purpose events**, among
   them its lid, its embedded controller and USB. **The enables must be
   put BACK after the clear** -- the first version masked them all and
   left them masked, and the machine then took two presses of the power
   button to start again, because one of those events IS the power
   button.

Either one leaves the machine entering S5 with a wake pending, which is
a machine that comes straight back up. Linux clears both in
`acpi_hw_legacy_sleep()` / `acpi_hw_disable_all_gpes()`. **The second is
the one this machine needed**; the first is kept because the spec
requires it and it costs two `outw`s. See `docs/decisions.md`.

**What the machine reported**, with `acpidebug` on the GRUB line:
`S5 type 7 to PM1a 0x1804`, `ACPI mode ON` (so the SMI handover at port
0xb2 works, and the legacy-mode-traps-to-SMI theory was wrong),
`pm1_sts 0x1800`, `gpe0 0x1880/32`.

**The two flags this left behind**, both in `docs/reference/boot-flags.md`:
`acpidebug` prints the plan on screen and pauses, because a machine that
reboots takes the log with it and a live image has no disk to keep one
on; `nogpe` skips the GPE disable, which is the one-boot A/B that tells
the two fixes apart.

**A third defect found in the same path** and not this bug: the poweroff
ladder fell through to `outw(0x604, 0x2000)` whenever ACPI declined for
any reason. On QEMU 0x604 is its own FADT's `PM1a_CNT`, which is why it
looked harmless; on real hardware it is a live chipset port being
written a sleep type the firmware never named.


## `tools/tests/sweep/virtio_boot_test.py` and `tools/tests/sweep/ahci_test.py` each fail ONE check every run

Measured 2026-09-02 with `tools/dev/predates.py`: the commit before the BAR
size probe fails the same two checks, so neither is that change's.

- **"virtio-blk became the active block device"** looked for `block:
  virtio-blk active`; the kernel has logged `block: virtio0 active`
  since the block registry started naming devices (the partition work,
  1190cfa). FIXED 2026-09-03 in both tools: they match the device name
  (`virtio\d+`, `ahci\d*`).
- **"writing 40 MiB grows the host image"** measures 10 MiB of growth
  and wants 40. Cause not established: the write-back cache, the
  seeded image's free-block pattern, or the way the tool measures the
  file could each explain it. The next check, that deleting the file
  hands blocks back through discard, passes.
- **2026-09-24: the growth check depends on the image's HISTORY.** On a
  `disk.img` that `preflight.sh`'s ktest run had just written to,
  `ahci_test.py` saw 0 MiB of growth; after `make clean-disk && make
  iso` the same build passed 19/19. And with no growth, "deleting it
  hands blocks back" passes vacuously -- it asserts the image ends near
  its baseline, which it never left.


## Under OVMF on i440fx, the PIIX IDE disk's first DMA read never completes

Repro (2026-10-29, QEMU on the HP Z1 G8 dev host, OVMF from Arch's
edk2-ovmf): a copy of `disk.img` that carries `EFI/BOOT/BOOTX64.EFI`,
booted alone as `qemu-system-x86_64 -m 2048 <tools/build/ovmf.py --qemu-args
vars.fd> -drive file=copy.img,format=raw,if=ide -vga qxl` (no
`-machine`, so i440fx). GRUB's EFI build loads the kernel from the disk
-- so OVMF itself reads it fine -- and then `ata.c`'s first READ DMA
(LBA 0, 1 sector) times out three times, the partition scan sees no table
and the root falls to ramfs.

What was looked at, with `-trace 'bmdma_*' -trace ide_dma_cb -trace
pci_cfg_write`: SaunaOS's PCI scan rewrites the IDE's command register to
0x7 (I/O, memory, bus master); the PRD is at 0xf72000 and reads back
`0x00f73000 0x80000200` (one 512-byte entry, EOT); the bus-master start
is written and `ide_dma_cb` runs once for 1 sector -- then no completion
callback, and the active bit is gone at the next read with no interrupt
bit. `info mtree` shows the IDE's bus-master alias enabled. Not tried: a
QEMU or OVMF other than the host's, and whether PIO reads work there
(there is no boot-time switch to force PIO).


## `damage_sweep.py` reports one violation on `start-menu dismiss`

Measured 2026-09-02 on 540dd6e5 and again with the rounded-corner
change applied: the same report both times, so it is not the corners.
Dismissing the Start menu changes a 64x14 box at (4,702) -- the Start
button's own face, the taskbar's hover/pressed state going back to
rest -- outside a damage rect that covers only the menu. The button's
state change needs its own `wm_damage_rect()`; not fixed because it
was found at the end of a long session, and recorded so the next sweep
does not report it as new.


## TFS3: A FAILED TRANSACTION CAN LEAVE LIVE REFERENCES TO FREED BLOCKS

**The mechanism.** `txn_commit()` (`kernel/fs/tfs3.c:1257`) writes the
journal, marks it committed, and then writes the targets. If a target
write fails it returns 0 -- but the journal is already COMMITTED, so
the next mount replays it. `do_write()` (`:1680`) reads that 0 as "the
write failed" and rolls its allocations back, freeing the blocks the
committed transaction is about to point an inode at. Replay then
installs an inode referencing freed blocks, which may by then have been
handed to something else.

Two smaller edges in the same place. A second transaction can overwrite
an outstanding journal before it is replayed. And a FAILED replay
(`:1305`) does not stop `init()` from mounting the volume writable,
so a filesystem whose recovery did not work is used as if it had.

**What the fix has to distinguish** is "failed BEFORE the commit point"
from "committed, needs recovery". Before it, rolling back is right.
After it, the allocations must be preserved and the journal must not be
reused until recovery finishes -- the transaction is going to happen
whether or not this call returns success.

**Reported by inspection on 2026-09-11 and NOT reproduced.** The test
that would prove it is a fault injected at each journal phase
separately -- `kernel/include/kernel/fault_inject.h` can already fail
the next N writes -- asserting after each that a remount either replays
the whole transaction or none of it, and that `fsck` finds no block
both free and referenced. Per-phase failure tests are the highest-value
thing missing here; they would catch more than any structural cleanup
of a 3,600-line file.


## TFS3: A LARGE FILE OFFSET CAN RUN PAST THE POINTER TABLES

**The mechanism.** `map_get_or_alloc_tables()` (`kernel/fs/tfs3.c:1463`)
walks direct, then single, then double indirect, and treats EVERYTHING
past double indirect as triple indirect without checking that the index
fits the triple-indirect range. An index beyond
12 + 1024 + 1024^2 + 1024^3 blocks indexes a table out of bounds. A
larger offset again can wrap when narrowed to `uint32_t`.

**What the fix needs** is one stated maximum file size, checked on read,
on write, on truncate and against the size an inode carries off disk --
with `offset + len` evaluated so the check itself cannot overflow, and
the bounds retained inside the mapping helpers rather than only at the
callers.

**Reported by inspection on 2026-09-11 and NOT reproduced.** Note the
trap this shares with the existing truncate tests: a fixture whose data
never reaches the branch leaves a positive control green, which already
happened here when 16 KB of test data fit inside the twelve DIRECT
pointers. A test has to reach each addressing limit -- the last direct
block, the first single-indirect, the first double, the first triple and
one past the last -- rather than writing something merely large.


## TFS3: SHRINKING THEN REGROWING A FILE EXPOSES THE OLD BYTES

**The mechanism.** `tfs3_truncate()` (`kernel/fs/tfs3.c:3067`)
deliberately keeps the bytes after the new EOF in the retained final
block. Growing the file again makes them readable, which contradicts
the zero-fill the API promises for a gap.

    write "ABCDEFGH"      -> 8 bytes
    truncate to 3         -> "ABC"
    grow to 8             -> must be "ABC" + five zero bytes
                             the implementation returns "ABCDEFGH"

**The fix** is to zero the newly exposed part of an already-allocated
block, with a path for the write failing.

**Why the existing test does not catch it:** it inspects a DISTANT hole
rather than the bytes immediately after the old EOF, and a distant hole
is a block that was never allocated, which is zero-filled for a
different reason. Extend it to read at the old EOF.


## TFS3: A STEPPED APPEND CAN ERASE THE FILE'S EXISTING PREFIX

**The mechanism.** `tfs3_write_range_step()` (`kernel/fs/tfs3.c:3136`)
zeroes the whole block when `file_off >= st->node.size`. An append AT
EOF satisfies that even when the block already holds valid data, so the
prefix in that block is erased.

    write  "AAAA"                    -> 4 bytes
    append "BBBB" via the stepped API -> takes the erasing branch
                                         and loses "AAAA"

**The fix** is the check the ordinary write path already has, which
tests the block START rather than the file size. The two should share
one helper rather than carrying two spellings of the same condition.

**The test both APIs need** is a partial-block append: write a few
bytes, append a few more inside the same block, and read the whole file
back. A boundary test shared by the normal and stepped paths is worth
more than either alone, because the bug is precisely that they diverged.


## TFS3: A FAILED INDIRECT-TABLE READ IS RETURNED AS ZEROS

**The mechanism.** `block_for_index()` (`kernel/fs/tfs3.c:668`) returns
0 for a block that is not mapped AND for a pointer-table read that
failed. `read_range_impl()` (`:2479`) reads 0 as a sparse hole and
supplies zeros. An I/O error on an indirect table is therefore delivered
to the caller as a successful read of fabricated data, which is the
worst direction for a storage error to fail in.

**The fix** is three outcomes where there are two: mapped, hole, and
error. Only the first two may produce bytes.

**Reported by inspection on 2026-09-11 and NOT reproduced.** The test is
a failure injected specifically while reading an INDIRECT TABLE -- not
just any read, since a failed DATA read already reports correctly --
requiring a short read or an error rather than zeros. Sparse-file tests
around every addressing limit belong beside it.


## TFS3: the five fixes, in order

The five entries above are the findings. This is how to work through
them, recorded with them so the order and its reasoning do not have to
be reconstructed. **Each fix starts with the regression test**, shown
FAILING on the current code and then passing -- which is this repo's
standing rule and matters more than usual here, because three of the
five produce plausible-looking data rather than an error.

**Use disposable images throughout.** `tools/build/tfs3_writer.py` and
`vm.py --disk <copy>` make one per run, and a fix to the journal is
exactly the change whose failure mode is an image you cannot mount
again.

**The order, and why:** journal recovery, then bounds, then the
truncate and extension zeroing, then the stepped write, then the
read-error path. Recovery comes first because a test for any of the
others can corrupt an image if the journal is unsafe, and the bounds
come second because the later tests want to write at the addressing
limits. **Keep each fix separately reviewable, and postpone any
restructuring of the 3,600-line file until these behaviours are
covered** -- a cleanup landing first makes every one of these diffs
unreadable.

**1. Make journal failures safe.** Map the transaction lifecycle
first: staging, commit durability, the target writes, and clearing the
journal. Replace the success/failure return with explicit outcomes that
separate an ABORTED operation from a COMMITTED transaction awaiting
recovery. After the commit point, preserve the referenced allocations,
block new mutations until recovery succeeds, and never overwrite the
outstanding journal. Make replay return a status, and refuse a writable
mount when committed work cannot be recovered. Audit every allocation
rollback caller, including indirect-table updates already written
before the failure. Test a failure at every journal write and flush
boundary, each followed by a retry and a reboot, checking file
contents, namespace consistency and allocation ownership.

**2. Enforce the size and addressing limits.** Derive one maximum file
size from the direct/single/double/triple layout in 64-bit arithmetic.
Validate offsets, lengths and truncate sizes BEFORE anything is
allocated or modified, using subtraction-based comparisons so the check
cannot itself overflow. Add defensive index checks inside both mapping
helpers, and validate the size an inode carries off disk. Test the last
valid block, the first invalid one, a write crossing that boundary, and
values near `UINT64_MAX`; a rejected operation must leave the file
unchanged.

**3. Restore zero-fill after a truncation.** Add the regression first:
write `ABCDEFGH`, shrink to three, grow to eight, require `ABC` and
five zeros. Zero the stale bytes in an allocated EOF block before
publishing an extension that exposes them. Cover truncate-growth and a
write starting beyond EOF, through both the normal and stepped paths,
within a block and across one, and after a remount. A failure must
leave the original visible prefix intact.

**4. Fix the stepped append.** Reproduce `AAAA` then a stepped append of
`BBBB` first. Share the normal path's partial-block preparation with
the stepped path rather than repairing the condition twice, and
preserve existing bytes whenever the block holds data before EOF. Run
identical cases through both APIs: a small append, repeated appends, one
crossing a block boundary, and injected read and write failures.

**5. Separate a sparse hole from a read failure.** Change the block
lookup to return distinct outcomes for mapped, hole, invalid metadata
and I/O failure, and update the callers so only a genuine hole produces
zeros, propagating the rest through the existing read-result contract.
Test a failed pointer-table read at EACH indirect level, beside real
sparse holes that must still read as zeros.

**After each fix:** run the filesystem suite against TFS3 v1 and v2,
exercise both strict and batched journal modes
(`storage.sync`), and `fsck` a disposable image after a remount.

### `SYS_DEV_CLAIM` HANDS OUT A DEVICE THAT A DRIVER USES WITHOUT A PCI BINDING -- the IDE controller under `ata`, the boot VGA under the display driver.

Found 2026-09-28. The claim's gate (`dev_claim.c`) is "no ring-0 PCI
driver is bound, or the bound one has a `remove()`". Two drivers here
use a PCI device without binding it: the legacy ATA driver talks to an
IDE controller's fixed ports, and the display registry's drivers
(`bochs`, `vesafb`, `intel_display`) take the boot VGA. To the gate both
devices look free.

Repro: in `userland/libs/base/udevice.c`, delete the `d[i].can_disable = 0;`
under the `ata` adoption, rebuild, and run
`usertest_run.py -k udevice` on a default guest -- `disabling
pci:00:01.1` returns 0 instead of `-ENOTSUP`. The same claim from any
process succeeds today; SYS_DEV_MAP_BAR would then map the registers,
and a release clears bus mastering under a driver that is using it.

The fix belongs in the kernel: a driver that uses a PCI device outside
the binding should mark it (`pci_device_claim()` exists for exactly the
early-boot case), so the gate sees it held.

### `vm.py exec` right after `vm.py start` returns NO OUTPUT for its first command.

Seen 2026-09-28. `vm.py start` reports `vm: ready`, the next `vm.py
exec "<cmd>"` prints only its `--- <cmd> ---` header, and every later
exec works. Directly: 3 starts in 4 (`lsusb`, `lspci`, `devctl`). Through
`usertest_run.py` on a UBSAN+KASAN build (slow boot): its first test,
`libc_test`, 3 runs in 3, and the guest's log shows the command never
reached the shell (no `elf_run` line). A normal build's usertest run
does not show it. Cause not established -- whether `ready` is declared
before the debug console's shell is taking commands, or the first
command is consumed by something else, was not measured.


## THE LENOVO'S RTL8156B HALTED ITS BULK OUT ENDPOINT FIVE TIMES IN 10 MS UNDER SUSTAINED TRANSMIT

**Repro (2026-09-30, the Lenovo, RTL8156B at 2.5 Gb/s, kernel 7c492c58):** `speedtest -s 31122` over the USB NIC. The upload phase logged `usb: slot 5 ep 0x2 recovered from halt` five times within 10 ms at 206 s; `speedtest` then blocked in both directions, and the dev host got no ARP reply from .112. Read through the kernel debugger on the onboard r8169 (`kdebug_bridge.py` + `toy-dmesg`), then after reboot with `log -p 1`. At 544 s the adapter dropped off the bus (`link SS.Inactive`, the entry above it in docs/roadmap/bugs.md), came back as a fresh device, and worked -- the maintainer's own speedtest ran fine on that copy.

**The recovery is fixed:** `xhci_deferred_work()` used to re-post the
interrupt-IN buffer pool on any endpoint and drop the in-flight bulk
TDs unreported, so `rtl_usb.c` leaked its transmit slots. A bulk
endpoint now gets its device's CLEAR_FEATURE(ENDPOINT_HALT) and each
abandoned TD reported failed (`xhci_bulk_abandon()`; the `xhci-ring`
KTEST "a recovered bulk endpoint reports each abandoned TD failed,
once"). Not yet seen recovering on hardware.

**Open:** why the OUT endpoint halted. Candidates: the adapter itself under sustained transmit; `rtl_transmit()` calling `xhci_service()` when its ring is full (added 2026-09-30 for 64 KiB datagrams); the completion code that halted it (the log does not print it -- worth adding). The ASUS's RTL8153 has not shown it.


## `gui click`s injected back to back are lost

Boot a guest (`tools/lib/vm.py start`, TCG), enter the desktop, `gui spawn
/bin/wm/apps/mines`, then send 81 `gui click X Y` debug-console
commands at the 81 cell centres of the Beginner board without waiting
between them (the cell centres come from the client's `mines: layout
board`/`cell` lines). Every completed click logs a `mines: state dig`
(or `lost`/`won`) line; count them after 15 s. Measured 2026-10-05:
23 of 81 at `576a02d1`, 33 with the Minesweeper redesign, and 27 of 71
with `desktop.animations` off. Not yet narrowed to the debug console's
injection, the window server's queue or the client's event loop, and
not tried with real input; a positive check would replay the burst
through QMP's `input-send-event` instead of `gui click`.


## `tools/cost_audit.py`: syscalls and disk reads of fixed commands and an idle desktop, against a stored baseline, at every release

The audit below is not a one-off: anything can grow a walk or a poll
again. So the first deliverable is the TOOL, and it is repeatable by
construction -- boot a guest, `strace -c` a fixed list (every `/bin`
command with typical arguments, each daemon's first minute, a minute of
an idle desktop), and compare the counts with a baseline file in the
repo (`tools/cost_baseline.json`). DISK TRAFFIC IS COUNTED BESIDE THE
SYSCALLS -- bytes and requests that reached the device, after the disk
cache, per command and per idle minute (the per-process counters Task
Manager reads, `base/uprocio.h`, and the block layer's own) -- because a
reader that re-reads the same files every pass costs the disk too, and
the disk is shared by everything else. Its output is a report of what grew
and by how much, not a verdict: a count that rose with a feature is
re-baselined in that feature's commit, one that rose with nothing is a
finding. It runs at a release the way `qemu_matrix.py` does (the
delivery checklist gains the step when the tool exists) and on demand
from `ondemand_sweep.py`. Linux's 0-day bot, Chromium's perf bots and
Firefox's Talos are the shape: tracking against a stored baseline, not
a one-time hunt.


## The debug console's `spawn` can hang the machine while processes queue on the root mount's lock

Seen 2026-11-30 while measuring the cached-read work (KVM, four vCPUs,
`--cpu host,+invtsc`): four `spawn /tests/syscall_bench dir /var/tmp
2000 64 ...` from the debug console, each reading and writing its own
`/var/tmp` file, with `kernel.lockless_syscalls off`. The console stopped
answering. QEMU's `info registers -a` (resolved by hand against
`kernel.bin` at the boot's slide): cores 1-3 spinning in `spinlock.c`'s
`take()` on `g_bkl`; core 0 in `kmutex_lock()` and
`scheduler_wait_arm()` with the root mount's lock (`g_slots0`) in RBX
and `bin_path` -- the console's `spawn` -- in R14. The mutex read `depth
1, handed 1`, its owner changing between samples. `kmutex.c` says it of
itself: a spinner that cannot sleep "spins HOLDING THE KERNEL LOCK", and
a holder on another core needs that lock to finish. Once in three such
loads; starting the copies from one ring-3 shell (`spawn /bin/dash`)
has not hung since. Not run on HEAD.

**Again 2026-12-06 at dd7abfbe, ONE vCPU (KVM), a different load:**
eight root `fsck -r /` loops started from the debug console's `tsh`
(`trap '' HUP; while :; do fsck -r / ...; done`, each detached) -- every
pass takes the root mount's lock exclusively. With two and four loops
the console answered throughout; with eight, the `tsh` line starting the
eighth got no prompt for 60 s and the guest never answered again. Four
`info registers` samples: ring 0 throughout, RIP moving
(`0x447ebc30`-`0x448d83d2`, not resolved against the boot's slide). 1 in
1; cause NOT established -- whether it is the same hand-off as above
cannot be told without the symbols.


## A boot double-faults in kernel context just after `init` starts `firstboot`

Three GUI-suite boots on the dev host (QEMU TCG, one CPU, a fresh image
each): `emoji_picker_test` at bb99309a (2026-12-07), `sync_test` at
0cc6fd4f and `pager_test` at bad456848 (both 2026-12-09). Each tool
failed with `could not connect to QMP` because its guest had already
panicked; the kernel log is beside it in the run's `--logs` folder
(`<tool>.klog`). The boot is ordinary up to `init: started firstboot as
pid 27` (and `screentrial` started in two, failed to start in one), then
six warnings, the same call sites in all three once the boot's slide is
taken off:

    kmutex: <mm lock> taken from atomic context (preempt 0, pid 0) at mm_lock (kernel/mm/mmap.c), from mmap_fault_try()
    kmutex: g_slots0 (the root mount) ... at mount_lock (kernel/fs/mount.c), from drain_readers()/lock_slot()
    kmutex: <mm lock> ... at region_of(), from fault_locked() (kernel/mm/mmap.c)
    kmutex: g_ata_lock ... at read_sectors() (kernel/drivers/ata.c)
    kmutex: g_slots0 ... at mount_io_end() (kernel/fs/mount.c)
    kmutex: <mm lock> ... at fault_locked() (kernel/mm/mmap.c)

then `PANIC: Double fault`, `RIP=0x0`, `RSP=0x0`, kernel context, pid 0.
So a page fault on a file-backed mapping is serviced with no process
current (pid 0 -- between processes, or in the idle path), it sleeps in
the disk wait, and the CPU comes back to a context with no stack.
Resolve the warning addresses with `addr2line -f -i -e build/kernel.bin
<address - slide>` (the slide is the boot's "kernel relocated +0x..."
line). Not reproduced on demand; the next step is a loop of fresh boots
to the desktop counting this panic, then a probe on the page fault's
entry recording `current` and the faulting address when pid is 0.


## A program that runs a shell on a pty of its own is killed by SIGHUP when it closes the master -- over telnet only

Found 2026-11-29 running `toshsubshell_test` on the ASUS: every check
passed, then the remote shell printed `killed by SIGHUP` for the test
itself. `deeppath_test`, which this change did not touch, does the same,
on the ASUS and on a QEMU guest reached through telnet (`vm.py
--hostfwd tcp::2397-:23`, `service start telnetd`, `remote.py --host
127.0.0.1 --telnet-port 2397 exec /tests/deeppath_test`) -- measured at
47af25da with the subshell work stashed, so it predates it. Run through
`vm.py exec` instead, both exit normally.

Both tests open a pty, spawn `/bin/tosh` on the slave with `PGID_NEW`,
`tcsetpgrp()` the master to it, and at the end SIGKILL the shell and
close the master. The test is in the TELNET session (no `SPAWN_SETSID`
for the shell), so the pty's session is that session too, and a master
close hangs up the pty's foreground group (`pty_close_master()`), and
`tty_of_session()` answers the FIRST terminal of a session -- either
could reach the test's own group. Neither is established; the next step
is a `dmesg` trace of which pid `pty_close_master()` and
`tty_session_leader_gone()` signal.
