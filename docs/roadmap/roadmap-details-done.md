
# Roadmap details: done

The long form of the items in [roadmap-done.md](roadmap-done.md): the
reasoning, measurements and reproductions behind work that is BUILT.
Moved here from [roadmap-details.md](roadmap-details.md), block by
block, by `tools/gen/gen_roadmap.py --write` when the item it describes
was ticked -- the newest moves at the end. A block may still be edited
here; keep its heading matching its item.

### Memory protection hardening

New milestone, lightly scoped -- added because the build surfaced the
gap itself: `make all` used to emit `ld: warning: build/kernel.bin has
a LOAD segment with RWX permissions`, and `CFLAGS` explicitly passed
`-fno-stack-protector`. Neither was a bug (nothing about them broke
correctness), but they're exactly the kind of baseline hardening a real OS
has and a hobby kernel this far along is a natural point to start closing.
Both of those are closed now; SMEP/SMAP, ASLR and the entropy source
they need are what's left:

- ~~NX bit enforcement~~ (userspace) -- done, see the commit that added it: EFER.NXE set at boot, `vmm_map_user_page()`
  now defaults to non-executable (correct for the stack/heap/
  framebuffer/window-buffer pages that were its only pre-existing
  callers), and `elf.c`'s loader reads each PT_LOAD segment's real
  `p_flags` instead of mapping everything RWX -- which only means
  anything because `userland/libs/rt/link.ld` now emits separate page-aligned
  segments per permission class instead of one merged one. Verified
  with exactly the deliberate "jump into a data page" test this bullet
  originally called for (`userland/tests/nx_test.c`, `run nx_test`): the
  kernel reports a Present+User+Instruction-Fetch page fault and tears
  the process down instead of executing the injected code. The
  kernel's own identity map (`boot.asm`) was left RWX at this point --
  the W^X bullet below is where the kernel half landed.
- ~~W^X on kernel + userspace mappings~~ -- both halves done, for ELF segments and the kernel image; anonymous `SYS_MMAP` memory came later and took W|X until 2026-11-15 (the `mprotect()` item: refused everywhere now). Userspace
  came with NX above (same `vmm_map_user_page()`/`elf.c` change: a
  segment's writable bit now comes from its real `PF_W` flag too, not a
  blanket 1). The kernel half is `paging_enforce_wx()`
  (`kernel/arch/x86_64/paging.c`, called from the top of
  `kernel_main()`): every one of the identity map's 2048 2MiB PDEs gets
  its NX bit set and stays a huge page, and the single slot holding the
  read-only part of the kernel image is split to 4KiB so `.text` can be
  executable-and-read-only while `.rodata` is read-only and NX. Plus
  CR0.WP, without which ring 0 ignores the read-only bit entirely and
  half the protection is decorative. `kernel/arch/x86_64/linker.ld` supplies the four real
  PT_LOAD segments, the `ALIGN(4096)`s and the boundary symbols it
  reads. This turned out much smaller than the estimate above: the
  whole read-only part of the image fits in the FIRST 2MiB page, so it
  is one static table out of `.bss` and no allocator, and `pmm.c`
  needed no change at all. Seven KTESTs, two positive controls that
  each fire on exactly the right check, and a live `PANIC: Page fault`
  from a deliberate write to `.text` -- see `docs/decisions.md`'s
  kernel W^X entry and the commit that added it.
- ~~Stack canaries~~ -- done, see the commit that added it:
  `-fstack-protector-strong` is on for both the kernel and userland now,
  with `-mstack-protector-guard=global` (a fixed constant, not random --
  no entropy source exists yet, see `docs/decisions.md`) since there's
  no TLS/FS-base infrastructure for GCC's default guard to read. (The
  kernel's has been random since krandom; ring 3's moved to `%fs:0x28`,
  random per exec from `AT_RANDOM`, on 2026-11-19.) A
  canary violation is caught and reported, not silently corrupting the
  stack -- verified for real with a deliberate userland self-test
  (`run stack_smash_test`), not just "the kernel still boots".
- ~~Kernel ASLR~~ -- done, all three stages; see the milestone list
  above for what landed and what the scoping got wrong. Was written up
  here as the lowest priority of the four, on the grounds that its real
  value depends on an attacker model this toy OS does not have -- which
  is still true, and the mechanism is worth having anyway. The entropy
  source it was blocked on arrived first, and the base still cannot use
  it (`krandom_init()` spins on a PIT that has not started this early),
  so the base has its own RDSEED/RDRAND/TSC path.

### TFS3 correctness: the five findings

Five defects found by reading `kernel/fs/tfs3.c` on 2026-09-11, none
of them reproduced at the time. They are unrelated bugs that happen to
share a file, so each is its own fix with its own regression test --
and each test was seen to go red against the unfixed code before the
fix was believed, since three of the five are the kind a fixture can
miss entirely.

**The order, and why.** Two of them are deterministic and need no
fault injection (the stepped append, the truncate tail), so they go
first and cost a KTEST each. The addressing limit is deterministic too
but its test has to REACH the limit rather than merely use a
large-sounding size -- the trap the truncate tests already fell into.
The remaining two are error paths reachable only through
`kernel/include/kernel/fault_inject.h`, and the journal one is last
because it touches every `txn_commit()` caller and the mount path.

**What each one was.**

- **The stepped append** (`tfs3_write_range_step()`). It asked whether
  the WRITE began past end-of-file, which an append always does, and
  zeroed the whole block on the strength of it -- so `AAAA` followed by
  an appended `BBBB` through the stepped API lost `AAAA`. The blocking
  path had asked the right question (does the BLOCK begin past EOF?)
  since the same bug was fixed there; the two ask
  `block_has_live_bytes()` now, which is the point -- one copy of the
  test cannot drift from the other. Fixed 2026-09-12.

- **The truncate tail** (`tfs3_truncate()`). A shrink kept the final
  partial block's bytes on disk, and the comment above it argued that
  nothing could observe them. A regrow can: the block still exists and
  the bytes are inside the new size. So can an ordinary write landing
  past the new EOF, which read-modify-writes that same block. The
  shrink zeroes the retained tail now, before the size commit, as
  ext4 does in `ext4_block_truncate_page()`. The existing truncate test
  could not see it -- it grows to a DISTANT offset and samples a hole
  no block was ever allocated for, while the bytes at risk are the ones
  immediately after the old EOF. Fixed 2026-09-12.

- **The addressing limit** (`map_get_or_alloc_tables()`,
  `block_for_index()`). Every index past double-indirect took the
  triple-indirect branch whether or not it FIT, so one block past the
  last addressable one indexed a 4096-byte table at slot 1024 -- four
  bytes off the end -- and a large enough offset wrapped when narrowed
  to the uint32_t block index. There is one stated maximum now,
  `T3_MAX_FILE_SIZE` (12 direct + 1024 + 1024^2 + 1024^3 blocks, ~4
  TB), checked at every door: `do_write()`, the stepped write's
  `begin()`, `tfs3_truncate()`, both mapping helpers, and
  `read_inode()` -- a corrupt inode's recorded size must not be able to
  drive the walk either. `t3_range_fits()` never evaluates
  `offset + len`, since at these magnitudes the addition is what
  overflows. The test asserts BOTH halves, because a limit set one too
  low passes the refusal half on its own: the last addressable block
  round-trips (four blocks of allocation at a ~4 TB offset, so it costs
  the volume nothing) and the next one is refused. Fixed 2026-09-12.

- **The failed indirect-table read** (`block_for_index()`). It
  answered 0 for a hole and for a pointer-table read that FAILED, and
  `read_range_impl()` reads 0 as a hole and supplies zeros -- so an I/O
  error on an indirect table reached the caller as a successful read of
  fabricated data. Three outcomes now: the block comes back through an
  out parameter (0 = hole) and the return value is whether the walk
  could be completed at all. A zero table pointer has to be tested
  before `rcache_get()`, which answers NULL to both. Ten call sites;
  the directory walks already stopped on either, so only the read path
  changes behaviour. **Aiming the test cost two attempts**, and the
  first one is the lesson: an injected read failure lands on the inode
  read unless the stepped reader is used (it reads the inode in
  `begin()`), and a verifying read before the armed step WARMS the
  pointer-table cache -- so the failure hit the data read instead, a
  short read the unfixed code also produced, and the positive control
  passed. The verification goes after the armed step now. Which read
  failed is settled by the control rather than by argument: only a
  table read can make the unfixed build report DONE. Fixed 2026-09-12.

- **The journal's commit point** (`txn_commit()`). It answered 0 for a
  failure before the commit point and for one after it, and every
  caller rolled back. Past the commit point the journal is durable and
  WILL be replayed, so the operation's blocks are live even though the
  operation failed -- freeing them hands a replayed inode pointers to
  space something else can take, and a later transaction can overwrite
  the outstanding journal before it is replayed. `txn_commit_raw()`
  has three outcomes now and `txn_commit()` consumes the third in ONE
  place, so none of the sixteen call sites changed and none of them
  can forget: past the commit point it cancels the allocation log
  (a caller's own `alog_rollback()` then frees nothing) and takes the
  volume read-only. A failed REPLAY at mount does the same. That is
  jbd2 plus `errors=remount-ro`, and for the same reason -- only the
  next mount's replay can finish the job, so nothing may reuse a block
  the journal still names. Enforcement is one gate in
  `vol_write_sectors()`; `mount_force_readonly()` is the REPORT, since
  at `init()` time there is no mount entry yet to flag. Fixed
  2026-09-12.

  **Testing it needed a second volume and a new injector.** A commit
  issues two barriers with the commit point between them, so a plain
  countdown always hits the first -- `fault_fail_block_flushes(skip,
  count)` is the skip that reaches the second. And the outcome is a
  read-only volume, which on the ROOT would fail every test after it:
  the post-commit KTEST skips unless a second TFS3 mount exists, and
  `tools/tests/sweep/multidisk_test.py` mounts one and runs `ktest fs` there. Two
  KTESTs, one per side of the commit point, and the control that
  restores the old behaviour reddens only the post-commit one.

### UBSAN in both rings: `-fsanitize=undefined` with our own handlers

**DONE 2026-09-28.** `make UBSAN=1` builds the kernel and all of ring 3
(Doom and dash excepted) with `-fsanitize=undefined -fno-sanitize=alignment`.
The handlers are `kernel/lib/ubsan.c`, compiled into both rings as
`kfmt.c` is: a failed check logs one line per SITE and returns, with a
stack scan in the kernel and to stderr in ring 3. `tools/tests/sweep/sanitize_run.py`
builds a scratch copy of the tree and reads a desktop boot, the kernel
suite and the ring-3 suite for reports. Why each of those choices is in
`docs/decisions/build.md`, "UBSAN is opt-in, logs and carries on, and is
run from a scratch copy".

Its first run found a real kernel out-of-bounds write (the /lib image
cache's check-then-sleep race), a test fake storing through NULL, and
signed left shifts in `fixed.h` and `geom.c`; all fixed in the same
change. What it does NOT cover: code no run reaches (the runner boots a
desktop and runs the suites, nothing more -- no network, no audio, no
USB), and the two vendored ports.

### KASAN: shadow memory over the kernel's heap, frames, stacks and globals

**DONE 2026-09-28.** `make KASAN=1` builds the kernel with GCC's
`-fsanitize=kernel-address` in Linux's generic mode: a shadow byte per 8
bytes at a fixed higher-half slot, outline checks on every load and
store, GCC's own stack redzones, globals registered by constructors,
the heap with exact bounds and a 1 MiB quarantine, and freed frames
poisoned. `tools/tests/sweep/sanitize_run.py` runs it beside UBSAN. Why each choice
is in `docs/decisions/build.md`, "KASAN is Linux's generic mode, with a
fixed shadow slot and outline checks".

Its first run found a real kernel use-after-free: a dying compositor's
page tables were freed before the window server revoked its framebuffer
grant, and the revoke then walked them. What it does not cover: ring 3
(the next item), DMA (a device writes memory no instrumentation sees),
and anything no run reaches.

### TTY / virtual terminals

The shell doesn't run *on* a terminal today -- it **is** the terminal. It
reads `keyboard_getchar()` directly and writes through `vga_write()`, and
the GUI Terminal app gets in on that by swapping the output sink
(`vga_set_sink()`, see `docs/decisions.md`). That works, and it's why
`edit`/`nano` can run in both places unchanged, but it leaves no layer
that owns the questions a terminal is supposed to answer: which process
is in the foreground, what `Ctrl+C` means, whether input is line-buffered
or raw.

This is the milestone that keeps showing up as a prerequisite elsewhere.
**The plan is `docs/design/signals-design.md`** (written 2026-08-20), which
covers signals, the foreground process and `Ctrl-C` as ONE problem for
the reason stated here.

**MOSTLY BUILT AS OF 2026-08-22, and the plan is
`docs/design/tty-design.md`.** A terminal is an OBJECT (`kernel/tty/`): an
input queue, a line discipline over it, an output sink, a `termios`, an
owner and a foreground group, with the physical console as `tty0` and a
pty per Terminal window. The INTR recognition left the keyboard driver
for `ldisc.c`, so `Ctrl-C` in a window and `Ctrl-C` on the keyboard are
one implementation -- disabling `signal_char()` reddens the checks for
both, and `Ctrl-Z` joined it later as three more lines.
Canonical mode, echo, erase/kill, `VEOF`, `termios` and the window size
all exist.

The virtual terminals on `Ctrl+Alt+F1..F4`, with scrollback per VT, and
the controlling terminal were built 2026-11-11..13 (`docs/design/tty-design.md`).
Scrolling regions (DECSTBM, with IL/DL/SU/SD/RI) and output processing
(`OPOST`/`ONLCR`/`TAB3`) were built 2026-11-11 -- `docs/design/tty-design.md`,
"Output processing and the scrolling region". The ALTERNATE SCREEN was on
this list until 2026-08-24 and is done: `ESC[?1049h/l` in
`kernel/lib/ansi.c`, saved and restored by the GUI Terminal, which is
why `less` now quits to exactly the prompt it started from. Scrollback
is deliberately NOT saved across the switch, and a consumer may ignore
the sequence -- the console does.

Signals & process control can deliver a signal, but "deliver SIGINT to the foreground
process" has no meaning without a foreground process. Shell pipes & job control's job
control (`fg`/`bg`) is the same problem wearing a different hat. Doing
those first means inventing a partial answer twice.

That scoping said: a line discipline the shell reads through instead of
touching the keyboard driver; a per-terminal foreground process; then
virtual terminals as the payoff, "since once a terminal is a *thing*
rather than the only thing, having four of them on `Ctrl+Alt+F1..F4` is
mostly bookkeeping". It ended with "the GUI Terminal and the physical
console should end up as two clients of the same layer, which is a good
test that the abstraction is real."

**They did, and it was the right test** -- it is what found the two
things the design doc got wrong (a pty must be claimed by its first
READER, not its opener; and an emulator needs a non-blocking read,
because it cannot block on its window or on its child). One prediction
in that paragraph was wrong in a useful way: `klineedit.c` was NOT
"moved behind the discipline". Canonical mode was written beside it, and
every shell turns it off -- which is what `readline` does on Linux, and
is recorded at length in `docs/design/tty-design.md` as a cost that was chosen
rather than overlooked.

**Needs:** Signals & process control -- a terminal without signals cannot deliver
Ctrl-C, which is most of what makes it a terminal.

**Items, in full.**

- [ ] A line discipline (line editing, echo control) separate from the shell's own input loop. **Partly built ahead of this milestone**: `kernel/lib/klineedit.c` is a real, shared line editor (readline keymap, kill ring, undo) that the physical shell and the GUI Terminal both drive, so "two clients of the same editing layer" already holds. What's still missing is the *discipline* half -- it's a library each front end calls, not something they read through, and it has no echo control or raw/cooked distinction. see the git history.

- [x] ~~`Ctrl+C`/`Ctrl+D`/`Ctrl+Z` as terminal signals, not keystrokes an app happens to notice.~~ DONE: INTR and SUSP signal the foreground group from `ldisc.c`, and `Ctrl+D` is `VEOF` -- as on every Unix it is NOT a signal: a canonical read ends, and on an empty line the reader gets 0 (2026-11-11: the roadmap line saying it was still owed was wrong). The *encoding* groundwork is done -- the keyboard driver emits Ctrl+letter as control codes (and a terminal gets Alt as an ESC prefix from `tty_input()`), so these keys now reach an app at all (they didn't before); today `Ctrl+C` abandons the input line and `Ctrl+D` on an empty line is recognised but has nothing to exit to.

### Signals & process control

**STAGES 0-2 ARE BUILT (2026-08-22): signals, process groups, and
`Ctrl-C` on the physical console.** `docs/design/signals-design.md` is the
authority on what landed and where it differs from what was planned;
this section is kept for the reasoning that led there, and the
paragraphs below are marked where the outcome contradicts them --
because two of them do, and one was wrong in a way worth recording.

What is LEFT: user-space handlers (a signal frame on the user stack and
a `sigreturn` to unwind it), `SIGSEGV` actually raised by the fault
handler rather than the process being torn down directly, `SIGCHLD`
actually sent on a child exit, and `Ctrl-C` in the GUI Terminal -- which
reads keys as window events, so it owns no console and has no foreground
group.

The original scoping, as written before any of it existed:

- Basic signal delivery -- a `kill(pid, sig)`-equivalent syscall that
  interrupts a running ring-3 process; needs a per-process pending-signal
  flag `scheduler_tick()` can check.
- Default dispositions -- at minimum "terminate" (the common case) and
  "ignore," without requiring a process to install a handler first.
- A `kill`/`ps`-style shell command -- list running processes
  (`scheduler.c`'s `procs[]` table has this info already, just not
  exposed) and send them a signal.
- Exit-status visible to a waiting parent -- largely closed already:
  `scheduler_on_exit()` records the code and holds the slot as a
  SCHED_ZOMBIE until `scheduler_poll()` reaps it (Async I/O to the desktop phase 4b).
  What is missing is a ring-3-visible `wait()`, not the bookkeeping.

**Ctrl-C specifically, because it is the feature people actually miss,
and because this file used to overstate what it needs.**

The long-standing claim was that SIGINT needs TTY / virtual terminals's TTY layer,
on the reasoning that "deliver SIGINT to the foreground process" is
meaningless without a foreground process. That is true for the PHYSICAL
shell, and it is true for job control (`fg`/`bg`). It is NOT true once
the terminal is a ring-3 process that spawns its own children
(The GUI in ring 3): such a terminal knows its child's pid because it asked
for it, so "the foreground process" is the terminal's own state and
needs no kernel concept at all.

What Ctrl-C actually requires, then:

- A `kill`-equivalent syscall and a per-process pending-signal flag the
  scheduler checks. This is the only new kernel mechanism.
- A TERMINATE default disposition applied at a safe point -- the next
  tick or a syscall return, never mid-handler -- and routed through the
  same teardown a normal exit uses, so the parent still gets a reaped
  result rather than a pid that disappears.
- An exit status a shell can distinguish from a clean exit, so it can
  say "Interrupted".
- Nothing in the keyboard driver: Ctrl already arrives as a control
  code (`keyboard.h`), so a ring-3 terminal receives `^C` today and
  simply has nowhere to send it.

Userspace signal handlers are a separate, larger item and must not gate
this: terminate-by-default is the behaviour nearly every program wants
from Ctrl-C, and shipping that first is what makes the shell usable.

**WHAT THE BUILD ACTUALLY FOUND, against the four bullets above.** The
last bullet is the one that was wrong, and the third understated what
was needed:

- **"Nothing in the keyboard driver" is false, and had to be.** It is
  true that a ring-3 terminal spawning its own children knows its
  child's pid -- but the PHYSICAL shell is not that terminal. `/bin/tosh`
  blocks in `read(0)` while its job runs, so a `^C` byte typed at that
  moment is delivered to whichever process happens to read next, which
  is the shell, after the job it was meant to interrupt has finished.
  The key has to be recognised where it ARRIVES. `keyboard.c` does, and
  `kernel/include/kernel/tty.h` records that this belongs to a line discipline once one
  exists.
- **"The foreground process is the terminal's own state" is true and
  insufficient.** A pipeline is several processes, so the unit has to be
  a GROUP -- otherwise `cat big | grep x | less` loses one stage to a
  Ctrl-C and hangs on the rest. Groups turned out to be an int per
  process and a field compare, which is smaller than this section
  assumed a kernel concept would be.
- **"A per-process pending-signal flag the scheduler checks" needed TWO
  check points, not one.** The end of a trap alone makes death a race
  against the process reaching `exit()` first, and losing that race is
  permanent. See `docs/decisions.md`.
- **The exit status a shell can distinguish is `128 + the signal`**, the
  convention every Unix shell prints -- so a Ctrl-C'd program exits 130.
  The shell prints its own `^C`, because with a job running the line
  editor never sees the key.

The last bullet's premise still stands where it was aimed: user-space
handlers did NOT gate any of this.

**Items, in full.**

- [ ] **Ctrl-C interrupting a running program**, the way it works in a Linux shell. Broken out because it is the signal feature people actually miss, and because the prerequisite chain turns out to be SHORTER than this file assumed -- see the Details entry below. The requirements, smallest first: - [ ] `SYS_KILL(pid, sig)` -- a ring-3 process can signal another. Needs a per-process pending-signal field on `struct sched_process`, which `scheduler_tick()` checks. - [ ] A default disposition of TERMINATE, applied at a safe point (the next tick or syscall return, never mid-handler), which must tear the process down through the SAME path a normal exit takes -- zombie + exit code -- so the parent's `scheduler_poll()`/wait sees a result rather than a vanished pid. - [ ] A distinguishable exit status, so a shell can print "Interrupted" rather than reporting a clean exit. - [ ] The foreground concept. **This does NOT need the TTY milestone's full TTY layer** once the terminal is a ring-3 process that spawns its own children (The GUI in ring 3): the terminal knows its own child's pid, so "the foreground process" is the terminal's own state. A kernel TTY is needed for the PHYSICAL shell's Ctrl-C, and for job control (`fg`/`bg`, Shell pipes & job control) -- not for this. - [ ] Nothing in the keyboard driver. Ctrl already reaches apps as a control code (0x03), see `keyboard.h`'s "Ctrl and Alt" note -- a ring-3 terminal receives `^C` as an ordinary key event today and simply has nothing to do with it yet. - [ ] Userspace handlers (a `signal()`-style trampoline that returns through the kernel) are explicitly NOT required for Ctrl-C and should not gate it -- terminate-by-default is the whole behaviour most programs want.

### A lockup detector: a CPU that stops scheduling, and a task stuck in an uninterruptible wait

Linux runs two separate checks. `softlockup` has a per-CPU timer notice
that the CPU's watchdog thread has not run for ~20 s -- something is
spinning in the kernel with preemption off; the NMI `hardlockup` variant
catches the same with interrupts off, off a perf counter. `hung_task`
walks the task list every 120 s for a task in `TASK_UNINTERRUPTIBLE`
whose switch count has not moved, and prints its stack.

Both failure shapes are written into this repo's rules already: a
kmutex or mount lock taken with the preemption guard raised spins
forever behind a sleeping holder, and a disk wait that never completes
parks its caller for good. Today either is found by a person noticing
the machine stopped. The cheap half is `hung_task`'s: a periodic scan
of the process table from the timer path, logging a pid, its wait
channel and a backtrace once per stuck task. The softlockup half needs a
timer interrupt that still arrives while the CPU spins, which the LAPIC
timer does unless interrupts are off; the NMI half is later and wants
the performance-counter setup nothing here has yet.

**BUILT 2026-11-15** (`kernel/include/kernel/lockup.h`), all three halves: soft from
the tick (20 s in the kernel, no switch, work waiting), hard from a
cycle-counter NMI (10 s with no interrupt taken; architectural perfmon
v2 -- real hardware and KVM, not TCG), hung tasks from a 5 s scan (a park
on a lock or disk for `hung_task=` s, logged once with its stack). Soft
and hard panic by default (`lockup=`), hung tasks never do
(`docs/decisions.md`). Proven by `tools/tests/sweep/lockup_test.py` on
TCG and KVM with a positive control; on the ASUS the hung-task report
and the NMI's arming are measured, a soft lockup's report is not (its
restart beat the TCO at `watchdog=40`).

### An AML interpreter, so SaunaOS can run the firmware's own methods (`_PTS`, battery, thermal, lid) -- uACPI

Put on the roadmap 2026-10-09 (not scheduled). Firmware describes its
own housekeeping as small programs -- AML Methods in the DSDT -- that an
ACPI operating system runs at the right moments: `_PTS` ("prepare to
sleep") before a power-off, `_WAK` after a resume, and the Methods
behind battery state, thermal zones and the lid. **Linux and Windows run
them because they include a full interpreter** (ACPICA, ~100,000 lines;
the NT AML engine). **SaunaOS deliberately does not**: it reads the
namespace and decodes constants (`docs/design/aml-design.md` stages 0-2) and
stops before executing anything -- stage 4 there, the 60,000-line
project of an operand stack, control flow, mutexes and OperationRegion
handlers for memory, I/O, PCI and the embedded controller.

**What it costs today, and how it is worked around.** On the ASUS
UX305FA, `_PTS` tells the embedded controller the coming sleep state;
skipped, the machine needed two presses of the power button to start
after a SaunaOS shutdown. The fix (b8913e60) lets the firmware do its own
tidy-up instead: when it left ACPI mode off, SaunaOS powers off through
its legacy path, which takes the firmware's own preparation. That is the
right substitute while nothing runs `_PTS`, and it is why this item
is not urgent.

**What changed the answer (2026-11-10).** The power button needs ACPI
mode, and on the ASUS a session spent in ACPI mode needs two presses to
start again even with S5 written the legacy way -- likely its embedded
controller, whose events are `_Qxx` Methods (`docs/decisions.md`). So
such a machine stays in legacy mode with no button, and the maintainer
picked VENDORING uACPI over writing stage 4 or carrying ACPICA. The plan
is `docs/design/aml-design.md`'s stage 4; the ASUS starting on one press with
its power button armed is the acceptance test.

**Stage 4a BUILT 2026-11-28**: uACPI 7.0.0 vendored
(`kernel/third_party/uacpi/`), loaded by the `kacpid` thread behind
`acpi=uacpi`, off by default -- clean on QEMU's i440fx, q35 and OVMF,
the power button still armed, the kernel suite `uacpi` running it on
every `make test`; on the ASUS 4339 nodes in 43 ms. **Stage 4b BUILT
2026-11-28**: the embedded controller served (`uacpi_ec.c`) -- on the
ASUS `acpi=uacpi` now enters ACPI mode, and the lid and brightness keys
arrive as `_Qxx` events. **Stage 4c BUILT 2026-11-28** (36792c5a):
power-off runs `_PTS(5)` and uACPI's S5, the power button is uACPI's
fixed event; the ASUS starts on one press -- but so it did with `_PTS`
skipped and without the interpreter, so the old two-press start did not
reproduce (`docs/design/aml-design.md`). The ASUS runs `acpi=uacpi` daily; next
is flipping the default after a few clean days, then 4d (both DONE
2026-11-29). **Stage 4e's
batteries, AC adapter and lid BUILT 2026-11-28** (0f22e301, 7a33df65):
kernel facts (`QUERY_POWER`), a clean shutdown at 3% on battery, the
tray item and Battery page, the lid's action (`desktop.lid`). On the ASUS
the adapter and lid read right but the battery answers its default
package -- its EC's battery-type byte reads 0xFF, cause not established
(a dead pack is the first suspect). Thermal zones and `_PRW` built the
same day (`uacpi_thermal.c`, `uacpi_wake.c`; `docs/design/aml-design.md`, 4e).

### `acpi=uacpi` the default, after a few clean days on the ASUS

Put on the roadmap 2026-11-28, once stages 4a-4c and 4e were built, to
wait on several days of the ASUS's kept boot logs showing no GPE storm,
EC timeout or failed power-off. **DONE 2026-11-29 after one day**: the
maintainer chose to flip now and fix what turns up. `acpi=noaml` turns
the interpreter off (the old SCI button, the byte-scan S5, the EC-legacy
exception); `acpi=uacpi` is redundant and ignored. Checked on QEMU both
ways: the default loads uACPI and powers off through `_PTS(5)`;
`acpi=noaml` logs `uacpi: acpi=noaml` and arms the SCI-only button. The
Ryzen desktop and the Lenovo had never booted the interpreter.

### Stage 4d: retire the paths uACPI replaces -- `_PRT` routing first, then the `_S5_` byte scan

The interpreter is on by default since 2026-11-29, so the hand-rolled
readers it replaces can go (`docs/design/aml-design.md`, 4d). **DONE
2026-11-29** (the maintainer's picks, `docs/decisions/drivers.md`,
"A PCI pin is attached once the namespace is up"): a driver REQUESTS
its pin (`pci_intx_request()`), a request made before kacpid has the
namespace is queued with the device polled, and kacpid attaches every
queued pin after `\_PIC(1)` from `_PRT` as uACPI evaluates it
(`kernel/acpi/uacpi_prt.c`) -- about 0.2 s after the probe on QEMU, well
before DHCP. `acpi_prt.c` and `aml.c`'s walk are deleted; with
`acpi=noaml` the BIOS's `interrupt_line` answers at once and the EC check
is the ECDT or a byte scan for its `_HID`. Once the namespace is up
the sleep types are `\_S5` as uACPI evaluates it, for every S5 path;
the `_S5_` byte scan serves only a boot with no namespace. New:
`msi=off`, which refuses MSI and keeps both APICs, so QEMU reaches the
pin path for every device. Checked on i440fx, q35, q35 `msi=off` (AHCI,
xHCI, HDA and e1000 all queued, then attached: AHCI's waits slept,
xHCI took 20 interrupts for 20 mouse moves), `nomsi` and `acpi=noaml`;
the `uacpi_prt` KTEST fails with `\_PIC(1)` skipped.

### A hardware watchdog that RESETS a hung machine

Put on the roadmap 2026-10-06 (not scheduled). The lockup detector above REPORTS a stuck
machine; this one RESETS it. Every test machine here is Intel, and the
chipset carries a TCO timer -- in the LPC bridge's I/O space on older
PCHs, behind the SMBus controller on Skylake and later, which is why
Linux reaches it through `i2c-i801` as well as `lpc_ich`. ACPI's WDAT
table describes a watchdog generically on machines that offer one. Two
things decide whether it works: the firmware may have set and LOCKED
`NO_REBOOT`, and whatever pets it must be something that stops when the
machine is wedged -- init, not a timer interrupt. With `bootcfg try`, a
trial boot that hangs then resets into the old default unattended, which
is what remote work on a laptop with no one at its keyboard wants.

**BUILT 2026-11-15** for TCO v2 (ICH9 to the 9-series PCH:
`kernel/drivers/watchdog/itco.c`, `/dev/watchdog`, fed by init).
Measured: QEMU's q35 resets at the full timeout and the next boot names
the watchdog; the ASUS (Wildcat Point-LP, `NO_REBOOT` clearable,
`TCO_LOCK` set) resets an interrupts-off hang by itself, but at the
FIRST expiry -- half the timeout -- with both status bits cleared, its
firmware's SMI handler doing the reset. Skylake and later, AMD and WDAT
are the roadmap's next line.

### Shell pipes & job control

**The milestone is BUILT** (2026-11-29), all of it in
`userland/libs/base/tosh.c`, `tosh_lex.c` and `tosh_jobs.c`: `|`
pipelines of any length, `>`/`<`/`>>`, Ctrl-C and Ctrl-Z, `jobs`/`fg`/
`bg` and `&` with `SIGTTIN`, quoting, `;`/`&&`/`||`, `$NAME` with
`export`/`unset`, globbing through libc's `glob()`, and aliases with
`~/.toshrc`. Its premise held exactly: every piece arrived after
`SYS_SPAWN`, process groups and the tty layer, and none of it needed
`fork()`.

**The one thing that did want a second copy of the shell** -- `a && b
&`, a backgrounded builtin, and `( list )` with them -- is a `fork()` of
tosh (2026-11-29); programs still spawn. `docs/conventions/shell.md`,
"tosh EXPANDS A PIPELINE JUST BEFORE IT RUNS", has the shape.

**BUILT** (2026-11-29) -- the summary is the section of the same name
above, subshells included (2026-11-29).

### Init & service supervision

The first four process milestones (TTY, `fork`/`exec`, signals, job
control) each build a mechanism. This is the milestone that uses all
four at once for something real, which is why it sits after them rather
than among them -- and using a mechanism in anger is reliably where its
gaps show up.

Scope it by what an init actually has to do rather than by what real
init systems have grown into: be process 1, start what `/etc` says to
start, adopt orphans whose parent died, restart what exits unexpectedly,
and shut down in reverse order. The restart policy needs a backoff from
the start -- a service that crashes instantly and is restarted instantly
is an infinite loop that will look like a hung machine.

The last item matters most: **one real service, not a framework with no
users.** A supervisor with nothing to supervise proves nothing, and this
project has the `k_strcasecmp` precedent for what happens to a mechanism
without a caller.

**STAGES 0-2 ARE DONE** (`docs/design/init-design.md` is the staged plan; stage
2 landed 2026-08-18). What exists: init holds pid 1 and cannot be
killed, orphans are adopted and reaped, `system.default_target` decides
what boots with `target=` on the GRUB line overriding it for one boot,
and `/etc/services.d/<name>` descriptors say what to start. The desktop
is the one real service -- it is init's child now, not the shell's, so
its clients are init's grandchildren and killing it reparents them here.
`Restart=always` restarts with a doubling backoff and gives up on a
crash loop.

The service candidate went the other way from the guess above: the
serial debug console stayed kernel-side (it is `scheduler_idle()`'s
work, and every GUI test tool arrives over it), and the DESKTOP became
the service instead -- which is better evidence, because it is a real
process with a real lifetime that a person can kill and watch come
back.

Three things that are NOT built, and the middle one is the interesting
one. Nothing ORDERS the services: they all start at once, because with
two services' worth of ordering requirements (none) a unit graph with no
edges would be a data structure pretending to be a design. Nothing shut
them down in reverse order on `reboot` -- built 2026-10-10: init stops
them, then everything else, before `SYS_POWEROFF`. And a service's output still
goes to the kernel log via stderr rather than anywhere a person would
choose -- readable with `dmesg`, which is enough for one service and
will not be for six.

**What stage 2 exposed rather than built:** the physical shell and the
desktop were competing for the keyboard the moment both were running at
once (see `docs/decisions.md`). Ring 0's blocking readers are suspended
while a compositor holds the role, which is a placeholder for real
console ownership -- the TTY milestone's per-TTY input queue with a
foreground process is the actual answer, and stage 3's console device is
the next step toward it.

**Planned in detail: [docs/design/init-design.md](../design/init-design.md)**, which
stages this together with the process tree it needs, the console device
a ring-3 shell needs, and retiring the kernel shell.

**Needs:** nothing outstanding for stage 2 (a TARGET setting); stages
0 and 1 are done. Stage 3 (a console device) is what the ring-3 shell
waits on. **Unlocks:**
the ring-3 settings daemon, a ring-3 shell, and any future name service.

*This item used to say it needed `fork`/`exec`, signals and job control.
That was checked against the code on 2026-08-18 and is wrong about the
first: `SYS_SPAWN` is already `posix_spawn()`-shaped, which is what an
init needs, and `fork()`'s real content is copy-on-write -- so it
depends on demand paging and sits BELOW this, not above it. Signals are
needed to stop a service gracefully, not to start or reap one, so they
gate the later checkboxes rather than the first three. The TTY is
genuinely needed, but only for the shell half; see the design doc's
staging.*

**Items, in full.**

- [x] ~~A real `init`: the first process, started by the kernel, parent of everything else~~ DONE 2026-08-18 (stage 1). `/bin/init` reaps orphans; it starts nothing yet -- that is the TARGET below

- [x] ~~A parent link (`ppid`) and reparenting of orphans~~ DONE 2026-08-18 (stage 0). Reparenting goes to 0 until init exists; `scheduler_reparent()` is the adoption half stage 1 uses

- [x] ~~pid 1 refuses to be killed~~ DONE 2026-08-18 (stage 1), by asking which pid init holds rather than testing `pid == 1` -- see `docs/decisions.md` for the boot where the difference matters

- [ ] A TARGET setting (`text` / `graphical`) deciding what init starts -- systemd's `multi-user.target` / `graphical.target`, SysV's runlevels 3 and 5 -- with a `target=` boot word overriding it so a desktop that faults on boot cannot cost you the machine

### Always on top, from a window's menu -- KWin's Keep Above: a layer over normal windows and under the taskbar

Put on the roadmap 2026-10-06; BUILT 2026-10-21. A stacking LAYER rather than a flag the raise
path checks: `windows[]` stays activation order (focus is still its last
toplevel) and `wm_stacking()` sorts it into layers -- normal, Always on
Top, a focused fullscreen window, popups; a dialog in its owner's. Drawing
and every "what is under the pointer" walk use the stacking; focus does
not, so a click on a window under a pinned one focuses it without
covering the pin. The window menu's ticked row, Ctrl+Super+T (PowerToys'
Win+Ctrl+T), an amber pin on the taskbar button, and WIN_STATE_ABOVE /
`uapp_set_above()` for a program; w16 maps SetWindowPos(HWND_TOPMOST) on
it. A client is not told when the user changes it -- Clock's own tick can
disagree after Ctrl+Super+T, as it would on Windows after another
program's SetWindowPos.

### Window placement, the rest -- maximized/snapped state, a save when a drag ends, a Settings switch, Forget

Size and position across runs are BUILT (`userland/apps/system/toywm/wm_geometry.c`,
`~/.config/windows.conf`, keyed on the program's path, written at close,
clamped to the screen at open; `RememberGeometry=false` in a desktop
entry opts out). Picked 2026-10-29: reopen a window maximized or snapped
as it closed, keeping its normal rect for Restore; write the placement
when a move or resize ends, so a crash keeps it; Desktop > Windows >
"Remember window size and position" (on by default); and a window-menu
"Forget saved position" that drops the app's entry, as KWin's rules do.

### A notification service: one API for an app's notice, a history, Do Not Disturb

BUILT 2026-10-29: `ui/unotify.h` (`WIN_REQ_NOTIFY`, fields in pieces,
answered with an id; `WIN_EV_NOTIFY` carries the action back), `/bin/notify`,
the toast as `crash_notice.c`'s compact card, and `wm_notify.c`'s history
behind the tray's bell with Do Not Disturb and `~/.config/notify.conf`'s
per-app On / History only / Off (Settings > Desktop > Notifications).
Open: the history is not kept across a desktop restart; the bell's card
shows the newest rows that fit rather than scrolling.

### A Quick Settings flyout -- network and volume as ONE tray target, Windows 11's grouping

BUILT 2026-10-29 (`userland/apps/system/toywm/wm_quick.c`, `tray_register_group()`).
Picked 2026-10-29 from a canvas of three shapes: Windows 11's card.
Network, volume and brightness become ONE tray button; the card has
tiles -- network, Do Not Disturb (the bell's setting), keyboard layout
(its FI tray text goes), remote desktop, the on-screen keyboard,
transparency -- whose chevron opens today's flyout as a page with a back
arrow, the volume and brightness sliders, and All settings. Drives and
the bell stay their own tray items. Each existing flyout draws into a
rect the host gives it.

### Device Manager: devices by bus with their bound driver, properties, and unbind/rebind

Chosen 2026-09-28. Windows' Device Manager lists devices by TYPE and
opens a properties sheet per device; KDE Info Center lists by bus. Every
fact it shows is already queryable -- the PCI and USB enumerations, the
driver registries (`lsdrv`), displays, sound devices, ACPI -- and the
kernel can already release and rebind a PCI device
(`pci_device_release()`/`pci_device_rebind()`). The app is the view, and
the one new capability is asking for an unbind or rebind from ring 3.

**Built 2026-09-28** (`userland/apps/system/devmgr/devmgr.c`, `/bin/devctl`, both
over `userland/libs/base/udevice.c`). No new kernel call was needed: disable is
`SYS_DEV_CLAIM` then `SYS_DEV_RELEASE` without a rebind (the USB pair for
USB), enable is the same pair with it. Layout A from the mockups -- a
tree By type / By connection beside a properties pane -- with icons added
to `uui_tree`. A device can stay disabled across a restart:
`/etc/devices.conf`, re-applied by the `devices` service before `netd`
and `soundd`. Not built: a properties sheet per device (resources, IRQ,
BARs), and ACPI/platform devices beyond PS/2 and the CPUs.

### A Network tab in Task Manager

Chosen 2026-09-28: per-card throughput, address, lease and the
connection log. BUILT 2026-09-29 as Windows has it, not as a tab: Task
Manager became a navigation rail, and each card is an Ethernet device on
its Performance page, beside CPU, Memory and Disk -- throughput from
QUERY_NETDEV's counters sampled per tick, the lease from netd's
`/var/dhcp-<card>.lease`, and the log from QUERY_CONNLOG, the ring
`netlog` reads.

### A hex viewer, read-only first, for disk images, fonts and WADs on the machine itself

Chosen 2026-09-28; **built 2026-10-31** as `/bin/wm/apps/hexview`, layout
H3 from the mockup: the structure map on the left (`base/ubinmap.h`'s
decoders -- ELF, DOOM WAD, TrueType/OpenType, MBR, GPT, FAT, QOI, BMP --
in a `uui_tree`, each region's bytes tinted), the byte grid
(`ui/uui_hexview.h`) in the middle, the data inspector
(`ui/uui_byteinspect.h`, its maths `base/ubyteval.h`) on the right. The
file is read in ring 3 through `base/urange.h`'s page cache -- open, lseek,
read, never held -- so a disk image of gigabytes scrolls; Find scans it on
a worker thread. Read-only, and sandboxed: `hexview_sandbox()` reads
everywhere and writes only in the person's home (Save selection as...). Why this
shape: `docs/decisions/gui-desktop.md`, "The Hex Viewer: decoders in lib,
read-only first, a sandbox that still saves". Left: the two items below.

### An archive viewer that browses and extracts .zip and .tar

Put on the roadmap 2026-09-28 (not scheduled). **The .zip half is DONE
(2026-10-06)**, as the File Manager's `zip:` virtual folder (`fm_zip.c`,
`uzip_list()`), Explorer's compressed folders rather than a separate app;
.tar is still to do, and would be the same kind of source. Ark's shape: a listing,
then Extract to a chosen directory. Stored and deflated zip entries
decompress with `userland/libs/base/uinflate.c`; writing an archive needs a
compressor, which does not exist, and is a separate item if wanted.

DONE 2026-10-14: .tar, .tar.gz, .tgz and .gz open the same way
(`fm_archive.c` over `base/uarchive.h`), and Compress to ZIP / Compress...
write archives (decisions: "Tar opens the same way, and Compress is two
commands, not an Archive Manager").

### A Recycle Bin on the freedesktop Trash spec

DONE 2026-10-06 (`base/utrash.h`; decisions: "Delete moves to a Recycle Bin, one per volume"). As planned: a per-volume `.Trash/` holding `files/` and
`info/*.trashinfo` (original path, deletion time), so a delete is a
rename and Restore knows where it came from. `rm` stays permanent, as it
is everywhere. The File Manager's design document ruled trash out of its
first version; this is the decision to revisit.

### Confirm the xHCI BIOS handoff on the laptop it was written for

**CONFIRMED 2026-08-28**, on the machine itself (Intel `8086:9cb1`,
Wildcat Point-LP): the live ISO boots past USB bring-up and an external
Logitech wireless receiver works -- which exercises the handoff, the
composite multi-interface binding and the hardware-only bring-up paths
(port power, 64-byte contexts, scratchpad allocation) in one boot. The
bug entry is deleted per docs/roadmap/bugs.md's rule; `git log` has its history,
and `docs/decisions/drivers.md`'s handoff entry carries the reasoning.

### `pci_bar_mem_size()`, so the xHCI capability walk is bounded by the real BAR

**BUILT 2026-09-02**, at enumeration rather than on demand -- see
`docs/decisions/drivers.md`, "BAR sizes are probed at enumeration".
The reasoning below is kept as the problem statement.

`walk_xecp()` follows a device-supplied chain whose every `next` is up
to 255 DWORDs, so 64 hops can reach ~65 KB from the capability base --
past a typical 64 KiB xHCI BAR, into MMIO nothing decodes, which on real
hardware is an unclaimed cycle rather than a polite 0xFFFFFFFF.

It is bounded today by `XHCI_XECP_MAX_OFF` (a flat 64 KiB) and an
all-ones check that stops the runaway one bad read would start. Both
stand in for the fact that would settle it: **how big the BAR actually
is.** `pci_internal.h` has `pci_bar_mem_addr()` and no size.

The probe is standard and belongs to PCI, not xHCI: disable memory
decode, write all-ones to the BAR, read back, restore the value and the
decode bit; the size is the low set bit of the returned mask. Getting
the restore wrong un-maps a working device, which is why it wants one
implementation with one caller-visible answer rather than open-coding in
a driver.

**Not urgent for correctness on the machine that prompted it** -- its
capabilities all sit between +0x8000 and +0x8480, well inside any
plausible BAR, and its hang was the BIOS handoff. This is the guard
becoming real rather than heuristic.

### An AQC113 (Aquantia 10G) driver, so the desktop's r8169 can be the `kdebug=net` card

The Kaby Lake desktop (.159) has an ASUS XG-C100C V2 at `01:00.0`, read
2026-10-05 as `1d6a:94c0` "AQtion AQC113CS" -- Aquantia's A2 generation,
not the AQC107 the first XG-C100C carried -- with no driver binding it.
`kdebug=net` takes a card BEFORE any driver binds it, and the r8169
(`03:00.0`) already has a polled backend (`r8169_kdb.c`), so a driver for
the AQC113 is what lets the desktop keep its network while its r8169 is
the debugger's (`kdebug=net,...,nic=03:00.0`).

**DONE 2026-10-08: `kernel/drivers/net/aq.c`**, both generations (A1
AQC100-112, A2 AQC113-116), one queue, one vector. The premise that
Linux's `atlantic` had to be the reference was wrong on two counts:
this repository is MIT and keeps off GPL drivers (`LICENSE`, the r8169
and ure notes), and OpenBSD's `aq(4)` (`if_aq_pci.c`, ISC/BSD) has
driven A2 since 2023 -- so it was the reference, with NetBSD's
`if_aq.c` for the A1 firmware-1.x calls OpenBSD leaves out. The
firmware-run link was confirmed: the driver asks for rates in the
interface buffer and reads back the result; nothing touches the PHY.
Measured on the desktop: firmware 1.3.18 boots in about 40 ms, the
link comes up at 2.5 Gb/s about 8 s later, DHCP and ping work, MSI-X
interrupts arrive. The A1 half is untested -- no A1 card is here.

### Per-card Ethernet adapter settings (EEE, speed, flow control, moderation) in Device Manager and Settings

**DONE 2026-10-08.** `SYS_NET_LINK` and `net_device.link_caps`/
`set_link` (`kernel/drivers/net/net_link.c`), `net/unetlink.c` (the
words, applying and saving), `netctl link`, netd reapplying the file
every pass, `uui_netadapter` in Device Manager and on Settings' Network
> Adapters page. `aq` offers all four, `e1000` interrupt moderation.
Verified on the desktop's AQC113 (a 1 Gb/s cap renegotiated at 1G, EEE
on came up "in use", defaults went back to 2.5G) and by
`tools/tests/gui/netadapter_test.py` on QEMU. **Not built**: the Connection row
only reports -- editing the address (static/DHCP) or the name from the
page; `r8169`'s speeds and EEE through its PHY; jumbo frames, which the
stack's fixed 1500-byte MTU rules out.

Chosen 2026-10-08 from mockups (A + C): an "Adapter settings" section in
Device Manager and a System Settings "Network" page, both drawn by ONE
toolkit widget, `uui_netadapter` -- the shape `uui_sndformat` already has
in both apps. Each card shows only what its driver can do; `e1000` and
virtio-net show nothing. Windows keeps these knobs in Device Manager's
Advanced tab (driver-declared properties), Linux in `ethtool` and in a
NetworkManager connection's Ethernet tab.

What it needs underneath: a configuration op on `struct net_device`
(today it has only `transmit` and `poll`), capability and current-value
fields in `QUERY_NETDEV`, a way to set them from ring 3, and per-card
persistence -- a `[card]` section in `/etc/net.conf`, applied by `netd`
when the card registers, as `/etc/sound-cards.conf` is per sound card.
`aq` can do all four (EEE, a rate mask, pause frames, the moderation
registers); `r8169` could offer speeds and EEE through its PHY later.
Its default stays EEE off: with the firmware's default (on) the
desktop's AQC113 came up 2 boots in 12 receiving corrupt frames.

### Remote desktop, stage 1: a VNC server

**DONE 2026-10-08.** `/bin/remoted` (a listener plus one `remoted session
vnc PEER` per viewer), RFB 3.8/3.7/3.3, VNC Authentication over
`base/udes.c`, Raw and ZRLE at 8/16/32 bits with the 64x64-tile compare,
keys, pointer and wheel through the new `SYS_INPUT_INJECT`, settings in
`/etc/remote.conf`. `tools/tests/sweep/vnc_test.py` drives it from a client written
in Python against QEMU's screendump. The whole plan, and why input enters
the kernel's input core rather than the compositor, is
`docs/design/remote-desktop-design.md`. **Not built in stage 1**: asking at the
screen (an unknown viewer is refused until stage 2), DesktopSize, the
Cursor pseudo-encoding (the pointer is drawn into the picture), the
clipboard (ClientCutText is read and dropped), CopyRect.

### Remote desktop, stage 2: the Settings page, the corner notice that asks, the tray indicator and a trusted list

**DONE 2026-10-08** -- `userland/apps/system/settings/set_remote.c`, `KIND_REMOTE` in
`userland/apps/system/toywm/crash_notice.c`, the flyout in `remote_popup.c`,
`net/uremote.c`, `ui/uui_card.c`, `ui/uui_actionlist.c`,
`QUERY_REMOTESESS`; `tools/tests/sweep/vnc_test.py` covers the asking, the tray's
View only and Disconnect, "Always allow" and the page's switch.
**Not built**: a "last connected" line per trusted address (nothing keeps
that history past the remote log's ring), and the RDP card's fields --
it says RDP is not built yet.

Chosen 2026-10-08 from mockups: System Settings > Network > Remote
Desktop with ONE CARD PER PROTOCOL (VNC, RDP), each its own switch, port
and sign-in; "When someone connects: Ask every time / Ask unless trusted
(the default) / Always allow" and "Allow connections from" shared below
them; a Trusted viewers list (an address or subnet, a label, last seen,
Remove); the connected sessions as a shared `uui_` widget, also in the
tray flyout. The P2 corner notice -- Allow / View only / Deny, an
"Always allow <address>" box, denied after 30 s -- is a compositor
notice kind, answered back to the waiting session. The Remote activity
tray item lights for a desktop session; the record is the kernel's,
taken from the SOCKET's peer as telnet sessions' are, so no program can
claim one.

### Remote desktop, stage 3: TLS on the server side, and VeNCrypt for VNC

DONE 2026-10-08: VeNCrypt X509Vnc and X509Plain over `utls_accept()`, an
ECDSA key made once in `/etc/remote.key` and a certificate naming the
machine's addresses, fingerprint on the Settings card;
`docs/design/remote-desktop-design.md`, stage 3. The same key could answer "A
TLS *server*, so `httpd` can speak https" -- `utls_accept()` is
general, the certificate's names are remoted's.

### Remote desktop: the clipboard both ways between a VNC viewer and the machine (cut text)

DONE 2026-10-08: ClientCutText into `media/uclip.h` (not from a view-only
viewer), ServerCutText when the clipboard's serial moves, Latin-1 on the
wire through `base/ucharset.h`.

### Remote desktop: VNC's UTF-8 Extended Clipboard

DONE 2026-10-30 (`docs/design/utf8-design.md`, step 4): `remoted` speaks it,
`vnc_test.py` checks it both ways. RFB's legacy cut text is Latin-1. The Extended Clipboard pseudo-encoding
(0xC0A1E5CE, TigerVNC's) carries UTF-8 zlib-compressed, with a caps
exchange and notify/request/provide; the server offers it only to a
viewer that lists it, and keeps Latin-1 for the rest -- Debian 12's
libvncclient (Remmina) does not speak it.

### Remote desktop: a resolution change keeps the VNC viewer (DesktopSize) instead of ending it

DONE 2026-10-08: the compositor answers a damage capture for the wrong
size with `WIN_SHOT_RESIZED`, `ushot_damage()` re-makes its mirror, and
the session sends DesktopSize and then the whole screen.

### Remote desktop: the machine's own mouse shown to a VNC viewer that draws the pointer (PointerPos)

DONE 2026-10-09: `WIN_SHOT_POINTER_POS` -- the compositor tells a caster
when the pointer moves (`WIN_CAST_POINTER`) and where (the damage
reply's `b`/`c`); the session sends PointerPos (-232) or VMware's cursor
position (TigerVNC), never echoing the viewer's own moves.

### Remote desktop: Tight encoding with JPEG, for a VNC viewer on a slow link

DONE 2026-10-09: `userland/services/remoted/rd_tight.c` -- each 64x64 tile a
fill, a palette (1 bit for two colours) or zlib, many-coloured runs as
JPEG when the viewer sent a quality level (TigerVNC's level-to-quality
table), through `uimg_encode_jpeg()`.

### 44.1 kHz through the ring-3 USB driver

Put on the roadmap 2026-10-06 (not scheduled). `userland/drivers/snd/usbaudio.c`
posts each completion group in one `SYS_USB_ISOCH_POST`, which takes a
single length and stride -- one syscall per group is what keeps the
driver fast enough at 8000 packets/s. 44.1 kHz needs packets of 44/45
frames (5/6 at high speed) from an accumulator, which the in-kernel
driver posts one by one, so the ring-3 driver offers only rates with a
whole number of frames per packet. The fix is a lengths array (or a
pacing rule the kernel applies) in the syscall. Test it on BARE METAL
(`audio_loopback_test.py --rate --host`): QEMU's USB passthrough breaks
packets whose length varies, under KVM too (docs/guides/testing.md).

DONE 2026-10-14: `struct usb_isoch_post_msg` takes a `lens` array, and
the plugin paces with the shared `usb_audio_pace` the kernel's driver
uses. `--rate --ring3 --host <asus-ip>`: 4/4, 1187.014 Hz, 0 phase
jumps in 398 windows.

### More than 4 GiB of RAM

**BUILT 2026-09-02, all five stages.** About's row reads "installed,
usable, free" with no subtraction now: usable is every frame the
allocator manages, high zone included, because a process can be handed
one. The gap that remains between installed and usable is the firmware's
own reservations plus whatever a partial 2 MiB granule cost -- not a
zone SaunaOS declines to use.

**Planned 2026-09-02, after a code audit.** The decision, and the
reason it is not Linux's layout, is in `docs/decisions/kernel-memory.md`
("The physical map is the identity map, extended"). The shape:

*This is not a constant to raise -- it is a structural property of how
this kernel reaches physical memory.* `boot.asm` identity-maps the low
4 GiB with 2 MiB pages before long mode; every user PML4 shares kernel
entry 0; and ALL physical access goes through that map -- `vmm.c` reads
page tables as `table_at(phys)`, the copy helpers reach user frames
through it (which is what makes SMAP absolute here, with no STAC/CLAC
window), the kernel heap IS `pmm_alloc_contiguous()` cast to a pointer,
every DMA ring is a static or a frame cast the same way, and KASLR's
relocation leaves the P2 entries alone because they are pure identity.
About 180 sites in `kernel/` dereference a physical address; none of
them is wrong, and a higher-half direct map would have to touch every
one. So the map stays identity and GROWS.

**Stage 1 -- the allocator. BUILT 2026-09-02.** The bitmaps are sized
from the highest usable address in the memory map (capped at
`UADDR_IMAGE_BASE`, where the identity map can never reach) and carved
out of low RAM at `pmm_init()` before anything else is handed out.
Every allocation takes a ZONE, `PMM_ZONE_DMA32` or `PMM_ZONE_ANY`, and
every caller says `DMA32`, so nothing moves yet; `ANY` prefers the high
zone. The ATA PRD table and the AC97 BDL are 32-bit registers by spec
and can never say otherwise; xHCI already reads `ac64` and refuses a
high frame, which is the model. `QUERY_MEMINFO` grew
`frame_total_high`/`frame_free_high`, About subtracts them, `meminfo`
prints them as a row. The `mm` KTEST "frames above 4 GiB are managed
and idle" SKIPS below 4 GiB and `tools/tests/sweep/highmem_test.py` runs it on an
8 GiB guest, refusing a skip; the positive control (capping the map at
4 GiB again) fails it on `high_total > 0`.

**Stage 2 -- the map. BUILT 2026-09-02.** `paging_extend_identity_map()`
runs right after `pmm_init()`: every usable region above 4 GiB, in
whole 2 MiB slots, from page directories taken from `DMA32`, capped at
`UADDR_KDEV_BASE`. 2 MiB only -- QEMU's default CPU has no `pdpe1gb`,
so a 1 GiB path would run on the laptop alone. Every walker in
`paging.c` (W^X, the guard-page split, `paging_kernel_leaf()`, PAT
retyping) descends from the boot PDPT now rather than indexing the
2048-entry array, and the `paging` suite asserts a high slot is huge,
writable and NX. pmm manages the high zone at the same 2 MiB granule so
a managed frame is always a mapped one; the `mm` suite writes an
address-derived pattern through the map and reads it back.

**Stage 3 -- the consumers. BUILT 2026-09-02.** The kernel heap moved
first (`heap_os_alloc()`), and `kfree()`'s red-zone reasoning was
rewritten to the property that actually holds (bits 63:48 clear, not
"fits in 32 bits"). Then everything else that is CPU-only: the user
stack laid out at spawn, the stack and heap fault-ins, mmap's anonymous
and file-backed pages and its `/lib` image cache, ELF image frames, the
compositor's window buffers -- and PAGE TABLES, which the plan had not
listed and which are reached through the same identity map as anything
else. What stays `DMA32` is what a device reads: every virtqueue, the
ATA PRD and AC97 BDL (32-bit registers by specification), the xHCI and
AHCI rings, the gfx back buffer, and the page directories
`paging_extend_identity_map()` allocates to CREATE the high map, which
cannot live in the memory they are about to map.

Three KTESTs name the frame behind a page the real path produced
(`vmm_user_phys()`), rather than asking pmm directly -- a check that
allocated for itself would pass whether or not the consumer had changed.
Reverting the three consumers turns exactly those three red.

**And the hazard stage 3 CREATES: the fallback.** `ANY` prefers the high
zone and falls back into DMA32, so on a mid-size machine user pages can
drain the one zone a 32-bit DMA engine can reach, and a driver is then
refused with gigabytes free. The fallback stops at a floor -- a
sixteenth of DMA32, clamped to [16 MiB, 128 MiB] -- which a caller that
NAMED DMA32 ignores. Linux's equivalent is `lowmem_reserve_ratio`. It is
zero on a machine with no high zone, which is why the `mm` check for it
runs on the ORDINARY 256 MiB boot and skips at 8 GiB: enforcement only
fires when the fallback runs at all. The floor is a runtime tunable,
`kernel.dma32_reserve_kb` (2026-11-30).

**Stage 4 -- MMIO. BUILT 2026-09-02, not as planned.** The refusals in
virtio-pci, xHCI and AHCI are gone, but the mapper is `ioremap`, not an
identity extension: on an 8 GiB QEMU machine SeaBIOS puts the 64-bit
PCI window at 768 GiB, inside the ring-3 half, so `paging_map_device()`
hands back a virtual slot in the `UADDR_KDEV_BASE` arena (uncached)
and the driver keeps the pointer. Found by running the whole suite at
8 GiB, where every virtio test had failed on that BAR. What is NOT done
is the memory type below 4 GiB: those windows still return the
identity address, write-back, as `docs/decisions/drivers.md` records.

**Stage 5 -- proof. BUILT 2026-09-02.** `tools/tests/sweep/highmem_consume.py`
spawns six `/tests/memtest` copies at 1 GiB each on an 8 GiB guest and
polls the high zone's free count for the PEAK, because a copy frees
everything as it exits and a reading taken afterwards reports an empty
machine. Measured: **5.00 GiB of high-zone frames held at once**, every
copy verifying its own address-derived pattern (so none of them shared a
frame), `meminfo --audit` clean afterwards, and the memory returned. The
low zone holds about 2.9 GiB on that machine, so a peak that size cannot
have come from anywhere but above 4 GiB.

`tools/tests/sweep/highmem_test.py` carries the cheap version of the same question:
after the suite, one process must move the high zone's free count by
more than 128 MiB. The KTESTs name a frame behind a page they mapped
themselves; this is the half that would survive a KTEST fixture drifting
away from the path a process really takes.

**What is NOT done: About on the laptop.** The reading has to be taken
on the 8 GB machine, and the code change it depends on (dropping the
subtraction) is in.

### Returning memory to a hypervisor

**Free page reporting BUILT 2026-10-22**; the reasoning is in
`docs/decisions/kernel-memory.md` ("Free memory goes back to a hypervisor by
free page reporting, walked from the idle loop").

- [x] ~~**The kernel heap returns empty regions to pmm.**~~ DONE 2026-10-22.
  `heap_core.c` used to only append regions, so the heap was a
  high-water mark: a 150 MiB `/tmp` file deleted left QEMU's RSS where it
  was. Now a region a free leaves wholly free goes back to pmm (small
  ones kept while the free cushion is under 256 KiB), and ramfs's file
  data is whole frames rather than kmalloc. The same `/tmp` fill and
  delete now drops RSS from 289 to 151 MiB within 3 s. Why this shape:
  `docs/decisions/kernel-memory.md`, "The kernel heap gives a region back once
  a free empties it".

### Shrink a FAT32 volume

**BUILT 2026-10-30** (`fat32_resize.c`'s `shrink()`): relocation into the
lowest free clusters, the directory tree walked from the root in the OLD
FAT with each cluster patched in its NEW place, every FAT copy relinked,
BPB_RootClus mapped; the floor is the used clusters, never under 65525
for a volume above it. `part` and `udiskops` run the filesystem first,
then the table. Proven by `fat32_grow_test.py` (400 -> 280 MiB with files
at the top; fsck.fat, mtools) and the shrink KTESTs.

Stage 4. Every used cluster at or past the new end moves to a free
cluster below it: copy the data, then patch the predecessor's FAT entry
or the directory entry holding the chain's first cluster, and a moved
directory's `..` entries. There is no owner map, so a walk from the root
finds the chain heads. The FATs are left at their size (shrinking them
would shift the data region again). `fat32_scan()` (30f3f903, named `fat_scan()` then) is the fast
way to read the FAT for the plan.

### Shrink a TFS3 volume

**BUILT 2026-10-30** (`tfs3_resize.c`'s `shrink()`; `docs/design/tfs3-design.md`,
"Shrinking a volume"): a read-only check first, blocks moved a
pointer-holder per transaction with the bitmaps journalled alongside,
inodes in dropped groups renumbered with every entry naming them, then
growing's three-block switch. Proven by the shrink KTESTs (every write
cut in turn) and `tfs3_grow_test.py` (700 -> 150 MiB).

Stage 5, the largest: `resize2fs`'s offline shrink. Whole trailing groups
are dropped, so every block a file or directory holds past the new end
moves below it (`tfs3_fsck.c`'s table walkers show how to enumerate an
inode's pointers), and every inode in a dropped group is renumbered --
an inode's number encodes its group -- which rewrites each directory
entry naming it, `..` included. Journalled a file at a time, so an
interruption leaves a consistent volume that is merely not yet smaller.
The same 512 GiB descriptor-table rule as growing.

### A ported POSIX shell

**Needs:** either `fork()`/`exec()`-style process model, or BusyBox's
no-fork re-exec path over `SYS_SPAWN`.

What porting BusyBox `ash` would take, measured against the tree on
2026-09-10 rather than assumed. The port PATTERN is the easy half and
already settled by Doom: vendored in-tree under `userland/third_party/<port>/upstream/`, GPL-2
so linked into exactly one binary, warnings off but the frame budget
on, platform glue in `userland/third_party/<port>/glue/`, a `LICENSE` entry for
`check_licenses.py`. What is missing is underneath it.

**The process model.** ash's evaluator forks for subshells, `(...)`,
`$(...)`, pipelines and `&`. **Written 2026-09-10, when SaunaOS had no
`fork()` and no `exec()`; both landed the next day** (`SYS_FORK` and
`SYS_EXEC` beside `SYS_SPAWN`, copy-on-write in vmm, 06881192), so this
half is no longer the blocker it reads as -- the no-fork route below
(BusyBox's NOMMU build re-executing itself with its state serialised,
busybox-w32 over `CreateProcess`) is the alternative, not the
requirement.

**The C library.** ash's `INTOFF`/`INTON` critical sections are built on
`sigprocmask`/`sigsuspend`, which `signal.h` refuses on purpose (there
is no syscall to block a signal outside its handler). `stat`/`lstat`/
`fstat` and `struct stat` are absent by decision (`sys/stat.h`: a
struct of invented zeroes lets ported code compile and then take wrong
branches on `st_mode`). `fcntl`, `ioctl`, `umask`, `getppid`, `times`,
`glob`/`fnmatch` (ash globs itself, over `opendir`), `<pwd.h>` and
`<err.h>` do not exist. `SIGTTOU` does not exist in the kernel and
`SIGQUIT` cannot be caught.

**The argument vector** was the one item every option needed and the
one that also unblocked `tosh`: `SYS_SPAWN` took a space-joined string,
so no shell could pass `"a b"` as one argument. Done as `SPAWN_ARGV`.

**Changing the shell.** Nothing names "the shell" today; `/bin/tosh` is
a compile-time constant in four places (the GUI Terminal, `telnetd`,
init's `tosh` service unit, libc's `system()`). Linux keeps it in
`/etc/passwd` with `chsh` and terminals honour `$SHELL`; Windows
Terminal keeps it per profile. Here the shape is a `system.shell`
string setting those four read. It is independent of the port and
could land first.

**Alternatives weighed.** `dash` is the same ash lineage, BSD-licensed
and free of BusyBox's Kconfig and applet framework, but has no no-fork
mode, so it only makes sense after a real `fork()`. Growing `tosh` is
the roadmap's stated direction and is what was chosen for now; the
items above are what a port would still need if that changes.

### Finish the app-deduplication pass: the smaller survey items

Started 2026-09-04 and stopped mid-flight for budget. What LANDED on
main that day: `base/usetting.h`, `base/udate.h`, `human_size_iec()`,
the `uui_*_height()` accessors, and `/lib/libuapp.so`. **All three
branches landed on 2026-09-04 and are struck through below.** What is
left is the survey findings, none of them started.

- [x] ~~**The `wm:` branch.**~~ LANDED 2026-09-04 as 3f559427.
  `userland/apps/system/toywm/tray_slider_popup.c/.h` is the shared slider flyout that
  `volume_popup.c` and `brightness_popup.c` now sit on; `wm_popup_place()`
  + `WM_POPUP_MARGIN` is the one clamp for four popups; `struct
  wm_overlay.close` + `wm_overlay_close_others()` is what makes them
  mutually exclusive, which fixes the hole where Super left an open
  volume or brightness flyout under the Start menu. Verified: the five
  static checks, `volume` 28/28, `brightness` 19/19, `calendar` 24/24,
  `hover` 5/5, `idle` 5/5, `menubar` 22/22, `settings` 71/71, and a
  positive control (`wm_overlay_close_others()` removed from the Start
  menu's open path reddens the two Super checks in `brightness_test.py`
  and nothing else). `taskbar_test.py`'s three overflow failures were
  MEASURED against unmodified main and are identical there --
  `docs/roadmap/bugs.md` already carries them.
- [x] ~~**The `notepad:` branch.**~~ LANDED 2026-09-04 as b7635f2a.
  `notepad.c` 1097 -> 906 lines: the private Open/Save dialog is a
  `uui_dialog` whose body is a `uui_layout` of `uui_fileview` +
  `uui_textbox`; the menu bar, status bar and dialog are declared in
  `desc.widgets`; `put_int` (which printed every negative as 0),
  `slen`/`scopy`/`seq` and the hand-rolled layout logger are gone. The
  toolkit gained body/focus/children/describe ops on `uui_dialog`, a
  container that can own the overlay and absorb the wheel in
  `uui_route.c`, and `describe` on `uui_statusbar`. Two things the merge
  needed: the branch re-added the `uui_*_height()` accessors main
  already had, so both copies compiled and collided, and the test's
  Open-dialog navigation counted arrow presses down an `ls` ordering the
  fileview does not use. Verified: five static checks, ktest, usertest,
  all 36 GUI tools including `notepad` 21/21 and `menubar` 22/22, and a
  positive control (type-ahead disabled in `uui_seek.c` reddens both new
  checks).
- [x] ~~**The `tests:` branch.**~~ LANDED 2026-09-04 as af706100. `userland/libs/base/utest.h`
  is the harness every self-checking `/tests` program reports through,
  and all 38 are migrated: one banner, one line per check, one epilogue
  in one shape. `UTEST_VERDICT_FILE` replaces the hand-rolled
  `/tmp/<name>.out` seven tests carried, and STREAMS rather than
  buffering, so a test that dies part-way leaves the lines it reached.
  `usertest_run.py`'s table went from a success string per test to 28
  rows that just say `None`; `net_test.py` and `init_test.py` follow the
  new epilogue. Where a test's own `check()` took its arguments in the
  other order, it keeps a three-line adapter rather than having its call
  sites transposed -- a transposed pair compiles and INVERTS the check.
  Verified: usertest 38/38, faulttest 4/4, ktest 636/0, and a positive
  control (one check in `libc3_test` broken; the epilogue names it and
  reports 1 of 43).

**Smaller survey findings.** DONE 2026-09-04: `cmd_fail_err()` in
`base/cmd.h` (cp, rm, mv, install each wrote the line out);
`base/ufile.h`'s `ufile_slurp()` for `install.c`, `media/uimg.c` and
`ui/ugfx.c` -- three copies of a read loop whose short-read handling is
the part that is easy to get wrong -- and `ufile_read_head()` for
`keep_images` and `keep_audio`; the three UNSORTED listings
(`crashlog.c` newest-first, `httpd.c` and `install.c` by name), with a
name-order check added to `net_test.py`'s server phase since "the file
appears" could not see order; and the file picker's own insertion sort,
which now defers to `dirsort_cmp()` within a group so its order matches
`/bin/ls` and `uui_fileview`.

**One finding was WRONG and is withdrawn**: `files.c` was said to
re-implement `uopen_spawn()`. It does not -- it calls the shared
`uopen_resolve()` and then spawns, deliberately, because it reports "no
app for x" and "could not start y" as different sentences in its status
bar and `uopen_spawn()` collapses both into -1. Folding it in would lose
a distinction a person reads.

**`QUERY_FOREACH` is done, and the finding was half wrong.** The macro
is in `userland/libs/rt/sys.h` and eleven programs use it. But the survey
said "three dialects across ~20 programs", and the measurement was: of
57 `sys_query_record` call sites, 21 read a single record at index 0 and
only 34 are loops at all. Of those, `/bin/df`, `/bin/mount` and
`/bin/dmesg` break on `<= 0` rather than on a short read, which ACCEPTS
a record shorter than this build's struct -- forward compatibility the
ABI explicitly promises, and one of them has a comment about it. Those
are not a dialect of the same idiom, they are a different decision, and
converting them would have deleted the allowance silently. See
`docs/conventions/storage.md`.

**The last three findings, settled 2026-09-11: one conversion, one
decline, two withdrawals.**

**DONE -- the WM's context menu is `uui_menubar`'s.** `context_menu.c`
keeps its header, its item struct and all four call sites, and is the
panel's item model over a `struct uui_menubar` opened through
`uui_menubar_open_at()` with `count == 0` (no bar strip). The
translation is a row-to-code map back to the caller's own
`on_select`/`ctx` pair, which is what lets `desktop.c` go on packing a
`gui_app *` or a window index into a row and `checked` into a tick. It
works in the panel because `uui_popup_open()` is a documented no-op
with no provider and the compositor installs none for its own surface,
so every level falls through to the in-window path and is drawn into
`wm_surface()`; the bounds handed to the widget are the rectangle
`wm_popup_place()` already clamps into. What the desktop's menu gained:
a vector tick and arrow instead of hand-drawn strokes, vertically
centred labels, disabled rows, submenus to any depth, and a flip above
the pointer near the taskbar rather than a slide. Not wired: the
keyboard, because `wm_overlay.h` has no key op.

One real bug came out of it, in the widget rather than the WM.
`uui_menubar_open_at()`'s header promises the popup's top-left at
`(x, y)` and its implementation anchored a 1x1 rect and placed BELOW
it, so every context menu in the tree sat one row low. Caught because
the WM's window menu has to line up under a title-bar icon and
`icons_test.py` asserts that; the anchor is zero-tall now.

**DECLINED -- the Start menu stays its own drawing.** The gap is wider
than the note said: per-row icons at a size derived from the row, with an
unconditional indent, a group divider that consumes no row, a warm
click flash with its own foreground colour on a tick deadline,
taskbar-anchored placement, and rows from a live registry rather than
a const tree. That is four features added to a widget no other caller
wants them in, to delete ~80 lines. Neither Windows nor KDE builds its
launcher out of its menu control either -- Win11's Start is a XAML
shell surface and Kickoff is a QML applet -- while both DO use one menu
implementation for an app's File menu and the desktop's right-click
menu, which is the split this tree now has.

**WITHDRAWN -- `uui_icon_label()`.** It is 8 sites, not five, and two
of the files the finding named (`context_menu.c`, `uui_menubar.c`)
contain no icon code at all: their leading marks are vector ticks and
arrows in a gutter. The overlap across the 8 is three lines --
`icon_get()`, one `ugfx_blit_alpha()`, and `text_x = icon_left + size
+ gap`. What differs: seven gap constants, four vertical policies (the
Start menu pins `+2`/`+3`, About's logo is top-aligned, the rest
centre), four missing-icon policies (the Start menu keeps the indent,
the taskbar button switches to a DIFFERENT draw path handing
`uui_button_draw()` the real label, `title_icon()` returns NULL below
10px), and three clipping policies (`wm_render.c:924` truncates by
character count, which is wrong on a proportional face; the drag ghost
measures its box instead of clipping). A signature covering all 8 needs
~13 parameters to replace 3 lines. Two honest sub-pairs exist if this
is ever revisited: the Start menu with `uui_sidebar`'s headings, and
Properties with About (an icon beside TWO stacked lines). The
taskbar and Start buttons' real shared idiom is not the icon at all --
it is `uui_button_draw(..., "")`, an empty button to place things in by
hand.

**WITHDRAWN -- the codec tables.** The coupling is real: selection is
probe-by-magic with no "decode as JPEG" entry point, so `uimg_probe()`
and `codec_for()` hard-reference every row and archive-member
granularity cannot drop one. The cost it predicted is currently ZERO.
Measured: `/tests/uimg_test` tests both JPEG and QOI, `/tests/usnd_test`
decodes both WAV and `/tests/sine1k.mp3`, and `init`/`reboot` touch
neither library -- and `toywm`, named as the third static consumer, is
not static at all (see below). No static-linked program pays for a
decoder it does not use. If one ever does, the cheap fix is a
`uimg_decode_with(&uimg_codec_qoi, ...)` entry point, not restructuring
the table. For scale if it is: JPEG is ~20.1 KB of text against QOI's
~1.76 KB, MP3 ~13.3 KB plus ~9.6 KB of tables against WAV's ~1.84 KB.

**Three stale claims fixed in the same change, all about the same
thing.** `make toywm` pointed at `build/userland/apps/system/toywm/main.elf`, which
has no source -- the WM's `main()` moved to
`userland/apps/system/toywm/toywm.c`, which IS auto-discovered -- so the
target failed with "No rule to make target" and the ~20 lines of
comment above it described a migration that had finished. Deleted. And
because that directory matches the dynamic `gui/%.elf` rule, **toywm
links dynamically**: two Makefile comments and `docs/conventions/INDEX.md`
all said it was static "by construction". `readelf -d
build/userland/apps/system/toywm/toywm.elf` names two `NEEDED` and an
`INTERP`. The rescue argument for the static set (a flash replaces
`/lib` while the old kernel runs) therefore does not cover the desktop;
that is a papercut on `docs/roadmap/roadmap.md` rather than a silent edit.

**And one drifted formula, of exactly the shape this pass is about.**
`wm_input.c`'s right-click path re-derived the Start menu's geometry --
its own comment said "revisit if a third caller ever needs it" -- and
its copy counted `gui_app_registry_count` rows where the menu draws
`gui_app_visible_count(GUI_SHOW_STARTMENU)` of them, then indexed
`gui_app_registry[hit_row]` with a VISIBLE row index. Latent today
(every shipped entry shows in the menu), and a single `.desktop` with
`ShowIn=desktop` would have misplaced every row and offered "Open" for
the wrong app. `start_menu_row_at()` is the one copy now, and
`start_menu_handle_click()` uses it too.

`preflight.sh` on main that day: build, boot smoke and usertest green;
ktest 633 passed, 3 failed, all three `r.leaked` -- the shape of the
"ATA fault-injection KTESTs leak a failed write into the NEXT
test" item below, not re-measured against the previous commit.

- [x] ~~Make the ring-3 apps reachable from the desktop~~ -- done: `gui_apps.h`'s `exec_path` turns a registry entry into a launcher for a `/bin` binary, so Shapes, Calculator (ring 3), Notepad (ring 3) and Terminal (ring 3) are in the Start menu and on the desktop. The apps also moved `/tests` -> `/bin`, where a user-facing program belongs.

- [ ] Remove the kernel-space Calculator once the ring-3 one is the default. **This is the next step, and it now has a second reason:** the Start menu carries both, distinguished only by a "(ring 3)" suffix on the label. Retiring the kernel-space Calculator, Notepad and Terminal drops the suffix and halves those menu rows. What it costs is the side-by-side comparison that made the migration verifiable, so the ring-3 versions should get a round of testing as the ONLY implementation first. Deliberately NOT done in the same change: keeping both is what made the migration verifiable (the two were compared side by side, and the shared engine means they cannot disagree on arithmetic). Retiring the old one is its own decision.

- [ ] ELF loader hardening -- `elf_load()` isn't told the file's size, so `p_offset`/`p_filesz` are unbounded and `p_vaddr` unchecked. Tolerable while every binary is one we built; not once loading ring-3 apps is the normal path. See the Details entry.

### Restore trust in the GUI suite: harness faults first, then the deterministic reds, intermittents kept with a rate

**DONE 2026-10-14.** The 2026-09-09 reds this item was written for
(`settings_test`, `font_test`, `taskbar_test`, `popup_test`) had been
fixed in passing by then. Measured afresh -- eight full `gui_regress.py`
runs on fresh images at 16 jobs -- the first run (b560eb73) had four
reds, and those plus four found in later runs were all HARNESS faults,
none a defect in the OS: a window read before its first frame (Notepad's
layout line, which had hidden 46 checks since at least 2026-09-21, and
Crash Reports' widget map), a sidebar position read across a reload,
gallery rects read mid-glide, fixed waits (`osk`, `livewall`), a control
over a fixed frame count (`halfframe`) and an unretried fixture drag
(`resizeedges`). `osk_test.py` also tested `disk.img` instead of the
runner's fresh image. Runs 4 and 6 of the eight were fully green; the
reds left are intermittent and listed in `docs/roadmap/bugs.md` with their
rates. The suite's own entry there ("The full parallel `gui_regress`
run fails a different tool each time") has the list.

*Why it was urgent (2026-09-11): a suite with known reds hides a new
one. Order: harness faults, then deterministic reds, and every
intermittent listed with its measured rate rather than re-run until
green.*

*The heading used to be struck through as "completed 2026-08-13" while
five boxes below it were unchecked. That is the milestone lying about
itself: what shipped is the harness -- registration, `make test`, CI,
fault injection, and moving the boot self-tests behind it -- and what is
listed after that is coverage work nobody has done. Struck-through means
DONE here, so the strike came off rather than the boxes going on.*

**Items, in full.**

- [x] ~~A registration mechanism for in-kernel tests~~ -- done, see the commit that added it (KTEST() + a `.ktests` linker section: tests register by existing)

- [x] ~~A `make test` target that boots, runs every registered test, and exits non-zero on failure~~ -- done (`tools/tests/gate/ktest_run.py` drives `ktest` over the serial debug console)

- [x] ~~Fault injection as a first-class facility~~ -- done, see `kernel/include/kernel/fault_inject.h` (fail the next N ATA writes/reads or kmalloc calls; 5 of the 14 tests use it)

- [x] ~~Move the existing boot self-tests behind it, so a normal boot stops paying for them~~ -- done; `kernel_main()` runs no tests at all now, and `tfs_init()` no longer writes at a 4.6GB offset on every disk-backed boot

- [ ] Coverage honesty: a list of what has NO test (the PIO disk path, the ELF loader's error branches, the WM event loop) rather than a percentage nobody can act on

- [ ] **A scriptable POINTER, not a one-frame override.** An injected cursor position survives exactly one `wm_run()` iteration -- it is applied at `apps/wm/wm.c:619` and clobbered by `mouse_get_state()` at the top of the next frame (`apps/wm/wm.c:606`) -- and there is no `mouse_set_position()` in the driver API at all, only `mouse_set_bounds`. So nothing can drive the cursor along a path: a hover test has to park the REAL PS/2 cursor via `DebugConsole.warp_cursor()` and confirm arrival, and no test can observe a drag mid-flight. The fix is a persistent pointer SOURCE the WM reads from, which is the same seam The GUI in ring 3's raw-input stage and a USB HID driver (USB) would both plug into -- so it is worth building as a source rather than as a test hook. Note `gui state` reports the real mouse (`wm_debug.c:451`), so it must learn to say which one is authoritative or it becomes a second thing that lies.

- [x] **`gui icons [--json]` -- desktop icon geometry.** DONE 2026-09-10: `desktop_icon_geometry()` answers by registry index from `icon_box()`, the function the hit test and the band use, and `tools/tests/gui/icons_test.py` samples what it reports rather than a constant. No `gui` command reports it: `gui probe` answers the bare region string `"desktop"` with no index, and the rects are private to `apps/wm/desktop.c` (`icon_hit_test()`, `icon_grid_cell_rect()`). So no test can click a desktop icon without hardcoding coordinates -- and those are the worst kind to hardcode, since icons are user-draggable and their positions persist to `/etc/desktop.conf`. Needs a `desktop_icon_rect()` accessor behind it. This is CLAUDE.md's "a geometry line an app does not report is one a tool will re-derive", still true for the one surface that has never reported any.

- [ ] **Finer `gui drag` interpolation.** `DRAG_STEPS = 8` (`userland/apps/system/toywm/wm_debug.c`), so a scripted drag moves in eight big hops rather than the per-frame motion a real drag produces. It can therefore step clean over a hit region, and it does not exercise `wm_update_drag_resize()` the way a hand does -- a drag test can pass while a real drag is broken. **Half-done**: the count is a per-call argument now (`gui drag X1 Y1 X2 Y2 [STEPS]`, `DebugConsole.drag(steps=)`), capped by the injection queue, so a test that wants per-frame motion can ask for it. The DEFAULT is still 8, and raising it changes the behaviour of every existing drag test at once, which is the part left. What it does NOT buy is DURATION -- injected positions are drained one per WM iteration and the WM iterates as fast as it can while input is pending, so 48 steps and 8 steps take about the same wall-clock time (~150 ms). Anything that needs a drag to LAST asks for a rate: `gui drag X1 Y1 X2 Y2 STEPS HZ` (2026-10-31) moves once every 1/HZ s and holds the button in between, inside toywm, so no host round trip has to.

- [ ] **A golden-image baseline for the GUI, diffed automatically.** The GUI suite asserts on facts it thought to check -- a pixel here, a reported geometry there -- so a rendering change nobody wrote a check for lands green. A committed reference screenshot per app, compared each run, catches the class of regression the targeted checks miss by construction. The comparison with a threshold and a highlight image existed as `screenshot_diff.py` until f662b8e3 deleted it for having no baselines; what is missing is the baseline set, and that comparison again and the masking. **Masking is the whole difficulty, not a detail**: the taskbar clock changes in every screenshot, so a whole-screen diff is pure noise, and the same goes for anything else time- or state-dependent. So this needs per-baseline ignore rectangles (the tray strip at minimum) and a way to regenerate a baseline deliberately when a change is intended, or it becomes a check everyone learns to re-bless without reading. Note this is NOT the retired `screenshots/` convention coming back: those were per-commit artifacts a human was expected to eyeball, which is exactly the part that does not work -- the value here is in the machine doing the comparison. See `CLAUDE.md`'s "Screenshots are a TESTING TOOL, not a deliverable".

### Full repaints where a small rect would do

Asked for 2026-10-28, after the File Manager's drag label sat still on the ASUS until the mouse stopped. The cause was one line: `wm_dnd_motion()` set `redraw_pending = 1` on every pass of toywm's loop while a drag was held, and `redraw_pending` with no damage reported is a FULL-SCREEN recompose (`wm_render_frame()` treats no damage as "unknown, be safe"). A fast mouse wakes the loop hundreds of times a second, so the ASUS composed ~1030 full 1080p frames in one five-second drag, and under QEMU with fast motion toywm took 1.54 s of CPU in 1.5 s while the File Manager got 0.03 s -- the app was starved, not slow. Fixed by damaging only the label's old and new boxes, and by asking for nothing at all while the pointer is over the source window, whose toolkit draws its own ghost.

**The same shape almost certainly exists elsewhere.** Two places to look:

- **The compositor** -- every bare `redraw_pending = 1` in `userland/apps/system/toywm/` that has no `wm_damage_rect()` beside it buys a full-screen frame. Each one is cheap when it fires once (a click, a window opening), and a bug when something can make it fire per input event or per loop pass. `grep -n "redraw_pending = 1" userland/apps/system/toywm/*.c` and read each for "can a moving pointer or a held button reach this every pass?". Known candidates: a focus change's title colour; the calendar, context menu and confirm dialog (their own roadmap line).
- **The apps** -- a uapp client repaints and presents its WHOLE window for any change (`flush()` in `userland/libs/ui/uapp.c`), so a small thing that moves with the pointer costs a full-window repaint per motion: the File Manager's in-window drag ghost is one. The toolkit's own fix is "The toolkit repaints only INVALIDATED widgets"; until then, look for per-motion `dirty = 1` with nothing in the window changing but a small overlay.

**DONE 2026-10-28 for the compositor.** Every ask is `WM_REDRAW()` now,
recording its site, and `gui frames` charges each full-screen frame to
the sites that asked (`userland/apps/system/toywm/wm_redraw.c`). A damage-sweep random
walk of 40 interactions measured 16 full-screen frames in 510 before;
four sites carried them all -- a press inside an app, its release, a
press on a title bar, and a held move that had not moved -- plus a focus
change that damaged nothing and leaned on those frames for its title
colours. After: 1 in 503. The convention is "Damaging a rect does not
ask for a frame -- `WM_REDRAW()` too, and only when something changed"
(`docs/conventions/gui-compositor.md`). **The apps' half is not done**: a uapp
client still repaints and presents its whole window for any change, and
that is the toolkit line "The toolkit repaints only INVALIDATED widgets".

**How to measure each candidate:** `gui compositor --json` before and after driving it -- `frame_full.n` is cumulative, so its delta is the number of full-screen frames the action cost; `windows.frames` and `copies.client_px` show how often clients presented. **Test with FAST motion**: `vm.py` plus `QMPSession.move_rel()` with no sleep (~1600 events a second) reproduces what a real mouse does; `warp_cursor()` is ~0.3 s a step and hides the whole class. A CPU split from `DebugConsole.processes()` (toywm against the app) says who is starved. `filemanager_test.py`'s "a drag inside its own window costs the compositor no full-screen frames" is the worked example of a check.

### The kernel ships ~62 KB of `.eh_frame` unwind tables nothing can ever read

**DONE 2026-09-12.** The loaded image lost exactly 155,328 bytes
(8,555,493 -> 8,400,165 across its PT_LOADs). The figure below said
62,076 when it was written and had reached 155,324 by the time anyone
acted on it -- a measurement in prose ages like every other number this
repo has stopped citing, so read it as the shape of the argument rather
than as a quantity.

Measured when this was written: `.eh_frame` was **62,076 bytes, 2.5% of
`kernel.bin`**. Those are DWARF call-frame tables, and their only possible
consumer is an unwinder -- C++ exceptions, `_Unwind_Backtrace`, a debugger
walking frames from inside the process. This kernel has none of the three.

It cannot even be used by the one thing that looks like it would want it:
the panic backtrace is deliberately a **stack SCAN**, not a frame walk,
because the build is `-O2` and an RBP chain would be fiction (see
`kernel/arch/x86_64/idt.c`). GDB unwinds from OUTSIDE via QEMU's stub and
the separate `.debug_*` sections, which are not loaded.

`-fno-asynchronous-unwind-tables` in CFLAGS removes them. What makes this
worth doing carefully rather than casually:

  * **`kernel/arch/x86_64/linker.ld` places `.eh_frame` EXPLICITLY**, in the read-only band,
    with a comment saying it is placed "rather than left as an orphan"
    because with `PHDRS` declared an orphan lands wherever `ld` chose --
    and the silent direction is the R+X band. Removing the section means
    removing that placement too, and a stale `*(.eh_frame)` line matching
    nothing is harmless while a REMOVED one that the flag does not
    actually suppress is the orphan trap all over again. Check with
    `size -A build/kernel.bin` afterwards, not by reading the script.
  * **The W^X KTESTs assert on band boundaries.** Deleting a section moves
    every address above it. That is exactly what those tests are for, so
    expect them to be the thing that tells you whether it worked.

**What was actually done, and the one surprise.** Both halves, as the
warning above asks: `-fno-asynchronous-unwind-tables` in the kernel's
`CFLAGS`, and `kernel/arch/x86_64/linker.ld`'s explicit placement replaced by a
`/DISCARD/` of `.eh_frame`/`.eh_frame_hdr` rather than deleted, so a
table from hand-written `.asm` cannot become the orphan that comment
warns about. `.eh_frame` is gone from the section table entirely and
the W^X line and all 732 KTESTs are unchanged.

The surprise: **`build/kernel.bin` got 30 KB BIGGER on disk.** With
`-g` and no asynchronous tables, GCC emits the same CFI into
`.debug_frame` instead -- not allocated, never loaded, and still
readable by GDB. So the ELF a developer debugs grew slightly while the
image the machine copies into RAM shrank by 152 KB. Measure the
PT_LOADs, not the file.

Not urgent -- 62 KB of read-only NX data costs nothing at runtime. It is
recorded because "why is this in the image at all" had never been asked,
and the answer turned out to be "nobody passed the flag".

### Completed milestones

Kept for the record, and because commits and `docs/decisions.md`
refer to them by number.

**Items, in full.**

- [ ] **Group DRAG for a rubber-band selection** -- moving every selected item together as one gesture. The selection half is built and shared (`userland/libs/base/rubberband.c`, both surfaces); this is the layer above it. What it needs: a per-item commit callback so the module can offer "item i moved by (dx, dy)" without learning what an item is, and a decision about how it composes with the desktop's existing single-icon drag (which currently arms on any press over an icon, including one that is already selected).

- [ ] **A ring-3 file manager**, the second caller the rubber-band module was shaped for. Until it exists, `RB_ADD`/`RB_TOGGLE` and the whole shared-source arrangement have exactly one caller -- which is this project's usual bar not yet met, recorded honestly rather than presented as vindicated.

- [ ] **Nothing detects an ordinary memory LEAK, in either allocator.** `meminfo audit` compares page tables against the frame allocator and catches the dangerous direction -- a live mapping of a frame pmm considers free. The reverse, a frame marked used that nothing references, is not symmetric and is not covered: page tables, the kernel heap, the kernel image and any DMA buffer all hold frames no page table points at, so a naive sweep reports every one of them as leaked.

- [x] ~~**`ata_dma_nonblocking_selftest()` has a 1040-byte stack frame.**~~ FIXED 2026-08-18: 64 bytes. Its two `uint8_t[ATA_SECTOR_SIZE]` buffers were 1024 of it and GCC cannot overlap them -- comparing one against the other is the point of the function -- so both moved to the heap as ONE allocation, which keeps the cleanup to a single `kfree()` across its six exits and makes the pair all-or-nothing. No alignment constraint applies: `dma_issue()` copies through its own bounce buffer, so the DMA engine never sees the pointer.

- [x] ~~**The shell's command dispatch is a long `if/else` chain, and the fix is not the obvious one.**~~ DONE 2026-10-07. `kernel/shell/shell.c`'s `dispatch()` is a chain of `else if (k_strcmp(cmd, ...))` branches whose handlers spread across `shell_sys.c` and `shell_fs.c`. It is the largest dispatch chain left in the tree and the one `tools/checks/check_dispatch.py` waives by name.

  Moving the everyday file commands to `/bin` (2026-08-20) shortened it by a fifth without touching the shape of the problem, which is the useful thing it proved: what is left is overwhelmingly KERNEL INTROSPECTION -- `meminfo`, `heap`, `kstack`, `ktest`, `dmesg`, `debug`, `ata`, `parttable`, `fsck`, `stress`, `gfxbench` -- so the table these want is a `/proc`-shaped interface (`docs/design/query-design.md`), not a registry of function pointers. Converting first would build the wrong table. The eviction is the part that could be done without answering that question, and it is done.

  **Done the other way round, 2026-10-07.** The query interface answered the introspection commands first -- `meminfo`, `heap`, `kstack`, `parttable` and `fsck` all became `/bin` programs over `QUERY_*` and syscalls -- and what was left was 30 commands that really are the shell's own (`cd`, `history`, `run`, `color`, the test drivers). Those are `SHELL_BUILTINS` in `kernel/shell/shell.c` now, bash's `struct builtin` shape, and tab completion reads the same table, which retired the separate `COMPLETION_COMMANDS` list and the "tab-completable but has no dispatch case" drift it had already suffered (`nano` was offered and handled by nothing).

- [x] ~~**Killing a process leaks its entire address space.**~~ FIXED 2026-08-18. `scheduler_kill()` zombied the victim and `scheduler_poll()` reaped it by marking the slot unused, and NEITHER ever tore the address space down -- that only ever happened when a process called `sys_exit` on itself. So a kill lost the victim's ELF pages, stack, heap and window buffer for the rest of the boot, at ~18 frames a time, reachable from the desktop through Force Quit.

- [x] ~~**The taskbar overflows off the right edge once enough windows are open.**~~ FIXED 2026-08-20. Reported with a screenshot, 2026-08-17: thirteen windows, and the last button clipped by the screen edge and running under the clock. The cause was that `win_btn_w()` returned a CONSTANT and three separate places walked the window list with it -- `draw_taskbar()`, and both hit-tests in `wm_input.c` -- so nothing could shrink a button without the other two disagreeing about where it was. A fourth walk existed in the debug console and was ALREADY wrong: it placed button 0 at `sw + 4` where the real one sat at `4 + sw + 8`, so every button centre it reported, and every test click aimed at one, was eight pixels left of the button.

  The layout is one function now, `taskbar_layout()` in `userland/apps/system/toywm/wm_taskbar.c`, and all four callers read it. Buttons take their natural width while they fit, SHRINK toward a font-derived floor (three characters plus padding), and past the floor windows of the same application COLLAPSE into one button carrying a count -- Windows' behaviour, and KDE Plasma's before it wraps to a second row. A collapsed button opens a list of its windows on click (Windows' jump list). The deliberate difference from both: past the point where even collapsed floor-width buttons will not fit, this DROPS the extras and reports them through `taskbar_hidden()` rather than drawing off-screen. A second row is the obvious next step and was not taken, because `taskbar_h` is a constant that the desktop icon area, the Start menu's anchor, the context-menu clamp and every damage rect all derive from.

  Grouping needed `struct window.app_id` to actually be populated, and on the ring-3 desktop it never was: `wm_client.c` passed `""` to `on_window_created()` because `WIN_REQ_WINDOW_INFO` carries exactly one `text` field and that was already the title. `WIN_REQ_WINDOW_APPID` is the second request that fixes it, asked once at create (an app id never changes). Every `uapp` now declares an `app_id`, not just the single-instance ones.

  Measured with `tools/tests/sweep/taskbar_test.py`: 80px buttons to 12 windows, 65 at 16, 51 at 20, 42 at 24, then one `notepad (28)` button at 28, with nothing ever crossing the tray's left edge. The positive control -- flat natural width AND the placement guard removed -- reproduces the original bug at 14 windows, the rightmost button ending at 1248 with the tray starting at 1184.

- [x] ~~**The ring-3 WM stops the moment it spawns a process.**~~ FIXED 2026-08-17, and the cause was mine and much duller than the diagnosis before it.

- [x] ~~**GUI tools that assume the desktop is NOT a process.**~~ FIXED 2026-08-18, and **the desktop is now ring-3 by default** -- all 23 tools pass against it, and `make iso KCMDLINE="gui0"` still selects the ring-0 one while `apps/wm/` remains in the tree.

- [x] ~~**`calculator_client_test.py` is INTERMITTENT.**~~ FIXED 2026-08-18. Two separate TOOL bugs, neither of them in the OS. Measured before: 2 runs in 6 passed. After: 8 in 8.

- [ ] **`newsyscalls_test` fails intermittently in CI, and not locally.** Seen once, 2026-08-18, on a DOCS-ONLY commit -- so it is not a regression from the change it failed on, and the two commits either side of it passed. Exit 1 with "at least one phase FAILED"; the phase was not captured, because the harness printed only the tail and the detail line was earlier.

- [ ] **Other GUI tools may share the calculator's mid-paint flake.** Every tool that compares one screendump against another has the same exposure: a capture landing while the frame is still being painted fails a comparison with nothing wrong with it, and the window manager being a PROCESS widens that window.

- [x] ~~**A syscall TABLE, and handlers in the subsystem that owns them.**~~ DONE 2026-08-18. `kernel/proc/syscall_table.c` is one row per number -- `{ name, handler, argument kinds, return kind }` -- and `syscall_dispatch()` is a bounds-checked call through it. The 37-branch `if/else` chain is gone; the handlers live in `kernel/proc/syscall_fd.c`, `kernel/fs/fs_syscalls.c`, `kernel/proc/proc_syscalls.c`, `kernel/proc/win_syscalls.c` and `kernel/core/sys_syscalls.c`.

- [x] ~~**`strace`'s syscall-name table stops at `SYS_GETRANDOM`.**~~ FIXED 2026-08-18: the fourteen syscalls added since it was written -- process control (spawn/waitpid/kill/pipe), the window protocol, the settings registry, the crash and power paths -- have names and argument types now. `kstack syscalls` reads the same table on purpose (it is the kernel's only list of these names), so it stopped reporting the deepest syscall as `#34`.

- [x] ~~**`syscall_dispatch()` has a 4832-byte stack frame.**~~ FIXED 2026-08-18: 864 bytes after the big branches were extracted, and **96** once the chain became a table (each handler pays for its own frame). The deepest measured path in the kernel went from 8680 bytes to 4456 (53% of a kernel stack to 27%).

- [x] ~~**Force Quit kills the ring-3 desktop.**~~ FIXED 2026-08-18, and the previous entry's "no crash in the log" was simply wrong -- the log has the crash, four lines after the kill:

- [x] ~~**`taskmgr` clicks row 0 and calls it the first listed process.**~~ FIXED 2026-08-17: it finds its victim's ROW BY PID now, clicking rows until Task Manager reports `selected pid N` for the pid it spawned -- robust to sort order, to the desktop being present, and to any future process appearing.

- [x] ~~**`taskmgr_test.py`'s "found the victim's row" is INTERMITTENT.**~~ The check is rewritten and no longer fragile, but **the flake itself stopped reproducing before that**, and the cause was never identified -- recorded plainly rather than claimed as fixed.

- [x] ~~**The ring-3 desktop cannot give a client a window.**~~ FIXED 2026-08-17. `win_server_request()` had `if (!g_ops) return -1;`, which refused every request past the compositor/framebuffer ones whenever no RING-0 presentation layer was registered -- which, with the WM in ring 3, is always. One guard, and it silently refused both `WIN_REQ_FONT` (so the desktop drew no text and every font-derived measurement collapsed: `WM_TITLEBAR_H` is `ugfx_char_h() + 8`, so chrome became 8px) and `WIN_REQ_CREATE` (so no client could ever get a window). A window server is EITHER a registered ring-0 layer or a registered compositor.

- [x] ~~**The ring-3 WM busy-waits instead of sleeping.**~~ DONE 2026-08-29. The wait is `SYS_WAIT_READY(ms)`: it parks until the compositor's event queue is non-empty or the deadline passes, and **consumes nothing** -- readiness, not delivery, because `wm_rawin.c` drains and dispatches the whole queue itself and a delivering wait would hide one event per wait from it. `poll()` with a timeout, which is what every Wayland compositor and the X server use. The deadline is the nearer of the earliest armed client timer and `WM_IDLE_WAIT_MS` (100 ms). Two things defeat the wait because the kernel cannot see them: a repaint already owed, and injected input from the debug console, which lives in ring-3 memory and would otherwise strand a press with its release still queued. **It was built on branch `wm-wait-ready` on 2026-08-27 and PARKED because it turned `uterm_test.py`'s two `edit` checks from intermittent into 6-failures-in-6; on 2026-08-29 the same change measured 6 passes in 6, against 6 in 6 for the control, and the full GUI suite green.** What changed in between was not established -- the COM1 backpressure fix (8be1b01) is the obvious candidate and reverting it alone did NOT reproduce the old idle-CPU baseline, so it is not evidence either way. The port also found a real defect the parking had hidden: `scheduler_wake_timers()` had since started writing `SYS_RETRY` rather than 0 for a deadline wake on any channel but `SCHED_CHAN_TIMER`, so the call timed out with `-4095`; `sys_wait_ready()` folds it.

- [ ] **Injected clicks are LOST under parallel `gui_regress` load, and the failing checks are finally named.** Reproduce by running the full suite (`python3 tools/runners/gui_regress.py --logs DIR`) at the default `-j4`; it needs the parallel load, so a single tool cannot show it.

- [x] ~~**Get blocking disk I/O out of the WM's event loop.**~~ **DONE 2026-11-29** -- "Bound how long a frame can block on I/O": the WM's frame thread makes no filesystem call, and `frameio_test` holds it there with the kernel's io watch.

- [ ] **Make the GUI test tooling RESOLUTION-AGNOSTIC.** The suite assumes 1280x720 in at least two places, which is what stops the default resolution being changed (and stops the tools running against a `video=`-booted guest). Known assumptions: `qmp_test.py`'s `QMPSession` starts the cursor at a hardcoded **(640, 360)** -- the centre of 1280x720, and the value `mouse_init()` resets to -- so every open-loop `goto()` would be offset at any other size; and `gui_flow.py` carries calibrated Start-menu numbers that have needed re-measuring three times already. **Newly REACHABLE rather than newly broken**: the `bochs` driver means a `video=`-booted guest is now one `make iso KCMDLINE=` away on the default `-vga std`, where before this only `VGA=vmware`/`VGA=virtio` could change the mode at all. `tools/tests/sweep/hires_test.py` runs clean at 1920x1080 today because it drives everything through `DebugConsole` (which injects input and reports geometry in guest coordinates) and never types a pixel of its own -- which is also the shape the rest of the suite would have to move to.

- [ ] **Retire `uui_button_group` once nothing needs it.** A standalone `uui_button` routes its own clicks now (press/motion/release on `uui_button_ops`), which is how QPushButton, GtkButton and a Win32 BUTTON all behave -- Qt's `QButtonGroup` exists for EXCLUSIVITY, not for delivering the press, so this toolkit's group is doing a job no real one does. It survives today only as a convenience for a grid of many buttons treated as one widget (Calculator's keypad, UI Demo's row). The work: move those callers to individual items and delete `uui_button_group.[ch]` plus its kernel-side twin. Not urgent -- both shapes work -- but the group is the one that should go, not the button.

- [x] ~~**`damage_sweep.py`'s `resize-shrink Terminal` step reports a real missed damage.**~~ FIXED 2026-08-20, and it was two separate things, neither of them a missed damage declaration.

  **The step was masking a compositor CRASH.** The sweep never got past it: `resize-shrink Terminal` killed the desktop, the sweep's next `by_title()` returned None, and the tool died with a `TypeError` before running its remaining seven interactions. The desktop was restarted by init within a frame, so `gui windows` afterwards showed a healthy machine with no windows and nothing pointed at a crash. Measured pre-existing against the previous commit (same failure, same `CR2=0x80c00fa000`, only the RIP moved).

  The cause: `comp_poison()`'s stated invariant -- *a live window's slot in the compositor's address space is never a HOLE* -- was written for a window being DESTROYED and silently did not cover one being made SMALLER. A shrink remaps the slot to fewer pages, but the compositor is a PROCESS and still holds the old width and height until it drains `WIN_EV_CLIENT_RESIZED` some frames later; its next blit ran off the end of the new mapping. `ugfx_blit()` faulted at exactly the pixel where the old size passed the new one -- CR2 decoded to pid 3, window 0, pixel 256000, against an old buffer of 670x450 and a new one of 560x380. `struct client_window::comp_span` is the fix: the slot's extent is a high-water mark that never shrinks while the window lives, and the tail beyond the live frames stays mapped to the poison page. A shrink now costs one frame of black at the bottom of the window instead of the desktop.

  **And 22 of the sweep's reports were not findings at all.** With the crash gone the sweep ran to completion and reported 12 violations. All of them were the verifier comparing two renders whose SOURCE had moved: a client window's content is another process's memory, written whenever that process likes -- there is no `wl_buffer.release`-style handshake in TWP, so `WIN_REQ_PRESENT` is a notification and not a promise to hold still. Terminal and Notepad blink a text caret; Calculator does not; every violation landed on the first two. `ugfx_verify_diff_masked()` excludes client CONTENT rectangles per pixel now, leaving chrome, the desktop, the taskbar, menus and the cursor -- everything the compositor draws itself, which is also where a missed damage declaration can actually originate -- fully verified. The sweep is 27 interactions, 0 violations.

  **Masking PER PIXEL rather than voiding the report is the part worth keeping.** The first attempt voided any report whose diff landed in client content, and the positive control caught it: a deliberately removed taskbar damage declaration produced a diff spanning a client window AND the taskbar strip underneath it, and voiding the whole report threw away the half that was genuinely verifiable. With masking, the same control reddens three checks, every one of them at y=700 -- the taskbar strip, exactly where it was broken.

- [ ] **On a machine with no invariant TSC, CPU percentages round to 0% for sub-tick work.** Accounting measures real elapsed time now (`kernel/include/kernel/clocksource.h`), but it can only be as fine as the live clocksource -- and where the TSC is unusable that is the 100Hz PIT, so anything finishing inside 10ms bills 0. Reproduce with `notsc` on the GRUB command line, or just boot under plain QEMU, which cannot offer an invariant TSC at all. Not a bug and not fixable in software: the honest fix is another clocksource with real resolution, which is what makes HPET (ACPI + real power/timer) worth more here than its rating suggests -- it works under plain TCG, where the TSC does not. Its discovery blocker went away on 2026-08-30; what remains is the driver.

- [ ] **`gfxbench`'s numbers are only meaningful under KVM or on real hardware.** Plain QEMU's TCG ignores guest memory types entirely, so a write-combined framebuffer behaves exactly like a cached one and the tool reports an implausible ~17 GB/s. This is not a bug to fix -- it is a permanent property of the emulator, recorded here because it has now cost two sessions. Use `make run KVM=1` / `python3 tools/lib/vm.py --kvm run "gfxbench 20"` for any framebuffer performance question, and treat a TCG number as evidence of nothing. `gfxbench` prints the live write-combining mechanism and whether the console is buffered beside its timings for exactly this reason. (The 2026-08-16 write-combining fix itself is SETTLED: confirmed on the maintainer's ASUS Zenbook UX305FA -- the GUI and the Shapes demo both run well now. The console-scroll regression that same change introduced is fixed and documented in `docs/decisions.md`.) **The console fix is now confirmed ON METAL too** (2026-08-16, same Zenbook, live ISO): `gfxbench 20` reports **1.8 ms** per scrolled text line against the 178.5 ms measured before it, with the console self-reporting as `buffered`. Note the bare-metal figure is ~3.6x the 0.5 ms measured under `--kvm`, and that gap is EXPECTED rather than a shortfall -- KVM honours guest memory types but its framebuffer is still host RAM, while a real one is a PCIe-attached surface where even a write-combined store is a bus transaction. So a KVM timing is the right tool for "did this get better" and the wrong one for "how fast is it"; do not quote a KVM number as a hardware target, which this file previously came close to doing.

- [x] ~~**`rammeter` doesn't appear at the physical console.**~~ RESOLVED 2026-08-20 by REMOVING `rammeter`, at the maintainer's request. The entry's own analysis was the argument: it ticked from `wm_render_frame()` only, the console has no repaint loop to hang it off, and the two obvious hooks were both worse than the gap. With the desktop in ring 3 a kernel-side overlay is also a second writer to a surface the compositor owns. `kernel/lib/rammeter.c`, `api/rammeter.h`, the `rammeter` boot flag and the `gfx_overlay_*` API that existed only for it are all gone; see `docs/decisions.md` for what it measured and what a replacement should look like.

- [x] ~~**Control Panel applets can't show hover.**~~ ALREADY FIXED, by the ring-3 GUI migration rather than by anything aimed at it -- recorded 2026-08-20 when the entry was checked against the code. `struct applet` no longer exists anywhere in the tree: Control Panel became System Settings, a ring-3 Toykit app whose controls are ordinary widgets, and `uui_radio_list` tracks `hovered` through its own `motion` op. The entry survived because nothing re-reads a bug list against a migration that deleted its subject.

- [x] ~~**`ui_checkbox` and `ui_radio_list` aren't in the focus ring.**~~ FIXED 2026-08-20, and the entry's names were stale: they are `uui_checkbox` and `uui_radio_list` in `userland/libs/ui/` since the ring-3 migration. The diagnosis held exactly as written -- both were act-on-contact with no keyboard behaviour, so a tab stop there would have been a stop that does nothing, which is also why a keyboard-only user could not toggle a checkbox at all.

  Both have `key`, `set_focused` and `accepts_focus` now. **Space toggles a checkbox** and nothing else does, which is what Win32, GTK and Qt all do (Enter belongs to the default BUTTON, not to the focused control). **The arrow keys move a radio selection and that IS the commit**, because arrowing is choosing on a radio group in all three -- there is no separate commit step, and the ends do not wrap (Win32 wraps, GTK does not; not wrapping cannot jump the selection across the whole list on a key repeat). Neither is an exception to `docs/gui-guidelines.md`'s press-then-commit rule: that rule exists so a press can be cancelled by dragging away, and a key has no drag.

  **The positive control found a second, older defect.** Disabling `uui_radio_list`'s `accepts_focus` should have made Tab skip it; Tab reached it anyway, because `uui_focus_next()`/`_prev()` walked to the next index unconditionally and NEVER CALLED `accepts_focus` at all. Five widgets declared that slot and nothing read it, so a listbox with no rows or a slider with no options was still a tab stop that did nothing -- the mirror of this project's usual ops-table trap, a slot present and ignored rather than absent and needed. The ring skips refusing widgets now, bounded by the item count so a ring where everything refuses clears focus instead of spinning.

- [ ] **`damage_hunt.py -j 4` loses VM SLOT 0 every run.** Reproduce: `python3 tools/tests/manual/damage_hunt.py --seeds 1 2 3 4 5 6 7 8 --random 20 -j 4` -- seeds 1 and 5 report ERROR every time (seed 1 with a `BrokenPipeError` partway through, seed 5 with a QMP `TimeoutError` at startup), while seeds 2,3,4,6,7,8 pass. Those two are exactly the seeds that land on slot 0 (`slot = index % j`), and seed 1 alone at `-j 1` passes with all 51 interactions, so it is neither seed-specific nor a kernel crash. Reported as `error` rather than counted clean since this session, so it is visible rather than silently reducing coverage. Likely slot 0's `.vm.pid`/`.vm.serial`/port 4445 being reused before the previous guest has fully gone; the other slots use per-instance names. Not diagnosed further.

- [ ] **`gui_regress.py`'s `uidemo` fails intermittently in the full parallel suite** with `RuntimeError: UI Demo reported no layout -- is this an older kernel?`, failing before its 15s spawn wait can matter. Measured 2026-08-16: roughly 3 failures in 6 full-suite runs, while `-k uidemo` alone and a 4-tool subset passed EVERY time (42/42 checks), on an unchanged kernel.

- [x] ~~Resizing a window by its grip sometimes doesn't take on the first drag~~ STOPPED REPRODUCING 2026-08-20, and the cause was never established -- recorded as a measurement rather than claimed as a fix. The symptom was a `resize-grow` followed by a `resize-shrink` starting from the *same* coordinates in `damage_sweep.py -v`, meaning the grow had moved nothing. It does not reproduce now: the sweep's shrink starts where its grow ended, and a focused loop of 8 alternating grip drags moved the window every time. The compositor crash fixed in the same change is a plausible cause -- a dead compositor cannot adopt a resize, and it died on exactly this step -- but that connection is NOT established, only consistent.

- [x] ~~**Kernel-side `fsformat tfs3` writes ~73 MB of zeroed inode tables (~3 s, and the host image loses that sparseness).**~~ DONE 2026-10-20 (2cb6a101): tfs3 v3 writes no group's tables until the group is used -- an inode-table high-water mark per group replaces zeroing ahead (`docs/design/tfs3-spec.md`). The text below is the old analysis. The host tool avoids it (skips fresh-image zeros, hole-punches on reformat); the kernel writes real zeros because it can't punch holes. Candidate fix: `ata_trim()` the table region instead, IF the drive guarantees deterministic-read-zero after TRIM (QEMU with discard=unmap does; IDENTIFY word 69 bit 5 is the honest gate). Until then it's a papercut, not a bug.

- [ ] The vmsvga HARDWARE cursor is off by default because it fights the relative PS/2 mouse (QEMU warps the host pointer). The display driver itself works. The configuration where a hardware cursor genuinely works is virtio-gpu + virtio-input below.

- [x] **Time sources -- DONE (2026-08-17).** `kernel/include/kernel/clocksource.h` registers PIT (rating 110) and TSC (300), and CPU accounting bills measured nanoseconds against whichever is live. See `docs/decisions.md`. The two pieces NOT done are both scheduled under ACPI + real power/timer, which is where they belong -- **HPET as a third clocksource** (it needed ACPI's HPET table to discover the base address; that table is found as of 2026-08-30, so only the driver is left) and the **`clock_event_device` half**, since timer EVENTS are still a fixed 100Hz PIT with no tickless idle. See that milestone's Details for why HPET matters more than its middle rating suggests. The original survey text follows.

- [ ] **~~Time sources -- the strongest candidate~~ (superseded above).** The tree names concrete clocks directly: `coarse_ticks()` (monotonic 100Hz, the scheduler's billing unit and `SYS_TICKS`) and the TSC (calibrated in `cpuinfo`, used by `gfxbench` and the relocation path). Three call conventions, no abstraction. ACPI + real power/timer (ACPI + real power/timer) brings HPET and TSC-deadline, which is the real trigger; a Linux-style `clocksource` (monotonic, resolution, "is it reliable across sleep") is the natural shape.

- [ ] **Stack block devices rather than hooking the filesystem, for M18 encryption at rest.** `block_device` is already shaped so a device can wrap another, device-mapper style, and encryption is size-preserving so it composes cleanly -- this is dm-crypt, and writing it as a block layer instead of as TFS3 hooks is the decision that is cheap now and expensive to undo later. Same for M36 swap. Note TFS2 deliberately calls `ata_*` directly, so a stacking layer covers TFS3 only; that is fine, TFS2 is legacy.

- [ ] **M16 block checksums are NOT simply a block layer, and that is the decision to make.** A block-level checksum layer has to put the checksums somewhere -- either shrinking the device's apparent size or carving a separate metadata area -- and that is a filesystem-shaped choice, not a transparent wrapper. It is why ZFS checksums inside the filesystem (it wants them beside the block pointers, which also gets it self-healing) while dm-integrity does it at block level and pays for a metadata region. Decide WHERE THE CHECKSUM METADATA LIVES before writing either half; the layering follows from that answer rather than the reverse.

- [x] ~~**`block.h` has ONE ACTIVE DEVICE, mirroring the VFS's one active backend**~~ DONE 2026-10-07 -- the same "one active X" call made twice, in both cases when only one existed. The tension with `partition.c` is RESOLVED and not the way this predicted: a partition is now a `block_device` that REPLACES its parent (`block_part.c`), so partitions are mountable one at a time with the singular active device intact. **The VFS half GAVE on 2026-08-25** and the block half only partly: `blk_part_create()` makes a device without making it active and a mount holds its own (read through `blkdev_*`), so two filesystems ARE readable at once -- but `blk_active()` still exists, and it is what `parttable`, `mkpart` and `fsformat` mean by "the disk". That last part is the ambiguity left to resolve.

  **Resolved 2026-10-07.** What was left of "active" turned out to be two things: an I/O path nobody called any more (`blk_read_sectors()` and the rest, removed), and one honest fact -- which device the ROOT is on. That is `blk_root()` and `blk_root_disk()` now, a name rather than an I/O path, and `parttable`/`mkpart`/`fsformat` default to `blk_root_disk()` because that is the disk a person means when they name none.

- [ ] **Interfaces that exist with exactly ONE implementation are the same problem seen from the other side, and this repo already flags them as unvalidated.** `struct win_transport` is called out in `docs/decisions.md` for precisely this; `win_server_ops` gets its second implementation in M41 stage 4. These matter more than the missing-interface cases above, because a wrong guess is already baked in rather than still open -- read the decisions entry before designing stage 4 around either.

- [ ] **Keep shaped, do not build (one implementation each).** Input (`mouse.c`/`keyboard.c`, PS/2 only; second arrives with M32 USB or virtio-input), audio (`speaker.c`, PC speaker; M34 sound card), networking (nothing today; M33), fonts (baked `font_ttf.c` tables; M21 runtime loading). Each stays concrete until the second one is real.

### ~~Memory protection hardening~~

      *How it works.* `tools/gen/genrelocs.py` extracts every absolute
      reference from a `ld --emit-relocs` link and emits it as a table
      (~7,400 fixups, 29 KB) that the kernel carries in `.krelocs`;
      `kernel/arch/x86_64/reloc.c` picks a base, copies the image,
      applies the table to the copy and repoints CR3 at the copied page
      tables. It runs from `long_mode_start`, before `kernel_main` --
      it moves the stack, so it cannot return into the frame that
      called it. The build fails if the table and the image disagree.
      `nokaslr` on the GRUB command line disables it.

      *Measured, not assumed.* 114 candidate bases on a 256 MB guest
      (~6.8 bits, against the ~6.5 predicted below); five consecutive
      boots gave five different bases, which is what makes the TSC
      fallback worth having; hardware entropy confirmed separately
      under `--cpu max`, where SMEP/SMAP also still engage. Eight
      KTESTs (suite `reloc`), and the whole suite passing on a
      randomized base -- 175 KTESTs, 8/8 ring-3 diagnostics, 3/3 fault
      tests, 13/13 GUI tools -- is what carries the claim that a
      relocated kernel actually works, since no test inside a running
      kernel can move the image out from under itself.

      *The scoping below got three things wrong, and the CR3 one is the
      interesting failure.* **CR3 DOES have to be repointed** -- not for
      any mapping reason (the boot tables identity-map the whole low
      4 GiB and already cover the new location) but because `paging.c`
      reaches them by LINKER SYMBOL, so after relocation
      `paging_enforce_wx()` writes into the copied table while the CPU
      walks the original. Nothing faults; W^X just stops applying. All
      six W^X KTESTs stay green with that step disabled, because they
      read the same symbol the code wrote -- only a check that asks the
      CPU for CR3 catches it. **`pmm.c` reserves two ranges, not one**,
      since a single span would swallow most of RAM on a randomized
      base. And **no `__bss_start` was needed**: `.bss` is copied rather
      than zeroed, which is what lets the caller keep its stack frame.

      *Still true from the scoping:* the base must stay in the low
      2 GiB (`-mcmodel=kernel`), and the copy is bounded by RAM and by
      the image's ~14.5 MB in-memory size, not by the random source.

      **The measurements below are from the 2026-08-15 scoping, kept
      because they are the part worth not repeating.**

      *Feasible, and the identity map is why.* VA==PA across the low
      4 GiB, so moving the image keeps it mapped and every PC-relative
      reference survives untouched. Linking the current objects with
      `ld --emit-relocs` and counting what lands in LOADED sections
      (`.text`/`.rodata`/`.eh_frame`/`.ktests`/`.data`) gives:

      | type | count | needs fixup |
      |---|---|---|
      | `PC32` + `PLT32` | 11,947 | no -- relative |
      | `32S` | 5,364 | yes |
      | `64` | 1,816 | yes |
      | `32` | 9 | yes |

      So **7,189 fixups**, about a 29 KB table -- small enough to embed
      in the image and apply at boot, which is Linux's `CONFIG_RELOCATABLE`
      shape (a build-time relocs tool over `--emit-relocs`, not a PIE
      link).

      *Two constraints found by measuring, not by reading.*
      `-mcmodel=kernel` (Makefile) makes every absolute reference a
      32-bit sign-extended immediate, so **the base must stay in the low
      2 GiB** -- a higher-half design is a different, much larger change.
      And the image is 2.3 MB on disk but **~14.5 MB in memory**, because
      `.bss` carries gfx's 13 MB back buffer; on a 256 MB guest that
      leaves roughly 92 slots at 2 MiB alignment, i.e. **~6.5 bits of
      entropy** (Linux's x86 physical KASLR gets ~9). Real, but modest,
      and worth deciding about before building rather than after.

      *Suggested staging, because a wrong fixup is a machine that does
      not boot.* (1) the build-time relocs tool plus a check that the
      table matches the image; (2) self-relocate with offset ZERO --
      nothing moves, so a failure there means the fixup code is wrong
      and nothing else; (3) turn on the random offset. Stage 2 is
      independently useful (it makes the kernel genuinely relocatable)
      and is the positive control for stage 3. `make debug` + GDB is the
      recovery path when a stage does not boot.

      *The three "also unresolved" items this scoping listed were all
      real, though not always for the reason given.* `pmm.c`'s
      reservation did need changing, but into TWO ranges rather than a
      wider one. `boot.asm`'s page tables living in `.bss` did force a
      CR3 reload -- not because the new location goes unmapped (it does
      not) but because `paging.c` names those tables by linker symbol,
      so after a move the code and the hardware disagree about which
      copy is live. And the copy stub did need to be position-
      independent -- satisfied by keeping it in C that runs entirely
      from the OLD image and only ever jumping into the new one at the
      end, in the two lines of assembly that adjust `rsp` and the call
      target.

### Measure desktop latency under heavy disk I/O, the yardstick for the three items below

A source review (2026-09-11) put responsiveness under I/O ahead of more
hardware support: the syscall gate runs with interrupts off and the
preemption guard is global, so a long filesystem operation stalls
pointer and keyboard delivery for its whole length. Nothing here
measures that yet. The measurement wanted is pointer-to-cursor and
key-to-echo latency while `stress` or a large copy runs, taken before
any of the three scheduler items land and again after each, so the
work is judged by the number it was started for. `tools/tests/sweep/ping_rtt.py`
is the shape (a round trip in microseconds, printed), pointed at input
instead of the compositor channel.

**BUILT 2026-09-12.** `tools/tests/sweep/latency_under_io.py` is the yardstick: it
samples a quiet baseline, spawns `/bin/diskbench`, and samples again
while it runs, reporting the compositor's `work`/`wake`/`ping`
distributions beside the kernel's per-syscall stall table
(`/bin/stalls`, `kernel.syscall_stall`). The first reference run, on a
`--kvm --cpu host,+invtsc` guest:

| | quiet | loaded |
|---|---|---|
| `wake` avg | 7.8 ms | **77 ms** |
| `wake` max | 10.0 ms | **207 ms** |
| `ping` max | 10.3 ms | **209 ms** |
| `write` worst handler | 857 us | **220 ms** |
| `open` worst handler | 14 us | **179 ms** |

Two findings worth carrying into the work below. **`work` got FASTER
under load** (388 -> 292 us average) -- when another process holds the
CPU the WM does no work at all, so every frame it eventually runs looks
quick and only the overshoot moves; `wake` is the number to read.
And **the effect and the cause agree**: the worst wake and the worst
ping land within 6% of `write`'s worst handler, measured by two
instruments that share no code.

**AND THE EMULATOR OVERSTATES IT BY ABOUT 60x, SO THE YARDSTICK IS THE
LAPTOP.** The same `diskbench --size 32` on the bare-metal ASUS
(2026-09-12, real SSD, real invariant TSC at 997 MHz):

| worst handler | QEMU/KVM | ASUS |
|---|---|---|
| `write` | 220 ms | **3.8 ms** |
| `open` | 179 ms | 2.3 ms |
| `unlink` | 143 ms | **14.5 ms** (the worst on hardware) |
| `listdir` | 5.3 ms | 9.0 ms |

The SHAPE is what to aim at rather than any single figure: of 22,528
calls, **18,246 finished under 2 us** and the whole problem is a tail of
48 calls over 2 ms, 8 of them over 8 ms. So most syscalls cost the
machine nothing and a handful cost it several frames -- which is the
distribution an interruptible gate exists to cut, and a mean would have
hidden completely. Judge the work against the tail on hardware; the
emulator's numbers are useful for seeing the effect at all, not for
sizing it.

What is NOT measured is pointer-to-cursor and key-to-echo latency
specifically -- the `ping` round trip is the client-responsiveness
proxy standing in for it. An input-path probe is still worth building if
the numbers after the trap gate are ambiguous.

### Storage waits, userfs, shared memory, the window server's kernel side and signal delivery audited

**DONE 2026-11-14, the sixth area**: the code left unaudited when interrupts went on inside syscalls by default. Read-only reviewers by area, each challenged by a skeptic: 23 reported, 22 stand (one, a usb-storage cancel failure, unsure). The maintainer's picks: all 22, area by area; one sleeping lock per address space (Linux's `mmap_lock`); an FXSAVE area in the signal frame; a timed-out disk command resets the device, retries once, then the device is dead.

**Shared memory and mmap, FIXED 2026-11-14** (`docs/conventions/INDEX.md`, the address space's lock):
- The data limit counted shm only when the object came SECOND: an object made first let a later anonymous map or heap grow past `RLIMIT_DATA`. `mm_data_allows()` counts the process's objects itself now. `mmlimit_test`'s `shmfirst` probe: red (child exit 1) with the count removed, green with it.
- shm's tables had no lock: an open, grant or unlink looked an index up and used it after a gap where a close could free the slot and a create reuse it (a NULL dereference, or another object handed out), and two creators of one name both won (`SHM_EXCL` broken, both uncharged). The preemption guard is the tables' lock now; a lookup that uses an object takes its reference in the same step; a create allocates outside and publishes under the guard, asking the name and the limit again. Fixed BY SHAPE.
- mmap held no reference on an shm or file descriptor across its work (`fd_get_held()` now); munmap released pages before retiring the region, so a sibling's fault re-mapped one; the region list's regrow freed an array a preempted sibling pointed into. The address space's lock covers mmap, munmap, the break, the DMA and BAR maps, fork's copy and fault-in; a file fault-in drops it across the read. Fixed BY SHAPE; KTEST 1269/0 and the userland suite 141/141 with it, and no `taken from atomic context` line.

**Signals, FIXED 2026-11-14** (`docs/conventions/INDEX.md`, the signal frame's FPU state):
- The frame saved no FPU/SSE state, so a handler that wrote an XMM register changed it for the code it interrupted. It carries an FXSAVE image now; the handler starts clean; sigreturn masks MXCSR. `sigstate_test`'s `fpu` probe: red (xmm7 changed) before, green after.
- A pending signal whose disposition had become an ignoring one still ran the default action, which terminates: a SIGCHLD left pending under a block and a handler killed the process when it was reset to `SIG_DFL` (exit 145). Delivery asks the disposition again. `sigstate_test`'s `ign` probe: red, then green.
- The raise tested the target's state and rewound its trapframe with interrupts on, so a wake in between left a re-issued syscall with the wake's value in RAX -- another call. One step with interrupts off now. Fixed BY SHAPE.
- Delivery at syscall entry failed any call without `SA_RESTART` with `-EINTR`, including one that never waited -- a SYS_SIGRETURN so failed ran into the restorer's `ud2`. Only a call a signal wake rewound may fail now (`SIG_FRESH_SYSCALL`). Fixed BY SHAPE; `signal_test`'s EINTR and SA_RESTART checks still green.

**userfs, FIXED 2026-11-14, all by shape** (`smb_test` 25/25 against Samba on loopback, KTEST and the userland suite green):
- A caller waiting with the mount's lock dropped missed the mount's removal when the daemon's reply had already finished its request, and went on with freed state (a listing asked for its next page). The failed retake of the lock is read before the done test, and a listing stops when its mount went.
- `QUERY_FSINFO` read a mount slot with nothing pinned and described a share whose state an unmount had freed. The slot's backend and state are read once, and `userfs_describe()` finds the state in its own table by address before touching it.
- A dead daemon's pid stayed its share's server, so a later process given that pid could take the share's requests (a sign-in's password among them) and answer them. The server is its address space now: its exit drops it (`userfs_space_gone()`), failing queued calls with `-ENOTCONN`.

**The window server's kernel side, FIXED 2026-11-14** (`kernel/proc/win_surface.c`):
- Revoking the holder (a compositor's death or re-registration) left the lessee mapped onto the scanouts, untracked once `g_count` was cleared. A revoke puts the lessee and an ex-lessee on the scratch frame now. KTEST `winshare`'s new check: red (still on the framebuffer) before, green after.
- A mode change freed the old scanouts first and re-mapped the holder after, with ring 3 free to run in between (the call is preemptible); the lessee stayed on the freed frames until the compositor's next lease. `win_surface_remode_prepare()` puts everyone on scratch before the driver runs, presents are no-ops until `win_surface_remode()`. KTEST `winshare`'s mode-change checks.
- The lease looked its lessee's address space up and published it outside any guard, the deferred unmap tested `g_stale` and then walked a table an exit had cleared (physical page 0 read as a PML4), and grant raced a VT hide. Every grant and lease entry is one guarded step now, FB_LEASE looks the space up inside it (`win_surface_lease_pid()`), an exiting process is dropped again once no lookup can find it, and a stale lessee is unmapped with the geometry it was mapped with. Fixed BY SHAPE; `fullscreen_test` 24/24, `modeset_test` 18/18, `compositor_death_test` 11/11.

**Storage, FIXED 2026-11-14, all by shape** (QEMU completes every command, so no gate test reaches a timeout; `ahci_test` 19/19, `nvme_test` 15/15, `virtio_boot_test` 11/11, `usb_storage_test` 12/12):
- An AHCI command that timed out stayed issued, and the next caller filled the same bounce buffer and command table under it -- one LBA's data could land at another, or a read return another sector's bytes. A timeout now takes the port back (stop; COMRESET if the engine will not stop), retries once, and a port that cannot be taken back makes the drive dead -- libata's error handler's shape, the maintainer's pick. An NCQ round that cannot be stopped does the same.
- virtio-blk handed a timed-out request's buffers back while the device could still write them, and its one discard segment was filled outside the request lock. A timeout resets the device (`virtio_reset()`, which takes every buffer back) and retires it; the segment is filled under the lock.
- xHCI's command ring had no lock, so two threads' commands took each other's completion and slot id; and the event drain's one-consumer guard was a test and a store. A per-controller `cmd_lock` from arming to completion; the guard is an atomic exchange.
- usb-storage ignored a failed endpoint cancel and reused the buffer the TD still pointed at (the skeptic's one "unsure"). The buffer is pinned and the device takes no more I/O.

Proven red first: 4 (the shm-first data limit, the FPU frame, the ignored SIGCHLD, the revoked lessee). The other 18 are fixed by shape, like a third of the earlier areas'. A throttled QEMU drive (`throttling.bps-write`) could push an AHCI command past its timeout and turn the first storage finding red; not built.

### The removable-media parsers audited

**DONE 2026-11-12, the third area of the maintainer's audit queue.** automountd mounts a stick on plug-in, so every parser of what a stick or a USB device says is hostile input in ring 0 with no user action. Scope (the maintainer's pick): partition tables, `fs_ident`, FAT32, exFAT, ISO 9660, tfs3's on-disk structures, and the device side -- USB descriptors, SCSI replies, HID, UAC. Method: four read-only reviewers by parser family, then a host harness that compiles the REAL sources under ASan + UBSan over a crafted image per finding -- red before the fix, green after -- now `mediaparse_hostcheck.py` and `usbdesc_hostcheck.py`, both in preflight. tfs3's two run as KTESTs on a crafted in-RAM volume.

**Proven -- red with the fix removed, green with it:**
- **A UAC descriptor with five playable formats panicked the kernel on plug-in.** The default was chosen whether or not the table of four held it; compaction then kept no format, the parse still succeeded, and the bind divided by the empty format's zero subslot (`sound_usb.c`'s `FB_OFF / a->stride`, a #DE in ring 0). The default is now one the parse stored, and a stream left with none is refused. `usbdesc_hostcheck.py`.
- **A READ CAPACITY of 2^64-1** gave the stick a size of 0, and one past 2^61 blocks a wrapped one. Refused in `scsi.c`.
- **A FAT32 directory whose chain loops** -- every entry deleted, or live ones -- listed forever under the mount's lock. Bounded by the specification's 65,536 entries.
- **A FAT count times FAT size past 32 bits** put the data region inside the FAT. 64-bit, and more clusters than FAT32 allows is refused.
- **A FAT32 directory at cluster 1**: a create in it wrote into the FAT.
- **A FAT32 file claiming 2 GiB on one cluster**: its first append zero-filled the volume (4.39 M sectors written). A chain shorter than its file is refused, for writes and truncates.
- **A '/' in a FAT32 name** reached ring 3 as two components. All three backends now share ISO 9660's rule (`k_path_component_from_disk()`, with a KTEST); exFAT, which could hand out "..", by shape.
- **A FAT32 shrink over a directory holding itself** doubled its stack to a 128 MiB request. Each directory is walked once.
- **GPT entries smaller than 128 bytes** read past a stack buffer into what `QUERY_PARTITION` hands ring 3. The header is refused; entries whose extent wraps in 512-byte sectors are skipped, and an MBR entry past 32 bits on a 4K device is refused rather than truncated.
- **`fs_ident`'s NTFS label walk** wrapped `a + len` in 32 bits and never ended -- inside every block-device listing -- and its value offset read past the heap buffer into the label. 64-bit.
- **A tfs3 tree aliased under itself** made one delete read its leaf 1024 times and free a million entries (10^9 with three levels). The first block already free, or the volume's own, ends the walk (`docs/decisions/storage.md`); a batched delete's list is bounded by the volume. KTEST `a delete of a tree aliased under itself stops at its first block already free`.
- **A refused block was discarded anyway** -- found while fixing the last: a crafted table naming the inode table got it TRIMmed to zeros. Only a freed block is discarded now. KTEST `a delete discards nothing of the volume's own that a crafted table names`.

**Fixed by shape, NOT reproduced** -- each needs a crafted exFAT entry set or a crafted USB device the gate does not have:
- exFAT: every FAT chain bounded by the cluster count and every directory by 256 MiB (a looping directory claiming 2^40 bytes spun); its check queues each directory once (a self-holding one grew the queue until the heap ran out).
- USB: a claim is dropped when its device detaches (the next device in the slot arrived claimed by the old holder -- usbfs's `usbdev_remove()`); interfaces bind from the device's own descriptor copy (a hub's children overwrote `g_desc_buf` mid-bind); ep0's packet size is one USB allows, 2^9 at SuperSpeed (a shift by the device's byte was undefined -- Linux's "Invalid ep0 maxpacket"); endpoint number 0 is refused for a data endpoint; a reconfigured interrupt endpoint frees its old report frame once the controller has the new one; device strings keep printable ASCII only (a control byte reached dmesg).

**Found and left**, each on the roadmap or below: tfs3's journal replay writes any block of the stick at mount, inside the stick only; a hub or stick that never answers holds the poll loop (no per-device time budget); the xHCI endpoint table is fixed at 10 per controller and a failed configure keeps its frames (deliberately -- a late DMA into a reused frame is the reset `xhci_disable_slot()` quarantines for); FAT32's free count can be pushed up by one per delete of a crafted chain, so `df` is off; an LFN with an embedded NUL truncates its name.

**libFuzzer found nothing the reviewers had not.** Its first 10 minutes (8 workers, ~7.4 M runs, 1,826 edges) never built a looping chain or a wrapped field; every red came from a finding turned into a crafted image. A second 10 minutes on the fixed sources, seeded with those images, reached 2,025 edges and found nothing. `mediaparse_hostcheck.py --fuzz` keeps it for longer runs.

### The syscall boundary and the sandbox audited

**DONE 2026-11-12, the second area of the maintainer's audit queue** (after locking and interrupts in syscalls), run the same way: four read-only reviewers by lens -- sandbox escapes, user memory, argument validation, kernel data reaching ring 3 -- each challenged by a skeptic, then a red test and a fix per finding in the main session. 26 reported, 1 refuted, 19 distinct once the lenses' duplicates merged. Every one is fixed; the tests are in `usertest_run.py`.

**Proven -- red with the fix removed, green with it:**
- **A wakeword kept a raw frame address through an `munmap`**, so the kernel's later bumps wrote into whoever owned the frame next. The frame is pinned while registered (`pmm_frame_pin()`; Linux's `pin_user_pages()`), and the sound driver's page the same way. KTEST `futex: a registered wakeword keeps its frame`.
- **A non-canonical RIP, RSP or FS_BASE from ring 3 faulted in ring 0**: `SYS_SET_TLS`, a thread's entry, stack and tls, a signal handler or restorer, a forged sigreturn frame. One unprivileged call stopped the machine under KVM (`PANIC: General protection fault`). `uaddr_is_user()` refuses each; a forged frame kills only its program. `canon_test` (the sigreturn probe is evidence under `--kvm`).
- **A `/tmp` write at 8 TiB spun the kernel forever**; other huge offsets indexed a NULL chunk table or aliased chunk 0. `RAMFS_MAX_BYTES`, Linux's `s_maxbytes`. `bigoff_test`.
- **`SYS_PROC_INFO`, `SYS_LISTDIR` and `SYS_QUERY` copied kernel stack out** in a name's tail, padding and a record's unused end: 50 of 50, 3200 of 3200 and 8 of 392 dirty. Zeroed before they are filled. `leak_test`.
- **A read-only private anonymous mapping escaped `RLIMIT_DATA`**, and so did **shm objects**; an **`mmap` near 2^64** wrapped into an unfindable region, and an **`munmap` whose length wraps** was accepted. `mmlimit_test`; `docs/decisions.md`'s data-limit entry has the widened rule.
- **An ELF with two segments over the same pages** replaced and leaked frames. Refused; nothing the toolchain builds shares a page (566 ELFs checked). `zerolen_test`.
- **A zero-byte `read` popped a byte from a pipe.** A zero count is answered with 0 before any op runs. `zerolen_test`.
- **Unveil was matched case-sensitively** while FAT32 resolves names without case: `/boot/GRUB/grub.cfg` passed a hidden `/boot/grub`. Matched both ways, and both must allow. `unveilcase_test`.

**Fixed by shape, NOT reproduced** -- each needs a device, a volume or a widened window the gate does not have:
- `SYS_GETTIME`'s padding byte (zeroed; `leak_test` cannot see it -- it read 0 without the fix).
- A USB isochronous buffer mapped to ring 3 unzeroed, and `SYS_USB_CONTROL` copying `len` bytes for a short reply -- it returns what the device sent now, which is what its ABI comment already said.
- `SYS_SETTING` checked one copy of the message and acted on a second (a double fetch): one copy now.
- `SPAWN_SANDBOX`'s arm was keyed by process, so a sibling thread's spawn could take or wipe it: keyed by thread, claimed under the guard.
- exFAT sized its cluster count in 32 bits: a size past the format's own maximum is refused.
- A zero-byte `write` to a file (libc's wrapper never makes the call).

**Refuted**: `QUERY_KSTACK` handing kernel stack addresses to ring 3 -- deliberate: it is a stack diagnostic, behind `PROMISE_QUERY`, which no hostile-input sandbox keeps, and the record is zeroed first. With no user model and a kernel mapping shared into every address space, hiding kernel addresses buys nothing yet.

### The compositor should use the hardware cursor plane instead of a software sprite

`display_driver` has had `cursor_define`/`cursor_move`/`cursor_show`
since vmsvga, and virtio-gpu implements them on its own queue -- but
nothing calls `gfx_hw_cursor_*()`. The ring-3 WM draws a sprite into the
framebuffer and maintains the bookkeeping that erases it again
(`prev_cursor_*`, `damage_cursor()` in `userland/apps/system/toywm/wm_render.c`).

Moving the pointer to the plane means a `win_proto` request the
compositor can call, and the sprite path standing down when the display
reports `DISPLAY_CAP_CURSOR` -- which is the delicate half: that
bookkeeping is what a stranded-sprite bug already came out of, so it has
to be disabled cleanly rather than bypassed. The payoff is that pointer
motion stops costing a damage rectangle, a transfer and a flush; on a
NEEDS_FLUSH device that is two virtqueue round trips per mouse move.

Until then `hwcursor` (the shell command) is the only caller, and it
exists so the plane has one at all.

### An Intel display driver: fastboot readout, cursor plane, backlight, power well

Built 2026-09-02 against the test laptop's Broadwell GT1 (`8086:161e`).
The readout on first boot, which is what the write paths were written
against: pipe A enabled with `PIPESRC` 1919x1079, the primary plane in
BGRX8888 at stride 7680 and surface 0, the GGTT entry behind it
`0xde000001` (16 MiB into a 32 MiB stolen region -- present bit only),
the backlight in PCH-override mode at period 937 and duty 937, the
power well already held by `HSW_PWR_WELL_CTL_BIOS`. `config set
brightness 40` then read back 40 through the PWM register and 100 put
it back. `docs/decisions.md` has the design; the KTESTs cover the two
encodings and the QEMU decline.

### A page flip on vblank: three scanouts and a buffer age over the framebuffer grant

Built 2026-09-02: `DISPLAY_CAP_FLIP` with `scanout_count`/
`scanout_at`/`flip`/`scanout_live` on `display_driver`, two extra Intel
scanouts in system memory behind GGTT entries past the cursor's (2025
pages each at 1080p, write-combining by PAT), `WIN_REQ_FB_MAP` mapping
every scanout at `WIN_FB_BUFFER_STRIDE` and returning the back index,
`WIN_REQ_FB_PRESENT` flipping without waiting and handing back the
buffer that is neither live nor pending, and a damage ring in
`ugfx_screen_present()` for the buffer age. virtio-gpu creates two
extra resources beside its first and flips with `SET_SCANOUT`, which is
what lets the headless suite drive the three-scanout path. The
two-buffer version that waited was built first and torn worse than no
flip; `docs/decisions.md` has why. `gui fb` reports the flips.

### Screen blanking: the backlight off on idle or lid, never persisted, and any key or motion brings it back

**BUILT 2026-11-10 for idle.** The desktop keeps a second clock beside
the saver's -- **Turn off the screen after** (`desktop.screen_off`, 10
minutes by default, 0 = never), Windows' "Turn off the display after"
and KDE's Screen Energy Saving -- and asks the kernel for a TRANSIENT
off (`SYS_DISPLAY_POWER`); the first key or motion turns it back on, and
so does a panic. On the Intel driver (gen8, the ASUS) the panel's own
eDP sequence goes down -- backlight, pipe, DDI, panel power -- and back
up with link training, i915's order, split out of the native modeset
(`intel_modeset_panel_power()`); measured on the ASUS: down in 60 ms,
back in about 0.25 s, trained at the first settings. A driver without
that sequence dims the backlight to 0 instead; hardware with neither
refuses, and the desktop stops asking until the setting moves.
`system.brightness` is never written, and a brightness set while dark is
the level to come back to. `display off|on|status` is the same switch
from a shell. Left: the lid (an ACPI device, after uACPI), and the
panel's power on gen9.

### Task Manager memory that adds up: private per process, a Kernel row and a Shared row

Asked for 2026-10-04 after the Kaby Lake desktop showed 159.5 MB in use
and processes summing to ~103 MB. Two causes, both measured: a
process's `MEM` is `vmm_user_bytes()`, EVERY page mapped into it -- so a
window buffer counts in its app AND in toywm, and toywm's 91 MB includes
the three scanouts (one of them stolen memory, not RAM at all) -- while
kernel memory (the 17.6 MB heap, gfx.c's 14.1 MB console back buffer,
the flip's two 14 MB scanouts, page tables, DMA rings) is in no row.
Windows' Task Manager shows the PRIVATE working set and "Hardware
reserved"; Linux's `smem` splits a shared page by PSS. The shape here:
a private column (frames with one mapper and no shm object), a Shared
row (shm and granted frames, counted once), a Kernel row (used frames
minus both), so the rows sum to "in use". Mock up before building.

BUILT 2026-10-04, mockups M1 + M2 chosen, with Graphics as its own row:
`struct vmm_audit` gained `private_bytes` (PSS for copy-on-write) and
`shared_bytes` (borrowed, managed), reported per process by a new
fact, `QUERY_PROCMEM`; `QUERY_MEMINFO` gained `shm_bytes` and `graphics_bytes`
(a display driver's new `ram_bytes` op plus gfx.c's back buffer);
`base/umemcomp.h` makes the four rows; Performance › Memory draws them
in `uui_stackbar`, Processes shows Private and Shared columns with
Kernel, Graphics and Shared memory rows under System, and `meminfo`
prints them. Measured in QEMU: apps 17.0M, shared 7.4M, graphics 3.5M,
kernel 38.3M of 66.3M -- the kernel row is mostly the 9 MB image, the
RAM-sized process table, stacks, page tables and the caches.

### Intel gen9 on the Kaby Lake desktop over HDMI: readout, adopt, GMBUS EDID, scaler modes, HDMI modeset

The third test machine (a Lenovo desktop, HD 630 `8086:5912`, one
monitor on HDMI at 2560x1440) ran on vesafb: the driver refused any
device outside `BDW_IDS`. Gen9 keeps gen8's display OFFSETS with
different FIELDS -- `PLANE_CTL` format in 27:24 (XRGB8888 = 4) and
tiling in 12:10, `PLANE_STRIDE` in 64-byte units -- and adds a display
buffer (DDB, `PLANE_BUF_CFG`/`CUR_BUF_CFG`) with per-plane watermarks:
a plane with no DDB slice fetches nothing. Clocks are `DPLL_CTRL1/2`
and `DPLLn_CFGCR`, not `PORT_CLK_SEL`/`LCPLL`; the scaler is
`PS_CTRL`, not `PF_CTL`. Linux's shape is i915's `skl_*` path plus
fastboot (inherit the firmware's mode); Windows runs the Basic Display
Adapter until the vendor driver loads. The stages, one flash each:

1. **1a, readout.** BUILT 2026-10-04: `intel_gen9.c` logs the planes,
   DDB and watermarks, transcoders, DDI buffers, DPLLs, power wells and
   GMBUS. On the desktop: pipe A at 2560x1440, the plane XRGB8888,
   linear, stride 160 (x64 = 10240), surface 0 in a 32 MiB stolen
   region; `PLANE_SURFLIVE` reads 0x20 in its low bits even on an off
   plane; the plane owns DDB blocks 0-445 and pipe B's off plane
   446-891, the cursor NONE; transcoder A on port D in HDMI mode, 8 bpc,
   2720x1481 total (CVT-RB); DPLL1 in HDMI mode, DCO 9660 MHz / 8 =
   5 x 241.5 MHz; the pipe scaler already on at 1:1; GMBUS's last
   transfer was the firmware's own EDID read (address 0xA0).
2. **1b, adopt.** BUILT 2026-10-04: claimed at the firmware's mode with
   CURSOR and FLIP only. The cursor's 32 blocks are carved from the end
   of the plane's slice (414-445, i915's placement) with a level-0
   watermark; scanouts start 256 KiB-aligned in the GGTT
   (`skl_plane_min_alignment` for linear), where gen8's are packed.
3. **2, EDID over GMBUS** on the pin pair the active DDI uses (SKL: DPB
   pin 5, DPC 4, DPD 6), so `lsdisplay` names the monitor. BUILT
   2026-10-04 (`intel_gmbus.c`): DDI D's pin 6 answered 128 bytes, a
   DELL U2515H, and the firmware's timing -- the transcoder's porches and
   DPLL1 decoded to 241.5 MHz -- MATCHES its preferred timing to the kHz.
4. **3, scaler modes**: BUILT 2026-10-04, after the scattered
   generation checks became `struct intel_gen_ops` (a review's point:
   a missed `if` is how a gen8 write reaches gen9). A smaller mode is
   `PIPESRC` and `PLANE_SIZE` shown through scaler 0 -- live, no pipe
   cycle, as i915's fastset does -- HQ mode, the medium filter and
   i915's phase formula; native restores the firmware's own scaler
   state (`PS_CTRL` 0x90800000, its PROGRAMMED coefficients). Confirmed
   by eye: 1920x1080 filling the Dell, 1280x1024 pillarboxed 380 px a
   side, native back.
5. **4, an HDMI modeset, with real lower modes**: BUILT 2026-10-04
   (`intel_gen9_modeset.c`), one mechanism per flash behind
   `kernel.intel_cycle` -- `pipe` (planes, transcoder, DDI function),
   `link` (also the DDI buffer; HDMI has no training), `native` (also
   DPLL1, its dividers recomputed by a port of `skl_ddi_calculate_wrpll`
   that reproduces the GOP's 0x80800192/0x2a4 from 241.5 MHz alone).
   REAL modes are the sizes the EDID lists -- established, standard and
   the CEA extension's video descriptors (read: the GMBUS read is 256
   bytes when the base block says an extension follows) -- that the
   DMT table can time, at or below the native clock; the rest of the
   ladder stays scaled. On the Dell: real 640x480, 800x600, 1024x768,
   1280x720, 1280x1024, 1920x1080; scaled 1600x900, 1366x768. Confirmed
   by eye with the monitor's own input notice: each cycle back, real
   1920x1080 (148.5 MHz, 8910 MHz / 12) and 1024x768, scaled 1600x900
   from a real mode (native re-lit first), and a boot with 1920x1080
   stored. NOT reprogrammed, and safe only BELOW the firmware's mode:
   the DDI buffer translations, TRANS_CLK_SEL, watermarks/DDB and
   CDCLK -- a mode above it would need all four.

### Pace composing to the vblank

**WHAT IT BUYS HERE IS CPU, NOT LATENCY -- this entry first promised the latter, and the code said otherwise (2026-10-18).** Mutter's "dynamic max render time" and KWin's latency policy start each frame just before the flip deadline because those compositors are paced to the vblank: one frame per refresh, composed right after the vblank, so input arriving later in the refresh misses it. toywm is not paced. It composes as soon as damage arrives and flips in MAILBOX mode (the Intel driver writes `DSPSURF`, latched at the next vblank; a later write replaces it), so the newest input is always what the next vblank shows -- already the least latency there is. What it costs instead is every frame composed between two vblanks except the last: work the panel never shows.

`gui compositor` now counts those ("composed within a refresh of the frame before"). An injected `guictl drag` composed 180 of 183 frames inside a refresh of the previous, but injected input arrives as fast as toywm takes it, so that was only an upper bound.

**MEASURED BY HAND, 2026-10-19**: Notepad dragged with a USB mouse on the ASUS, the counter reset first -- 8161 frames composed, 8143 of them within a refresh of the frame before; damage-limited p50 1.6 ms, p99 2.3 ms; about 13.8 s of composing in all. The drag was not timed, but 8161 frames at 60 Hz would be 136 s of showing them, so most were never seen: the compositor composes back to back while the mouse moves. Worth building for battery.

**THE CAP IS BUILT (2026-10-28)**, the half of this that needs no
vblank: toywm composes at most one frame per refresh (the EDID's, else
60 Hz) -- the first change after a quiet moment at once, everything
arriving within a refresh of the last frame folded into the next one,
the hardware cursor never held back (`userland/apps/system/toywm/wm.c`, "FRAMES ARE
PACED TO THE REFRESH"; `tools/tests/gui/frame_pacing_test.py`). Under QEMU a fast
window drag went from 216 frames a second to 74 against a 75 Hz monitor.
What is left is the ALIGNMENT below, which turns the CPU saving into a
latency one too.

Building it needs the kernel to say where the beam is -- the pipe's scanline register (`PIPEDSL`) and the mode's timings give the time to the next vblank, which is how i915 computes vblank timestamps -- exposed to the compositor, with QEMU's displays answering "unknown"; then toywm composes at the next vblank minus the p99 render time, folding the input that arrives meanwhile into that one frame.

**BUILT 2026-10-31.** The display driver's optional `vblank` op (Intel:
`intel_vblank()`, from `PIPEDSL` and the transcoder's timing registers,
the period from the pixel clock, nothing while the transcoder is off --
a calibration against successive vblanks, built first, locked onto
18-20 ms on the ASUS's 16.67 ms panel and held a restarted desktop's
first frame for minutes; removed 2026-11-24) is the `QUERY_VBLANK` fact
(`config get vblank`); toywm starts each frame at the next vblank less
the most a frame cost in the last 16 and 2 ms (`wm.c`). `gui compositor`
reports frames shown, frames replaced before a vblank showed them, and
the lag from a change being owed to the vblank that shows it; `gui drag
... STEPS HZ` paces injected moves like a mouse. **Measured on the ASUS**
(`tools/bench/vblank_pacing.py`, 2 s drags of Notepad at 250 Hz, four runs a
mode): pacing to the refresh alone showed 116 of 120 refreshes every run
-- the cap, at an unknown phase, skips one every half second -- with the
change-to-shown lag p50 22.4-23.5 ms and p99 31.8-32.5 ms; paced to the
vblank, 120-121 shown, p50 15.4-16.2 ms, p99 18.3-18.6 ms, none
replaced. A lone change (7 Hz moves, 35 each) was level within noise:
p50 9.0-10.5 against 10.1-10.4 ms. Machines without the op -- QEMU, the
X99's GOP framebuffer -- keep the refresh cap.

### Runtime mode switching: a display driver can set a mode after boot

virtio-gpu can program a mode -- that is what its probe does, and what
makes `video=<W>x<H>` work there. It does not advertise
`DISPLAY_CAP_MODESET` because a mode change AFTER boot would allocate a
new framebuffer and free the old one, while `gfx.c` caches the surface
pointer it got at `gfx_init()` and `win_surface.c` has mapped those
frames into the compositor. Both would keep writing into freed memory.

Built 2026-09-02: `kernel/core/screen.c` is the one ordered function,
`system.resolution` the setting that calls it, `WIN_EV_SCREEN` the
notification, `win_surface_remode()` the padded re-grant and
`wm_screen_changed()` the compositor's re-layout. All three QEMU
drivers advertise `DISPLAY_CAP_MODESET`; the Intel driver does not
(the next stage). `docs/decisions.md` has the design and what was
measured; `tools/tests/gui/modeset_test.py` is the check.

### Initcall levels: drivers declare a boot slot instead of being called by name from `kernel_main()`

Linux's shape: a linker section collects `DRIVER_INIT(core, foo)` and
the core runs each level in turn, with link order deciding within a
level. This repo already has the machinery -- `.ktests` is exactly that
trick.

Not built yet, on purpose. The problem ordering mistakes actually caused
was that they failed SILENTLY, and that is fixed
(`kernel/include/kernel/bootstage.h` panics naming the caller). What is
left is the ergonomics of `kernel_main()` being edited for every new
driver -- which is a cost worth paying while the list is short enough to
read, because the list is also the best documentation of boot that
exists. Build this when a third driver needs a slot and the ordering
argument is being had for the third time, not before. Note that levels
alone do not express dependencies: Linux needs `-EPROBE_DEFER` on top
for that, which is its own project.

### A Local APIC, and MSI-X interrupts on top of it

virtio-input uses legacy INTx, because MSI-X is not deliverable on this
kernel: an MSI interrupt is a memory write the device performs to
`0xFEE00000`, and it is the **Local APIC** that turns that write into a
CPU vector. This kernel has no APIC code at all --
`kernel/arch/x86_64/irq.c` is the 8259 PIC's 16 lines with a handler
chain per line.

What a LAPIC would buy, in rough order of value: MSI-X (no shared lines,
so no "was it me?" ISR read, and one vector PER VIRTQUEUE rather than
one per device); more than 16 interrupt vectors; a per-CPU timer better
than the PIT; and it is the prerequisite for SMP, which is the real
reason to want it. What it costs: enabling the LAPIC, moving IRQ routing
to the I/O APIC, and keeping the PIC path working for a machine that
has no APIC. **The ACPI half of that is already paid** (2026-08-30):
the MADT is parsed, the Local APIC address is known including the
type-5 override, and the I/O APIC count is reported. What the MADT walk
does NOT yet read is the type-2 interrupt source overrides, which is
what says an ISA IRQ number is not the GSI -- a loop body in
`acpi_madt_init()`, and the thing that makes this work on real hardware
rather than only on QEMU's default machine.

Worth doing before a NIC, since a busy network device is where per-queue
interrupts start to matter. Not worth doing for input, which is why INTx
was the right size here.

### Re-key `/usr/share/kbs` layouts to evdev keycodes, removing the input core's translation table

The canonical input event is an evdev keycode
(`kernel/include/kernel/input.h`), but the keyboard layout files are
keyed on AT set-1 scancodes, so `input_report_key()` translates keycode
-> set 1 before feeding the existing state machine. The table is small
(codes 1..83 are identical; only the 0xE0-prefixed block needs
entries), and it is the seam's one piece of legacy.

Removing it means regenerating `/usr/share/kbs/*` keyed on evdev codes --
`tools/gen/gen_kbs.py` already reads XKB keycodes, which ARE evdev + 8, so
it is arguably a simplification of the generator -- and changing
`keyboard.c` to switch on keycodes rather than scancodes. The PS/2
driver then translates set 1 -> keycode at its edge, which is exactly
what Linux's `atkbd` does.

Not done with the input core because it touches every layout file and
the keyboard state machine at once, and the seam is correct either way:
what a new driver reports is evdev today.

### Four overlays still opt out of damage tracking

DONE 2026-10-04. The context menu (a rect per open level), the calendar
and the confirm dialog damage their own rects on open, close, hover and
click, as the Start menu already did; the file picker is a client's
dialog now and never was one of the panel's overlays. The Leave page
still repaints the whole screen, which it is, and one full frame follows
any of the others closing, for whatever the menu ran. With fifteen
windows open on the laptop the full repaints had cost 100-119 ms a
frame for as long as a menu was up.

### An RTL8153 vendor driver for USB Ethernet

**BUILT 2026-08-31** -- `kernel/drivers/net/net_usb_r8153.c`, split on
2026-09-09 into the `rtl_usb.c` core and `rtl8153.c` when the RTL8156
arrived. What is left here is what a later session would otherwise
re-derive: what was measured, and what was not.

**The hardware.** A TP-Link UE300 (`2357:0601`, RTL8153, chip version
0x5c20), passed through to a guest:

    sudo chmod o+rw /dev/bus/usb/BBB/DDD      # the maintainer runs this
    python3 tools/lib/vm.py --usb-host 2357:0601 start

**What was proven, on the maintainer's own segment.** `PLA_IDR` read
back the adapter's own MAC -- the checkpoint that says the register layer
is honest, and without which nothing after it would have been. Then a
real DHCP lease, ICMP 3/3 to the gateway, an HTTP response fetched from
it, and 730,605 bytes served OUT of the guest by `/bin/httpd` and
verified byte-for-byte against the source file at ~3.9 MB/s (31
Mbit/s) -- which exercises the receive path too, since every ACK in that
stream is a bulk transfer completing.

**What is NOT proven.**

- ~~**Aggregation.**~~ ON since 2026-10-15, in 48 KiB buffers, with
  `rtl_agg=off` to compare: a 12 MB LAN `wget` on the ASUS went from
  ~30.6 to ~38.4 MB/s (`docs/decisions/drivers.md`, "Why receive
  aggregation is ON"). The figure that prompted it -- a 16 MB fetch over
  the RTL8156 moving ~33,900 frames in ~70 s, about 450 a second -- was
  a passthrough GUEST's; bare metal was never capped there. The same
  guest on the RTL8156B, re-measured under `--kvm`: 3.1-3.3 MB/s off,
  4.0-4.2 on, 3.05 frames a transfer.
- **Anything but a 5C20 stepping among the 8153s.** The version gate
  REFUSES an RTL8153B and an RTL8152: those want a different init
  sequence and there is nothing here to test one against. (The RTL8156
  has its own chip file since 2026-09-09 -- see its heading below.)
- ~~**SuperSpeed.**~~ PROVEN 2026-08-31 on the bare-metal laptop, where
  the adapter sits on a USB 3 root port: `port 13: connected,
  super-speed`, bound with `1024 B/packet` (against 512 at high speed),
  link up at 1000M, DHCP and sustained traffic all fine.
- **Hot unplug of a bound adapter**, and the throughput ceiling: 3.9
  MB/s is what one HTTP fetch did, not a measured limit.

**The licence constraint, for whoever extends this.** SaunaOS is MIT.
Linux's `r8152.c` is GPL-2.0 and must not be transcribed. The reference
is FreeBSD's `ure(4)` (`sys/dev/usb/net/if_ure.c`, `if_urereg.h`),
BSD-2-clause, Kevin Lo, and its notice is in `LICENSE`. Register
addresses and descriptor layouts are FACTS about the device and carry no
notice; code adapted from theirs does.

### An RTL8156 driver, the 2.5G USB part

**BUILT 2026-09-09** -- `kernel/drivers/net/rtl8156.c`, a `struct
rtl_usb_ops` over the `rtl_usb.c` core; the sequence is ure(4)'s
`ure_rtl8153b_init()`/`ure_rtl8153b_nic_reset()` with the 8156 and
8156B branches kept and the 8153B-only ones dropped. Proven on a Realtek
`0BDA:8156` (version `0x7410`, an RTL8156B) passed through to QEMU with
`vm.py --usb-host 0bda:8156`: super-speed enumeration into the vendor
configuration, `link UP 2500M` three seconds after bind, a DHCP lease
from the real LAN once carrier came up, ICMP to the laptop, and HTTP
fetches of 1 MB and 4 MB from a Linux server on the development host
(`python3 -m http.server`), checksummed. `ifconfig` prints `2.5 Gb/s`
rather than rounding it to 2.

**What the bring-up measured.** With the 8153's four buffers per
direction, a download's ACK stream had a THIRD of its transmits refused
(`tx … 654 dropped` of 2155 for 1 MB): every buffer was still on the
wire awaiting its completion. The peer read the silence as loss and
retransmitted -- 5.8 MB received for a 4 MB file -- and a 16 MB fetch
wedged. Sixteen buffers per direction (`RTL_BUFS`) took transmit drops
to zero and the 4 MB fetch to about 16 s; the peer still retransmits
about a tenth, so frames are still being lost on the RECEIVE side --
not in the descriptor walk (`rx_dropped` stays 0) but before it, which
is the device with nowhere to put a frame. **The 16 MB fetch that
wedged has not reproduced since**: re-measured 2026-09-10 on this same
adapter and server it completed in ~70 s both before and after
out-of-order reassembly was built, with no out-of-order segments seen
at all. The loss that day was real and the stall was real; what caused
it was never established, so do not treat either as a standing
property of this driver.
The same server-side fragility is why fetches from SaunaOS's own `httpd`
truncated on BOTH the e1000 path (3.8 MB of 8) and this one: the
in-order stack on either end.

**What is NOT proven.** Receive aggregation is ON since 2026-10-15
(the 8153's heading above has the measurement); whether it cures the
receive-side loss above (larger transfers, fewer of them) is not
measured. The RTL8156 "A" (`0x7020`/`0x7030`) path is written from the reference and
has had no device. Hot unplug of a bound 8156, and the 8156 on the
bare-metal laptops (neither has one plugged in).

### A PNG DECODER, which needs inflate

`userland/libs/media/uimg_png.c` writes PNG and its codec row leaves `decode`
NULL, so `uimg_decode()` answers `-ENOTSUP` with a sentence saying this
build writes the format and cannot read it. That is honest and it is
still a gap: a screenshot saved as `.png` cannot be opened by the Image
Viewer that shipped with it.

What it needs is inflate -- fixed and dynamic Huffman, a 32 KiB window --
which is roughly the size of the deflate already written here and wants
its own testing pass against Python's `zlib` rather than arriving as a
prerequisite of something else. That is the same argument `uimg_qoi.c`'s
header made for picking QOI over PNG for icons in the first place.

Once it exists, the decoder side is the ordinary PNG chunk walk plus the
five unfilters, all of which `tools/hostchecks/uimg_codec_hostcheck.py` already
implements in Python as its second oracle -- so the reference to check
against is written.

### ~~`vm.py` can put a file INTO a guest~~ -- done 2026-09-16

`remote.py` drove the bare-metal machine with `put`/`get`/`sync` over
TFTP while `vm.py` had no file transfer at all, so getting a test file
into a guest meant seeding a disk image from the host and rebooting --
fine for a fixture decided before boot, useless for anything a test
wants to plant mid-run. It cost the ABI check above its automated test.

`vm.py put <host-file> [guest-path]` now does it, and the two decisions
worth keeping are about REUSE and about the guest's side.

The transfer is `remote.py`'s `do_put()` called directly, not a second
TFTP client: that one already carries the blksize/windowsize
negotiation and the retry behaviour, and a second copy would be a
second thing to get wrong. Only the addressing differs -- a QEMU
hostfwd onto 127.0.0.1, on a port derived from `--instance` exactly as
the QMP port and serial socket are, so parallel guests cannot collide.
The forward is added to EVERY launch rather than being something a
caller opts into; it is inert until something connects, and a transfer
that only works when you remembered a flag at boot is a transfer nobody
will use.

`tftpd` is started on demand because it is NOT a service in the default
image -- `/etc/services.d` has no inetd or tftpd, the bare-metal laptop
enables them and a QEMU guest does not, which is why the first attempt
at this found nothing listening. Spawned, not enabled: a service would
persist into the next boot and change what every other tool is testing.

### The debug console as its own tty on COM2, so no tool's reply shares a wire with the kernel log

Every harness here talks to the guest over ONE serial line that carries
two streams: the debug console's commands and replies, and the kernel
log, written to the same port asynchronously from any context. A reply
has no framing -- `vm.py` ends it where the bytes happen to end with
`dbg> ` -- so a log line can tear it, end it early, or ride inside it.
Measured 2026-09-26: 4 full `usertest_run.py` runs in 25 lost a verdict
that way (`wrap_test: ` + two log lines + `all checks passed`).
`readfile` fixed the verdict reads by framing one reply and holding the
log off the wire while it goes out; this is the general fix.

**A second port alone is not enough, and the reason is the design.**
`sh cat` runs a ring-3 program whose stdout is THE CONSOLE, which is
mirrored to COM1 -- so with the debug console moved to COM2, a command's
OUTPUT would still come back on COM1, mixed with the log. The debug
console has to become a terminal of its own: a serial-backed tty on
COM2 (the TTY layer and its line discipline already exist, from job
control) that the commands it launches inherit as stdin/stdout. That is
Linux's shape -- kernel messages on `console=ttyS0`, a `getty` on
another tty -- and QEMU's guest agent goes further with its own
virtio-serial channel and framed JSON.

**BUILT** -- the two ports 2026-09-26, the terminal 2026-09-27. How it
works, and why a leftover job falls back to the machine console rather
than failing as Linux's `vhangup()` makes it: docs/
decisions.md, "The kernel log and the debug console are two serial
ports". Since 2026-11-09 Ctrl-C reaches a program started by `run` as well as one by bare name (both are
scheduled processes).

Real hardware mostly has no serial port -- `remote.py` drives it over the network --
so this is a VM-harness change, not a product one.

### ISO 9660, and an .iso mounted as a virtual CD drive

Picked 2026-11-01 from the "Disc images: ISO 9660 and a virtual CD drive"
canvas (https://claude.ai/artifact/RecyuQqaUA4hFBJnRZ951r): a KERNEL fs
driver (`kernel/fs/iso9660.c` beside fat32 and exfat, as Linux's isofs and
Windows' cdfs.sys) reading plain ISO 9660 and Joliet's long names, mounted
from the image FILE (there is no loop device, and the block layer refuses
2048-byte sectors); double-clicking an .iso in the File Manager MOUNTS it
and opens it (I2, Windows 8's Explorer) as a CD drive under This computer
at /media/<label>, read-only, with Eject in the sidebar, the details pane
and the drives flyout; "Mount as a CD drive" in the menu and a Mount
button in the details pane (I1); and Retro Launcher's "Add drive... > A
disc image" (R3 on the Retro Launcher canvas) in the same track, the image
mounted when the drive is used and the drive marked CD-ROM. Rock Ridge
not picked. An image is untrusted input: every read bounds-checked.

A PROGRAM'S OWN CD, picked 2026-11-01 for the same track: two
per-program keys after `missing` -- `cd` (a folder or an .iso) and
`cd_letter` (D: by default) -- and an "Its CD" row in Retro Launcher's
details panel (None / Folder... / Disc image...) with its letter. The
drive exists for that program alone, over a global drive at the same
letter, marked CD-ROM for MSCDEX, labelled as a global one is; an .iso
is mounted when the program starts. DOSBox's per-game `imgmount` is the
shape; 3.11's own drives were the machine's, and Wine's are a prefix's.
The whole drive table per program was the other choice, not picked:
every drive to fill in for a program that wants one disc. Mockup first.

BUILT 2026-11-01, all four stages, in the picked order "DK first":
- the kernel backend (`kernel/fs/iso9660.c`): PVD + Joliet, multi-extent
  files, every record and extent bounds-checked; `mount <file> <dir>`
  (SYS_MNT_IMAGE); a mounted image's file is pinned (no delete, rename,
  unmount of its volume, or mount over its folder). The lock-order trap
  and `mount_drop_begin()` are in `docs/conventions/storage.md`. KTESTs
  plus `tools/tests/sweep/iso9660_test.py` against xorriso; DK's disc sampled.
- automountd mounts an image when asked (MOUNT_IMAGE / EJECT_IMAGE, the
  path in 64-byte PATH_PART messages); `base/uiso.h` reads a label in
  ring 3; a mounted image is a drive in `udrive_list()`.
- w16: a drive or a program's `cd` that is an image is mounted as the
  program starts (left mounted until Eject, picked), a CD-ROM to MSCDEX
  labelled from the disc. DK's TIEDE runs from `/home/user/DKMMSCIE.iso` on
  QEMU (drive_d=/home/user/DKMMSCIE.iso).
- Retro Launcher: Add drive... / Change... ask "A folder..." or "A disc
  image (.iso)..." (R3, a drop-down through the new `uapp_popup_menu()`);
  an image drive's programs listed once mounted; the details panel's
  "Its CD" and "As drive" rows (C2 on the Retro Launcher canvas).
- the File Manager (`userland/apps/apps/files/fm_disc.c`): Open on an .iso mounts it
  through automountd and goes there; "Mount as a CD drive" after Open
  (I1); the details pane's Label/Format/Where and Mount; a CD row under
  This computer with Eject, and the drive's card (I2); the tray flyout's
  image rows with Open and Eject; `tools/tests/sweep/disc_desktop_test.py`.
- Plain ISO 9660 names are shown AS WRITTEN (upper case, Windows' and
  3.11's), ";1" and a bare trailing dot dropped; lookups ignore case.
- From the code review (2026-11-01): an image is mounted ONCE (the kernel
  refuses a second mount of the same file, by path or identity), so a
  path past QUERY_FSINFO's 64-byte `source` is found again by its prefix;
  EJECT_IMAGE unmounts only an image's mount; automountd refuses image
  requests from a sandboxed process (it mounts with its own reach); a
  disc's "." / ".." names are no entries and '/' in one is '_'; the pin
  holds under another case's spelling (FAT32's).
Left: `open` and the desktop's double-click still go by Handles= (Hex
Viewer, its own roadmap item); the ASUS run.

### w16: Control Panel's applets working for real

Chosen 2026-10-24: the shell plus Sound, International, Color, Mouse,
Keyboard and Fonts working, their settings Windows programs' only (WIN.INI,
as Wine keeps them); Desktop, Ports, Printers, Date/Time, Drivers, Network
and Fax opening and saying plainly what w16 cannot. 386 Enhanced declines at
CPL_INIT (WFWSETUP.DLL's real-mode calls) and is out of scope.

Where each stood on 2026-10-24, on an installed WfW 3.11 tree (`w16
--skip-missing` lists a program's next calls):

- **Color**: opens collapsed on Windows Default (the display driver's
  OEMBIN resource, VGA.DRV loaded for its resources only) with its sample
  drawn as 3.11 draws it -- holes cut with ExcludeClipRect, scroll arrows
  from VGA.DRV's OBM_ bitmaps. SetSysColors recolours what GetSysColor
  answers, not w16's own frames.
- **Fonts**: lists WIN.INI's `[fonts]` (the installer writes it, as Setup
  did); the sample is empty and each font says 0 KB on disk.
- **Mouse**: works -- the swap and the double-click speed apply to the
  program's own windows (WIN.INI's keys, SaunaOS's own double-click setting
  when WIN.INI has none); the tracking speed is stored and not applied.
- **Sound**: works -- its Files list (DlgDirList) and Test, which plays
  through SaunaOS's sound; with no sound card its lists are greyed, as
  3.11's are (waveOutGetNumDevs answers 0).
- **Printers, International**: open with their lists filled -- CONTROL.INF
  and SETUP.INF read through LZEXPAND (`userland/utils/w16/lz16.c`), found as
  OpenFile finds a bare name, in C:\WINDOWS and SYSTEM.
- **Drivers**: lists SYSTEM.INI's drivers and says "Cannot load the MIDI
  Mapper driver" -- no installable driver loads (OpenDriver answers NULL).
- **Icon order**: Sound comes before Drivers, where 3.11 has Enhanced,
  Drivers, Fax, Sound -- the .CPLs in the folder's order, which on SaunaOS's
  disk is not FAT's.
- **Desktop, Keyboard, Ports, Date/Time**: open with every control.

Finished 2026-10-28 (3729b57d), each side by side with the reference:

- **Fonts**: the list is LBS_EXTENDEDSEL, and w16's list box had no
  multiple selection, so LB_GETSELCOUNT's LB_ERR read as "more than one
  font". The sample needs GetFileResource (a .FOT's resource 204 names
  its .TTF), AddFontResource and the .FOT loaded with LoadLibrary, and
  its Sample box is an LBS_OWNERDRAWVARIABLE list whose rows each keep
  their own height (Courier's 10, 12 and 15 point). "0 KB" is 3.11's own
  answer while nothing is selected. Pixel for pixel, the list, the Sample
  box and the buttons sit a pixel off 3.11's (the "last pixels" item).
- **Date/Time** sets the date and time the moment a field is left (INT
  21h 2Bh, 2Dh). They set Windows' own clock, an offset kept in memory,
  so only Control Panel sees it, until it closes (chosen 2026-10-28: each
  program is its own w16, and SaunaOS's clock is never Windows' to set).
  Its fields are one-line multiline edits for ES_CENTER, which 3.1
  honoured only there.
- **Keyboard** saves KeyboardDelay and KeyboardSpeed, and a held key
  repeats on them in every Windows program: w16 pairs each physical
  press (WIN_EV_KEY_PHYS) with its key and repeats it itself, dropping
  SaunaOS's PS/2 repeats -- so USB keyboards repeat in Windows programs,
  as they do nowhere else in SaunaOS yet.
- **International** saves to WIN.INI's `[intl]` (Finland checked).

### w16: full windows -- a second top-level window and a captioned child as 3.1's (Windows Basics)

**Picked 2026-11-03 ("Full windows"), over fixing only what each Windows
Basics page uses.** In 3.1 USER draws every window's frame, caption,
caption buttons and menu bar itself and runs their moves and sizes. When
this was picked w16 did so for the main window only: a second top-level
window was a popup with a dialog's frame, no menu bar, no Minimize or
Maximize; a child's non-client area was a border and scroll bars, never
a caption; and the menu bar was one per program, a class's menu loaded
only for the main window. Stages 1-3 below changed all of that.

The Windows Tutorial's Windows Basics lesson needs all of it: its
"Program Manager" is a real top-level `WS_OVERLAPPEDWINDOW` (class
`tutprogman`, menu `MAKEINTRESOURCE(10000)` from its class, `GetMenu()`
then filled with File, Options, Window and Help), and its groups are
children with captions (`tutaccgroup`, style `0x40CF0000`) that the
lesson has you open, move, size, minimise and maximise. Under w16 the
lesson stops on its second page.

Stages, each compared with the 3.11 reference VM:

1. **DONE 2026-11-03 (441d102e).** A menu bar per window: `struct w16_wnd`'s own HMENU; SetMenu,
   GetMenu and DrawMenuBar by window; a class's menu for any top-level
   window, by name or by number.
2. **DONE 2026-11-03.** A second top-level window drawn and handled as the main one: the 3.1
   frame, caption buttons and its menu bar (`frame16.c`, `menubar16.c`),
   the caption's move, the frame's size, Minimize, Maximize and Restore,
   the control menu -- the main window's handling in `utils/w16/w16.c` made
   per window rather than copied.
3. **DONE 2026-11-03.** A child with WS_CAPTION: 3.1's caption, frame and buttons drawn in
   its non-client area, moved (SC_MOVE's loop, already built for the
   Tutorial's drag exercise) and sized inside its parent with the dotted
   outline, minimised to an icon there and maximised to its client --
   what MDI programs (File Manager, Program Manager) need too.
4. **DONE 2026-11-16.** Windows Basics walked against 3.11, page by page:
   matched to its maximized Write window on 2026-11-03, and to the
   Minimize page on 2026-11-05 after eight fixes, each checked by
   `fullwin.exe` (w16_gui_test's `fullwin`): FrameRgn's width, an icon's
   VGA colours and its 16-colour picture, a screen read seeing what a
   second window has just drawn (the opened group was missing from the
   Tutorial's photograph of it), a journal hook's last click before its
   unhook's post (a stray "Click the Continue button" tip after every
   demo), SW_SHOWNORMAL restoring a maximized second window (the arrow
   at Minimize pointed at the maximized one), a byte-aligned window's menu bar
   titles rounded to 8, Restore's four-row arrows, and no SaunaOS shadow round
   a second window. Left on those pages: a polygon region's edge a pixel
   off 3.11's on the arrows, and a disabled push button's label a pixel
   off. **2026-11-07: matched on to the sizing exercise** (Minimize,
   restoring from an icon, the move exercise there and back) after four
   fixes, each a `fullwin` or `wingeom` check that went red without it:
   toywm restoring an owner's saved size onto its dialog (Write opened
   640x480 on every run but the first), the focus left on a hidden
   popup's button, a push button's corners the parent's grey, and a
   program's MoveWindow byte-aligned. The sizing exercise stopped on
   "w16: screen-DC drawing over the program's own popups" -- its
   tip and flashing outline are drawn on the screen over Write -- built
   2026-11-08, with a release over another of the program's windows
   sent there, and the tip matched to 3.11's. The exercise itself --
   Write sized to the outline -- matched the same day after three fixes:
   a resize repaints only what it uncovered unless the class has
   CS_HREDRAW/CS_VREDRAW, the screen's drawing over a popup is cleared
   only by an erase (Write swallows its own), and DrawFocusRect's dots
   lie on the screen's checkerboard; left only the pointer's shape over
   the border (3.11's sizing cursor, toywm's arrow). The pages after it
   (27-30: back to size, the menu bar) match but for the pointer. **Next,
   page 31, Write's File menu opened by the Tutorial**: it plays
   WM_SYSKEYDOWN/UP for Alt (VK 0x12) and Down arrows through its
   WH_JOURNALPLAYBACK hook. w16 plays only WM_KEYDOWN/UP, posts played
   keys straight to the program (never through the main thread, where
   its menus take keys), has no Alt-alone menu mode, and no keyboard
   mode for a second window's menu bar at all -- so the menu never
   opens, and every later page lags the reference by one click (Write's caption on a click on the
   Tutorial's window is that entry's "Left"). **2026-11-15: the keyboard
   menus built** (3.1's WM_SYSKEY* path and DefWindowProc's SC_KEYMENU, one
   bar for every window -- decisions/gui-w16.md "A Win16 program hears Alt as
   3.1's system keys"): the Tutorial's played Alt lights Write's File and
   its Downs drop it. **Matched through page 31 the same day**, and the
   one-page lag gone, after three fixes, each a `menukeys` check red
   without it: two HC_GETNEXT asks an event while the menus have the
   keyboard (the Tutorial's hook moves on at every ask; asked once it
   lands on Exit and posts WM_USER+1, which turns no page -- "w16: count
   3.1's HC_GETNEXT asks per event on real 3.11" below), an open menu in a
   program's own screen reads (it photographs Write with File dropped),
   and the title SC_KEYMENU lights drawn lit at once (the photograph is
   taken before w16's main thread has heard). Pages 30 and 31 are 0
   pixels off but the pointer. Next, the pages after 31: the menus'
   commands and dialogs. **2026-11-16: the lesson ends at page 47**; 32 and
   38 match but for the pointer. Pages 33-37 are Write's Open dialog,
   which now sits at 3.11's x: 3.1 byte-aligned every dialog (#32770 is
   CS_BYTEALIGNWINDOW) to the NEAREST multiple of 8, measured with
   `dlgplace.exe` on 3.11 (w16_gui_test's `byte_aligned`). **2026-11-16: the
   tips over the dialog, as 3.11 has them** -- the Tutorial photographs its
   Open dialog with a screen DC, hides it and paints the photograph and its
   tips on its own window; w16's SW_HIDE left a dialog's window on the
   screen, and a dialog was made active only when its window opened, after
   the photograph (`dlghide.exe`, w16_gui_test's `dialog_hide`, the same
   answers as 3.11). **2026-11-16 (later): walked to its last page, 47** --
   pages 33-47 match 3.11 but for the pointer and the drop capitals (Times
   New Roman, "w16: TrueType text hinted and drawn bilevel" below), after six
   fixes, each a probe run on 3.11 first and a w16_gui_test check:
   SetFocus into another top-level window activates it inside the call, as
   3.1's SetActiveWindow did (pages 41 and 43 photograph Write lit or dimmed,
   and in front, straight after; `dialog_hide`'s AfterSetFocus); that
   activation erases each window's owed background at once, its paint left
   owed (3.1's synchronous paint: page 43 photographs Program Manager blank
   after SetSysColors; `syscolor_erase`); SetCursorPos on a fullscreen
   program counts its fit and place (`fullscreen`); a combo box drops its
   WS_BORDER and is h + 4 + min(h / 4, 4) tall for its font's h, its text 3
   in (page 39's Flavor box; `combo_height`); a list box makes itself a
   pixel bigger on every side, a border or none (the Open dialog's file
   list; `border_rects`); and the first focus in a dialog does not make a
   template's plain OK the default (`dialog_hide`'s OkStyle). Page 42's
   inactive caption is dithered on 3.11's 16 colours, a near-white the
   Tutorial sets with SetSysColors -- the same colour, solid at w16's 256.
   **The review round after it** made activation 3.1's all through (SetFocus
   activates inside the call, captions through WM_NCACTIVATE, toywm's stale
   reports dropped, the erase only when a window is raised -- each measured
   with a probe), which took pages 33-37 back to a dimmed Open dialog where
   3.11's is lit: "w16: the Windows Tutorial traced on 3.11 itself" below.

### w16: screen-DC drawing over the program's own popups (the Tutorial's tips)

**What stops Windows Basics' sizing exercise** ("w16: full windows",
stage 4, 2026-11-07). The Tutorial draws its "Size the window to the
flashing outline" tip and the flashing outline with `GetDC(0)` (`hdc
6000` in a `--trace`), over its own Write window. `w16_gdi_screen_dc()`
answers the MAIN window's DC, so the drawing lands in the main window's
buffer, under Write's toywm window, and nobody sees it. 3.11 had one
framebuffer: what is drawn on the screen shows over every window until
the window under it repaints. A compositing X server broke the same way
(`IncludeInferiors` drawing on the root does not show over redirected
windows; the Composite overlay window is the fix); Wayland lets no
client draw on the screen at all.

**BUILT 2026-11-08: an overlay per second window** (picked by the
maintainer over writing into the window buffers, which loses anything
drawn on a frame or caption, and over skipping the page; the decision
"A Win16 program's drawing on the screen lies over its own popups in an
overlay"). `GetDC(0)` is now a DC of its own, in screen coordinates --
it had drawn at the main window's CLIENT origin, a frame and caption off
for a main window that has them (the Tutorial's has neither) -- and a
call on it that reaches a popup goes through `screen16.c`. Checked by
`fullwin.exe` (w16_gui_test's `fullwin`): a black bar over its second
window's caption and client and on onto the main window at exactly its
screen coordinates, a strip inverted twice back to what it was, and the
bar gone from the client once the window repaints -- each red on the
build before it, the last red with the clear after BeginPaint's erase taken out.

**Compared with 3.11 on 2026-11-08** (`wb_walk.py` in the local
`scripts/compare/`: W, Continue, `>>` 25 times -- each page sets itself
up -- `<<` once, the exercise's own "Now you try it" page): a click on
the outline below Write draws the tip "To size the window, point to the
window's border..." over Write, and it matches 3.11's pixel for pixel;
only Write's caption differs (below).

**The sizing drag, fixed 2026-11-08:** the tip is drawn on a BUTTON
RELEASE -- Write's procedure handles WM_LBUTTONUP, the main window's
too -- and the drag lets go over the main window. 3.1 sent a release to
the window under the pointer when no capture was taken; w16 posted it
to Write, where it was pressed, as WM_NCLBUTTONUP (toywm keeps a pressed
button's events on the window pressed in). `input16.c`'s `top_under()`
now sends an event outside the window it came to, with no capture, to
the program's window under it; the drag's tip then matches 3.11's but
for the pointer. (The Tutorial's WH_CBT hook only refuses the task
switcher's system commands; it plays no part.)

**Write's caption, 2026-11-08.** After a page change it is active
again, as on 3.11: the Tutorial ends each page with
`ShowWindow(Write, SW_SHOW)`, which 3.1 made activate a window already
shown, and w16 now asks toywm to (the decision "A client may bring its
own window forward only while it has the focus"; ownact.exe checks it).
**Left:** after a click on the outline below Write, 3.11 still shows
Write's caption active and w16 does not, and the Tutorial calls nothing
that activates after that click. Ruled out: SetActiveWindow,
BringWindowToTop, SetWindowPos; its SetFocus calls (its own client); its
one SetCapture (released before Windows Basics); a WM_NCACTIVATE of its
own; WM_MOUSEACTIVATE handling (it has none); 3.1's owner rule itself --
ownact.exe on the reference: a click on an owner activates it there too
-- and Write swallowing WM_NCPAINT (ownact swallowing it, 3.11 still
repaints the caption inactive). Cause not established.

Not modelled: a moved popup carrying its screen-drawn pixels along
(3.1's window move copied the screen bits; the overlay is dropped and
the program draws again), and a frame repainted on activation clearing
what lies on it.

To see it: the reference and `scripts/compare/` (docs/design/w16-design.md,
"Comparing with real Windows 3.11"), `wb_walk.sh p27`, then the sizing
drag (`step.py p28 drag 440 267 440 336 --wait 4`; on this machine
`wb_walk.py SIDE try drag 440 267 440 336`): both show the tip and a
flashing outline at Write's left; they differ in the pointer's shape over
the border, and in Write's caption after a click on the outline.

### w16: ask for a program's missing runtime DLL (VBRUN300.DLL...)

The maintainer's idea, 2026-11-15: w16 never ships a vendor's runtime
(`docs/decisions/gui-w16.md`, "Windows' own DLLs are w16's code; a program's
redistributables run as shipped"), so a program that assumes one is
installed -- most Visual Basic shareware assumed VBRUN300.DLL -- must ask
for it. Today w16 exits with one log line (`needs VBRUN300.DLL, which is
not there`) and the person sees nothing. Windows 3.1 said "Cannot find
VBRUN300.DLL"; Windows 10 says "An app on your PC needs .NET Framework
3.5" and offers to install it. Ours: a dialog naming the DLL and what it
is (a small table of known redistributables: VBRUN100/200/300, VB40016,
CTL3D, THREED.VBX...), Choose file..., copied into C:\WINDOWS\SYSTEM, the
program started again. Never a download. Mock up before building.

**BUILT 2026-11-15**, the "w16: a missing runtime DLL" canvas's B and C:
- **`w16 --check`** prints `needs VBRUN300.DLL Visual Basic 3.0 runtime` for
  each DLL the program -- or one of its own DLLs, at any depth -- imports
  that is in none of the loader's places (its folder, drive C:'s
  `WINDOWS\SYSTEM` and `WINDOWS`), or is there but no library. Its sandbox
  unveils those two drive C: folders read-only, found before it closes. The
  table of what each is lives in `module16.c` (`w16_dll_what()`): VBRUN100,
  200, 300, VB40016, CTL3D, CTL3DV2; the rest "a DLL the program needs". A
  VBX (THREED.VBX) is not in it: VB's runtime loads one with LoadLibrary,
  never as an import.
- **w16** asks BEFORE loading anything (`w16_missing_dll()`, then
  `needdll16.c`'s "Runtime test needs a file" window on the uapp thread):
  Choose file... opens the toolkit's chooser at the program's folder, the
  file is checked to be an NE library and written to drive C:'s
  `WINDOWS\SYSTEM` under the imported name, and the question is asked again
  -- the next DLL may be missing too -- before the program loads. A load that
  had failed halfway could not be undone (the arena, selectors, the JIT),
  hence the question first. The sandbox is unchanged: a run already reads
  the whole tree and writes drive C:. Cancel ends w16 as before.
- **Retro Launcher**'s panel shows the warning row with **Add file...**, Run
  (and Run with trace / skipping) greyed, the tile "1 file missing"; the copy
  goes to the program's own drive C:, and `--check` is asked again.
- Samples: `needsvb.exe` imports VBRUN300.THUNRTMAIN; `rtstub.dll` (gen_ne's
  new `;w16: library`) exports it. `w16_gui_test.py --only missing_dll`.
- Not done: a DLL a RUNNING program loads (`LoadLibrary`) is not asked for;
  the call fails with error 2, as before.

### Per-core allocation caches, so a lock-free call's bounce buffer does not queue on the heap lock

DONE 2026-11-22 as the narrow version: a bounce buffer per core, for the
lock-free calls only (`docs/design/smp-design.md`, stage 7). Under 3 x
`syscall_bench` the heap lock went from 41% of 7.1 M takes waiting to
none of 196 k. Per-core caches inside `kmalloc` itself (Solaris's
magazines, Linux's per-CPU slab freelists) were offered and not taken:
nothing measured waits on the heap now. The scheduler lock (42% of takes
waited) and the descriptor pool's lock (32%) are what does.

### A screen-size trial tells "GRUB set no mode at all" from "this size was refused"

Found 2026-11-23 on the X99 (UEFI, an RTX 2070 on vesafb). Its GOP
offers 2560x1440 -- `videoinfo` lists it as mode 0, with the monitor's
EDID preferring it -- yet a `bootcfg resolution 2560x1440` trial came up
at 1024x768, and `screentrial` wrote `firmware_refused_uefi=2560x1440`
and greyed the size. Every boot of that disk came up at 1024x768, the
mode the firmware hands over, even GRUB's own default request
(`1280x720x32,1280x720,auto`, which the GOP also offers): its boot
loader set no mode at all. After `install --bootloader confirm` the
same disk boots at 1280x720 by default, and the 2560x1440 trial is kept.
Why the earlier loader set nothing is not established (its module stamp
was overwritten by the refresh before it was read).

The shape: a trial that comes up at neither the size tried NOR GRUB's
fallback (1280x720) -- the firmware's own boot mode -- is "this boot
loader cannot set screen sizes", not a refusal: nothing is greyed, and
the dialog points at the boot-loader refresh (System Update's offer, the
item below, or `install --bootloader confirm`). A stale refusal is
cleared by a refresh or `bootcfg resolution forget`.

**Built 2026-11-24** that way: `ubootmode_outcome()` reads SET, REFUSED
(GRUB's fallback) or NOT_SET (anything else), `screentrial` says "The
boot loader did not set WxH" for the last, and `ubootrefresh_run()`
forgets the refusals of the boot path it wrote.

### A Configuration Editor: every setting and fact as a raw tree, editable

**BUILT 2026-11-25** as picked below (`userland/apps/system/confedit/`),
with the open question answered: a KERNEL-REGISTERED setting edits
(From says Kernel, the write goes to its `/etc` file through the kernel,
as System Settings' does) -- the debugging knobs are most of them, and
users D3 revisits it when pointer, keyboard and font become per-person.
The tree is `base/usetting_tree.h`, shared with `config get <branch>`;
where a value came from is `uschema_origin()`. Beyond the mockup, the
design language's menu bar (File, Edit, View) sits over the command bar.

Picked 2026-11-25, after users stage D1b. System Settings stays the easy
view; this is the RAW one -- regedit, GNOME's dconf-editor and Firefox's
`about:config` -- with every value in one tree and editable in place.
Mockups: https://claude.ai/artifact/VNeJgK7vRDzMgmQac6S3QY (layout A
picked).

- **What it shows:** every setting, kernel-registered and declared, and
  the kernel's facts read-only, under one dotted tree: what `config get`
  walks (`userland/utils/config.c`'s tree commands over
  `base/usetting.h`'s `usetting_each_name()` / `usetting_dispatch()`, and
  the query registry for facts, `docs/reference/settings-and-queries.md`).
- **Layout A, two panes:** a branch tree on the left (namespace counts,
  "16 facts"); the chosen branch's values in a table -- Name, Value,
  From (You / Machine / Default / Kernel), Type; a details strip under it
  (label, description, You / Machine / Default values, choices or range,
  scope and the file a write goes to); a command bar with Edit value...,
  Reset to machine's, Copy name, and Find (name or value). A status line
  ("11 settings, 1 changed by you").
- **Editing:** validated as `config set` is (the registry's three-way
  answer shown honestly: saved, applied but not saved, refused with what
  would be accepted). A user key writes the person's `~/.config` file;
  Reset unsets the person's override. A machine value edits through
  privd's prompt (users D3b1, BUILT 2026-11-26); a fact never edits. A
  kernel-registered setting is a person's, the seat's or the machine's
  by its `who` (`SETTING_ABI_SF_PERSON`/`_SEAT`).
- **Where a value came from** needs one small `libbase` call beside
  `uschema_stored()` (the person's file, `/etc`, or the schema's
  `Default=`); kernel settings report Kernel.
- **Its own app** in System tools (`userland/apps/system/`), a Start-menu
  entry (`data/wm/applications/`), an icon (`tools/gen/gen_icons.py`);
  System Settings' "Kernel and debugging settings" page may link to it.
  Composed from `ui/uui_tree.h` + `ui/uui_table.h` + `ui/uui_splitter.h`
  -- no new widget (the maintainer's pick); the app design language is
  Image Viewer's (`docs/gui-guidelines.md`).
- **Tests:** the app's logic on the host (`tools/hostchecks/uitest/`, an
  offscreen `uapp`), one end-to-end GUI tool in `tools/tests/gui/` that
  edits a value and reads it back through `config get` (an independent
  path), and the scroll checks for both panes (more rows than fit).

### A process has one channel per service (`base/uchan.h`)

A uchan client's ring is named `<service>.<pid>`, and opening one unlinks
any ring of that name first ("a previous holder of this pid"). So a
process that opens a second client to a service it already talks to --
toywm's lock screen calling `upriv_auth()` beside its privd agent --
replaces the first, and the server's next scan drops that client as gone.
Found 2026-11-26: privd had no agent after every unlock, and each prompt
answered ENXIO until toywm restarted. Worked around in toywm
(`wm_priv_reopen()`: the agent registers again after its own calls),
which left a window where privd had no agent: a prompt asked straight
after an unlock failed on every KVM run.
**Built 2026-11-27, D-Bus's shape**: a ring per CONNECTION. A process's
first ring keeps `<service>.<pid>` and its pid as the connection id; a
further one is `<service>.<pid>.<n>`, each claimed with `SHM_EXCL`, its
id from `UCHAN_CONN_EXTRA` up (past every pid). recv, reply, send and a
scan's `gone` speak connections; `uchan_server_peer_pid()` is the
identity. ubulk's peers and pages follow (`ubulk_msg.conn`), privd
answers by connection, and init, netd, automountd and the compositor
check the peer's pid. The workaround is gone.

### Pinned taskbar apps

BUILT 2026-10-29 (`userland/apps/system/toywm/wm_taskbar.c`, `start_store.h`'s
`taskbar` list). Picked 2026-10-29 from a canvas: P1, Windows 11's shape.
A pin is its app's icon until the app runs, then the app's window button
takes that spot; unpinned windows follow. Pin to / Unpin from taskbar on
a window's button menu, a group's, a pin's and Start's app menu; a drag
reorders the pins. Shipped pins: File Manager, Web Browser, Terminal.
Open: a jump list (recent files per app) on a pin's menu; an unpinned
window cannot be dragged in among the pins (KDE's default, kept).

### Grow a TFS3 volume

**BUILT 2026-10-29.** `SYS_FS_RESIZE` (`FSRESIZE_INFO` says what a
volume allows and why not), the `fs_ops` `resize` op behind
`FS_CAP_RESIZE`, `kernel/fs/tfs3_resize.c`, `part resize`, Disks'
Resize... dialog and `ui/uui_resizebar.h`. It runs on a SCRATCH state
of its own, as a format does, holding the VOLUME rather than any mount's
lock (storage.md, "A format or resize of an unmounted volume holds no
mount's lock", 2026-10-30; it held every lock until then, and froze the
desktop for a whole shrink). The commit is ONE journal transaction
(superblock, the old last group's descriptor block and its bitmap), so a
mount re-reads the superblock after a replay; the `decisions/storage.md`
entry "A TFS3 GROW COMMITS ITS NEW SIZE THROUGH THE JOURNAL" says why.
Refused: v1/v2 volumes (no uninitialised groups), a grow past the
descriptor table's line, and a new last group under 2 MiB (left out, as
resize2fs leaves one). Tests: two KTESTs (a filled volume grown three
times, and a grow cut short after each of its writes), `tfs3_grow_test.py`
and `disks_resize_test.py`.

Stage 2 of the partition resize the maintainer asked for on 2026-10-23
(stage 1, Delete, shipped af16d1a4). Choices made then, from mockups
(https://claude.ai/artifact/GHrfwpdgdDx2yRdp5tCzD6): **R1**, one
Resize... dialog with a draggable end on a small map, the used part
hatched, the smallest and largest sizes, and New size / Free space after
fields; **a `part resize PARTITION SIZE confirm`** that resizes the
filesystem too, in the safe order (the table first when growing); and
**the bar as a shared `userland/libs/ui/` widget, `uui_resizebar`**, which the
installer's "install beside another system" will reuse.

What exists: `partition_edit_of()` already moves an entry's END
(`PART_EDIT_RESIZE`, KTEST-covered), behind `SYS_PARTEDIT`. What is
missing is the filesystem half: a `fs_ops` resize op on an UNMOUNTED
volume, reached through vfs.c's `long_op()` so a mount list keeps
answering, with mkfs-style progress (the stage dialog). Growing TFS3 is
cheap: the superblock's `total_blocks`, `group_count` and the last
group's span change, the old short last group becomes full (its padding
bits cleared), new groups go in uninitialised (`BLOCK_UNINIT|INODE_UNINIT`),
and the backup superblock and GDT snapshot move to the new last groups,
the old ones erased so a stale backup cannot claim the disk. **A resize
that changes the descriptor table's size is refused**:
`t3_v3_gdt_blocks()` is fixed at 16 up to 512 GiB and grows with the
volume past it, and group 0 starts after it, so crossing that line would
move every group.

### Grow a FAT32 volume

**BUILT 2026-10-29.** `kernel/fs/fat32_resize.c` behind the same
`resize` op, `part resize` and Disks' Resize... unchanged but for the
warning, which comes from a new `FS_RESIZE_UNSAFE` flag. Two ways, the
cheaper whenever it gives as many clusters (`fat32_grow_plan()`): IN
PLACE when the FATs' last sector already has entries for the new
clusters (the boot sector's total, FSInfo and those entries zeroed), and
otherwise a SHIFT that copies only the clusters in use, back to front.
What the paragraph below expected to cost the whole data region costs
the used data. Refused: a dirty volume, unmirrored FATs, a shift over
bad clusters, past FAT32's cluster limit or 2 TiB. The
`decisions/storage.md` entry "A FAT32 GROW SHIFTS ONLY THE CLUSTERS IN
USE" says why. Tests: five KTESTs (`kernel/fs/fat32_resize_test.c`:
both ways, on a 4K-sector disk, the plan at the limits, the refusals),
`fat32_grow_test.py` (fsck.fat and mtools judge volumes mkfs.fat made)
and `disks_resize_test.py`.

Stage 3. A FAT is sized at format for exactly the clusters present
(`fat32_format()`), so growing past them needs larger FATs -- and the
data region starts after the FATs, so every data sector shifts by the
growth times the number of FATs. Cluster numbers do not change, so no
directory entry does; the cost is copying the whole data region, back to
front. FAT32 has no journal, so an interruption mid-shift corrupts the
volume -- libparted's FAT resize has the same exposure -- and the
confirm says so. `fat32_parse_bpb()` already accepts a volume smaller than its
partition, so a grow that leaves slack is legal.

### Interruptible syscalls

**THE DEFAULT SINCE 2026-11-14; `syscall_irq=off` opts out** (`syscall_irq=on` is still accepted and changes nothing). The ASUS booted the flag by default from 2026-11-12: eight boots of daily use on the builds up to 64010042, every one logging `interrupts ON inside a call`, with no panic recovered, no crash report and nothing in the boot logs. The lost remote-shell line (`docs/roadmap/bugs.md`) has not recurred. Still unaudited, listed below: the storage drivers' waits, `userfs.c`, shared memory, the window server's kernel side and signal delivery's frame restore -- `syscall_irq=off` is the A/B when a race there is suspected. The history below is in the order it happened, newest first.

**`syscall_irq=on` BUILT 2026-11-11, OFF BY DEFAULT, and not proven safe yet.** The maintainer's pick: a boot flag first, the default flipped only after a clean soak in QEMU and on the ASUS. With SYSCALL the flip is not the FMASK bit -- SYSCALL does not switch stacks, so FMASK still clears IF and `syscall_entry` sets it once the frame is on the kernel stack (Linux's `entry_SYSCALL_64` shape). Measured at the flag, under TCG: `ktest_run.py` 1244/0; the full `usertest_run.py` 6 runs in 6 clean, alternating with 6 at the default, also clean -- the `applog_test`/`argv_test` stalls below did not appear. **But `-k fsrace` alone breaks 3 runs in 12 at the flag and 0 in 12 without it** -- a kernel panic, a read returning another file's bytes, a lost append (`docs/roadmap/bugs.md`, the `syscall_irq=on` entry). Those three held the default until 2026-11-12 (below). The fixture fault below (`0 overwrites`) did not reproduce once in 18 runs at the flag; `fsrace_test` waits for its overwriter's first cycle anyway now.

**The three `fsrace_test` failures are gone since 2026-11-12: 0 runs in 24 at the flag, against 3 in 12.** An audit of the locking found `fd_desc_alloc()` claiming a free open-file description with a test and a later store, a 4 KiB clear between them: a thread preempted there shared its description with the next open. `tests/fdrace_test` (four threads, each opening and reading only its own tagged file) shows it -- with a temporary spin in the window, red 3 runs in 3 before the fix and green 3 in 3 after; at the natural rate, one hit in 20 s and none in another 60 s. The claim is under the preemption guard now, a description is not claimable until its teardown has finished, and every change to its count is guarded (`docs/conventions/INDEX.md`, the pool-slot rule). All three symptoms fit the one defect -- another file's bytes and a misplaced append through a shared path and position, the panic through `ops` cleared under a new owner (its RIP, `0xf000ff54f000ff53`, is the 8 bytes at address 0x10, where `((struct fd_ops *)0)->write` reads) -- but WHICH failure was which path was not established; the measurement is the rate.

**The park's "was I woken?" test and the park are one step since 2026-11-12.** `block_common()` and `scheduler_block_kernel_until()` tested `armed_woken`, cleared `arm_chan`, and only then turned interrupts off; a wake in between was dropped. `tests/wakerace_test` (a parent that starts a child, waits for it, and a watchdog thread beside it) shows the first: with a temporary spin in the gap for the test's own process, red 9 runs in 12 -- the parent parked for 3 s on a pid that init then reaped as an orphan with the child's own exit code -- and green 3 in 3 with the same spin after the fix. At the natural width it was never seen; the race tests at the flag ran 12 times in 12 clean with the fix. The mid-call park has NO TEST: with its gap widened, a wake recorded in the gap was followed by a park of 277-295 ms, 8 times in 2 runs; who ended those parks was not established, and a quarter of a second is too short to assert on a loaded host. Interrupts now go off before the test and come back on the path that declines to park. Whether this was the `block(child)` stall measured at 1 run in 30 under the trap gate is likely, and not established. Measured on the way (FIXED 2026-11-20: both park paths restore the caller's flag on resume): A THREAD THAT HAS PARKED MID-CALL RUNS THE REST OF THAT CALL WITH INTERRUPTS OFF (29 of the test's 32 disk parks arrived that way), because a resumed kernel context does not get its interrupt flag back until the call returns -- so the flag exercises less of a long call than its name says.

**The six windows the audit left are closed since 2026-11-12, each with a test that went red with the window widened by hand and green with the same widening and the fix** (a 30 ms spin in the window, gated on the test's process name, then removed). One test per window, all in `usertest_run.py`, all evidence only at the flag except `readref_test`:

1. **The exit paths dropped the preemption guard before the `cli`** (`sched_exit.c`, three places): a tick in between marked the dying slot READY, and it was later resumed onto its own freed tables. `exitrace_test` (children reaped, threads joined): red as a kernel stop at the new `switch_to()` check, `SWITCH INTO A FREED ADDRESS SPACE`. Interrupts now go off before the guard drops.
2. **The exit's teardown was preemptible with the group still runnable** (`scheduler_exit_group()`): a sibling still in ring 3, or the exiting thread itself, was switched to on tables being freed. `grouprace_test` (a child that exits with a thread spinning): red at the same check. The siblings are released before the teardown, a leader that is not the exiting thread waits as an unreapable zombie, and the group's slots give up their `pml4_phys` (0 = the kernel's tables in `switch_to()`) before the tables go -- Linux's `exit_group()` then `exit_mm()` order.
3. **A thread preempted inside a syscall was killed where it stood**, its mount lock orphaned. `killrace_test` (a child that stats in a loop, killed, then a stat here): red, the stat parked for good. A rotation now records `preempted_in_kernel` (the interrupted CS was ring 0), `group_parked()` counts it as it counts a mid-call park, and `scheduler_kill()` tests and zombifies under the guard.
4. **Waits that tested and parked unarmed.** `parkrace_test` (a futex turn passed between two threads; threads joined): both red, both children's watchdogs fired. `futex` wait and thread join arm first now; so do the terminal's key waits and the socket calls, whose wakers are interrupts the preemption guard does not hold off (NO TEST for those -- same shape, not reproduced). The pipe, pty-output and `flock()` waits needed nothing: they hold the guard across test and park, and only processes wake them. **The dispatcher now drops any arm a call leaves** -- a stale arm counts as woken, so a `futex_wake(1)` could be spent on a process not waiting at all. **And a signal raised between a wait's test and its park was left pending beside a sleeper** -- `scheduler_signal_raise()` wakes only what is BLOCKED -- so `block_common()` answers a pending unblocked signal itself, under the same interrupts-off test as the arm (the check its own note said would come back with preemptible syscalls). NO TEST for that one either.
5. **A read or write in flight held no reference on its description.** `readref_test` (a read of a file of 'A's while another thread closes the descriptor and opens a file of 'B's, which takes the same number): red 8 rounds in 8, every read returned 'B's. `fd_get_held()`/`fd_put()` -- Linux's `fdget()`/`fdput()` -- now hold one across `read`, `write`, `fstat`, `ftruncate`, `futimens`, `fchmod` and `fsync`. Wrong with the flag OFF as well, wherever the call waits. Still on plain `fd_get()`: `lseek`, `mmap` of a file, `flock`, the terminal ioctls and the socket calls -- none hands the description's path to a wait that a close could outlast, by reading.
6. **The frame allocator's bitmap and counts were unlocked read-modify-writes.** `pagerace_test` (two threads reading their own tagged files into pages never touched, so each read faults its page in from inside the call): red, both threads crashed on page faults. `pmm.c` changes every bit, count and reference with interrupts off now. **And the same test then found a second window**: `ensure_next_level()` tested a page-table entry, allocated, and stored, so two fault-ins in one address space each installed a table and the first one's mapping went with the overwritten table (red once more: one page read short, one foreign). A table is installed only where the entry is still empty, the loser freeing its own; a demand fault-in maps through `vmm_map_user_fresh()`, which maps only where nothing is yet, so two fault-ins of one page keep one frame. Green 3 runs in 3 with the spin.

Measured after, with the spins gone and the flag on: the race tests (these six and `fsrace`/`fdrace`/`wakerace`/`listrace`) passed 12 runs in 12 and `readref_test` 12 in 12; `ktest_run.py` 1259/0; the full `usertest_run.py` 134/134. **The soak, 2026-11-12, and the default NOT flipped yet.** Under KVM (`usertest_run.py --kvm`, new for this): the race tests 10 runs in 10, `readref_test` 10 in 10, the full suite 134/134 twice, `kvm_soak.py -n 10` clean. On the ASUS, booted once into a copied entry with the flag (`bootcfg copy`, `reboot --entry`): `dmesg` confirms the flag; the ten race tests 15 rounds in 15 under a background `diskbench` (10 at 128 MiB, 5 at 2 GiB so the disk stayed busy throughout) and nothing in the log -- but one round lost its command line in the remote shell (`docs/roadmap/bugs.md`, "A remote shell line lost 12 bytes"), cause not established, and 0 in 2,000 typed lines afterwards. Then, to settle it: 15 more rounds at the flag and 15 on the default entry, every one clean -- the lost line has not come back, and one event cannot say whether the flag matters. **Next, the maintainer's pick: daily use.** From 2026-11-12 the ASUS boots the flag by default (its `SaunaOS (syscall_irq)` entry; the plain one stays in the menu as the way back), and the project default flips if a few days of real use turn up nothing.

Not read by the audit: the AHCI, NVMe, virtio and USB storage wait paths, `userfs.c`, shared memory and the window server's kernel side, signal delivery's frame restore.

**Re-measured 2026-09-25 with `fs_isolation.py`, and NOT flipped again: it buys nothing there either.** Flipping HEAD to `0xEF` first PANICKED AT BOOT, 4 boots in 4 -- a #GP at `isr_resume_frame`'s `iretq`, a context resumed through a frame that was no longer its own. The cause: `scheduler_rotate()` switched with IF SET when reached from a syscall (`scheduler_trap_exit()` at every trap's exit, and `SYS_YIELD`), so a tick nested between "state = READY" and `switch_to()`'s save tore the switch. The block and exit paths already took `sched_switch_begin()`; the rotation did not. It predates the tickless timer (cb7c9e4f at `0xEF`: 1 GPF and 1 `RUNNING while cur=-1` invariant in 4 loaded boots), which made it frequent: every equal-priority deadline wake now sets `g_need_resched`, so nearly any syscall exit can rotate. Fixed; at `0xEF` 4 boots in 4 clean afterwards, plus 10 loaded runs with no panic or invariant. The measurement, KVM `+invtsc`, 256 MiB `diskbench` on `/`, 5 runs a side alternating, both builds fixed:

| probe under load | gate | calls (~4780 alone) | avg us | p99 us | max ms |
|---|---|---|---|---|---|
| stat `/tmp` | 0xEE | 1624-2351 | 111-233 | 349-541 | 3.6-104 |
| | 0xEF | 1287-2157 | 156-249 | 650-940 | 12-83 |
| stat `/etc` | 0xEE | 548-623 | 4136-4785 | ~19-20k | 20-26 |
| | 0xEF | 490-574 | 3944-5490 | ~19k | 21-32 |

The same-volume probe waits on the volume, not on the gate (fslock stage 5's territory); the other-mount probe is no better and its p99 slightly worse. What would make the flip pay is unchanged from below: a long CPU-bound syscall, or a signal that must interrupt one.

**Before a flip ships, `fsrace_test` needs a fixture that holds at 0xEF.** 30 `usertest_run.py` runs at HEAD with the fix: `fsrace_test` failed 14, always on the same check, `appended 2048 records against 0 overwrites` -- its overwriter thread never ran during the appends, so the race it exists to exercise was not exercised. Data was never wrong (`0 bad`, no lost append). It passed in the one 0xEE gate run that day. The spawned-test stalls (`docs/roadmap/bugs.md`, `block(child)`) also still appear at 0xEF, 1 run in 30.

**Re-measured 2026-09-23 and NOT flipped.** With the sleeping lock and the sleeping disk waits in, `0xEF` costs nothing it used to -- the compositor's loaded wake latency matches `0xEE` (5.1-6.2 ms avg against 5.9-7.4) where it was 300-400 ms before -- and wins nothing measurable either, because a disk wait already yields under the interrupt gate. The one new cost seen was the console: `usertest_run.py` missed one test's banner per run (the test itself passed), torn by another process's line -- the kernel-side single-write fix `docs/roadmap/bugs.md` asks for would take that away. Full numbers: `docs/design/blocking-design.md`, stage 4.

A syscall runs with IF clear (SYSCALL's FMASK; until 2026-10-16 the
`int 0x80` interrupt gate, `0xEE`), so a ring-3 process
cannot be preempted inside one. That is what actually freezes the
machine during disk I/O -- not `vfs.c`'s preemption guard -- and it is
why `ata.c`'s `wait_dma_irq()` polls the Bus-Master status register
instead of blocking.

The work is leaving IF set (taking `RFLAGS_IF` out of FMASK; the trap
gate `0xEF` in the `int 0x80` days) plus the reason that was
unsafe before: `g_next_kernel_rsp` (idt.c) is a single global "where to
resume" pointer, so a nested interrupt overwrites it while an outer
`int 0x80` handler is still on the stack. That bug has been hit twice
here -- once for `SYS_READ_KEY`, once during the ring-3 GUI migration --
and descheduling was adopted specifically to sidestep it rather than fix
it. Making syscalls interruptible means finally making it per-context.

It unlocks three things below it: a real sleeping lock in place of the
FS preemption guard, bounding how long a frame can block on I/O, and
`hlt`-based waiting inside a syscall instead of polling.

**The preparatory work is DONE and the flip is NOT. Measured
2026-09-13.**

Three things landed first, each shipping on its own: `isr_dispatch()`
keeps its resume pointer per call, so a nested IRQ cannot clobber an
outer syscall's frame; `heap_os_lock()` is real in ring 0, so a tick
landing mid-`kmalloc` cannot hand the free list to a second walker; and
`query.c` guards its providers' file-scope state at the one place every
caller passes through. Two more sites that say "the kernel is
single-threaded" were audited and need nothing -- `completion.c` because
it is compiled twice and each ring has its own statics, `tunables.c`
because every writer puts identical bytes in the buffer.

**Then the gate was flipped to `0xEF` and two KTESTs went red**, both in
`win_input_test.c`: a ring-3 process that must block in
`SYS_WAIT_EVENT`, and `SYS_WAIT_READY`'s timed wait. Both reach
`KTEST_ASSERT(exited)` having already passed the earlier "it is parked,
not spinning" assert, so the helper blocks correctly and is then never
seen to exit. Measured both ways on the same tree -- 736 pass at `0xEE`,
734 at `0xEF`. The suite also runs 35% slower with it on (42.9s against
31.7s).

**THE TWO RED TESTS ARE THE SMALL HALF. The gate also kills the machine
outright, and that is the thing to fix.** Running the `win_input` suite
alone with `-v` shows what the whole-suite report filters out:

    RING-3 CRASH: Page fault
      RIP=0x800002f57c  CS=0x23 (ring 3)  error_code=0x14
      CR2=0x800002f57c
    crash: report written to /var/crash/netd-5.crash
    PANIC: Double fault
      RIP=0x630140c  CS=0x8 (ring 0)  in isr_common+0xb
      no backtrace: RSP=0x0 is not a walkable stack

`netd` -- a process with nothing to do with these tests, blocked in a
syscall waiting on the network -- is resumed at an RIP that is not
mapped (`CR2 == RIP`, error code bit 4 set: an instruction fetch). The
kernel then double-faults at `isr_common+0xb`, which is inside the
register-push prologue, with RSP zero. `isr_common`'s only source of RSP
is `mov rsp, rax` from `isr_dispatch()`'s return value, so that call
returned 0: `g_next_kernel_rsp` was zero when `isr_dispatch_body()`
returned.

**Rate: 2 of 3 full-suite runs, 1 of 1 `win_input`-only run.** The
control is clean -- three `win_input` runs at `0xEE` on the same tree,
`PASSED -- 9 passed, 0 failed` each, zero `RING-3 CRASH` lines and zero
double faults -- so the corruption is the gate's and not a pre-existing
flake.

**MEASURED: `g_isr_depth` REACHES 348.** A guard on `isr_dispatch()`'s
return value (it now reports rather than letting the CPU fault three
instructions later with no walkable stack) caught the zero and named its
context:

    ISR RESUME IS ZERO: vec=128 cs=23 depth=348 pid=8

`vec=128`, `cs=0x23` -- an ordinary top-level ring-3 syscall, not a
nested IRQ. The depth should be 1 or 2. It is not genuine nesting: 348
frames of ~200 bytes is ~70 KB on a 16 KiB kernel stack, so the stack
would have died long before. **The counter LEAKS**, and `idt.h` already
says what that costs -- "leaving the depth raised would make
`isr_in_progress()` lie for the rest of the boot". `ata.c:157` reads it
(`if (isr_in_progress()) return spin_not_busy();`), so a leaked depth
pins the disk on its spin path permanently.

**`g_isr_depth` is a single global describing a PER-CONTEXT property --
the same defect as `g_next_kernel_rsp`, which this item already says to
retire.** The increment is at one site and the decrements at three; a
preemption inside a syscall increments on one context and decrements on
another, because the parked dispatch's epilogue does not run on the
stack that incremented. Under the interrupt gate that cannot happen at
all, which is why it is trap-gate-only.

**FIXED.** The counter is save/restore in `isr_dispatch()`'s wrapper
(per call, on the C stack, beside the resume pointer) and travels with
`kernel_rsp` across a context switch -- `procs[idx].isr_depth`, saved
wherever `kernel_rsp` is saved and restored in `switch_to()` /
`switch_to_kernel()`. Measured under the trap gate afterwards: depth
reads 1 and 2 where it read 348, and **the double fault is gone, 0 runs
in 3 against 2 in 3 before**.

**`g_next_kernel_rsp` IS RETIRED, AND THE MACHINE IS STABLE UNDER THE
TRAP GATE.** The second defect was the wrapper itself:

    isr_dispatch_body(regs);
    uint64_t resume = g_next_kernel_rsp;   // may not be this call's
    g_next_kernel_rsp = outer;

The body may SWITCH AWAY and be resumed much later; by then another
wrapper has restored its own `outer`, and the outermost restores the
initial 0. Guards on BOTH writers -- `switch_to()` with a slot that has
no saved frame, `switch_to_kernel()` with no captured kernel frame --
never fired, which is what located it here rather than there.

The value is now a LOCAL of the live `isr_dispatch()` call, and a
per-context pointer names it (`isr_resume_set()`); the pointer travels
with `kernel_rsp` exactly as `isr_depth` does. Nothing any other
dispatch does can change what this one returns, which is the property a
global could not have. No stack-swap rewrite was needed --
`context_switch.asm` stays where it is, used by the legacy
`process_run_ring3()` path only.

**Measured under the trap gate, full suite, 6 runs: zero double faults,
zero ring-3 crashes, zero zero-resumes, 736 passed / 2 failed every
time.** Against 2 double faults in 3 runs before. The double-fault class
is gone.

**NOT "stable", though: one `PANIC: stack smashing detected` at boot in
7 runs.** The kernel stack canary, on a run whose only source difference
was a `#define` used by tests. Cause NOT established, and it has been
seen once -- recorded here rather than rounded down, because a canary
failure under a change that lets interrupts nest is exactly the thing
not to wave away.

**THE TWO `win_input` TESTS ARE NOT A LOST WAKEUP. That was published
here and it was WRONG.** The evidence for it was indirect: raising
`TIMEOUT_TICKS` from 500 (~5s) to 2500 (~25s) took the suite from 11.2s
to 51.2s and both tests still failed, so the helper genuinely never
exits -- and `win_syscalls.c`'s own comment names a lost wakeup as what
the trap gate would open, which fitted.

**Asking the process settled it.** A probe reporting
`scheduler_proc_info()`'s state at the deadline says
`PROC_STATE_RUNNING`, wait reason 0. A process that had parked and
missed its wake would read `BLOCKED`. It is RUNNING -- spinning, not
sleeping -- so nothing is being slept through and the helper is looping
without ever finishing. `scheduler_poll()` also returns RUNNING rather
than INVALID, so it is not init reaping it first either.

**IT IS NOT THE HELPER'S LOOP EITHER.** A 200,000-iteration cap inside
`/tests/event_test`'s own "ask again" loop never fires, and sampling the
state across the whole deadline gives READY and RUNNING with **zero
BLOCKED samples** -- it never parks at all. Disabling
`scheduler_wait_arm()` changes nothing, so it is not the new primitive.
Runnable and making no progress is the signature of a context resumed at
the same frame over and over.

**MECHANISM, AND IT IS THE DEFERRED SWITCH.** `block_common()` marks the
process BLOCKED, sets `current_index` to the process it picked, and then
RETURNS -- the switch itself does not happen until the dispatch epilogue
runs `mov rsp, rax`. So between `switch_to(next)` and that epilogue, the
scheduler believes B is current while A's kernel code is still
executing. A timer tick in that window -- which only a trap gate makes
possible -- runs `scheduler_tick()`, which does
`procs[current_index].kernel_rsp = regs` and saves **A's trapframe into
B's slot**. B is then resumed at A's frame, and the frame A's block
saved is stale.

**THAT WINDOW IS CLOSED NOW AND IT WAS NOT THE CAUSE EITHER.** The
window is real: `sched_switch_begin()` holds interrupts off from "this
process stops being current" to the epilogue that moves the CPU, in
`block_common()` and both exit paths -- the tick's switch already ran
with IF clear, and every gate but 128 is an interrupt gate, so nothing
can land in the gap any more. Linux's shape, which holds the runqueue
lock with IRQs off across `__schedule()`. **Measured at 0xEF with the
guard in: 758 passed, 2 failed -- the same two `win_input` tests, byte
for byte.** So the deferred switch is not what breaks them, and the
eager-switch rewrite this item was named after is NOT owed on this
evidence.

**THE CAUSE IS THE EXIT PATH, AND IT IS FIXED.** The helper ends up
`SCHED_RUNNING` while the kernel is what executes -- a terminal state
leak, since `switch_to()` is the only writer of that state and the one
place a process is put back to READY is the rotation's
`if (current_index >= 0)` branch, which cannot run for a process that is
not current. Unschedulable for the rest of the boot, never reaped, and
the parent never hears that it exited: exactly a `scheduler_poll()` that
never reports EXITED.

`scheduler_on_exit()` marks the slot ZOMBIE at the top and switches away
at the bottom, and its whole middle -- releasing threads, the window
server, reparenting, notifying the parent -- ran PREEMPTIBLE. A tick in
there runs the rotation, which saves the frame and marks the slot READY
over the ZOMBIE; the process is then resumed part-way down the function,
`switch_to()` makes it RUNNING on the way in, and the tail sets
`current_index` to -1 and leaves it there. An interrupt gate hid it by
construction: IF is clear for the whole syscall, so no tick can land
inside an exit.

`scheduler_preempt_disable()` over that middle fixes it (and the same
shape in `scheduler_on_thread_exit()`). Interrupts-off would be the
wrong tool -- the teardown releases descriptors and can reach the disk,
which needs the very interrupt a `cli` would hold off.

**How it was found, since reasoning failed three times:** a ring of the
last couple of dozen scheduler transitions (`scheduler_trace_dump()`)
plus a latched invariant check -- at most one slot is `SCHED_RUNNING`
and it is `current_index`, tested at every switch. The dump showed
`win_gone`/`pre_notify`/`exit` all at `state=2` with the function's own
first three trace points MISSING from the window, which is only possible
if the function was re-entered in the middle. Both are kept: they are
cheap, and this is the second bug of this class.

**THE KERNEL SUITE IS CLEAN AT 0xEF: 15 RUNS IN 15**, 760/0/31 every
time (5 by hand, then `flake_hunt.py ktest -n 10`). That includes the
`win_input` pair and `sched_test.c:156` -- the legacy-process test that
failed 1 run in 3 was measured before the thread-exit guard landed and
has not reproduced since.

**WHAT HOLDS THE FLIP NOW IS `usertest_run.py`, AND AS FAR AS MEASURED
IT IS THE HARNESS RATHER THAN THE KERNEL.** At 0xEF about half the runs
report one or two of the spawned tests as failed, victims varying
(argv, applog, env, errno, focusring, shm). **Three of them have been
shown to PASS by reading their own verdict file by hand afterwards** --
`focusring_test`, `applog_test` and `argv_test` each end with `all
checks passed` while the harness reported them truncated. The harness
reads those files through the debug console, where the reply
interleaves with the console's own output, and a trap gate widens every
window it depends on.

One real harness fault was found and fixed on the way: a spawned test
was given a FIXED 3-SECOND SLEEP before its verdict was collected, which
is the thing CLAUDE.md forbids. It polls the verdict now -- an artifact
that must come to exist, since every utest program ends with one of two
lines. That alone took `focusring_test` from failing 5 runs in 5 at
0xEF to passing, and at 0xEE the pair that `docs/roadmap/bugs.md` records as
failing 2 boots in 3 now passes 3 runs in 4. **The obvious shortcut in
that poll is wrong and was measured wrong**: returning early when the
reply says "not found" matches unrelated console text and makes the
poll return on its first read.

**THE HARNESS HALF IS FIXED, AND THE GATE IS CLOSE.** The deadline was
the other half of it: 15 s was a BUDGET where it should have been a hang
guard, and `argv_test` -- which spawns `/bin/tosh` several times -- was
still on its third check when the poll gave up, which reads exactly like
a truncated verdict. At 90 s the suite goes from 5 runs in 5 failing to:

| | ktest | usertest (whole suite) | `files` alone |
|---|---|---|---|
| 0xEE | 3 of 3 clean | **6 of 6 clean** | 142/0 |
| 0xEF | **15 of 15 clean** | **1 of 4 clean, plus one HANG** | 142/1, 143/0, 142/1 |

**THE GUI HALF IS SETTLED AND THE KERNEL HALF IS CLEAN; THE USERLAND
SUITE IS NOT.** `files` at 0xEF now matches its documented baseline
exactly -- the one failure in two of three runs is the tree-row drop
already in `docs/roadmap/bugs.md` at its 2-in-3 rate -- once two harness faults
were fixed (a wait that did not require the focus the next keystroke
needed, and a `wait_layout(...) or lay` whose stale layout was then
INDEXED). `gfxdemo` and a `KeyError` in the full suite were suite LOAD:
`gfxdemo` passes 3 runs in 3 alone. `font` and `fullscreen` fail
identically at both gates and are already recorded.

**An earlier "7 of 8 clean" for usertest at 0xEF is WITHDRAWN -- it was
luck.** Six more runs gave 1 clean, 3 with failures (`applog_test` and
`errno_test` in three of four, plus `hash_test` and `fork_test` once
each) and one that HUNG for the full 15-minute timeout, leaving its
guest behind. Against 6 of 6 clean at 0xEE with the same harness.

**`errno_test` IS FIXED, AND IT WAS A REAL KERNEL BUG.** There are TWO
tables -- `FD_MAX` descriptors per process and `FD_DESC_MAX` open-file
DESCRIPTIONS for the whole system, 16 and 32 -- and `open()` needs one
of each. `sys_open()` answered EMFILE for BOTH, so a caller that ran the
system out of descriptions was told its OWN table was full. The test
believed it, concluded the next `dup()` must fail, and reported a bug
when `dup()` succeeded -- which it will, because `dup()` takes only a
descriptor and shares the description it copies. On a machine with a
dozen services alive holding two descriptions each, the shared table
runs out first; a trap gate changes process lifetimes enough to make it
usual rather than occasional. The split is POSIX's and `sys_pipe()` in
the same file already had it right.

Measured at 0xEF, full suite, 4 runs after the fix: `errno_test` clean
in all four, against 3 failures in 4 before.

**A LOST WAKEUP IN `waitpid` WAS REAL, AND IS FIXED.** `sys_waitpid()`
polled for a dead child and then parked, and a child exiting between the
two woke a parent that was not blocked yet -- `scheduler_wake()` only
finds one that is, so the wake was dropped and the parent slept beside
its own zombie. An interrupt gate hid it by construction: nothing else
runs inside a syscall. Both park sites arm first now
(`scheduler_wait_arm()`, the primitive that landed with `prepare_to_wait`
and until now had only `win_syscalls.c` as a caller).

**It was caught in the act rather than reasoned about**, and that is the
transferable part: `usertest_run.py` asks the guest `ps`, the verdict
file and `dmesg` WHEN A TEST FAILS, before tearing the machine down. The
second run printed

    8  1  7  block(child)  0.02  52  shm_test
   11  8  7  zombie        0.00   0  shm_child

which is the whole bug in two lines. Before that, three sessions had
diagnosed this class from output alone against a machine that no longer
existed -- and an attempt to recreate the conditions by hand produced a
reproduction that was a harness bug of my own (the `#` shell has no `;`,
so `spawn a; spawn b` ran nothing and read as a hang).

Measured at 0xEF, full suite: **6 runs of 8 clean**, against 4 of 8
before, with ktest still 760/0/31.

**TWO STALLS REMAIN, both named by the same probe and both a DIFFERENT
fault from the one above.** `applog_test` sits in `block(child)` with no
child in the table at all -- waiting for a child that does not exist
should answer ECHILD rather than park. `argv_test` sits in
`block(pipe)`, parked on a pipe whose writer is gone, which is the
"last writer closes, the reader sees EOF" contract failing. Neither is
diagnosed.

**WHAT WAS THE HANDOFF BEFORE THIS, and is now answered:** Several
spawned tests -- `applog_test` most often, also `shm_test`, `env_test`,
`hash_test` -- stop PART-WAY through at 0xEF inside the suite and pass
alone: 4 runs in 8 have one or two of them, against 6 of 6 clean at
0xEE. The verdict is not truncated by the harness; the test stops
producing it.

For `applog_test` the place is exact and unchanged across runs: after
its fifth check, whose next statement is
`run("/bin/cat", "/no/such/file/applog-probe", SPAWN_FD_LOG)` -- a spawn
followed by `sys_waitpid`. So it is a spawn-and-wait that does not
return on a machine that has already run fifty tests. **That is the
same family as the preemptible exit fixed earlier** (a process that
exits without its parent ever hearing), which makes it a target rather
than a mystery: the parent is parked in waitpid and the child's death
has to reach it.

One stall of a different kind WAS found and fixed on the way, and it is
worth knowing because it is a kernel-side contract rather than a test
bug: `QUERY_APPLOG`'s enumeration had no end. `applog_fill()` re-read
`oldest` on every call and answered "is oldest+index still held?", which
stays true for an index growing in step with a writer -- so any reader
walking the class until the query runs out loops forever on a machine
that is logging, and terminates on a quiet one. It is bounded within the
call now, as `klog_query.c` already was.

The hang seen once has no diagnosis at all -- the harness buffers its
output, so a run killed at the deadline leaves an empty log and a live
guest. Re-run it with `python3 -u`, which is what the campaign does
now.

**AND THE (resume slot, depth) PAIR WAS SAVED WRONG, FOUND ON THE WAY.**
A context is resumed with `mov rsp, <trapframe>; iretq`, which runs no
dispatch tail at all -- so every dispatch entered after that frame was
pushed is abandoned, and saving the LIVE pair resurrects a frame that no
longer exists. Two halves, and each is proved by the other:
`isr_context_defer()` installs the incoming pair only after
`isr_dispatch()` has restored its own (installing it earlier means the
tail overwrites it with the outgoing stack's values), and
`isr_context_outer()` saves what the abandoned dispatch WOULD have
restored -- with a ring-3 frame saving an EMPTY chain, since such a
frame is the outermost one on its stack. **The deferral alone panics**:
a page fault at a ring-3 RIP reported in "kernel context (no process)",
2 runs in 2, which is what says the pair was internally inconsistent.
With both, no panic. At 0xEE none of this is observable -- nothing
nests -- so it is carried on the 0xEF evidence and not on a green
suite.

**`prepare_to_wait` LANDED ANYWAY, and is worth having on its own.**
`scheduler_wait_arm()`/`_disarm()` (api/scheduler.h) let a caller
announce a wait BEFORE testing its condition, so a wake arriving in the
window lands on the announcement and the park declines rather than
sleeping through it. It is Linux's shape, per PROCESS rather than a wait
queue entry, so it needs no allocation and no channel table.
`win_syscalls.c`'s two waits use it. The remaining ~16 park sites do
not yet -- that is the audit, and it is still owed whatever turns out to
be wrong above.

**And the trap gate now panics somewhere new**: a general protection
fault in `mmaudit_count()` under `providers_fill()`/`query_read()`,
during a `query` KTEST, before the suite even reaches `win_input`. That
is a THIRD site, not the one this entry is about -- query.c's provider
walk is not safe against preemption despite the guard that was added for
it.

**Two candidates were checked and KILLED, both by a guard that did not
fire.** They are recorded so a later session does not re-derive them.
`switch_to_kernel()` with `kernel_saved_rsp == 0` -- reachable on paper,
since `find_next_runnable()`'s FALLBACK returns `ROT_KERNEL` without
asking `kernel_slot_runnable()`, and it would produce exactly RSP=0; a
guard there never fired. And signal delivery on a return path that is
NOT going back to ring 3 -- already guarded, since `sig_pid` is gated on
`regs[18] & 3`, so a nested IRQ inside a syscall (CS=0x08) delivers
nothing. The `block_common()` candidate recorded below is likewise not
this: it is about parking a process with a signal pending, not about a
leaked depth.

**Do not flip the gate again without fixing this first.** It is one line
and it looks harmless; it corrupts an unrelated process's resume state
and panics the kernel in two runs out of three.

**RE-MEASURED 2026-09-15 AND THE BLOCKER ABOVE NO LONGER REPRODUCES.**
`flake_hunt.py ktest -n 10` at `0xEF`: **10 runs of 10 clean**,
767/0/31 every time, zero `#GP`, zero panics, zero ring-3 crashes.
`query_test.c`'s "class 0 describes the registry, itself included"
enumerates `QUERY_PROVIDERS`, whose `fill()` asks every provider for its
count -- so `mmaudit_count()` and its `audit_walk()` over every slot's
PML4 WERE exercised on each of those runs, which is the check that says
the data reached the code rather than the run being vacuous. What fixed
it was not identified: several things landed between the two
measurements, and nothing was aimed at this. **Treat the paragraph above
as history, not as current state** -- and re-measure before believing
either way, because a fault that appeared in 2 runs of 3 and then not in
10 has not been explained, only stopped being observed.

**THE USERLAND SUITE IS NOW THE SAME AT BOTH GATES, AND THAT IS THE
REAL NEWS.** Standalone `usertest_run.py`, one run at a time on an idle
machine:

| gate | clean runs | what failed |
|---|---|---|
| `0xEE` | 7 of 8 | `applog_test` once -- missing its completion banner |
| `0xEF` | 12 of 16 | `env_test` once by name, 1-2 unnamed in two more runs |

4 in 16 against 1 in 8 is not a difference these counts can resolve, and
**every failure is the same family**: a spawned test whose completion
banner never arrives. That is the pair of stalls this entry already
lists as undiagnosed (`applog_test` parked in `block(child)` with no
child, `argv_test` in `block(pipe)` with the writer gone), and
`docs/roadmap/bugs.md` records the `env_test` signature at `0xEE` as well. So
the remaining work is those contract bugs, which are worth fixing at
`0xEE` regardless -- not something the gate introduces.

**AND THEN THE GUI SUITE WAS MEASURED, AND IT NAMES A NEW BLOCKER.**
`files` ALONE at `0xEF`, on an idle machine, is 1 clean run in 2:

| gate | runs | result |
|---|---|---|
| `0xEE` | 3 | 316s each -- 143/0, 142/1, 142/1 (the tree-drop entry below) |
| `0xEF` | 2 | **695s / 107 passed, 21 failed**, then 285s / 143 passed |

The bad run is not slow-but-correct and it is not the tree-drop flake:
**21 checks fail in ONE family** -- every drag check reports `drag=None
drop=None`, i.e. the app saw no drag session at all, plus Ctrl+click,
the rubber band and the tree-follow checks. A full-suite run at `0xEF`
reproduced the same shape and hit the 600s hang guard at 612s. So the
trap gate degrades pointer input in roughly half of this tool's runs,
which nothing at `0xEE` does.

**This supersedes the "files 142/1, 143/0, 142/1" line recorded for
`0xEF` earlier in this entry** -- that measurement did not run the tool
alone often enough to see the bad half. It is also what the `-u` fix to
`gui_regress.py` bought: the 612s run now reports the last checks it
printed instead of "NO output at all", which is how the family was
identified rather than guessed.

`preflight.sh` at `0xEF` also fails, on the ring-3 userland tests
(50/51), same family as the standalone runs above.

**AND IT IS NOT LOST INPUT -- THAT WAS MEASURED AND RULED OUT.** The
obvious reading of `drag=None` is that the press never arrived, and it
is wrong. A probe that presses, reads the compositor's OWN button mask
out of `gui state` (`buttons=0x..`, which is text, not JSON) and
releases, with no app in the loop at all, is **40 pairs of 40 clean in
every condition tried**: idle at `0xEE`, idle at `0xEF`, and at `0xEF`
under sustained disk load with the load confirmed alive in `ps` at both
ends of the run. So the hardware -> i8042 -> input core -> compositor
path does not drop a button edge, and the failure is above it.

**The likelier reading is TIME, and the numbers were in the run all
along**: the bad `files` run took 695s against 285s for the clean one,
and the full-suite one hit the 600s guard at 612s. A tool 2.4x slower
fails its waits, and a wait that expires before the app has acted
presents EXACTLY as `drag=None` -- the drag has not happened yet rather
than having been lost. This entry already records the gate costing ~35%
on the kernel suite (42.9s against 31.7s), which is a different order
from 2.4x, so what varies run to run is the open question.

**AND IT WAS RUN, AND THE FLIP MAKES THIS MILESTONE'S OWN METRIC
20x WORSE.** `tools/tests/sweep/latency_under_io.py` under KVM with
`--cpu host,+invtsc`, two runs per gate on one host, LOADED column:

| microseconds, loaded | `0xEE` | `0xEE` | `0xEF` | `0xEF` |
|---|---|---|---|---|
| compositor `wake` avg | 13492 | 14491 | **292739** | **408680** |
| compositor `wake` max | 22345 | 27986 | **1435545** | **1240428** |
| `ping` avg | 19218 | 19933 | 126896 | **1027984** |
| frames in the window | 39 | 39 | **8** | **6** |

The `0xEE` column reproduces the baseline recorded at the end of this
entry (`write` 19556 us max against 19654, `unlink` 16358 against
16365), so the instrument agrees with itself across sessions. The
compositor's wake latency goes from ~14 ms to **0.3-0.4 s average with a
1.2-1.4 s worst case**, and it gets a FIFTH of the frames. The syscall
stall table barely moves (`write` 36766 us max against 19556), so the
extra latency is not one handler getting slower -- it is the compositor
not being RUN.

**THIS EXPLAINS THE `files` FAILURES COMPLETELY**, and retires the
"lost input" and "why does a drag never start" framings above: a tool
whose waits are sized for a 14 ms wake fails them when the wake is 400
ms, the run takes 2.4x as long, and a drag that has not happened yet
reports exactly as `drag=None`.

**THE ENTRY PREDICTED THE DIRECTION AND UNDERSTATED THE SIZE.** It
already said the flip "does not let the compositor be SCHEDULED any
sooner: `FS_OP()` still holds preemption off for a whole backend call".
Measured, it is not neutral but strongly negative. The mechanism is NOT
established; the shape consistent with the numbers is that a syscall
holding the preemption guard now also takes interrupts, so it occupies
the CPU for longer in wall-clock while still preventing any switch --
but that is a hypothesis, not a measurement.

**SO THE CHAIN IS THREE LINKS, NOT TWO, AND `docs/roadmap/roadmap.md` NOW SAYS
SO.** The first reading of this measurement was that the dependency
simply inverted -- build the lock first. That is wrong for the reason
`docs/decisions.md`'s `FS_OP()` entry already gives: at `0xEE` a ring-3
syscall is atomic because IF is 0, so a lock changes nothing on the
syscall path, and **a lock cannot be written at all yet**.
`block_common()` parks a caller by saving its RING-3 TRAPFRAME
(`procs[idx].kernel_rsp = regs`) and resuming with `iretq`, so a blocked
syscall RE-RUNS -- fine at an entry point, impossible for a mutex deep
inside `tfs3`'s block walk, whose position is on the kernel stack that
gets abandoned.

What changed since that entry was written is that **suspending a kernel
stack now works** -- a tick preempting a syscall under the trap gate
saves and restores exactly that, which is why ktest is clean at `0xEF`.
It has no VOLUNTARY door. So:

    a schedule() that suspends the kernel stack   <- missing
      -> a sleeping lock replacing FS_OP          <- needs it
        -> the trap gate pays off                 <- 20x regression
                                                     without both

The trap-gate item keeps its place at the END of that chain rather than
being abandoned: everything the campaign above fixed still holds, and
the gate is still what lets interrupts be serviced during a syscall. It
is simply not shippable on its own, which is what today measured.

**So the flip is NOT clear, and the next question is why a drag never
starts under the trap gate** -- `docs/roadmap/bugs.md` already records injected
clicks being lost under parallel load, and this is the same symptom
without the load. The one-in-seven `stack smashing` boot panic has not
been looked for again; ~26 boots at `0xEF` across these campaigns showed
none.

**What the flip is expected to buy, and what it is not.** It stops
interrupts being masked for ~20 ms at a stretch, so keyboard, mouse and
timer IRQs are serviced DURING a long syscall. It does not let the
compositor be SCHEDULED any sooner: `FS_OP()` still holds preemption off
for a whole backend call. That is the sleeping-lock item, and it is why
`ata.c` waiting on its DMA IRQ cannot simply deschedule -- inside an
`FS_OP` a yield has nothing to yield to. `sti; hlt` is what is available
there until the lock lands.

**The baseline to beat**, taken on KVM with `--cpu host,+invtsc` before
any of this: compositor `work` avg 163 -> 701 us quiet to loaded, `wake`
avg 2266 -> 12199 us with a 27939 us max, `ping` avg 9934 -> 15466 us.
Per-syscall stalls: `write` 19654 us max, `unlink` 16365, `open` 13867
with a 7107 average.

See `docs/decisions.md`'s entry on why `FS_OP()` is not a sleeping lock,
which records the full measurement -- including that a spin lock inside a
syscall would deadlock rather than merely wait.

**Re-measure it with `tools/tests/sweep/fs_isolation.py` (2026-09-24).** The 09-23
"no win" came from `latency_under_io.py`, which times the compositor --
and with the filesystem lock split per mount and per inode (fslock
stages 2-4a), what an unrelated call still waits for under disk load
is largely the CPU: a syscall runs with interrupts off, so a probe on
`/etc` during diskbench's SEQ-write averages ~1.4 ms on a lock nobody
holds. That is the one thing the trap gate changes. Probe with
`--during SEQ-write` on both gates, KVM `+invtsc`, several runs a side.

### The cache's write-back sends one sector per command -- `atac_flush()` walks slots, not LBAs, and never merges neighbours

**DONE 2026-11-02.** `atac_flush()` finds each run's head (a dirty line
whose predecessor is not dirty) and writes the run as one command, up
to 64 sectors, through a static gather buffer; a failed command leaves
its lines dirty. `atac_stats.writeback_cmds` counts the commands, and
the `atac` KTEST checks a rewritten 4 KiB file goes out in fewer
commands than sectors and reads back from the disk with both caches
dropped (red with the run written one sector off). Still not measured:
the mount lock's hold time per barrier before and after. The entry as
written:

Seen 2026-09-26 in gdb samples of a guest under `fsrace_test`: one
`txn_barrier()` -> `blkdev_flush()` -> `atac_flush()` issued a separate
DMA command per dirty line (`count=1` at LBAs 135641, 135819, 135822,
...), each through the full issue-and-wait cycle, all under the mount
lock. `write_back()` takes one line; `atac_flush()` loops over the cache
array in slot order. Sorting the dirty lines by LBA and sending runs of
neighbours as one command (up to `ATA_MAX_SECTORS_PER_XFER`) is the
obvious shape -- the filesystem's own writes were coalesced the same way
long ago ("Coalesce contiguous block writes into fewer ATA commands").
Not measured: how many commands a typical barrier sends, or what merging
would save. It is a lock-hold-time question as much as a throughput one,
since the barrier holds the mount lock throughout.

### A USB class-driver table

**BUILT 2026-10-15**, per interface -- `docs/decisions/drivers.md`, "USB
class drivers bind per interface, from a table". What follows is the
item as it was written.

`usb_bind_drivers()` binds in a hard-coded order and `usb_detach_slot()`
and `usb_claim_take()` each call every driver's unbind by name, so a new
USB class driver joins three lists and missing one fails silently.
Linux's `struct usb_driver` (probe, disconnect, an id table) walked by
the core is the shape; `configuration_is_driveable()`'s class list
would become each driver's own "can I drive this?". Named in the
2026-10-15 review of the NIC-buffer fix (`docs/decisions/drivers.md`,
"A USB driver cancels its own transfers in unbind").

### System Update offers the boot-loader refresh when the installed one is older than the staged one

An update replaces the kernel and every file, but never the boot sector,
GRUB's core image or `/boot/EFI/BOOT/BOOTX64.EFI`: those change only by
`install --bootloader confirm`, by hand. So a machine keeps the boot
loader of the medium it was installed from -- on the X99 (2026-11-23)
one that set no GOP mode, and on any machine one without `videoinfo`.
`/etc/grub-core.modules` records what the installed core carries and
`/install/core.modules` what the staged one does: when they differ, the
updater (and the System Update app) offers the refresh as a step of its
own, Windows' "a firmware update is available" -- never silently, since
it is the one write that decides whether the machine boots.

DONE 2026-11-23: the record moved beside the core
(`/boot/grub/core.modules`, its modules plus `grub-version=`), written by
whatever writes GRUB; any difference from the staged record, or none at
all, gives System Update an info bar with "Update boot loader..." (asked
first, with what is written) and `update` a closing line.
`base/ubootrefresh.h` is the write, shared with `install --bootloader`;
`docs/decisions/build.md` has why.

### `fork()`/`exec()`-style process model

**BUILT 2026-09-11: `fork()`, `exec()` and copy-on-write are in**, and
`docs/design/fork-design.md` is the design and the record of what each stage
found. The breakdown below is kept as it was written. Every item in it
is built: real PID allocation landed 2026-10-02 (`pid_alloc()` in
`kernel/proc/scheduler.c`; pids cycle and the table is sized from RAM,
so the `MAX_PROCS = 4` the text quotes is long gone).

New milestone, lightly scoped. Today's only way to start a ring-3 process
is `spawn_from_fs()`/`elf_run_from_fs()` -- load a fresh ELF from disk and
jump straight to its entry point; there's no way for a running process to
duplicate itself or replace its own image. A real Unix-style shell (job
control in Shell pipes & job control, `run` as it exists today) eventually wants the
`fork()`+`exec()` split instead: a first rough breakdown --

- `fork()`-style address-space duplication -- copy a process's page tables
  (copy-on-write to avoid a full physical copy up front; `vmm.c`'s
  per-process PML4 model already gives each process an isolated address
  space, so this is "duplicate and mark pages read-only + a fault handler
  that copies on write," not a new isolation mechanism).
- `exec()`-style in-place replacement -- tear down a process's current
  address space and load a new ELF into it without allocating a fresh
  scheduler slot, unlike `spawn_from_fs()` today.
- `wait()`/exit-status reporting -- a parent process needs to learn its
  child exited and with what code; `scheduler_on_exit()` today discards
  the exit code entirely (see its own comment: "no exit-code tracking
  yet").
- Real PID allocation -- `scheduler.c`'s `MAX_PROCS = 4` fixed-slot table
  reuses slot indices as "PIDs" today; a real fork/exec model wants PIDs
  that don't get reused the instant a slot frees up, so a parent's
  `wait(pid)` can't accidentally match the wrong process.
- Larger/growable user stack -- DONE 2026-08-23. It went 1 page -> 4
  pages -> this. A process now reserves 8 MiB of stack address space
  (`UADDR_STACK_MAX_PAGES`, deliberately Linux's default `RLIMIT_STACK`)
  and the loader maps four pages of it; everything below arrives on
  fault through the same hook that faults in heap pages, which is Linux's
  `expand_downwards()`. Any fault in the reservation grows it, however
  far below the bottom (since 2026-11-11, Linux 4.20's rule; a 64 KiB
  refusal was the first design), with a 1 MiB guard below the floor.
  `userland/tests/stackgrow_test.c` walks ~1.6 MiB down and verifies each
  frame on the way back out; no KTEST can see any of this, since the map
  macros are correct whether or not the handler grows anything.

### Scheduler: blocking, priorities, classes

**Where this came from.** A user-reported desktop freeze (2026-08-17)
turned out to have three causes, and the third was structural: any
ring-3 app doing file I/O could corrupt a kernel-side filesystem
operation, because the backends keep module-level scratch state and the
kernel context is preemptible. That was fixed where the damage was. The
question it raised -- "what change stops this happening again for any
ring-3 app?" -- is what this milestone is.

**What is actually wrong today, in order of what it costs.**

1. **No blocking state.** This is the gap everything else hangs off.
   `uapp_desc.tick_ms` exists precisely because an app without a cadence
   has nothing to wait ON, so it polls; the WM waits for the disk by
   halting inside a rotation participant. Wait queues fix the CPU waste,
   make `tick_ms` optional, and stop a busy app degrading the desktop.
2. **No priorities.** The compositor and a background demo are peers.
   Every real desktop ranks the compositor above ordinary apps.
3. **The kernel context is itself a rotation participant** (`ROT_KERNEL`
   in `scheduler.c`), which is unusual, load-bearing today, and
   DISAPPEARS with The GUI in ring 3 stage 4. Strong argument not to build
   scheduler features that assume it.

**On "make the scheduler pluggable, like Linux".** Worth being precise,
because the premise is a common misreading: Linux does not swap
schedulers. It has scheduling CLASSES -- stop, deadline, RT,
CFS/EEVDF, idle -- queried in a fixed priority order and compiled in.
Pluggable schedulers were proposed repeatedly and explicitly rejected
for years; the runtime-swappable mechanism (`sched_ext`, BPF) only
landed in 6.12 and is an escape hatch for experimentation, not how Linux
schedules. So the model worth copying here is classes, not plugins.

**And a plugin interface would be actively wrong for this project right
now**, by its own standing rule: a seam with exactly one implementation
is UNVALIDATED (see `docs/decisions.md` on `struct win_transport`). A
scheduler plugin API with one scheduler behind it is that trap with more
surface area. Two concrete classes with two real users is the honest
version of the same idea; a plugin interface can come later if a genuine
third policy ever turns up.

**Suggested order:** wait queues first (biggest win, subsumes the
workarounds), then the two classes, then convert the preemption guard to
a sleeping lock. Only then consider anything pluggable.

Today's scheduler is a preemptive round-robin over `procs[]` with the
KERNEL CONTEXT as one of the rotation participants, no priorities, and
**no blocking state at all**. Nothing can sleep until an event; it can
only spin. Everything below follows from that one gap, and the staging
matters more than the individual items -- see the Details entry.

Prompted by a real bug (2026-08-17): a ring-3 app doing ordinary file
I/O could freeze the desktop for seconds and silently corrupt
kernel-side filesystem operations. Both were fixed at the point of
damage (a preemption guard in `vfs.c`, `fs_read_into()`, a lost-wakeup
race in `ata.c`), and none of those fixes address the shape that let it
happen.

**Sequencing:** do this AFTER the GUI's move to ring 3, stage 4. Moving the WM to
ring 3 deletes the scheduler's strangest case -- the kernel context as a
rotation participant (`ROT_KERNEL`) -- and it would be a waste to design
priorities and wait queues around a participant that is about to stop
existing.

**Items, in full.**

- [x] ~~**Blocking + wait queues.**~~ DONE 2026-08-20 -- a wait channel is an ADDRESS, so a wake reaches one pipe or one client rather than a category. The roadmap ticked this and this list did not, which is the drift a duplicated item always produces.

- [x] **Retire `uapp_desc.tick_ms` as a REQUIREMENT.** DONE 2026-10-10: a `tick_ms` of 0 arms a 33 ms timer, and the polling loop is `UAPP_POLL`'s, which DOOM and `fsclient` set. It exists because an app with no cadence otherwise polls with `sys_yield()` at full speed; Control Panel omits it and burns 100% of every slice it is given. With wait queues it becomes an optimisation rather than the difference between a well-behaved app and a spinning one.

- [x] **Two scheduling classes, Linux-shaped.** DONE 2026-10-10: `SCHED_FIFO`/`SCHED_RR` (1..99) above `SCHED_OTHER`, nice a CFS weight rather than a rank, a per-process watchdog and a work-conserving throttle, and only init may raise anything -- services ask through `CPUSchedulingPolicy=`; toywm runs `SCHED_RR 1` and snddrv `SCHED_FIFO 20`. Under four busy ordinary processes the compositor's worst frame-wake lateness went from 975 us to 30-34 us (KVM, `latency_under_io.py --load cpu`). Built before the GUI's ring-3 stage 4 after all: the kernel context simply takes part in the fair class at nice 0, so nothing here assumes `ROT_KERNEL` stays. `docs/decisions/kernel-processes.md`, "Two scheduling classes: realtime above fair, and nice is a share".

- [x] **Realtime for a program started by hand.** DONE 2026-10-16: a program asks init over its control channel (`INITCTL_REALTIME`, `uinitctl_realtime()`, `chrt`), and init grants it only when the target pid's PROGRAM -- the kernel's exec-path record -- is a loaded service's `Exec=` with a realtime `CPUSchedulingPolicy=`, or an `/etc/realtime.d` entry's, at no more than the listed priority. An exec now ends a granted class, and `chrt`'s launch form spawns its program `SPAWN_STOPPED` so a refused one never runs. A hand-started `snddrv` asks for itself and serves `SCHED_FIFO 20`. `docs/decisions/kernel-processes.md`, "Realtime for a program started by hand: init checks the PROGRAM".

- [x] ~~**Replace the preemption guard with a real sleeping lock.**~~ DONE 2026-09-18 (69c02656), and its payoff landed 2026-09-23 when `ata.c`'s DMA and cache-flush waits started sleeping under it. What that took, and the convoy it exposed, is `docs/design/blocking-design.md`'s "What stage 2 found".

- [x] **Journal commits off the volume lock.** DONE 2026-11-30: 5d's last run was taken on the X99 (NVMe) in place of the Lenovo -- `strict` worst 58 us-1.0 ms, `batched` 5.4-5.5 ms, the ASUS's shape -- after the fix the run found: every NVMe wait from a syscall polled holding the kernel lock, which stalled every core's syscalls under `smp=run`. **Status 2026-11-01: 5a (kernel threads), 5b (handles on one running transaction), 5c-1 (the commit thread's commits in a lock gap) and 5c-2 (an op's own commit in one, 61436c7c) are BUILT** -- on the ASUS under `strict` a `stat` during RND4K-write averages 79-118 us against 4.8 ms, worst 8-34 ms against 135-165 ms; `kvm_soak.py -n 10` clean. **5d's evidence, 2026-11-11, all but the Lenovo**: `kvm_soak.py -n 10` clean 10 in 10 at d73b7065 and red 2 in 10 with the mount lock made a no-op; on the ASUS a `stat /etc` timed inside RND4K-write by `fslat_bench --during` waits at worst 117-119 us under `strict` (the quiet figure) and 2.5-5.4 ms under `batched`. The design doc has each part. The rest of `docs/design/fslock-design.md`, whose stages 0-4a are BUILT (2026-09-23/24): explicit mount state; the journal and scratch per mount and one lock per mount (a `/tmp` stat under disk load on `/` ~10 ms -> ~70 us); data reads and in-place overwrites with the volume lock dropped (an `/etc` stat during diskbench's overwrite phase 12.4-13.1 ms -> 53-83 us); per-inode locks that no op holds while waiting. 4b -- allocating writes unlocked -- was built, won nothing measurable and was dropped; the design doc has why. What still holds a volume longest is a metadata COMMIT: journal images, targets and two device-cache flushes, 25-225 ms each on the ASUS under load. **Measured 2026-09-28 on both laptops** (`docs/roadmap/bugs.md`, the `stat` entry): a `stat` on `/` during `diskbench` waits 146-181 ms at worst under `strict` and 8-75 ms under the default `batched`, so under the default what this stage buys is those tails; it does not touch the per-create lock hold (a create's own commit and metadata work), which the create trims and the directory inode cache cut instead. jbd2's shape is the plan: stage into a running transaction under a short journal lock, commit (flushes included) while the next one fills. The batched transaction is its seed, and it is exactly what the design doc's "honest risk" is about: a missing lock passes every TCG test, so the evidence is `kvm_soak.py -n 10` with a lock-removed control, and `fs_isolation.py --during` for the win.

- [x] ~~**Bound how long a frame can block on I/O.**~~ **DONE 2026-11-29 -- by construction, and enforced.** The kernel's IO WATCH (`kernel/include/kernel/iowatch.h`, f2670ad3, Android StrictMode's disk check in the kernel): a thread that asks with `PR_SET_IOWATCH` has every take of a mount's lock counted (`proc_info`'s `iowatch_hits`) and the first 8 logged (`iowatch:` in dmesg, the call and its path); the WM watches its frame thread from its first frame. `frameio_test`'s tour holds that count at ZERO across an app launched, dragged and closed, a desktop file come and gone, a setting flipped and the Start menu -- red at 2394 calls with the frame not trusting the config cache. The first tour, before the moves, counted 1239 calls in a minute: ~880 were uconf's freshness check (`fs_generation_of()`, whose search-permission walk takes `/`'s lock -- the kernel-wide cost is "A path walk that takes no volume lock"), 24 page faults into the WM's own libraries, the rest the sites below. **What moved off the frame**: the frame trusts uconf's cache (`uconf_trust_cache()`) and the worker's refresh keeps it fresh, and the settings library answers it from a snapshot of every kernel setting's INFO (`usetting_kernel_prefetch()`: a kernel getter such as the time zone's reads its file, and INFO reads the stored value); the cache is warmed at start (`uconf_warm()`), and the libraries read in (`mlockall(MCL_CURRENT)`, the new `SYS_MLOCKALL`); a new icon draws its letter tile and decodes on the worker (`icon_cache_defer()`), the tray's own `tray-*` set decoded at start so a state change never shows one; every launch spawns on the worker (`wm_spawn.h`, GIO's `g_spawn_async`); config and setting writes are written behind (`wm_conf_set()`, `wm_setting_set()`, dconf's writer), a queued value answered at once; the Desktop folder's listing and its launchers' parse, its New folder, rename, Add to desktop and Recycle Bin check, its thumbnails and folder previews, the drives tray's usage poll, the live background's program lookup, the zone and region (`newlocale()` there, `uselocale()` here), the theme's path and the screenshot card's picture are the worker's (`uworker_call()`). **Left, each its own item**: the screen-on panel power-up ("Turn the panel on at screen-on without holding a frame"), w16's `WIN_REQ_LAUNCH` (its reply carries the pid), and `gui spawn` (a test lever). The history: delay accounting first (2026-11-12, the maintainer's "measure first"), whose numbers -- one 2.15 s frame in `desktop_entries` in eight ASUS boots, all lock wait -- moved the app-list reload, config re-reads, icon decodes and the wallpaper to a worker on 2026-11-14.
- [x] ~~**Turn the panel on at screen-on without holding a frame.**~~ **DONE 2026-12-01 -- the waits sleep, and the WM asks from its worker.** The only frame stall the delay accounting found besides the app-list reload was 296-301 ms in `clients` at every screen-on on the ASUS. The cause was bigger than the frame: `SYS_DISPLAY_POWER` BUSY-WAITED through the eDP power-up (the power-cycle wait, T1+T3 padded to 210 ms, training, T8) under the kernel lock, so every core's syscalls waited too. Now each wait of a millisecond or more sleeps (`scheduler_msleep()`, Linux's `msleep()`), sequences are serialised (`display.c`'s and `intel_modeset.c`'s locks), `edp_light()` reads the plane's address just before the pipe comes back so a flip made meanwhile is what lights, and toywm's `screen_wake()` sends the call to its `uworker`. On the ASUS, before: `SLOW FRAME 301 ms -- worst phase 'clients' 297 ms`; after: no screen-on frame over 40 ms in six cycles over two boots bar each boot's first (its ~100 ms render predates the change: "The first screen-on after boot renders ~100 ms with ~50 filesystem calls on the frame"), the panel back trained each time, and the same for a screen turned off from a shell. Rejected: DRM's `ATOMIC_NONBLOCK` shape (a kernel thread and a request queue for one caller that already has a worker) -- `docs/decisions/gui-compositor.md`, "Screen-on sleeps in the driver and is asked from the WM's worker, not a nonblocking commit". Left on the frame: the screen OFF, 50-70 ms while it goes dark.
- [x] ~~**A path walk that takes no volume lock.**~~ **DONE 2026-12-01 -- a VFS directory-attribute cache** (`kernel/include/kernel/dirattr.h`, `kernel/fs/dirattr.c`). `stat()` and `fs_generation_of()` checked search permission on every folder of the path (users stage C) by asking the backend under the mount's sleeping lock, so a program's cheapest "did it change?" question waited behind any commit on `/` -- the io watch found ~880 of 1239 calls in the desktop's first tour were uconf's freshness checks. Now a permission check asks `fs_perm_attrs()`, which answers a folder it has seen from a path-keyed cache of {mode, uid, gid}, read under a per-slot sequence count with no lock; a miss runs the locked `fs_attrs()` and fills. Measured by `/tests/pathwalk_test` as uid 1000: a warm `fs_generation_of()` seven folders deep takes **0** mount-lock takes (one per folder, 7, with the cache off), a warm `stat()` one -- its own entry's. An entry is good while three counters are where its fill read them BEFORE asking the backend: a global one (`fs_chmod`, `fs_chown`, `fs_rename*`, the end of exclusion), its path's bucket (`fs_delete` -- the maintainer's pick over a global bump per delete, which would keep the cache cold through a build or an `rm -r`) and the mount epoch. Keyed by the whole path, not its hash (FNV is forgeable); a backend opts in with `fs_ops.attrs_local`, and userfs (its server can change a share's modes) and FAT32/exFAT (names fold case, so a folder has several spellings) do not. Rejected: a tfs3 `stat` under the mount lock taken shared, the cached read's shape (5445b39c) -- it still waits whenever `/` is held exclusive; and Windows' shape, no traverse check at all ("Bypass traverse checking" for Everyone), which would change POSIX semantics. The why is in `docs/decisions/storage.md`, "A folder's owner and mode are cached by path for the permission walk". Left: "fs_generation_of with no kernel lock".

- [x] ~~**fs_generation_of with no kernel lock.**~~ **DONE 2026-12-01 -- an MPSAFE row that answers the common case and declines the rest.** `SYS_FS_GENERATION_OF` is the poll every config cache makes; its permission walk took no mount lock once the folders were cached, but the call still took the kernel lock. Now `generation_of_lockless()` (`kernel/fs/fs_syscalls.c`) answers an ABSOLUTE path under 192 bytes whose folders are all in the directory-attribute cache and searchable: the string through a new `vmm_copy_string_from_user_nofault()` before anything else (no lock may come between that walk and its read), no cwd (a sibling's `chdir` writes it under the lock), the cache alone (`fsperm_may_search_cached()` -- a miss or a refusal declines, so the locked path fills the cache and logs the refusal), creds read as they are (set at spawn, never replaced). The dispatcher already declines for strace, a monitor ring and a sandbox, which the locked resolve consults. The cache's hit and miss counters moved into `struct cpu` (`this_cpu_add()`), summed by `dirattr_counts()`. `lockless_test` holds it (counted lock-free, the locked path's answer, moves when a file is made, a relative path takes the lock) and so does `pathwalk_test` as uid 1000 (5000 warm calls all lock-free); both red with the row unflagged, and green on one vCPU and four.
- [x] ~~**w16's launch request starts its program off the WM's frame.**~~ **DONE 2026-12-01 -- answered when the spawn thread is done.** `WIN_REQ_LAUNCH`'s last piece checked the file (`stat`) and spawned `/bin/w16` on the frame. Now the policy -- who is asking, a process query, and the vector's shape -- stays on the frame, and the file's check and the spawn go to the WM's spawn thread (`wm_spawn_argv_file()`); the answer is sent from its completion on a later frame. The asker is parked in its call meanwhile, so nothing else is answered on its ring; an answer owed to a client that went away is dropped by ticket (`wm_launch_forget()`), and `uapp_launch()` waits up to 10 s rather than the 1 s other calls do, since an answer arriving after a call gave up would be taken as the next call's. `w16_gui_test`'s MDI round counts the WM thread's filesystem calls across WinExec: 0, and red with the on-frame version.
- [x] ~~**The first screen-on after boot renders ~100 ms with ~50 filesystem calls on the frame.**~~ **DONE 2026-12-01 -- the lock screen's first draw, prepared on the worker.** `guictl frameio trace on` named them on the ASUS: the first wake is the first LOCK, and its frame read `/etc/passwd` twice (`lock_on_resume()`'s and `pick_account()`'s `getpwuid()`, 10 calls in 'clients', with privd's has-a-password probe beside them) and rasterized the hero clock face from `liberation-sans-bold.ttf` (39 calls in 'render': `ugfx_font_hero()`, a whole face at four times the session's height, ~110 ms of CPU -- 0 ms waited). The Leave page's display-size face cost the same way, 53 ms, at its first open. Now the WM builds the three sized bold faces on its worker at start and after a font change (`ugfx_font_sized_build()`/`_install()`, `wm_fonts_prepare()`), and looks up its own account and whether it has a password on the worker at start, when the screen goes dark, when the saver starts and after an unlock (`wm_login_prepare()`) -- prepared when the lock begins, not at wake, as a Linux screen locker is started at idle. On the ASUS, before: `SLOW FRAME 116 ms -- render 111 ms; filesystem calls 49`; after: `SLOW FRAME 51 ms -- render 50 ms; filesystem calls 0`. `frameio_test`'s first-lock round holds it (Super+L and a saver's end: no call, no face rasterized by a draw, three installed by the worker), red with the start-time prepares removed. What is left is per lock, not per boot: "The lock screen blurs the wallpaper on the frame at every lock".
- [x] ~~**The lock screen blurs the wallpaper on the frame at every lock.**~~ **DONE 2026-12-01 -- the backdrop is made on the worker and kept.** `wm_login.c` copies the wallpaper on the frame thread (a blit: the decoded picture is the frame's state) and blurs and darkens it on the WM's `uworker`, with a blur scratch of the worker's own (`ugfx_blur_rect_scratch()`; `ugfx_blur_rect()`'s stays the main thread's). It is made at start, when the screen goes dark, when the saver starts and after an unlock -- the account lookup first, the blur behind it -- and again whenever the wallpaper, the screen's size or the display scale (the blur's radius) changes, and kept between locks. With none at the screen's size yet (the greeter's first frames) the lock shows the plain slate until the worker's is in. On the ASUS at 1920x1080, before: `SLOW FRAME 51 ms -- render 50 ms`; after: no frame over 15 ms across a lock, the backdrop ready at open. `frameio_test`'s first-lock round holds it (`gui login`'s `backdrop.at_open` is `ready`), red with the start-time prepare removed.

### DOS stage 1b: EXEC (21h 4Bh) and our own small shell

Picked 2026-12-03 as the session after stage 1 (`docs/design/dos-design.md`).
EXEC loads a child program into the memory its parent left, with its own
PSP and JFT copied from the parent's, and 4Dh then gives its exit code;
the shell is our own (DOSBox's shape, chosen 2026-12-02): COMMAND.COM's
built-ins (DIR, CD, TYPE, COPY, DEL, SET, ECHO, VER...), `.BAT` files
with their own small language, and redirection and pipes -- which MS-DOS
6.22's MORE needs, reading only standard input, as `TYPE FILE | MORE` and
`MORE < FILE`. EDIT is a 413-byte stub that EXECs `QBASIC /EDITOR`, so
it is the first real program to reach for the pair.

### The DOS Sound Blaster lacks MIDI, ADPCM decoding and DMA identification; recording gives silence

Not built in stage 3 (`userland/utils/w16/sb16.c`, 2026-12-04): the DSP's MIDI commands (30h-38h) and an MPU-401 at 330h, so General MIDI music has nowhere to go; ADPCM decoding -- 16h/17h, 74h-77h and their auto-init forms run on time and raise their interrupts, but play silence; E2h's DMA identification, which Creative's own diagnostics use; the ASP (0Fh, F9h); and recording, which writes silence through DMA. Each is a command `command()` ignores or treats as silent today. Built 2026-12-04: the MPU-401 at 330h in UART mode and the DSP's 38h/34h-37h, played by `media/umidi.h` through the system's SoundFont; ADPCM decoded by `uadpcm_ct_byte()`.

### DOS: the pacer cuts a game waiting on the 3D card (Descent II's level ~10 fps on the ASUS, host idle)

Found 2026-12-12 with Descent II's 3Dfx build on the ASUS (`w16 --stats`
read twice in a level, 110 s apart): ~10 frames a second, the emulated
CPU at ~5 MIPS (a few thousand instructions a millisecond), the CPU
thread dozing 70% of the time, the render thread drawing 25%. The level
is card-bound -- the render thread needs ~31 ms a frame -- so the CPU
waits on it (`settle()`, a status poll), and full speed's pacer
(`dosapp16.c`'s `max_pace()`) reads a millisecond that held such a wait
as the CPU being slow: a stall, a late window, a cut, until the CPU is
slow enough not to wait. Tried and not kept: leaving the waits out of
the busy time, the stall test and the lag -- 26 frames a second at 63%
of real time, but Tomb Raider fell from 28 to 18 with its render thread
drawing slower (`docs/decisions/gui-w16.md`). Built 2026-12-12: a
status poll waits to the end of the machine's millisecond at most, and
every wait of the CPU thread for the card passes as much emulated time,
counted halted (`pc16_stall()`); the pacer leaves it out. ASUS, the same
key script, 100 s of a level: 11.6 -> ~25 frames a second at 100% of
real time, the card drawing ~88% (card-bound); Tomb Raider 27.3 -> 28.2.
