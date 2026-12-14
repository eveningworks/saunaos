# Roadmap: details

Full reasoning, phased test plans and `docs/decisions.md` pointers for
the items in **[docs/roadmap/roadmap.md](roadmap.md)**, which is the list itself.

Split out on 2026-08-18, when the two halves together passed 4,300
lines: the list is read every session and the details once per item, so
keeping them in one file meant scrolling past the half you did not want.
The order here follows the old milestone numbering rather than the
list's layers, deliberately -- these are anchors, and re-sorting them
would break every pointer into them.

**Only the long form of OPEN work is here.** When an item is ticked,
`tools/gen/gen_roadmap.py --write` moves its block to
[roadmap-details-done.md](roadmap-details-done.md).

Full reasoning, phased test plans, and the git history/decisions.md pointers for
every item above, in the same order.

### Async I/O to the desktop

Apps run in kernel space, so a disk write from Notepad's Save, the shell's
`stress`, or a future Terminal command all sit inside the same call stack
`wm_run()`'s event loop is also on -- a slow write freezes the whole
desktop, not just the operation. Broken into phases, each independently
testable:

1. [x] ~~Non-blocking DMA start/poll primitive~~ -- done (see the v0.1.0 release): `dma_transfer_start()`/`dma_transfer_poll()`
   (`kernel/drivers/ata.c`/`ata.h`), built from the same `dma_issue()`/
   `dma_finish()` halves the existing blocking `dma_transfer()` uses, so the
   blocking path is unchanged. No real caller yet -- proven standalone via
   the `dmatest [lba]` shell command (read-only, byte-compares a blocking
   read against the non-blocking one, reports poll count).
2. [x] ~~Steppable write API~~ -- done (see the v0.1.0 release
   entry): `fs_write_range_begin()`/`fs_write_range_step()` (`fs.h`,
   dispatched through `fs_ops.h`/`vfs.c` to `tfs.c`'s
   `tfs_write_range_begin()`/`_step()`), built from the same
   `write_range_one_block()` helper `write_range_impl()` uses, so the
   existing blocking path is unchanged. No real caller yet -- proven
   standalone via the `steptest <mb>` shell command (writes via an explicit
   step loop the command drives itself, verifies byte-for-byte against
   readback, reports step count).
3. [x] ~~Wire up one real caller~~ -- done (see the v0.1.0 release): `wm_run()` polls a pending write once per frame
   (`apps/wm/wm.c`, a new WM-global `pending_write` slot) instead of
   calling `fs_write_range()`/`fs_write()` and blocking; Notepad's Save As...
   (`apps/notepad.c`) is the first non-blocking caller, via two new public
   entry points (`wm.h`'s `window_start_write()`/`window_write_pending()`)
   and a completion callback (`gui_apps.h`'s `on_write_complete`). A real
   bug (a stale cached `struct window *`, not safe to hold across frames in
   this WM -- see `docs/decisions.md`) was caught and fixed during QMP
   testing, not by code review alone. Test: QMP -- seeded a large file
   directly onto `disk.img` (the writer tools via `tools/build/seed_disk.py`, no boot needed),
   Notepad Save As... over it, clicked a second window immediately after
   confirming Save -- caught "Saving..." with the Save button disabled, and
   the desktop successfully switching focus to the other window while the
   write was still in flight, proving it didn't freeze.
4. [x] ~~Generalize to reads and the plain shell prompt~~ -- done (see
   the v0.1.0 release). Read side:
   `fs_read_range_begin()`/`fs_read_range_step()` (`fs.h`, dispatched
   through `fs_ops.h`/`vfs.c` to `tfs.c`'s `tfs_read_range_begin()`/
   `_step()`), built the same way Phase 2 built the write side, plus a
   second `wm_run()` poll slot (`pending_read`/`pending_read_win`)
   mirroring Phase 3's write slot -- Notepad's Open... is the first
   real caller.
   Shell side turned out not to need `wm_run()`-style ambient polling
   at all: `shell_main()` (`kernel/shell/shell.c`) is a REPL with no equivalent
   per-frame tick between "block on keyboard input" and "dispatch one
   command", so there's no loop to hang a pending op off of the way
   `wm_run()`'s `for(;;) { hlt; ...; }` does. The actual gap (see
   `keyboard.c`'s own `keyboard_getchar()` comment) is narrower: a
   blocking command doesn't get `debug_console_poll()`/
   `vga_cursor_tick()` serviced at all until it returns, unlike the
   shell's idle wait at the prompt (already rides `keyboard_getchar()`'s
   `hlt` loop) or the GUI (rides `wm_run()`'s poll). Closed by making
   `cat` (`kernel/shell/shell_fs.c`) -- the shell's one command with no size cap
   on how much it blocks reading, unlike Notepad's Open... which is
   capped at `SCROLLBACK_CAP` and finishes in 1-2 steps regardless -- use
   the stepped read API in its own loop, calling
   `debug_console_poll()`/`vga_cursor_tick()` between blocks instead of
   not at all. No `hlt`/throttling in that loop (unlike `wm_run()`'s,
   which is gated on its own idle wait) -- `cat` has real work to do and
   wants to finish as fast as the disk allows, it just also services the
   debug console/cursor between blocks now.

Separately, async/continuously-armed process spawning for the GUI Terminal
(Async I/O to the desktop phase 4b) -- [x] done, see the v0.1.0 release
entry. Was deliberately deferred, not started, when `ls` migrated to a
real `/bin` binary (blocked in the Terminal same as `run` at the time,
see docs/decisions.md) -- the blocker was architectural, not a small fix:
`elf_run_from_fs()`/`process_run_ring3_args()` (`kernel/proc/elf_run.c`,
`kernel/proc/process.c`) is synchronous and blocking by design, and
`wm_run()` is a plain, uninterrupted kernel-space event loop, never itself
scheduler-managed. Built as planned:
- **A public, non-blocking spawn API**: `scheduler_spawn(path, args)`/
  `scheduler_poll(pid, &exit_code)` (`kernel/include/api/scheduler.h`,
  `kernel/proc/scheduler.c`) -- a thin public wrapper over the M16
  scheduler's existing (previously `static`) `spawn_from_fs()`, extended
  to build a real argv via a newly-exposed `elf_build_argv_on_stack()`
  (promoted out of `elf_run.c`, same layout `elf_run_from_fs()` itself
  uses) instead of the trapframe always zeroing rdi/rsi. A process that
  exits now becomes a `SCHED_ZOMBIE` (holding its exit code) instead of
  being freed straight to `SCHED_UNUSED` -- `scheduler_poll()` is the
  explicit reap step, same two-phase shape a real `wait()`/`waitpid()`
  has.
- **The scheduler continuously armed**: `scheduler_armed` is now set once
  in `scheduler_init()` and never unset (`scheduler_demo_run()`/
  `schedtest` no longer touches the flag at all) -- safe because an armed
  tick over an empty process table is a byte-for-byte no-op, the same
  invariant that made the old demo-only flag safe in the first place, see
  `scheduler.c`'s updated top comment.
- **`wm_run()` polling a running process**: a third WM-global slot,
  `pending_proc`/`pending_proc_win` (`apps/wm/wm_internal.h`), polled
  once per frame via `scheduler_poll()` -- mirrors `pending_write`/
  `pending_read`'s exact shape (`wm.h`'s `window_start_process()`/
  `window_process_pending()`, `gui_apps.h`'s `on_process_exit`
  callback), including `bring_to_front()`/`close_window()` keeping
  `pending_proc_win` accurate and `close_window()` refusing to close a
  window with a process pending. One real difference: this poll doesn't
  make the process's output appear -- that already streams straight into
  the window's scrollback via `vga_putc()`'s active sink (`vga.h`) the
  instant each `SYS_WRITE` syscall runs, independent of `wm_run()`'s
  frame rate; the poll only detects completion.
- **Per-window process state in `apps/terminal.c`**: `st->running_pid`
  (blocks all keyboard input while set, same as `st->in_editor` does for
  `edit`/`nano`) and `st->saved_sink`. `ls` always spawns async now;
  `run <name>` does too, but ONLY for names on a new explicit allowlist,
  `RUN_ALLOWED_BINS` -- the opposite of `BLOCKED_CMDS`'s blocklist
  approach, deliberately: each entry (`crash_test`, `exit_test`,
  `file_test`, `hello`, `lspci`, `newsyscalls_test`, `socket_test`,
  `write_bad_test`, `write_test`) was checked against its own
  `userland/*.c` source for the two real hazards -- reading stdin (there's
  no stdin routing to a spawned process yet, so one blocked on it would
  hang forever, and `close_window()` refuses to close a window with a
  process pending, stranding the whole window) or touching the
  framebuffer/its own window directly -- not assumed safe by name alone.
  Excluded: `echo` (loops on `SYS_READ_KEY` waiting for Esc, which never
  arrives), `gui_test` (framebuffer takeover; `win_test` was here too
  until it was deleted on 2026-09-08 with the path it exercised),
  `counter_a`/`counter_b` (infinite-loop-by-design `schedtest` demo
  processes, not real commands). `crash_test` deliberately faults --
  verified safe anyway: `idt.c`'s fault handler was already
  scheduler-aware from M16 (`recoverable`'s `scheduler_current_pid()`
  check), tearing the process down and reporting "RING-3 PROCESS
  CRASHED" through whatever sink is active with exit code -1, exactly
  like a legacy `run crash_test` from the physical shell -- confirmed by
  actually running it through the new path in QMP testing, not assumed.
- Test: QMP -- `schedtest` still spawns/interleaves/exits its two counter
  processes correctly with the scheduler now permanently armed; the
  physical shell's legacy `run <name>`/`ls` unaffected; in the GUI
  Terminal, `ls` lists a real directory and reports "Process finished.
  Exit code: 0", `run exit_test`/`run crash_test` report the right exit
  code (42, CRASHED) without freezing or hanging, `run gui_test` and
  `schedtest`/`gui` still get the expected refusals, and the window
  closes normally afterward with no stuck state. `tools/runners/preflight.sh`
  (build + boot smoke test) passed throughout. Screenshots in
  `screenshots/2026-08-12/`.
- Not done this round, deliberately out of scope: stdin routing to a
  running process (needed before more of `RUN_ALLOWED_BINS`'s exclusions
  could be reconsidered), and any Terminal-side visual indicator that a
  process is running beyond the missing prompt/blocked input (no
  spinner/"Running..." status the way Notepad's Save/Load show one --
  every allowlisted binary finishes in well under a frame in practice, so
  there was nothing to visually prove was non-blocking the way Notepad's
  Save As... needed a deliberately large file to demonstrate).

### Storage hardening

**TFS3's bitmap barrier, traded for replay reconciling the bitmaps.** The bitmaps are written unjournaled BEFORE the transaction that makes an allocation reachable, and a drive with a write cache may put the committed journal header on the media first; replay does not look at the bitmaps, so a crash there left a replayed inode on space marked free -- a double allocation waiting for the next allocator. The fix (2026-10-17) is barrier 0 in `txn_commit_raw()`: a device flush before the journal writes whenever bitmap or GDT blocks went out since the last one (`alloc_unfenced`). Its cost is one extra flush per create and one per batched commit, on a path where barriers were already 56-69% of block time on real hardware. The alternative pays nothing at run time: when replay applies a transaction, mark every block and inode the replayed records reach as allocated before the volume is used -- e2fsck's pass 5 after an unclean ext2 shutdown, or ext4's answer of journaling the bitmaps themselves. Its cost is a full reachability walk at mount after every crash that replayed (the fsck walk, already written, run in repair mode for "referenced but free" only) and the code to run it before anything allocates. Worth it only if creates measure flush-bound: a create loop timed on the ASUS with and without barrier 0 would say.

**`rename()` that replaces its destination atomically.** TFS3, FAT32 and ramfs all refuse an existing destination ("destination taken"), so a program publishing a file others read does it in three steps -- write `x.new`, move `x` to `x.old`, rename `x.new` to `x` -- and a reader in the gap finds no file at all. `tftpd` and init's status file (2026-09-23, after `service` read it half-written) both carry the dance. POSIX `rename(2)` replaces in one step, and the journal already stages a rename's two inodes in one transaction, so the backend change is removing the refusal and freeing the displaced inode inside that transaction.

**Path watches for any process, not just the compositor.** `SYS_FS_WATCH` (2026-09-23) exists so the desktop stops polling the disk, and its event goes to the kernel's one event queue -- the compositor's. System Settings and the File Manager still poll on timers. The general shape is inotify's: a watch table per descriptor and a `read()` that returns records, which needs a readiness wait over more than one kind of object first.

`root=` on the boot line -- `kernel/fs/vfs.c`'s `try_partitions()` mounts
the FIRST partition any volume-relative backend claims, minus the ones
whose GPT type says they are the firmware's. That is unambiguous while
TFS3 is the only filesystem and stops being so the moment FAT32 lands:
a disk with TWO ordinary partitions each holding a filesystem a backend
claims would boot the first, whichever the user meant. Real systems NAME
the root volume rather than discovering it (Linux's `root=`, then
`/etc/fstab`), and that is the fix -- not a cleverer probe order, which
would only move the guess. Wants `docs/reference/boot-flags.md` to grow a row, and
the flag has to accept a partition INDEX at minimum; naming by GUID or
label is the better answer and needs somewhere to put the label.

The ESP half of this is already answered, and by type rather than by
guessing: the stock disk carries a FAT32 ESP (it is where the kernel
lives -- `tools/build/install_grub.py`), and `partition_is_firmware()` keeps
it out of the scan entirely, so a future FAT32 backend will never be
offered it. What is left is genuinely ambiguous cases.

**The root filesystem is a PARTITION, or it is RAM** -- designed in
`docs/design/rootfs-design.md`, not built. Three of the four roadmap items
above are its stages, and the order between them is load-bearing: a
`ramfs` backend has to exist before a flat volume can be refused, or
the refusal's failure path is a machine with no filesystem at all.

What the design settles, so it is not re-derived: "RAM-only" today is a
label on nothing (a diskless boot mounts no filesystem and every `fs_*`
call fails); ramfs is a real `fs_ops` backend over the kernel heap
rather than TFS3 on a RAM block device, because a journal and a
superblock buy nothing against memory that dies with the power; file
data is CHUNKED because `heap_os_alloc()` asks
`pmm_alloc_contiguous()`, so one buffer per file fails on a fragmented
machine while `meminfo` still shows memory free; and it takes a byte
budget (half of free RAM, tmpfs's own default) because this kernel has
no OOM killer and the ramfs would compete for frames with the allocator
everything else depends on. The doc also enumerates exactly what
refusing a flat volume breaks -- six things, including the live image,
which gains a partition table rather than an exemption.

~~Batched journal barriers~~ -- **done, and it landed differently from
how this item framed it.** The framing was `ata_flush_begin()`/`_end()`
generalised into the block layer so a write shares one flush. What
shipped defers the COMMIT itself (`storage.sync = batched`), which is
strictly more: skipping the barriers alone still performs every commit's
four block writes, and measuring showed that batching beats `lazy` --
which does skip the barriers -- by more than 2x on hardware.

A write-back page cache -- **stages 0, 1a, 1b, 3 and 4 are BUILT; stage 1
is re-scoped and stage 2 demoted, both by measurement.** Stage 1b is the
write-through DISK CACHE under the filesystem (2026-10-17): on the ASUS
it took a real session from 126,200 block pages read off the disk to
11,355. `docs/design/pagecache-design.md` has the detail. `fsync()` arrived early, scoped to the volume rather than the
file, because `batched` needed it.

What the last measurement says about the rest: with everything built, a
sequential write on the laptop spends 43% of its block time in flush
even in `batched`, 16% in reads and under 1% in path resolution. The
remaining commits are forced by OTHER operations opening transactions,
so reducing them further needs per-transaction journal staging -- a
change to the journal, not a cache above it. **The workload is no longer
read-bound, and a page cache does not sit where the cost is.**

That measurement was a linear benchmark, which has no repeats. The
boot word `cachesim` and `/bin/cachesim` measured what a page cache
(and a block cache under the filesystem) would hit on the machine's
real workload; the laptop's session chose the block cache (stage 1b).
What stage 1 has left is CPU, not disk -- measure it before building.

The number it chases is measured rather than guessed: on the bare-metal
laptop, `storage.sync = lazy` (barriers off entirely) gives 36.55 MB/s
sequential against strict's 14.68, and 4.01 against 1.09 at 4 KiB. That
is what removing flush cost is worth on real hardware, and a page cache
aims to reach it by BATCHING barriers rather than skipping them.

Two things in that document are worth knowing before starting: the
journal can already group-commit (32 slots, and `create_entry()` and
`fs_rename()` each stage several blocks and two inodes under one
transaction), so no format change is needed; and the kernel has NO
reclaim mechanism of any kind, so a page cache is the first thing here
that would have to give memory back.

One AHCI command at a time costs ~7x virtio per command -- measured
2026-09-04 with `QUERY_BLKSTAT`, KVM, 16 MiB: a sequential read issued
13189 block reads at **100 us each on AHCI** against **14 us on
virtio-blk**, with the call counts within 4% of each other because they
are the filesystem's and not the driver's. That control is what
separates the two problems: the filesystem was issuing too many
commands (fixed), and AHCI is slow per command (not).

Three candidates, none yet measured against each other: `run_command()`
uses ONE command slot and waits for it, so the round trip cannot be
pipelined; inside a syscall the wait is a busy-poll on `PxCI` with
interrupts off and no `pause`; and every transfer is memcpy'd through a
64 KiB DMA bounce buffer rather than mapping the caller's pages. The
first is what NCQ and the async block interface below would address, and
the third is a PRDT that describes the caller's buffer instead. Worth
knowing before assuming this is emulator overhead: real hardware does
real DMA, so the bounce copy and the poll are a larger share there, not
a smaller one.

Run the kernel suite on AHCI too. `ktest_run.py` defaults to ATA and CI
runs the suite twice, on ATA and on virtio-blk (`docs/conventions/build.md`)
-- so **AHCI, which is what every modern machine and the bare-metal
laptop actually boot, is the one backend no automated run covers.**

That is not hypothetical. `sys_sync()` was ATA-only: with no software
sector cache it returned "nothing was pending" having asked the drive
for nothing, so `sync` was a silent no-op on AHCI and virtio-blk alike.
The KTEST written for it (`blkstat`, "sync flushes the device even with
no software cache") demonstrates the gap exactly -- restore the old
early return and it PASSES on ATA and FAILS on AHCI. A suite that only
ever runs the backend with the cache cannot see a bug in the ones
without it.

`vm.py --disk-kind ahci` already exists, so this is a runner change
rather than new machinery.

A sector cache on the AHCI and virtio paths -- `ata_cache.c`'s 256 KiB
write-back cache is reached only through `ata.c`'s read/write, so a
machine whose root is AHCI (every modern laptop) or virtio-blk has no
sector cache at all. `struct atac_ops` is already a three-function
abstraction, so the code is close to reusable; what needs deciding is
OWNERSHIP, because the cache is a singleton and all three drivers
initialise at boot. Claiming it when the ROOT is chosen is the obvious
answer and is not what happens today -- `ata_init()` takes it
unconditionally, so on a machine with both, ATA holds a cache it barely
uses while the root gets none.

Why it is worth doing, measured on QEMU/KVM/AHCI, 16 MiB sequential
write: after the pointer-table caching landed, reads are still **76% of
block-layer time** (974 ms of 1288) at 2.4 read calls per block written.
Those are bitmap, group-descriptor, inode and dirent reads -- small,
repeated, and exactly what a sector cache absorbs. The pointer tables
themselves are already handled inside TFS3 and are not the remainder.

The caution from `docs/decisions.md` still stands and is why this is not
simply "move it to the block layer": a cache above the drivers would sit
where `g_whole` and a partition on it alias the same physical sectors at
different LBAs, so a partition write and a whole-disk read of the same
sector would be different keys and could disagree silently.

~~A TFS3 test reaching double- and triple-indirect addressing~~ --
**done.** `fs_test.c`'s two "indirect blocks survive a write and a read
back" tests reach both tables, and the entry below was wrong about what
made it expensive: it assumed a file of tens of megabytes and therefore
a host-side tool. Writing SPARSELY costs the pointer chain and one data
block instead of everything in front of it, which is how TFS2's own
selftest reached 4.6 GB, so both are ordinary KTESTs. The gap was real
and it cost something: the write path's middle-level walk was rewritten
with the whole suite green, because nothing exercised it.

The original entry, kept for the reasoning it still carries: TFS3 has
the same 12 direct + 3 indirect-level inode as TFS2, but the deepest
thing any current test touches is SINGLE-indirect (`fs_test.c`'s
"truncate cuts a file that uses indirect blocks", 20 blocks). The test
that covered the deeper tables was TFS2's own `tfs_selftest()` and was
removed with TFS2. Reaching the triple-indirect table means a file of
tens of megabytes, so this wants a host-driven tool (the shape
`tools/tests/sweep/ls_test.py` uses to stage a 300-entry directory) rather than a
KTEST inside a booted kernel.

~~Full end-to-end multi-GB file write/read stress test over TFS2~~ --
**done, 2026-08-13.** Both `stress 4200` (326 s) and `stress 8192`
(692 s) PASSED, each written, read back and verified byte-for-byte,
at 23.2 and 21.7 MB/s write. 8192 MB is the whole point of the 9 GiB
image: it exercises the block allocator, the indirect-pointer chains and
the journal at a scale nothing else here reaches.

Two things worth keeping from how this finally happened. It had been
sitting unattempted because the estimate was wrong in a discouraging
direction -- this entry predicted ~20 and ~40 minutes from a
then-current ~3.5 MB/s, but the write-batching work landed in between
and the real runs came in at 5.5 and 11.5 minutes. An estimate written
against an old measurement is worth re-deriving before letting it decide
what's too expensive to try. And the first `stress 4200` attempt did NOT
pass: it died at 11% on an ATA timeout that turned out to be a real
driver bug (see the commit that added it on the pre-issue
busy wait). The scale test earned its keep by failing first.

~~TFS2/ATA write performance, part 2~~ -- done, see the commit that added it. Went exactly the way this item predicted (raise the
per-command cap, then batch contiguous runs into it): the DMA bounce
buffer grew from 1 frame to 16, `ATA_MAX_SECTORS_PER_XFER` went 8 -> 128
(one full PRD), and `contiguous_run()` merges consecutive blocks into a
single `ata_write_sectors()`/`ata_read_sectors()` call. One thing this
item didn't predict and the measurement did: the zero-fill write every
freshly allocated block used to get was doubling the command count and
splitting the coalesced runs apart, which is why the first cut only
reached 20.3 MB/s of the eventual 25.1. Still open in this area: a
sequential-read benchmark that isn't dominated by `stress`'s own
byte-for-byte verify loop, which is why the read-side gain (27 -> 30.5
MB/s) is measured less precisely than the write side.

~~Also: journal-batched flush~~ -- done, and it landed differently
from how this item framed it. The framing here was "flush once per
logical operation rather than once per physical block", which would have
weakened the per-record guarantee to a per-operation one. What the
protocol actually needs is narrower and costs nothing: of
`persist_record()`'s four flushes, only two are barriers the recovery
path depends on (after the commit header, after the table slot); a torn
journal-data write is caught by the checksum, and a lost header-clear
costs one idempotent replay. Dropping the other two halved metadata cost
with the crash-safety argument unchanged -- a 256-record format went
0.73s to 0.34s. See `docs/decisions.md`.

~~GPT/MBR partition table parsing~~ -- done, see the commit that added it: `kernel/drivers/partition.c`'s
`partition_read_table()` reads LBA 0 (and LBA 1 + the entry array, for a
protective-MBR-signaled GPT disk), exposed via a new `parttable` shell
command. Read-only, parse-only, same as originally scoped here --
a fresh `disk.img` is one raw TFS3 volume (which deliberately
reserves its first 32 KiB for an MBR/GPT -- see docs/design/tfs3-design.md's
"Volumes and partitions"), not a partitioned disk,
and this never gets consulted by the mount path. See `docs/decisions.md`
for why the GPT half of this couldn't be verified via a live in-VM boot
test the way the MBR half was (TFS2's own self-test unconditionally
overwrites LBA 1, the GPT header's mandated location, on every boot) and
what verified it instead (a host-compiled unit test including the real
kernel source unmodified, `tools/lib/mkpart_test.py`).

~~Mounting a filesystem from a partition, and writing a table~~ -- done.
`kernel/drivers/block/block_part.c` makes a partition a `block_device`
that shifts every LBA (Linux's `bd_start_sect`, Windows' `partmgr`), so
TFS3 mounts from one with no backend change; `vfs.c`'s `try_partitions()`
scans the table at boot and mounts the first partition a
volume-relative backend claims. Writing is `SYS_MKPART` + `/bin/mkpart`,
which take a table DESCRIPTION rather than a raw sector write -- this
kernel has no privilege model to gate a write-any-sector primitive
with. `partition.c` also stopped calling `ata_read_sector()` directly,
which had made `parttable` blind on any machine without an IDE
controller. Verified by `kernel/drivers/partition_test.c` (a GPT and an
MBR round-tripped through the writer and the parser in a running
kernel -- the live GPT proof the entry above could not get) and
`tools/tests/sweep/partition_test.py` (four boots, two images, `df` reporting the
partition's size and not the disk's). Host side:
`seed_disk.py --partition`, `tfs3_writer.py --at-lba`,
`mkpart_test.py --layout`. See `docs/decisions.md`.

### Drive health: SMART over AHCI/IDE and NVMe's health log, shown in Device Manager -- `smartctl`, GNOME Disks

Put on the roadmap 2026-10-06 (not scheduled). SATA reports health through SMART READ DATA and
its threshold page (ATA `B0h`), NVMe through the SMART/Health log page
(Get Log Page `02h`); both drivers exist and neither asks. The useful
part is small: an overall verdict, temperature, power-on hours,
reallocated and pending sectors, media errors -- what GNOME Disks shows
and Windows' "Drive health" condenses to one line. A `/bin` command
first, then Device Manager's properties pane.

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

### A faster GUI suite

Measured 2026-12-08: 173 tools, ~7,100 tool-seconds, ~920 s at 8 guests;
a guest boots to the desktop in ~4 s and idles at 5-8 % of a core, so
the time is in the tools. The input cache (BUILT, `docs/decisions/workflow.md`)
skips what did not change; a change to the kernel, toywm or `libs/ui`
still runs all of them, which is what the other three items are for.

- **The fifteen slowest tools** -- w16, sdlwindow, saver, hoversweep,
  browser, shotopts, uterm, sysupdch, paint, placesmenu, glass, anim,
  settings, dos16_window, crashview: ~31 % of tool time. Start from a
  `gui_regress.py --sleep-profile` run, replace fixed waits with waits on
  what is asserted. The slowest one is also the run's floor.
- **A quick tier** -- ~25 tools chosen to cover the toolkit, the WM and the
  main apps, run on every change; the full suite at a release and
  overnight. A RUNNER header key (`tier`) rather than a list kept apart.
- **An overlap report** -- per tool, which apps it starts and which widget
  ops it reaches (the cache's guest lists already say the first), so a
  merge or a drop is argued from a measurement.

### AddressSanitizer for ring 3: a shadow per process, and libc's malloc poisoning it as the kernel heap does

`heap_core.c` is ring 3's `malloc` too, and its KASAN hooks are already
the right shape. What ring 3 lacks is the rest: a shadow region in each
process's address space (reserved at exec, demand-paged, zero means
accessible), `mmap`/`munmap` and thread stacks keeping it current, a
signal handler's frames unpoisoned on `sigreturn`, and the checks'
runtime in libc -- compiler-rt's shape rather than the kernel's. The
vendored ports would want it most and would report the most.

### Demand paging & shared memory

Today a process's pages are all mapped up front, and every process gets
its own private copy of everything. That's the simplest thing that works,
and it's why `fork()` (`fork()`/`exec()`-style process model) needs copy-on-write to not be
absurd -- but COW is one instance of a general mechanism this kernel
doesn't have: deciding what to map at fault time rather than at load
time.

Build the general version once: a page-fault handler that consults a
per-process mapping description, then allocate-on-first-touch, then
file-backed `mmap`, then `MAP_SHARED` between processes. Shared read-only
text pages between two instances of the same binary fall out of it almost
for free, and are a satisfying thing to demonstrate in Task Manager
(two Calculator windows, one copy of the code).

Ordering note: this and `fork()`/`exec()`-style process model's COW are the same machinery. Whoever
does either should look at the other first -- doing `fork()`/`exec()`-style process model's COW as
a `fork()`-specific special case would mean writing it twice.

### Ring-3 ASLR: randomise the user stack, the mmap base and `ld-toy.so`'s base -- KASLR exists; ring 3 is laid out alike every run

Put on the roadmap 2026-10-06 (not scheduled). Nothing in `kernel/proc`, `kernel/mm` or
`userland/libs/ldso` draws on `krandom`, so a program's stack, its mappings
and the loader sit at the same addresses on every run. Linux randomises
all three by default (`randomize_va_space=2`) and the executable too
when it is PIE. The cheap half is the stack top and the mmap base, at
page granularity, with a `norandmaps`-style switch for debugging; a PIE
main program is a later step, since `cc-design.md` emits `ET_EXEC` at a
fixed base.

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

### A zone's fans (`_ACx`/`_ALx`), and a `_HOT` that hibernates -- no machine here has the one, nor S4 for the other

Found 2026-11-28 by the thermal stage (`kernel/acpi/uacpi_thermal.c`). A
zone may list fans by temperature: `_AC0`..`_AC9` trips and `_AL0`..`_AL9`
packages of fan devices, each switched on through its power resources --
Linux's active cooling. None of the ASUS's three zones has one (it has no
fan), so nothing here could be tested, and the zone's `_ACx` is not read.
`_HOT` asks for S4; with no hibernation it is logged once a crossing. Both
need a machine that has them first.

### The brightness keys change the panel's brightness

Found 2026-11-28 by stage 4b: on the ASUS with `acpi=uacpi`, Fn+F5/F6
raise the EC's `_Q0E`/`_Q0F`, which run and end in a `Notify()` on the
display device (ACPI's 0x86/0x87, "brightness down/up"). Nothing in
SaunaOS installs a notify handler, so the screen stays as it was. Linux's
`acpi_video` turns those into key events the desktop answers;
SaunaOS's Quick Settings already sets the panel's brightness, so this is
a handler on the display device (uACPI's `uacpi_install_notify_handler`)
that steps it -- after 4c, beside 4e's lid and AC adapter.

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

### TFS3: an inode layer

**LANDED 2026-08-14** -- `docs/design/tfs3-spec.md` is the format as shipped,
`docs/design/tfs3-design.md` the decision record. The prose below is kept as
the design-time motivation (written in future tense; the forks it
poses were all decided -- no migration, `FS_MAX_FILES` retired to
TFS2's table size, `FS_PATH_MAX` still binding callers only).

TFS2 stores a flat table of up to 256 records, each keyed by a full
`char path[FS_PATH_MAX]` string (`struct file`, `tfs.c`). Directories
are implied by those path strings rather than being containers -- there
is no object representing "the file itself" separately from the name
pointing at it. That's a fair design for what it does today, and it's
also the single structural reason several ordinary things can't be
expressed:

- **Hard links** need two names for one file. A path-keyed table has
  exactly one name per record, by construction.
- **`rename()`** is a directory operation on a name; here it can only be
  copy-then-delete, which is neither atomic nor cheap for a large file.
- **Unlink-while-open** -- deleting a file something still holds an fd
  to, and having reads keep working until the last close -- needs a link
  count separate from the name. Ordinary POSIX programs do this
  routinely (it's the standard temp-file idiom).
- **`st_ino`/`st_nlink`/`st_dev`** have nothing to be derived from.

The change: split each record into a directory entry (name -> inode
number) and an inode (metadata + the block pointers `tfs.c` already
has). The block layer, the journal, and the write-ahead sequence all
stay -- this is a change to what a record *is*, not to how records reach
the disk. `rename()` becomes a single journalled metadata write, which
is the one place this makes an existing operation genuinely simpler
rather than just more capable.

Worth doing before Multi-user & file permissions (permissions) rather than after: owner
and mode bits belong on the inode, so the other order means putting them
on the path record first and moving them immediately after. While the
record layout is open, it's also the moment to add room for Milestone
32's `time_t`, raise `FS_PATH_MAX` (64) and `FS_MAX_FILES` (256), and
decide whether TFS2 v3 images migrate or just get reformatted -- the
project has already accepted "start fresh" once for `/etc` config
formats (see `docs/decisions.md`), so reformatting is a legitimate
answer here as long as it's a decision and not an accident.

Not a prerequisite for POSIX *alone* -- it's the piece POSIX compatibility
needs that no other milestone owns, but hard links and atomic rename are
worth having regardless of whether that milestone ever happens.

### Block integrity: checksums & scrubbing

`fsck` can tell you the filesystem's *shape* is wrong -- a leaked block,
a bad pointer, a dangling reference. It cannot tell you a block's
*contents* are wrong, because nothing anywhere records what they should
have been. A single flipped bit inside a file is, to every layer in this
kernel, simply the file's contents.

Placed immediately after the inode layer for a practical reason: a
per-block checksum wants to live next to the block pointer that
references it, and TFS3: an inode layer shipped that structure with the room
already reserved (inode bytes 92-95). Add
it then and it's a field; add it later and it's a second format change
with another migration.

CRC32C is the answer for the algorithm, and not only because it's the
standard choice -- `kernel/drivers/partition.c` already needs a CRC32
for GPT header verification, so this shares code with something that
exists rather than introducing a new dependency. The honest limitation
to write down: with no redundancy anywhere, detection is all this can
offer. A mismatch means "this data is wrong", never "here's the right
data" -- which still beats silently returning corruption, and is what
makes a `scrub` command worth having (finding rot while a good copy may
still exist somewhere off-machine is the entire value).

Testing this is unusually tractable: the writer tools already
injects deliberate, precisely-known corruption for `fsck`. A
`--flip-bit` mode is the same idea one layer down.

### Multi-user & file permissions

**`docs/design/users-design.md` is the plan now** (four stages, picked
2026-11-23), and stage A -- identity, nothing enforced -- is BUILT
(2026-11-24): a process carries a uid, gids and groups (`SYS_GETCRED`),
`/etc/passwd` and `/etc/group` ship root and `user`, init's `User=` runs
the desktop and the shells as `user`, and `id`, `whoami`, `ps --user`
and Task Manager show it. No file has an owner yet. The rough breakdown
below predates the design and is kept for its notes:

- A minimal user/group model -- DONE as stage A: the real `/etc/passwd`
  and `/etc/group`, read by `<pwd.h>`/`<grp.h>`, because ported programs
  parse them.
- Per-file owner + permission bits -- on TFS3 the inode already
  RESERVES the room (bytes 92-95, earmarked uid u16 + mode u16 at
  TFS3: an inode layer), so filling it is not even a format bump; TFS2 would
  need a record-layout version bump and is the awkward case, probably
  answered with "permissions are a TFS3 feature" + a caps bit.
- Permission checks in `fs_ops` calls -- `vfs.c`'s dispatch layer is the
  natural enforcement point (one place, every backend benefits), rather
  than duplicating checks in `tfs.c`.
- A login prompt -- even if the default (and only) account needs no
  password yet, having the concept in place makes every later step of
  this milestone meaningful instead of theoretical.

### DOS: a 3dfx Voodoo 1 for Glide games (Tomb Raider's 3Dfx build) -- an emulated card that 3dfx's own glide2x.ovl drives

Asked 2026-12-11, roadmapped rather than scheduled. Tomb Raider Gold's
eXo set (`saunaos-other/tombraider`, `TOMB3D/`) has the 3Dfx builds
(`tomb.exe`, `tombub.exe`) and 3dfx's real DOS Glide 2 driver,
`glide2x.ovl` -- it calls `grSstQueryBoards`/`grSstQueryHardware`, so it
drives the card itself rather than trapping out.

**Two shapes, as other emulators have them.** 86Box/PCem and DOSBox
Staging emulate the SST-1 and run the game's own overlay (Staging's and
DOSBox-X's emulation come from MAME's Voodoo code -- check its licence
before taking any); DOSBox-X also offers Glide passthrough, a stub
`glide2x.ovl` that traps each call to the emulator (OpenGlide and
nGlide's idea). The hardware shape works for every DOS Glide game,
including one with Glide linked in; the call shape reaches first pixels
sooner but needs the overlay.

**What the hardware shape needs in w16:** a PCI device (`INT 1Ah B1xxh`
and ports `CF8/CFC`, vendor 121Ah device 0001h); its 4 MB window
(registers, frame buffer, texture memory) through `cpu16`'s MMIO window,
as the VGA's planar memory goes; DPMI's 0800h mapping that physical
address for DOS/4GW; triangle setup and a software rasteriser (Gouraud,
perspective-correct texturing, bilinear filtering, depth, alpha, fog,
chroma key, dithering); and the card's picture replacing the VGA's while
it scans out. Speed is the open question on the ASUS: 640x480 filtered
likely wants the rasteriser on a second thread.

**Picked 2026-12-11: the hardware shape in w16's own C**;
`docs/design/voodoo-design.md` has the stages and the speed budget.
Stage 1 is built (the card on a PCI bus, its window, its start-up, its
picture, and the `nodpmi` memory manager glide2x.ovl needs): Tomb
Raider's 3Dfx build finds the card, opens it at 640x480 and stops with
"Failed to download texture to 3Dfx board", since Glide sizes texture
memory by drawing textured triangles and reading them back. Stages 2
(triangles) and 3 (textures) are built too (2026-12-11): it reaches its
title and plays Demo Mode. Stage 4 (speed) is built too (2026-12-12): a
render thread and a helper for big triangles, 10.9 to 20.4 frames a
second on the ASUS. Snapshots keep the card (stage 5's first part,
2026-12-12). Left: a second TMU and the other DOS Glide games (the rest
of stage 5).

### DOS: the Voodoo's pixels generated at run time for a mode the compiled table lacks (86Box's shape) -- a game no recording has listed

The pixel loop is compiled in C for each mode the swept games draw most
(`voodoo16_modes.h`, 2026-12-12, `docs/design/voodoo-design.md`): with the
five mode registers constants it costs a third or more less than the
generic loop (Carmageddon's race 86 -> 54 cycles a pixel on the dev host,
Tomb Raider 72 -> 48; on the ASUS Carmageddon's race 11 -> 18 frames a
second, Descent II's level 26 -> 54), and the table covers ~99% of each
game's pixels. A
game not yet recorded draws through the generic loop until its modes are
added -- a line each, from `dos16_check voodoo-replay F --generic`.

**What run-time generation would add, and what it would not.** 86Box
emits x86 for each mode a game sets (`vid_voodoo_codegen_x86-64.h`), so
every mode is covered with no list. Where the table hits, the code would
be what GCC already made: no faster. Wider SIMD is not the lever either:
a loop four pixels a pass (SSE, the depth and chroma tests as masks) beat
the compiled scalar loop by ~7% on Carmageddon's main mode, the texel and
fog-table reads -- scalar per pixel -- being the cost. So this pays only if
games keep arriving whose modes nobody has recorded; until then, a table
line per game is the cheaper way.

### The other daemons off root -- soundd, logd, netheal, snddrv, automountd, kdfiled (users stage E)

Stage E (`docs/design/users-design.md`) moved the network's daemons to
their own accounts, `remoted` among them (the compositor brokering the
clipboard, `docs/decisions/kernel-processes.md`); each of these still
needs something only root has:

- **soundd** opens every client's private audio ring by name, which only
  root may (`kernel/mm/shm.c`). Either clients grant soundd's pid their
  ring, or -- PipeWire's shape -- the mixer runs in each person's session.
- **logd** clears `kernel.panic_record` after saving it, a root setting;
  `/var/log` would be its home.
- **netheal** reboots the machine (a seat row) and writes
  `/var/lib/netheal`.
- **snddrv** claims a PCI device (`dev_claim.c` asks for root): a
  `device` right, scoped to the device it binds.
- **automountd** and **kdfiled** mount and unmount: `automountd` fits
  the `mount` right as it is (`/media/`); `kdfiled` mounts elsewhere.

None of them parses input from the network, which is why they waited.

### Meltdown/Spectre mitigations (KPTI, retpolines), or a written decision -- the ASUS's Broadwell lets ring 3 read the kernel

Put on the roadmap 2026-10-06 (not scheduled). Every address space shares the kernel's mapping
(`vmm.c`: PML4 entry 0), so on a CPU affected by Meltdown -- every Intel
core before Coffee Lake's refresh, the ASUS's Broadwell included -- a
ring-3 program can read kernel memory speculatively, which voids what
KASLR and SMAP promise there. Linux answers with PTI (a second, user
page table carrying only the entry stubs; PCID keeps the switch cheap)
and retpolines or IBRS for Spectre v2; Windows with KVA Shadow. Nothing
in the tree does either -- `cpu_features.h` only names the CPUID bits.
Until there is more than one user the attacker is already the owner, so
this lands with the user model -- except that a SANDBOXED process (the
browser's engine, since 2026-10-16) is an attacker who is not the owner,
and on such a CPU it can still read kernel memory; the honest alternative is a decision in
`docs/decisions/` saying why not, and what that leaves exposed.

### Encryption at rest

Placed after multi-user rather than with the storage work, because the
two need the same machinery: deriving a key from a passphrase and
verifying a password are the same slow-hash problem, and building it
twice would be the `k_path_resolve` mistake again -- two
implementations that disagree in ways nobody notices until they do.

**This is the one milestone where "it runs" tells you nothing about
whether it's correct.** An AES implementation with a subtly wrong round
key still produces confident-looking ciphertext, encrypts and decrypts
consistently, and passes any end-to-end test written against itself --
while being worthless. Published test vectors, as KTESTs, are not
optional here the way they'd merely be nice elsewhere. That's the real
reason this milestone is scoped as "primitives first, plumbing second".

Design intent is full-volume encryption *below* the filesystem, so TFS3
stays completely unaware of it -- the same layering argument as
`fs_ops`: the block device is a driver, what runs on top of it isn't. A
per-block tweak derived from the block number is the one cryptographic
subtlety that can't be skipped; without it, identical plaintext blocks
encrypt identically and the ciphertext leaks the shape of the data.

And write the threat model down plainly, because encryption invites
overclaiming: this protects a powered-off disk image. It does nothing
against anything with access to the running machine, and a toy OS with
no memory protection between the kernel and its own apps should say so
rather than imply otherwise.

### Desktop visual polish

- [x] **A display scale for the whole desktop.** BUILT 2026-10-29 from the "SaunaOS display scale" canvas (M1, S2): `display.scale` (Display > Screen, 100/125/150/175/200 as steps, a live `uui_scalesample` and the step recommended from EDID's size, or the width alone without one -- recalibrated the same day to the maintainer's 125% on both the ASUS and the X99; First-boot setup's Appearance page starts at it). fontd rasterizes at text size x scale and publishes the scale in its beacon; ring 3 multiplies a fixed pixel through `ugfx_px()` (radii, gaps, pads, the focus ring, the taskbar's height, resize bands, popup margins, desktop icons); the cursor takes its exact in-between set (`arrow@1.25x.qoi` .. `@1.75x`, the same day), else the nearest whole one; open windows grow by new/old, as Windows' WM_DPICHANGED suggests. **Strokes stay 1 px** -- the window frame and a control's border -- as Windows 11's window border does: the frame's 1 px is spelled `x + 1` / `w - 2` through the WM and the content-size protocol. Open: icon art above 64 px; window sizes remembered in pixels.

- [x] **A thin-at-rest scrollbar that costs no column.** DONE 2026-10-10 for the Terminal, the maintainer's ask the same day: at rest the 3 px thumb sits inside the margin, the grid takes the column back, and under the pointer the bar widens over the last column. Lists keep the reserved strip -- their rows run to the edge with no margin to hide a resting thumb in (`docs/decisions/gui-toolkit.md`, "Every scrollbar is one shared state in a reserved strip").

~~Basic image support~~ -- done: a BASELINE JPEG decoder in RING 3
(`userland/libs/media/uimg_jpeg.c`, behind `uimg.h`'s codec table), with
`/bin/imginfo` to inspect a file, `uui_image` to put one in a layout,
and Image Viewer to look at one. The kernel contains no image parser at
all and gained no syscall -- see `docs/decisions.md` on why this differs
from the font parser, which IS in ring 0. Arithmetic-coded, lossless,
12-bit and CMYK files are refused BY NAME (`-ENOTSUP`, with a sentence)
rather than half-decoded into a plausible wrong picture. Progressive was
in that list until 2026-09-16; see its own entry below.

What it is checked against, since a decoder tested against itself is
worthless: libjpeg, in three places. `tools/hostchecks/uimg_hostcheck.py` compiles
the same `.c` with the host gcc and compares ~180 generated images pixel
by pixel (worst channel difference 3, which is the level two conforming
IDCTs are allowed to differ by); `/tests/uimg_test` runs nine committed
vectors in ring 3, including the three refusals; `tools/tests/gui/imgview_test.py`
compares the FRAMEBUFFER against libjpeg's decode of the same file. The
host harness earned its place immediately -- it showed the first
version's chroma upsampling was visibly wrong (replication needed a
tolerance of 70; libjpeg's triangle filter brought it to 3).

Measured cost, since it decides whether a wallpaper is affordable: 97 ms
to decode 1280x720 under TCG, once, at desktop start.

~~Progressive JPEG~~ -- done 2026-09-16. SOF2 is decoded end to end:
DC-first and DC-refinement scans, AC-first and AC-refinement with
end-of-band runs, spectral selection and successive approximation, then
one dequantise-and-IDCT pass once every scan is in. That last part is
why it needed a COEFFICIENT BUFFER and could not be bolted onto the
sequential path -- a block's coefficients arrive across many scans and
nothing can be transformed until the last one. The arrangement is
libjpeg's and stb_image's.

Non-interleaved scans came with it and are the reason the change is
smaller than it sounds: every progressive AC scan names one component
and walks that component's own block grid (`ceil(dw/8)`, not the
MCU-padded width), and once that geometry existed the baseline
multi-scan files that used to be refused by name worked too.

Checked the same way as the sequential path: `tools/hostchecks/uimg_hostcheck.py`
now generates every image progressively as well, 137 of them, and
compares against libjpeg at the same tolerance of 3. It carries a
`--positive-control` that removes the successive-approximation
correction bit -- the one place a coefficient is adjusted rather than
assigned, and the bug that would leave a plausible, slightly wrong
picture. It reddens every judged progressive check and no baseline one.
The smooth-gradient images are excluded from that verdict on purpose:
they quantise to almost no nonzero AC coefficients, so the sabotaged
line is never reached and five of them decode identically without it.

~~EXIF orientation~~ -- done 2026-09-16. Tag 0x0112 out of the APP1
segment, applied AS THE PIXELS ARE WRITTEN rather than by rotating a
finished image (a second full-size buffer for a 16-megapixel photo is
64 MB nobody has to ask for). `uimg_info` reports the size as it will be
SHOWN, since the stored size is not a fact about the picture. libjpeg
deliberately does not do this and GdkPixbuf makes it a separate call;
every actual viewer applies it, and so does a browser, so this one does
too. All eight orientations are checked against Pillow's own
`ImageOps.exif_transpose`; seven of the eight go red if the tag is
ignored, the eighth being the no-op.

~~A JPEG encoder~~ -- done 2026-09-16, `userland/libs/media/uimg_jpeg_enc.c`,
filling the codec table's `encode` slot so `uimg_save("x.jpg", ...)`
works. Deliberately the plain textbook encoder: baseline sequential,
4:2:0, the Annex K quantisation and Huffman tables, the IJG's integer
forward DCT. No optimised tables, no progressive output, and no quality
knob -- `uimg_encode()` takes a format and no options, and one integer
does not justify inventing an options struct.

How it is checked is the part worth copying. Two comparisons, because
they fail differently: our decode of the file against LIBJPEG's decode
of the same bytes, at the decoder sweep's tolerance of 3 (two
independent decoders reading one bitstream must agree to a rounding
step); and how much the file LOST against how much libjpeg loses
encoding the same image at the same quality. The second is a comparison
rather than a threshold on purpose -- 4:2:0 at q85 moves a 3-pixel
checkerboard by 180 levels and that is the format working as designed,
so any absolute bar loose enough to pass it would pass real damage too.
Measured: within 0.17 mean levels of libjpeg across every pattern, and
file sizes within 5%.

~~Image Viewer decodes on a worker thread~~ -- done 2026-09-16. A
1280x720 JPEG takes 280 ms here and the window used to take no input and
repaint nothing for all of it. One decode at a time, and a request that
arrives during one is REMEMBERED rather than started beside it: arrowing
down a folder fires a request per row, and running them concurrently
would be N decoders competing for one CPU to produce N-1 pictures nobody
asked to see.

The measurement that shaped it: of ~9.9 ms on the host, the colour and
upsample pass is 54% and the IDCT 40%, so micro-optimising the decoder
could never have fixed this -- only moving it off the loop could. What
the decoder did gain is a flat-block IDCT shortcut (an all-AC-zero block
is one constant, which most blocks in a photograph are), worth
9.1-9.9 ms -> 6.6-7.3 and 340 ms -> 280 in the guest. It is BIT-IDENTICAL,
not an approximation, checked by decoding the whole sweep with and
without it and requiring byte-for-byte equality.

Proving the window keeps painting took three attempts and the first two
are the lesson. The layout log is DEDUPLICATED per frame, and a
mid-decode frame has exactly the rects of the one before it -- so "no
layout line between the two log lines" was green against working code.
Catching the "decoding..." status text in a screenshot is a race against
a 200 ms window whose flakes would be blamed on the app. What works is a
count the APP kept: it reports how many frames it painted while the
decode was in flight, and a synchronous decode paints none by
construction. The positive control for it found a real bug in the
fallback path -- `g_active` was published only after the thread started,
so a failed `pthread_create` decoded the image and then dropped it.

~~Real wallpaper images~~ -- done: `/usr/share/wallpapers` holds one
JPEG per background and two REGISTERED SETTINGS choose between them --
`desktop.wallpaper` (a filename stem, or `none`) and
`desktop.wallpaper.mode` (`fill`/`fit`). So `config set
desktop.wallpaper dusk` works from any shell, System Settings gets a row
with no edit to it, and Image Viewer's Desktop menu goes through the
same registry rather than writing a private key. The desktop notices
through the generation counter it already polls for `.desktop` files.
See `docs/decisions.md` for why the value is a NAME rather than a path,
and for the two GUI tools that had to start turning the wallpaper off.

~~Desktop icons are a letter in a tile~~ -- done: real artwork, in QOI
(the second codec, chosen for its ALPHA channel and its lossless edges
-- see `docs/decisions.md`), composited over the wallpaper at three draw
sites: the desktop grid, the Start menu rows and the taskbar buttons. A
`.desktop` entry's `Icon=` is a NAME resolved under `/usr/share/icons`,
a one-character value is still the old letter tile, and Crash Test ships
with no icon file on purpose so the fallback runs on every boot. The
artwork is drawn by `tools/gen/gen_icons.py` and ENCODED BY PILLOW, so
nothing in this repo writes the format its own decoder reads.

Two limits, stated rather than left to be discovered: one 64x64 master
is box-filtered to every size (freedesktop keeps per-size art because a
reduction loses the silhouette -- if a 20px menu icon ever looks mushy,
that is the fix and it changes only the lookup), and there is one icon
set, so the theme mechanism cursors have is not here yet.

~~Desktop icon repositioning/dragging~~ -- done, see the commit that added it: each icon now has real per-icon {col, row} state
(`apps/wm/desktop.c`'s `icon_col`/`icon_row`), draggable via a reusable
icon-grid + drag-session widget (`apps/ui/ui_icon_grid.h`) built with a
future file manager's icon view (Desktop productivity apps) as a second caller in
mind, not desktop-only. Positions persist across reboot in
`/etc/desktop.conf`, keyed by app name.

Per-icon desktop context menus -- BUILT 2026-09-10 for what has an
identity: a file icon (an entry of `/home/desktop`) offers Open, Cut,
Copy, Delete, a launcher offers Open. Rename and Properties followed on
2026-10-01 with the menu redesign: Cut, Copy, Rename and Delete are a
command strip, Rename edits the caption in place (a launcher's `Name=`),
and Properties starts the Properties app with the path.

More compositor work beyond `gfx_present()`'s dirty-pixel blit and the
cursor-sprite save/restore path -- partially done now, see
the commit that added it: `apps/wm/wm_render.c` computes a
SCENE-level damage region each frame (comparing each window's last-
rendered rect/visibility to its current one, plus explicit reports from
`bring_to_front()`/`close_window()`/desktop icon drag/keyboard input to
the focused window) and clips the whole repaint pass to it via a new
`gfx_set_clip_rect()` (`kernel/drivers/gfx.c`) -- a window move, resize,
open, close, minimize, restore, or z-order change no longer touches the
full screen. Redrawing everything within the damaged region, back-to-
front, is what makes this correct for overlapping windows without
needing separate "what got exposed" tracking -- confirmed directly via
QMP (dragged one window off another, the revealed area repainted
correctly with no stale pixels; see
`screenshots/2026-08-12/compositor-exposure-after-drag.png`). Two real
bugs found and fixed during that testing, not just inspection -- see
`docs/decisions.md`: the taskbar strip wasn't included in a window's
own damage (a stale taskbar button survived a close until the next
unrelated full repaint), and a thin sliver of a desktop icon's
selection-highlight (which draws 4px above the icon's own y) was left
behind mid-drag by a damage strip anchored exactly at that y with no
margin.

Phase 3 (skipping a window's draw call entirely, not just its pixel
writes, when it doesn't intersect the damage region) is done now too --
see the commit that added it: `wm_render_frame()`
(`apps/wm/wm_render.c`) tests each visible window's rect against the
frame's damage box and skips `draw_window_chrome()`/`on_draw()`/
`draw_resize_grip()` entirely for one that doesn't overlap, rather than
calling them and letting `gfx_put_pixel()` clip their writes away.
Doing this precisely enough to matter surfaced one real latent bug in
Phase 1+2's own damage reporting -- `bring_to_front()` (`apps/wm/wm.c`)
was only damaging the newly-promoted window's rect, not the
previously-frontmost window's, even though that window's titlebar tint
(focused blue vs. unfocused gray) changes too. Harmless before Phase 3
(that window's chrome still got called, just clipped away outside the
old damage box, and its tint pixels happened to be inside it anyway in
every case tested), it became a real visible bug the moment the call
itself started getting skipped -- fixed by damaging the
previously-frontmost window's rect too. Verified via QMP: opened two
non-overlapping windows, swapped focus between them via taskbar clicks
and confirmed both titlebar tints update correctly every time; dragged,
minimized, and closed windows and confirmed no stale pixels or missed
redraws anywhere -- screenshots in
`screenshots/2026-08-12/compositor-phase3-*.png`.

Still open: menu/taskbar-content-click/dialog redraws still fall back
to a full-screen repaint (no damage reported for those yet) -- a
natural next step, not attempted this round.

**A Quick Settings flyout.** The centred taskbar style was chosen from a
mockup that drew the network and volume icons as one hover target
opening one panel, as Windows 11's Quick Settings does. What shipped
keeps one target and one flyout per tray item in every style, because
there is no combined panel for the group to open -- `volume_popup.c`,
`network_popup.c` and `brightness_popup.c` are separate overlays. The
work is a panel that hosts their controls (the sliders already live in
`tray_slider_popup.c`) plus a tray item that stands for several; the
styles themselves need nothing.

### Virtual desktops -- Windows 11's Task View, KDE's; a window belongs to one, the taskbar shows the current one's

Put on the roadmap 2026-10-06 (not scheduled). Each window carries a desktop number (or "all"),
a switch hides one set and shows another, and the taskbar lists only the
current desktop's windows, which is Windows 11's default. Ctrl+Super+
Left/Right is Windows' binding. Alt+Tab, still unbuilt, should then
answer "this desktop" first.

### Night light: a warm tint on a schedule -- KDE's Night Color; the Intel pipe's gamma table, the compositor elsewhere

Put on the roadmap 2026-10-06 (not scheduled). On the Intel driver, the pipe's gamma table
costs nothing per frame; on virtio-gpu and a bare framebuffer the
compositor multiplies the final frame, which is a per-pixel cost to
measure first. A colour temperature, a schedule (fixed times, or sunset
from the timezone's city), and a tray toggle.

### Accessibility

Put on the roadmap 2026-10-06 (not scheduled). Nothing here was planned before. What exists
already: a huge pointer size, a switch for the WM's animations, and a
focus ring that Tab moves. What is missing is below, each in the shape
both Windows and KDE ship.

- **Magnifier**: the compositor scales a region of the final frame
  around the pointer or the focused control (KWin's Zoom), so no app
  takes part.
- **High contrast**: a palette on the theme object, checked against
  WCAG's 7:1, which Theme switching makes possible.
- **Filter keys**: sticky modifiers, a slow-key delay and a bounce-key
  window, in the input core so a PS/2, USB and virtio keyboard all get
  them (X11's AccessX is the same three).

### A layout engine for the GUI

Every widget position in `apps/` is arithmetic somebody worked out by
hand. That's why windows can't be resized: the numbers are baked into
each app's draw function, so there's nothing to recompute. It's also
why `docs/decisions.md` has an entry about `gfx_draw_string()` not
clipping, and a follow-up about the same bug one axis over -- both are
what happens when a widget's size is a constant rather than something
derived from its content.

Placed before the apps that would use it (Desktop productivity apps's file manager,
control panel and image viewer) for the obvious reason: writing three
more apps' worth of hand-computed rectangles first, then converting
them, is strictly more work than having the engine first.

Scope is a box model, not a browser. Stack children in a direction with
spacing and padding, let a child grow into leftover space, propagate
minimum and preferred sizes up from the leaves. The piece that makes it
real is teaching `apps/ui/` widgets to *report* a preferred size instead
of being handed a rectangle -- today the caller decides and the widget
obeys, which is precisely the coupling that prevents resizing.

Two decisions worth making deliberately rather than by accident. **A
window's minimum size should fall out of its content's minimum**, not be
a guessed constant, or resizing just moves the clipping bugs somewhere
new. And **immediate-mode versus retained**: the WM already redraws from
scratch each frame, so recomputing layout each frame is the option that
matches how everything else here works -- worth confirming that's still
true when the time comes rather than assuming.

Convert Calculator first. Its grid is pure arithmetic today, it's
`multi_instance` so two windows can be compared side by side, and if the
engine can't express a uniform button grid it can't express anything.

**The WM's `desktop.c` and `uopen.c` onto `lib/uappentry`** (2026-10-02).
Four programs read `/usr/wm/applications`: the WM's `desktop.c`, `uopen.c`
(Exec= by stem, Handles=), Task Manager and Crash Reports. The last two
moved to `lib/uappentry` (read one entry, walk them, find by `Exec=`, on
`uconf`) when it was written; the WM's loader and `uopen.c` move when each
is next touched (CLAUDE.md, "fix as touched"). `uopen.c` needs `Handles=`,
which the struct does not carry yet -- add the field then, not before.

### Runtime font loading & text metrics

**Most of this shipped on 2026-08-20** -- `userland/libs/media/ttf.c` parses and
rasterizes a TrueType face in fixed point, `kernel/drivers/font_face.c`
is the `/usr/share/fonts` registry, `fontface`/`fontsize` switch face and
size (any size, not just a baked one), and text is MEASURED through
`gfx_char_advance()`/`ugfx_char_advance()` rather than multiplied.
`docs/decisions/drivers.md` and `docs/decisions.md` carry the
reasoning; what follows is only what is still missing, and why each piece
is where it is.

**The atlas ceiling was the one that limited the feature, and it was not
a font problem.** A runtime atlas rasterizes exactly the set
`tools/gen/genttf.py` bakes -- ASCII 32-126 plus Latin-1 0xA0-0xFF -- so
DejaVu Sans Mono's other ~3,000 glyphs are not in it. That set is
deliberate and is the same one everywhere, which is what makes an atlas a
drop-in for a baked variant. **Ring 3 is past it** (UTF-8 step 1,
2026-10-28): `ui/ugfx_glyph.c` rasterizes any other character on first
use from the face's own `.ttf`. The kernel console still draws the baked
set -- the UTF-8 migration's step 4.

**Weights are blocked by there being one active face.** `font_face.c`
holds one selected face and one atlas per size of it, so `-Bold.ttf` can
be *chosen* as its own face but cannot be drawn BESIDE the regular one --
no bold window title, no emphasised label. That is the same gap as
"multiple faces live at once, selected per widget", and weight is its
first real caller: a `uui_label` that could ask for bold would justify
the API, where "an app might want a different font" never quite did.

**Hinting: BUILT 2026-11-16.** A light, vertical-only autohinter
(`media/ttf_hint.c`), FreeType's latin autohinter in light mode cut down;
why this shape and not the font's own instructions, and why sRGB and
grayscale: docs/decisions/gui-drawing.md, "Small text: our own light autohinter,
blended in sRGB, grayscale only". `tools/dev/font_compare.py` draws it
beside FreeType's.

**Kerning** (`kern`/`GPOS`) matters now that the interface face IS
proportional by default (`liberation-sans`, 2026-09-14): `AV` and `To`
sit visibly wrong without it, and every measurement chokepoint applies
it. This entry said "nothing on the desktop uses a proportional face by
default" for as long as that was true and one commit longer.

**Moving the parse out of ring 0** is the security item, and it is not a
font task. A `.ttf` is untrusted input being parsed in the kernel -- the
surface Windows spent a decade of GDI CVEs on before Windows 10 moved it
to `fontdrvhost` -- and `ttf.c` is bounds-checked throughout because of
it. Actually moving it needs a way to hand a rasterized atlas from a
ring-3 process to the compositor and the console.

**THAT BLOCKER IS GONE (2026-09-09).** This entry said the atlas needed
"shared memory this OS does not have"; the window-server migration built
it. An atlas becomes a named shm object the font process creates and
grants (`SYS_SHM_OPEN` / `SYS_SHM_GRANT`), which is the shape
`/bin/soundd` and `/bin/clipboardd` already use for a large buffer one
process produces and others read. What is still owed is the CONSOLE's
copy: ring 0 draws text before any ring-3 process exists, so the baked
tables stay as the boot font whatever happens to the session font.

**Composite 2x2 transforms** are skipped: a component glyph is placed by
its offset and drawn at natural size. Every accent in both shipped faces
is a pure translation, so nothing renders wrong today, and this is
recorded so that a face which DOES scale a component is a known
limitation rather than a mystery.

**Complex-script shaping** -- bidirectional text, ligature substitution,
combining marks -- stays out. It needs UTF-8 first, and pretending
otherwise would put a dependency here on something far below it.

Two bounds that are decisions rather than gaps, stated so they are not
mistaken for bugs. The atlas cache holds 8 entries / 4 MiB and REFUSES a
build past either, keeping the current size drawing rather than evicting
an atlas a client still has mapped. And the cell is measured with
`genttf.py`'s tightening formula so a runtime face at 14px matches the
baked 14px to within a pixel -- layout everywhere is font-derived, so
disagreeing would reflow every window the moment a face was selected. The
cost is the slight accent and descender clipping every fixed-cell
terminal font accepts.

### Desktop productivity apps

~~File manager app -- needs a proper filesystem API surface first~~ --
done 2026-08-23, and **the precondition this entry named had already been
met without anyone updating it**: `SYS_LISTDIR`, `SYS_FSTAT`,
`SYS_MKDIR`, `SYS_RENAME`, `SYS_UNLINK`, `SYS_CHDIR` and `SYS_LSEEK` all
shipped in the meantime, so the "fixed ad hoc calls" this warned about
were already gone. `docs/design/filemanager-design.md` is the full writeup: it
is a two-pane COMMANDER rather than an Explorer, because copy and move
between two visible directories need neither the clipboard nor
drag-and-drop, and this system has neither.

**The folder tree following the active pane was built and REVERTED**
(2026-08-30), and the reason is the design, not the code. Following
means expanding every ancestor of wherever the pane is; the existing
tree also lets you COLLAPSE a branch by hand and expects it to stay
collapsed. Those two are in direct conflict the moment you collapse a
branch you are standing in -- and the tree's own tests assert the
collapse half, so the follow turned two passing checks red.

KDE's Folders panel resolves it by moving the SELECTION up to the
branch you collapsed rather than undoing the collapse, and that rule is
the missing piece. The reverted attempt otherwise settled four
questions worth keeping: follow always (Dolphin's behaviour; Explorer
hides the same thing behind "Expand to open folder", off by default),
auto-expanded ancestors STAY open, the node and open-path arrays grow on
demand rather than at fixed caps of 96/24, and the tree expands to the
restored directory at startup rather than sitting collapsed at `/`
contradicting the pane before the window is touched.

Nothing is left of this entry: the icon view landed 2026-08-28 as
`UUI_FILEVIEW_ICONS` (a mode of `uui_fileview`, not a new widget),
reusing `api/icon_grid.h` for cell geometry and giving
`api/rubberband.h` the second caller it was shaped for -- the sweep's
selection is applied straight onto the marks the multi-selection work
had already put in the widget.

~~That filesystem API surface also needs seek~~ -- `SYS_LSEEK` exists,
and Doom (which needed it to read a WAD's lump directory) runs on it.

Desktop calendar: DONE 2026-08-24. A popup panel above the taskbar,
opened by clicking the tray clock, showing a month grid with today in
the accent, `<`/`>` paging and a title that snaps back to today
(`userland/apps/system/toywm/calendar_popup.c`). Days are not clickable -- there are no
events to select one for. The week's first column is the locale's
(`locale.week.start`, else the region's). Redesigned 2026-10-01 from
mockups: a clock card (time, long date, zone) on top, the neighbouring
months' days greyed to fill six rows, ISO week numbers where the locale
shows them, and a "Date & time settings..." link.

The plan here said "a reusable `widget_calendar` piece the same way
`widget_scrollback`/`widget_button` are", and that was stale twice over
by the time it was built: that widget set (`apps/ui/`) was deleted when
the desktop moved to ring 3, and the window manager hosts no `uui`
router at all -- it draws with `ugfx` like `start_menu.c` beside it. So
the grid is drawn by the popup, and a `uui_calendar` widget waits for a
second real caller. See `docs/decisions.md`.

Control panel window with pluggable "applets" (Windows-style) -- first
applet: display settings (font size + color theme), since both already
exist as the `fontsize`/`color` shell commands, so the applet is mostly a
GUI wrapper around logic that's already implemented and tested.

### Hex Viewer step 2: editing -- an undo log, overwrite and insert, and a decision about writing in place

The grid already owns a cursor, a selection and two columns, so typing
hex digits or text is a widget change; what is missing is the DATA side.
HxD and Okteta keep edits as a piece table over the unchanged file and
write on Save; insert or delete in the middle of a large file then means
rewriting everything after it, so Save needs either a temporary copy and
a rename, or a write-in-place path for overwrite-only edits. Decide that,
add the undo log (`uui_undo`'s shape, but for byte ranges), and widen the
sandbox's write unveil to the file being edited -- today it is the person's home
only.

### Hex Viewer: a raw disk or partition view -- needs a privileged raw block read; ring 3 has none

What HxD's "Open disk" does. There is no ring-3 path to a block device's
sectors: the partition calls (`SYS_MKPART`, `SYS_PARTEDIT`) take a
table's DESCRIPTION, deliberately never a raw sector (abi/syscall_abi.h
says why), and no call reads one. It needs a read-only raw block read
behind `PROMISE_ADMIN` (or a device a sandbox can unveil), after which the
viewer reads through a sector source in `urange`'s place and the MBR, GPT
and FAT decoders already describe what it shows.

### Paint: BUILT through text, layers, shapes, brush kinds, paste, selection and gradients

Put on the roadmap 2026-09-28; layout P3 and the whole v1 scope chosen
2026-10-14. **Stage 1 is built**: the window (`apps/apps/paint/paint.c`), the
tools (`apps/apps/paint/paint_tools.c`) over `media/upixel.h` and `media/upixundo.h`,
the two new widgets `ui/uui_paintcanvas.h` and `ui/uui_swatches.h`, a
vertical `uui_toolbar` for the rail, opening JPEG/GIF/BMP/QOI/PNG and
saving PNG/JPEG/QOI, Rotate and Flip, and "Edit in Paint" in the File
Manager. Left to build, in order:

- **Built since stage 1** (2026-10-14): New picture with size cards,
  Image > Resize and Canvas size (one dialog, two tabs, an anchor), the
  canvas's edge handles, the text tool with its floating font bar
  (`ui/uui_fontpick.h`), and Open/Save listing each format. The open text
  box edits like a field (`ui/uui_edit.h` over `ui/utextflow.h`), moves
  by its frame and wraps at a width set by a side handle.
- **Layers are built** (2026-10-14): the panel's Layers tab
  (`ui/uui_layerlist.h`) -- new, duplicate, delete, merge down, flatten,
  move, rename, hide, opacity, drag to reorder, all in one history --
  and `.ora` (`media/uora.h`) keeps them; PNG/JPEG/QOI save flat.
- **Text layers are built** (2026-10-14): a let-go box is a layer that
  keeps its words, face and colours, re-opened by the Text tool; a brush
  on it asks to make it pixels; `.ora` keeps the words.
- **Shapes are built** (2026-10-14, S2): line, curve, rectangle,
  rounded rectangle, ellipse, polygon, triangle, arrow and star on a
  floating bar with outline, fill, width and Smooth; editable by handles
  until let go.
- **Brush kinds are built** (2026-10-15, B1): the panel's row of
  Round, Square, Soft, Spray and Highlighter, each with its own size;
  Hardness for the soft brush and the eraser, Density for the spray,
  which keeps spraying while held still; the highlighter multiplies.
  Soft strokes are painted from one coverage buffer per stroke
  (`media/upixel.h`), so a stroke never darkens itself. On an EMPTY layer
  the highlighter has nothing to darken and lays its colour at half
  strength -- layer blend modes (a Multiply layer, `.ora`'s
  `composite-op`) are what would let it darken the layers below.
- **Selection is built** (2026-10-15, L1): the Select tool (M) and its
  bar -- Rectangle, Lasso, Magic wand with a tolerance; New / Add (Shift)
  / Subtract (Alt); marching ants and a light wash; every tool paints
  inside it; a drag inside moves it; Cut, Copy, Delete, Crop, Invert,
  Select all, Deselect, on a right-click too. The mask is
  `media/upixel.h`'s. Changing a selection is not an undo step.
- **Gradients are built** (2026-10-15, G1 and G2): the Gradient tool (G)
  with Linear, Reflected, Radial, Diamond and Conical, Colour or
  Transparency, Dithered, its ends draggable until let go; and the
  bucket's Solid | Gradient, filling the region a click would. The
  renderer is `media/upixel.h`'s, rendered once a frame however many
  motions arrive.
- **Polish is built** (2026-10-15): the brush's outline as the pointer
  (the system pointer hidden through `WIN_CURSOR_NONE`); an ellipse
  selection; selection changes in the history; the status bar's tool,
  size and selection panes.
- **Next**: a selection's own handles, to scale what is selected in
  place; an animated (marching) edge.
- **Stage 3, what is left**: a selection's own handles, to scale it in
  place.
- **Not v1**: zoom past the wheel's steps by a typed value; layer
  blend modes.

### Clock: timer, stopwatch, alarms through `soundd`, and a world clock over the timezone city list

Put on the roadmap 2026-09-28 (not scheduled). Windows' Clock and KDE's
KClock. An alarm must fire with the app closed, so alarms belong to a
small service (or init's timer), with the app only editing them.

### Solitaire (Klondike) beside Mines, its card art generated by a tool in `tools/`

Put on the roadmap 2026-09-28 (not scheduled). Drag-and-drop between
piles on `uui_canvas`, and card faces generated the way the icons are
(`tools/gen/gen_icons.py`), so there is no artwork licence to track.

### Disk Usage: a treemap of where the space went -- Filelight, WinDirStat; needs a treemap widget

Put on the roadmap 2026-09-28 (not scheduled). A scan of one mount, then
nested rectangles sized by bytes (WinDirStat's treemap; Filelight draws
rings instead), with the largest directories named and a click to
descend. The per-directory change counters (`SYS_FS_GENERATION_OF`) let
it rescan only what changed. The treemap is a `userland/libs/ui/` widget
with a second plausible caller in Task Manager's memory view.

### Syntax highlighting in Notepad -- KSyntaxHighlighting's shape: definitions as DATA files, C and Markdown first

Put on the roadmap 2026-10-06 (not scheduled). Kate reads a language from an XML definition
(contexts, keywords, regular expressions) rather than code per language;
a much smaller data format of the same shape keeps a new language a file,
not a rebuild. Needs a styled run per span from `utext`, which the
Markdown preview may already have shaped.

### GUI clipboard + drag-and-drop

The clipboard half is BUILT, and it landed differently from the sketch
this section opened with -- worth stating, because the sketch is what a
reader would otherwise plan the rest against.

**It holds FILES, not text, and the SERVER holds it.** The sketch said a
kernel-space buffer of plain text pasted by whichever widget has focus.
What the File Manager actually needed first was a set of PATHS, and the
buffer lives in the window server so a copy survives its source being
Force Quit -- which is the whole reason X11's selection-owner model is
considered a mistake and why Wayland's `wl_data_device` has the
compositor hold the data. `WIN_REQ_CLIP_SET`/`_GET`, `media/uclip.h`, and
`WIN_EV_CLIPBOARD` to say it changed. Text is still unbuilt and is a
second FORMAT on the same buffer, not a second buffer.

**Ctrl+C/X/V are the APP's keys, not the WM's.** Ctrl+C is INTR in a
terminal, so a compositor that grabbed it would break the shell; every
desktop leaves these to the focused client for the same reason.

What remains, and what each needs:

- **Text on the clipboard**, and paste into Notepad/Terminal. Typed
  formats first (`text` vs `files`), since a paste has to know what it
  is getting.
- **Drag-and-drop within one window** -- BUILT 2026-09-10 as a router
  session (`docs/conventions/INDEX.md`, `docs/decisions.md`): a row
  press past a threshold is a drag, empty space is still the band, a
  target highlights in the accent, move by default and copy with Ctrl.
  `filemanager_test.py` drives it with a confirmed row aim and a
  waypoint drag, and reads the drop through the shell's listing.
- **Drag-and-drop BETWEEN windows** -- BUILT 2026-09-10: `wm_dnd.c`
  carries the payload state, offers `WIN_EV_DRAG_OVER/LEAVE/DROP` to the
  window under the held pointer, and the desktop is a source and a
  target. The payload rides a DRAG SLOT beside the clipboard in the
  same page (`docs/decisions.md`), not the clipboard itself.
- **A clipboard history ring**, once there is more than one format.

### Runtime + interop

Inter-process IPC (message passing) -- today's ring-3 processes are
isolated from each other with no way to communicate.

A real C library on top of `filetest`'s fd-aware syscalls. **Most of
the runtime this paragraph once listed as missing now exists** -- crt0
with argc/argv/envp off a SysV stack (`userland/libs/rt/crt0.asm`), a typed
syscall layer (`userland/libs/rt/sys.h`), FPU/SSE context-switch
save/restore (eager FXSAVE/FXRSTOR in `scheduler.c`), and malloc/free
(`kernel/lib/heap_core.c` compiled twice over a demand-paged `SYS_SBRK`
that is no longer single-process-only). What is left is the libc
itself, staged in `docs/design/libc-design.md`.

The KERNEL has no TLS (FS.base), which is why
`kernel/lib/stack_protector.c`'s stack-canary guard uses
`-mstack-protector-guard=global` instead of GCC's normal TLS-based
default -- confirmed directly, not theoretical, see
`docs/decisions.md`. Ring 3 has TLS (2026-11-19) and GCC's default guard. **It is NOT a libc prerequisite**, despite having
been listed as one: with no threads, `errno` is a global behind
`__errno_location()`, which is what musl itself does.

A FAT16/FAT32 driver -- real interop with other OSes' tools and USB
drives, distinct from the AHCI/SATA item (that's the controller; this is
the on-disk format).

`g_next_kernel_rsp` reentrancy fixed properly, so a real blocking syscall
doesn't need to spin-poll from ring 3 the way `echotest` does today.
(Partially addressed already -- `isr_in_progress()`/`isr_reset_depth()`,
see `docs/decisions.md`, cover the DMA-wait case Async I/O to the desktop relies on --
this item is the general fix.)

`wintest` (`SYS_WIN_*`) windows made non-modal, sharing scheduler time
with the kernel-space window manager instead of taking the CPU
exclusively. Needs the scheduler to give the kernel-space WM loop and a
scheduled ring-3 process fair turns -- `scheduler_tick()` currently only
resumes kernel-space code when nothing is `READY`, and once any process is
armed, kernel-space code doesn't get scheduled again until every process
exits. Also: mouse input isn't piped to ring 3 at all yet, so `wintest`'s
close button is drawn but not clickable.

### Real mount points

`vfs.c` dispatches every call to one ACTIVE backend (`g_fs`) -- since
TFS3: an inode layer selected at boot by a superblock probe over two compiled-in
backends (TFS3 and TFS2), not a compile-time constant, but still one at
a time; `docs/decisions.md` explains why a mount table stayed out of
scope. What sets this milestone off is wanting two filesystems READABLE
at once -- FAT (Runtime + interop) and USB mass storage (USB) both
produce that need. Both head starts this entry predicted have since been SPENT, and
correctly: the per-partition iteration is in the probe loop
(`try_partitions()` in `vfs.c`), and mounting TFS3 from a partition
needed no backend change at all -- the offset went into a
`block_device` wrapper (`block_part.c`) rather than into the seam, so
TFS3's volume is still `{0, blk_sector_count()}`. (TFS2 stays
absolute/flat-only, and declares `volume_relative = 0` to say so.)
What that did NOT buy is this milestone: one partition is mounted at a
time, exactly as one whole disk was. The remaining work is unchanged.
The per-backend-statics warning below applies to `tfs3.c` exactly as it
does to `tfs.c`.

**BUILT.** `kernel/fs/mount.c` holds the table and the boot policy;
`kernel/fs/vfs.c` resolves a path to a mount and forwards. The five
rules are in `kernel/include/kernel/mount.h` and the reasoning is in
`docs/decisions/storage.md`. TFS3 serves `/`, FAT32 serves `/boot`
(read-only by default), and `mount -t ramfs none /mnt` is a third.

**The suggested first proof was a second TFS3 image at `/mnt`, and it is
DONE (2026-08-31).** The prediction in this entry was right about the
problem and wrong about the fix. It was right that several `tfs3.c`
statics (the superblock, the group descriptors, both bitmaps, the name
and pointer caches) are per-*volume* state a second instance needs its
own copy of, and so are FAT32's FAT sector cache and read buffer. It was
wrong that raising `max_mounts` needs a handle on every op.

What it needs is per-mount state plus somewhere to say which mount a
call means, and this kernel already has the second half: every backend
call goes through `vfs.c`'s `FS_OP`, which holds a preemption guard
across it. So the state moved into a `struct t3_state`/`fat32_state`/
`ramfs_state` reached through a `static ... *S`, and the mount table
set `S` around every call. All three backends declare `FS_MOUNTS_ANY`.

The handle on every op that this entry once called "the remaining item"
landed as stage 1 of `docs/design/fslock-design.md` (2026-09-24): every
`fs_ops` op takes the mount's state, and `S` is gone. It was needed
before a second core after all -- a sleeping fs lock that is ever
dropped mid-operation cannot share a current-state pointer.

What replaced the second TFS3 image as the isolating proof along the
way was **ramfs at `/mnt`**, and it is still what `kernel/fs/
mount_test.c` drives: two ramfs mounts, different files, different
sizes, neither visible from the other.

What DID have to change, and was not predicted here: `probe()`,
`format()`, `wipe()` and `init()` take a `struct block_device *` now
instead of reading `blk_active()`. With two mounts there is no single
active device a backend could correctly assume. See
`docs/conventions/storage.md`.

Two things this entry warned about that turned out to cost nothing:
relative paths and `..`. Every path reaching `fs_*` is normalized
before it arrives (`api/fs.h`), so `..` is gone before any mount is
consulted, and `cd` across a boundary is the shell's lexical
normalization doing exactly the right thing. `fs_list()` on a directory
containing a mount point works because the mount point is a REAL
directory on the parent filesystem -- rule 3 requires it.

### Mount a disk image FILE -- a loop block device, Linux's `losetup`; a FAT image opened on the machine itself

Put on the roadmap 2026-10-06 (not scheduled). A `block_device` whose reads and writes go to a
file on another mount, so any filesystem driver can open an image
without knowing it is one. The lock order matters: the backing mount's
lock is taken beneath the loop mount's, which is the parent-before-child
rule turned upside down unless the loop device always counts as the
child.

### FAT32

**BUILT** on 2026-08-25 -- `kernel/fs/fat32.c`, read-write, with VFAT
long names, mounted at `/boot`. What follows is what it deliberately is
NOT, because every line of it is a decision rather than an oversight and
the next session should not have to re-derive them.

**Not FAT12 or FAT16.** Those are not "FAT32 with smaller numbers": the
root directory is a fixed-size region rather than a cluster chain, and
the FAT entries are 12 or 16 bits with a nibble-packed edge case. That
is a second set of paths through every function in the file, for a
format nothing on this machine uses. A volume that is not FAT32 is
REFUSED by name at `probe()` -- a parser rejects rather than guesses.

**4096-byte sectors: supported, slowly.** `fat32_parse_bpb()` scales the BPB
to the block layer's 512-byte units and every sub-block access goes
through `blkdev_*_partial()`, so a FAT32 on a 4K-sector disk is a
read-modify-write per 512 bytes. Fine for an ESP; see the roadmap item
under NVMe / modern storage if one is ever a data volume.

**Long names are UTF-16, case-folded in ASCII only.** Since 2026-10-28
(UTF-8 step 3) a long name is read from UTF-16 into UTF-8 -- a surrogate
pair whole, an unpaired one as U+FFFD -- and created from UTF-8, invalid
UTF-8 refused as exFAT refuses it, with Windows' `_`-per-character
`~1` alias. Lookups fold ASCII case and compare the rest exactly. A long
name past 63 bytes of UTF-8 (what a listing carries) is reported by its
8.3 name. A short name with bytes past ASCII -- a DOS code-page name --
is passed through as bytes.

**Not journalled, because FAT is not.** An interrupted write leaves
whatever the last completed sector left. There is no analogue of TFS3's
credit-counted transactions to add -- the format has nowhere to put
one. That is a real reason to prefer TFS3 for anything that matters,
and the reason `/boot` is mounted read-only by default.

**`check()` is report-only.** It finds cross-linked clusters and
pointers outside the volume, and repairs nothing. A real FAT repair
means rebuilding a lost-cluster list and reconciling the FAT copies,
which is `fsck.vfat`'s whole job; a half-repair on the partition holding
the bootloader is worse than a clear report.

**The `ino` is the first cluster**, so every empty file shares 0 --
which is exactly why `fat32_ops` does not claim `FS_CAP_INODES`. FAT has
no inode number to report.

**A cluster count below 65525 is accepted, and that is out of spec.**
The threshold exists so a driver implementing FAT12/16/32 can tell them
apart; this one implements only FAT32 and discriminates on the BPB's
FAT32-only fields (`fat_size_16 == 0`, `root_entry_count == 0`, a
nonzero `fat_size_32`). It is what lets `kernel/fs/fat32_test.c` use a
512 KiB image rather than a 34 MiB one -- which matters because the test
volume is a `kmalloc()` and `pmm_alloc_contiguous()` fails on a
fragmented machine long before it fails on a small one. `format()` still
picks a cluster size clearing the floor wherever the volume allows, so
nothing SaunaOS WRITES is out of spec.

**The steppable read/write pair completes in `begin()`** rather than
genuinely stepping, as ramfs's does. Doing it properly means a second
write path through the chain walker, for a mount that is read-only by
default and holds a bootloader.

**Updating the machine's own kernel is HALF done.** `/bin/update`
(2026-09-30) writes `/boot/kernel.bin` with the running kernel kept
as `kernel.old` -- GRUB's *previous kernel* entry -- and refuses while
GRUB could not offer that entry (no menu, or no such entry), since the
undo is then unreachable. Since 2026-11-14 a rescue boot keeps
`kernel.old` (the `kernel=previous` word) and `set fallback=` boots it
when `kernel.bin` cannot be loaded. What is still missing: nothing
verifies the image is a KERNEL (the crc32 only proves it arrived as the
server sent it), and nothing notices a kernel that LOADS and then fails;
that is boot counting (roadmap) or A/B slots, `docs/design/update-design.md`
stage 5.

### Observability

- [x] **Idle polling `pmon_watch.py` found: fontd reads settings ~28 times a second (a fifth fail), toywm opens privd's object ~10 a second.** Done 2026-12-01: the clock page carries two change counters (`shm_gen`, `setting_gen`, `abi/clock_abi.h`), read free through `base/uchange.h`; uchan's liveness check and server scan, toywm's generation, logd's caps, privd's and init's scans and soundd's rescan skip their by-name work while the counter is unmoved, fontd sleeps on its wakeword (`SETTING_OP_WATCH`), soundd reads `sound.conf` only while mixing, smbfsd re-reads `/etc/passwd` only when it or the seat changed. QEMU idle 889 -> 84 calls in 10 s, the ASUS 2091 -> 763 (the rest is the 1 Hz network waits and a refresh the capture's own sign-in sets off). `callbudget_test.py`'s idle budget 700 -> 80, with toywm (10) and fontd (0) budgets of their own.

- [ ] **A process-exit watch (pidfd's shape): a wakeword bumped when a named pid exits -- no caller needs it yet.** Considered with the idle-polling fix (2026-12-01) and not built: every loop that checks a peer's liveness already wakes for other reasons, so the clock page's `shm_gen` (a dead creator's names move it) answers it for free. Wanted the day a process must SLEEP until a peer dies -- Linux's pidfd in poll(), Windows' WaitForSingleObject on a process handle. Shape: `futex.c`'s watch bits (`FUTEX_WATCH_*`) with a pid, bumped from the exit path.

- [ ] **inetd, remoted, telnetd and tftpd wake once a second each while idle, on an `accept`/receive with a 1 s timeout.** The ASUS's idle capture after the polling fix (2026-12-01): ~31 `Accept` each from inetd and remoted, ~11 `Read`/`UDP receive` from telnetd and tftpd, per 10 s -- the largest share left. Each is a blocking wait that times out to check something else; a wait with no deadline (or one on the wakeword) ends it.

- [ ] **soundd still wakes every 20 ms with the card released -- no calls now, but it could sleep on its beacon's word.** Its idle pass is free since 2026-12-01 (`rescan()` gated on `uchange_shm()`, `gains_poll()` only while mixing), but `sys_sleep_ms(20)` still runs 50 times a second. A client's first write could bump the beacon's word as uchan's does.

- [ ] **A telnet sign-in (or `pmon` starting) sets off one full toywm settings refresh, ~300 calls -- which watch fires is not known.** On the ASUS (2026-12-01) every toywm call in a 20 s `pmon -p 25 -t 20` landed in its first second: a `Setting count`/`Setting info` per setting and a `Query changed` per `/etc/settings.d` file and `.desktop` entry -- `wm_watch_poll()`'s worker refresh. Nothing wrote a setting (`pmon -c settings` saw none), so a watched topic moved; which one is not established.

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

### AHCI/SATA driver

~~**NCQ (queued commands).**~~ DONE 2026-09-23, as a SYNCHRONOUS batch rather than the asynchronous interface this entry said it needed: `blkdev_submit_batch()` hands the device several independent transfers and waits for all of them (Linux's plug shape), and AHCI queues them as READ/WRITE FPDMA QUEUED on up to the drive's tag count, each DMAing straight into its caller's buffer. A failed round is recovered and replayed one command at a time rather than parsed out of the NCQ error log. Its one caller is tfs3's journal commit, whose contiguous journal images also go out as a few large writes now.

**Bigger batches.** Measured the same day: the queue works -- live on the ASUS's Samsung SSD with 32 tags, 0 replays, correct by the `ahci` KTEST that compares a queued batch with single reads -- and buys nothing measurable yet, because tfs3's commits carry about TWO target blocks each (1516 batches of 3035 commands creating 500 small files on QEMU; 135 of 272 under `diskbench` on the ASUS). Small-file creation took 4.5-5.2 s with the batch path and 2.9-5.0 s without; `diskbench` on the ASUS was within its own noise both ways (sequential read alone swings 140-250 MB/s within one build). What would give NCQ something to overlap: commits that carry more (the batched transaction's slot ceiling), readahead for a sequential read, and a directory scan issuing its blocks together. The per-command cost it would hide is ~100 us on QEMU's AHCI, ~75 us of it waiting for the device, against virtio-blk's ~17 us.

~~**AHCI's command wait sleeps, as `ata.c`'s does.**~~ DONE 2026-09-23. `wait_command()` parks a scheduled caller on the port's interrupt (`sleep_command()`), holding `g_ahci_lock` across the sleep. On the ASUS, `diskbench --size 32` under `stalls`: CPU held with interrupts off fell from ~1 s to ~0.17 s a run (`open` 409 -> 26 ms total, max 9.2 -> 0.36 ms; `read` 340 -> 72 ms; `write` 239 -> 72 ms; `unlink` max 9.0 -> 0.48 ms), two runs each side. Found on the way: the halt path tested `g_irq` alone, so the ASUS's MSI controller polled even from the kernel context; it tests "any interrupt" now.

**BUILT** -- `kernel/drivers/ahci.c` and `kernel/drivers/block/block_ahci.c`.
A SATA drive behind a host bus adapter carries the root filesystem, with
DMA transfers and interrupt-driven completion, on
`make run DISK=ahci`. `tools/tests/sweep/ahci_test.py` is the only thing that
exercises it, and `docs/decisions/drivers.md` carries the three design
calls (why one port is driven and every port is reported, why there is
no sector cache, why `noahci` is a precedence word rather than a kill
switch).

What is deliberately NOT built, and what each would actually need:

- **NCQ.** The real reason AHCI outperforms IDE, and it needs an
  ASYNCHRONOUS block interface rather than more AHCI code:
  `struct block_device` has no submit/complete split and every caller
  above it issues one transfer and waits. Adding slot allocation and
  `PxSACT` handling today would keep exactly one command in flight,
  which is what slot 0 already does with none of it.
- **A second drive.** The driver already enumerates and reports every
  port; what it cannot do is register two block devices, because
  `blk_active()` is singular and this OS has no `/dev`. Real mount
  points made two MOUNTS possible, not two disks.
- **A shared sector cache.** `ata_cache.c` is ATA-private on purpose
  (its header says why). Generalising it to hold a `block_device` is
  the shape, and the bar is a measurement rather than symmetry --
  virtio-blk has been uncached and faster than ATA throughout.
- **A fault-injection hook that makes the DRIVE refuse a command.**
  `port_recover()` exists because a fatal error clears `PxCMD.ST` and
  nothing restarts it, so without it one bad sector wedges the disk
  permanently -- and it is the one path in the driver that no test
  reaches. The bounds check refuses a bad LBA before the drive sees
  one, and QEMU produces no media errors. `fault_inject.h` fails a
  transfer from the KERNEL side, which is the opposite direction: what
  is missing is a way to make the DEVICE answer with `PxIS.TFES` set.

- **Hot-plug and surprise removal.** `PxIE` masks the PHY and
  hot-plug bits today, because a handler with nothing to do about the
  event is worse than no handler. It needs the block layer to be able
  to say "this device is gone" to a mounted filesystem, which is the
  same missing piece as surprise removal of a USB stick.
- **Port multipliers.** Detected and reported by signature already
  (`/bin/ahci` names one); speaking to the devices behind it is the
  part that is not built.

### NVMe / modern storage

New milestone, lightly scoped. AHCI (AHCI/SATA driver) covers SATA; NVMe is
PCIe-attached and the actual default storage interface on most real
hardware sold today, so it's the natural step past AHCI rather than an
alternative to it. A first rough breakdown:

- PCIe NVMe controller discovery -- class 0x01, subclass 0x08, similar
  shape to AHCI's own PCI discovery step.
- Admin queue + identify command -- NVMe's equivalent of ATA IDENTIFY,
  but queue-based (a circular submission/completion queue pair) rather
  than a single register-poll command.
- I/O submission/completion queues -- the actual read/write path, one or
  more queue pairs (NVMe is designed for many parallel queues, though a
  first driver only needs one).
- Backend parity with `ata.c`/AHCI (AHCI/SATA driver) -- same
  `ata_read_sector()`/`ata_write_sector()`-shaped contract so `tfs.c`
  doesn't care which backend is active, matching the pattern AHCI itself
  follows.

### Data journaling & snapshots

`tfs.c`'s top comment is honest about the gap: the journal protects one
table *record* -- metadata and block pointers -- and nothing else. A
crash mid-write to a large file can leave a data block partially written,
or a pointer set before its target block's content was durable. The
record itself can't be torn, so the filesystem stays structurally sound;
the file's contents just might not be what the last write said they were.

Closing that means journaling arbitrary-sized writes, which needs a
journal that isn't one record wide, which is most of the work. Once
blocks are being written copy-on-write rather than in place, snapshots
are close to free -- and that's the argument for treating these as one
milestone rather than two: the expensive part is shared.

One consequence worth planning for: `fsck` currently treats a block
referenced from two places as corruption it refuses to repair (see
`docs/decisions.md`). Under snapshots that's the *normal* case, so the
check needs a notion of intentional sharing -- refcounts, or a snapshot
generation number -- before snapshots land, not after.

### ACPI + real power/timer

**Table parsing, poweroff and reset are DONE (2026-08-30).**
`kernel/acpi/` finds the RSDP (multiboot2 tag 14/15, with a BIOS-area
scan as the fallback), walks the RSDT or XSDT, and decodes the FADT, the
DSDT's `_S5_` object and the MADT. `system_poweroff()` now writes the
sleep type this machine's own firmware named, to the port its own FADT
named, which is what makes shutdown work on VirtualBox and real
hardware rather than only on QEMU; `system_reboot()` tries the FADT's
reset register before the 8042 pulse. `/bin/acpi` prints all of it and
`tools/tests/sweep/poweroff_test.py` asserts that the log line naming the parsed
path is the one that ran. The MADT half is `docs/design/smp-design.md`'s
Stage 1, so the processor list exists and nothing is started on it.

What is NOT done here is everything that needs an AML interpreter
(battery, thermal, S3) -- see `docs/decisions.md` on why the `_S5_`
byte scan is the one deliberate exception -- plus HPET, whose table is
now found and whose registration is described below.

**HPET as a clocksource, which is now a small job.** The registry
landed 2026-08-17 (`kernel/include/kernel/clocksource.h`), so adding
HPET is one file plus a `clocksource_register()` call -- a rating of 250
on Linux's scale, sitting between the PIT's 110 and the TSC's 300. What
it is waiting on is discovery: HPET is memory-mapped and its base
address comes from ACPI's HPET table, which is why this sits here rather
than beside the registry. (The alternative, hardcoding the conventional
`0xFED00000`, works on QEMU and essentially every PC chipset and was
deliberately not done -- it is a guess rather than a discovery, and the
machine it fails on is the one that is hardest to debug.) It also needs
its MMIO range mapped uncached, which the PAT work already provides.

**That blocker is GONE as of 2026-08-30.** `kernel/acpi/` walks the
tables and `acpi_find_table("HPET")` answers; `/bin/acpi` lists the
table on any QEMU machine here. What is left is a driver: read the
32 bytes the HPET table carries (base address, the counter's minimum
tick, the block id), map them uncached, work out the period from the
capability register and call `clocksource_register()`. Nothing else in
the tree is in its way.

**Its real value here is REACHABILITY, not resolution.** The TSC
clocksource cannot be exercised under plain QEMU at all: TCG does not
implement `invtsc` (it warns and clears the bit) and KVM withholds it
even under `-cpu host`, so the only way to run that path is
`python3 tools/lib/vm.py --kvm --cpu host,+invtsc`. HPET works under plain
TCG. (The ACPI PM timer now gives plain TCG a free-running clock at
279 ns, which took the urgency out of this.) Adding it would make
sub-microsecond timekeeping testable in the
DEFAULT environment -- CI and `gui_regress.py` included, where KVM is
not a given -- which is worth more than the middle rating suggests. It
would also give the CPU percentages real resolution on any machine
without an invariant TSC, where they currently round sub-tick work to
0% (see the known-issues entry).

**APIC + a clock_event_device, the other half -- DONE, and then one-shot
and tickless (2026-09-24).** The tick is a `clockevent`, on the LAPIC
timer where there is one; with a free-running clocksource (TSC or the
ACPI PM timer, which plain TCG has) it is ONE-SHOT, armed for the next
deadline, and it stops in the idle helper. Measured on a quiet TCG
desktop at `option hz = 1000`: the tick stopped ~95% of the time, ~70
timer interrupts a second, sleeps ending within ~60 us of their
deadline. `docs/decisions.md` has why it is not simply a faster
tick. What is left is listed under this milestone: TSC-deadline mode, a
one-shot PIT for machines without a LAPIC, and nanosecond waits in the
ABI (every wait is still asked for in whole milliseconds).

**Calibrate the TSC and LAPIC timer against the PM timer directly.**
**DONE 2026-11-01.** `clocksource_rate_of()` measures a counter against
the current clock in one window when that clock runs without interrupts
-- 50 ms for the TSC, 10 ms for the LAPIC timer -- pairing each reference
read with a sample on both sides and keeping the narrowest of five
(Linux's `tsc_read_refs()`). The PIT's tick-counting loops remain only
where there is no PM timer. The TSC rate is kept in Hz (`cpu_tsc_hz()`),
so the clock is no longer built from a whole-MHz figure. A KVM boot on a
Broadwell CPU model had calibrated by 0.06 s, against 0.26 s before.
CPUID leaf 15H is still not read; 16H answers where it exists.

**Leave the PIT unprogrammed when nothing needs it.** Once the tick is
on the LAPIC timer and the clock is the TSC or the PM timer -- and
calibration no longer counts PIT ticks -- the PIT's channel 0 is started
at boot only to be masked (`docs/decisions.md`, "the PIT is
masked rather than stopped"). Linux has skipped initialising it since
about 5.3 when `apic_needs_pit()` says so. Here that means `pit_init()`
only on the paths that use it: no LAPIC, `nomsi`, `clocksource=pit`,
`highres=off` where the PIT is the tick. Under QEMU a programmed PIT is
also a host timer firing at its rate whether or not the guest listens,
so `tools/bench/idle_cpu.py` is the before/after. Channel 2 (the PC speaker,
`speaker.c`) is separate and stays.

### Deeper CPU idle than `hlt`: MWAIT C-states from a per-model table, Linux's `intel_idle` -- judged by RAPL's package energy

The idle loop halts, which is C1. On Broadwell the package reaches C6
and deeper only when every core asks for it with `MWAIT` and a C-state
hint. Linux's `intel_idle` carries a per-model table of hints, exit
latencies and target residencies (`bdw_cstates`) and picks the deepest
state whose residency fits the time to the next timer -- which the
tickless idle already knows. No AML is needed, unlike ACPI `_CST`.

TCG does not model `MWAIT`, so this is judged on the laptops. The
instrument is RAPL's package energy counter (`MSR_PKG_ENERGY_STATUS`)
sampled across an idle minute, before and after; the package C-state
residency MSRs say where the time went.

### CPU frequency scaling without HWP: ratios from `MSR_PLATFORM_INFO` into `IA32_PERF_CTL`, `intel_pstate`'s legacy mode

HWP -- the CPU choosing its own frequency -- arrived with Skylake, so
neither Broadwell laptop has it. `intel_pstate` still drives these parts
without ACPI: minimum and maximum non-turbo ratios from
`MSR_PLATFORM_INFO`, turbo from `MSR_TURBO_RATIO_LIMIT`, and a target
ratio written to `IA32_PERF_CTL` from a load estimate each sample. The
ACPI `_PSS` route (`acpi-cpufreq`) is often in SSDTs the firmware loads
dynamically from `_PDC`, which needs AML execution this kernel does not
have. Same instrument as the idle item: RAPL energy under a fixed
workload.

**What it would buy is POWER, not speed -- measured on the ASUS
2026-10-31** with `lscpu`'s frequency block (read-only, `cpufreq.c`).
The firmware leaves `IA32_PERF_CTL` at ratio 20, the Core M-5Y10c's
top turbo for one and two busy cores (base 10, lowest 5), SpeedStep
enabled, turbo available; APERF/MPERF gives 1995-1996 MHz busy, and six
back-to-back `spin_test` runs took 18.7 s each over two minutes, so
sustained single-core load does not throttle. A governor would lower
the ratio when idle, and the idle loop's `hlt` already stops the clock,
so the win is heat and battery at low load -- judged by RAPL, like the
idle item. The other machines are unmeasured: the X99 and IdeaCentre
were down, and the Ryzen is AMD, which `lscpu` does not decode.

### Laptop input

What the two test laptops' own input devices do beyond a plain keyboard
and a pointer. Both items start by establishing what the hardware
actually sends; neither has been.

### Touchpad scrolling and tap-to-click -- the pads act as a plain PS/2 mouse; their native protocol is not established

A laptop touchpad on i8042 answers the standard PS/2 mouse protocol by
default and switches to its native one only when asked. Linux's
`psmouse` probes in turn for Synaptics, Elantech, ALPS and FocalTech
(the last written for ASUS laptops); a Windows Precision Touchpad is
instead an I2C-HID device, which Linux drives with `i2c-hid` +
`hid-multitouch`. Step one is a probe log on each laptop. If either is
I2C-HID, `hid_parse.h` already parses the report descriptor, and the
new work is the I2C controller. Scrolling feeds the wheel path the
mouse already has.

### Laptop Fn keys for brightness and volume -- both settings and their tray flyouts exist; no key reaches them

How the key arrives is per machine. Some send an extended i8042
scancode (Linux maps these to `KEY_BRIGHTNESSUP` and friends in
`atkbd`); many send nothing on the keyboard at all and raise an ACPI
Notify instead -- the ACPI video device's 0x86/0x87 for brightness, or
ASUS's ATK/WMI device for everything -- which needs AML method
execution. Log a keypress on each laptop before designing anything.

### SMP
**`docs/design/smp-design.md` is the full design**, staged so each step ships on
its own -- ACPI tables, then the Local APIC, then application processors
parked, then a real spinlock and one kernel lock, then the scheduler,
then TLB shootdown, then splitting the lock in measured order. It also
carries the measurement of what in the tree is single-core today, and
the honest case AGAINST doing this at all.

**Stage 1 is DONE (2026-08-30)** -- `kernel/acpi/` walks the tables and
the MADT, `QUERY_CPUS` lists the processors, and `/bin/lscpu` counts
them. It landed because SHUTDOWN needed the FADT, not because SMP was
started; nothing runs on the other cores and every entry reports
`online: no`. The prediction that made it look cheap held exactly: no
AML interpreter, four files.

**Stage 3 is DONE (2026-11-19)** -- `kernel/arch/x86_64/smp.c` starts
every core the MADT enables, one at a time, through a trampoline below
1 MiB; each loads its own GDT and TSS from a `struct cpu` that GS.base
points at, replays the BSP's CR0/CR4/EFER/SYSCALL MSRs/PAT/MTRRs, and
parks in `cli; hlt`. `lscpu`, `acpi` and Task Manager count them online;
the scheduler still runs on the BSP alone. Every entry path swaps GS
(`isr.asm`'s ring check, and a paranoid entry for NMI, #DB, #BP, #DF and
#MC). The kernel debugger's roundup moved to stage 5: a parked core runs
nothing for it to stop.

**Stage 4 is DONE (2026-11-19)** -- a ticket spinlock
(`kernel/proc/spinlock.c`), a call IPI that hands a parked core work
(`smp_call()`), `kmutex`'s state under its own spinlock, memory-type
changes replayed on every core, and the big kernel lock taken on every
entry (`kernel/proc/bkl.c`): owned by a core, recursive, its depth
saved and loaded by `switch_to()`. Nothing a person sees changes; the
APs still run no process.

**The finding that still shapes the rest** is the BKL. It is not a
mistake to avoid: it is what makes SMP shippable before the locking
audit is finished, which is exactly the position Linux 2.0 was in and
exactly the position this kernel is in now.

**What threads bought it** (done 2026-08-26): the scheduler entity is
now the right object for a per-CPU run queue to hold, and two runnable
threads of one program is the first real reason to want a second core.
Threads also create the first TLB shootdown hazard, since two cores can
now be in one address space.

### A driver in ring 3

`docs/design/umdf-design.md` is the plan and the authority; this is the short
version of what a reader of the roadmap needs.

**Stage 1 is BUILT (2026-09-20).** `SYS_DEV_MAP_BAR` hands a process one
PCI device's memory BAR, validated against the kernel's own enumeration
-- the caller names an INDEX, never an address, which is the whole
safety of it. Mapped `VMM_MT_UC` (a register file may not be
write-combined) and BORROWED (teardown never hands registers to the
frame allocator). Refused while a ring-0 driver is bound, which is
vfio-pci's unbind-first rule.

**What it buys, stated honestly: crash isolation, not containment.**
This machine has no IOMMU, so a ring-3 driver that can DMA can point a
card at any physical page. Windows UMDF resolves that by forbidding DMA
in user mode; DriverKit and VFIO require an IOMMU. The plan takes
UMDF's answer first, which is why the PARSING moves before the DMA.

**Stage 2 is BUILT (2026-09-20).** `SYS_DEV_CLAIM` / `SYS_DEV_RELEASE`:
the kernel unbinds the ring-0 driver, records the holding process, and
the BAR grant then REQUIRES that claim -- so an unbound device is no
longer a free-for-all either. The claim drops when the process dies and
the device is left UNBOUND, so a supervised driver finds it free when
it restarts; `DEV_RELEASE_REBIND` is how it goes back deliberately.

**THE ONLY GATE IS THE DRIVER'S `remove()`.** There is no uid here, so a
driver CAPABILITY stands in for a privilege check: a device whose driver
cannot let go can never be claimed, and no block driver has one.
`hda` is the first BUILT-IN driver with one; `e1000` and `r8169`
already had one, since a module cannot be unloaded without it. So the
claimable set is the sound card and the NICs, and no storage
controller.
That is not a permission model and is not described as one.

**The payoff was stage 3**, not stage 5: HDA's codec graph is ~250 lines
of ring 0 walking what a card reports about itself -- untrusted input,
the same argument that moved the font rasteriser and the image decoders
out.

**Stages 3-5 are BUILT (2026-09-21), and the IOMMU decision was taken:
TRUSTED, AND SAID SO.** The maintainer's call, on the grounds that VT-d
is Intel's and requiring one would mean the ring-3 path silently not
existing on much of the hardware this OS runs on. `/bin/snddrv` is the
end state -- a process claims the HD Audio controller, routes the
codec, and registers as a `sound_device`, so `soundd`, `aplay` and the
Audio Player play through it with nothing changed above it. What it
buys is crash isolation, not containment, and `docs/design/umdf-design.md`
says so in as many words.

**A split driver is a legitimate end state**, not a half-finished one:
that is what DriverKit's audio drivers are. The split landed at the
BUFFER, not the engine -- `sound.c` owns the ring and the
consumed-chunk zeroing, `snddrv` programs the card to read it and never
writes a sample (a 16-bit card's copy and USB's packets read the ring
through a read-only mapping).

**IT IS THE DEFAULT SINCE 2026-10-07**: the `snddrv` service, with
`Restart=on-failure` as the supervisor a crash needs (a dying holder
leaves the card unbound), `--pci` so a USB DAC stays on the kernel's
driver, and the card registered under the kernel's own name so
`audio_device` and a remembered format survive the move. (The ring-3
USB driver plays 44.1 kHz since 2026-10-14, so `--pci` now waits only on
moving DACs over -- "USB DACs on the ring-3 driver by default".)

**WHAT IS LEFT is deleting the ring-0 copies.** `hda.c` and `ac97.c`
stay as the fallback -- `service stop snddrv` hands the card back to
them -- until the service has run on both laptops for a while; the
kernel's Calculator went the same way once the ring-3 one was the
default. `sound_usb.c` follows once USB DACs run on the ring-3 driver
by default (it plays 44.1 kHz since 2026-10-14).

### USB DACs on the ring-3 driver by default: snddrv's service drops `--pci`

The condition `--pci` was written against -- the ring-3 USB driver
playing 44.1 kHz -- was met 2026-10-14 (`SYS_USB_ISOCH_POST` takes a
length per packet). Dropping it from `/etc/services.d/snddrv` makes a
USB DAC plugged in at boot the ring-3 driver's; it needs a run on the
G6 (UAC1 and UAC2, `.claude/rules/usb-audio.md`) and on a laptop with
both a PCI card and a DAC, since `snddrv` drives ONE card today.

### USB
**BUILT** for xHCI, a HID boot keyboard and a HID boot mouse; see
`docs/conventions/INDEX.md` and `docs/decisions/drivers.md`. What
remains is listed on the roadmap: the legacy-support handoff (hardware
only), mass storage, hubs, and report-descriptor parsing.

**FOUR THINGS THE PLAN BELOW GOT WRONG**, kept because the corrections
are the useful part. (1) Step 4 names `SET_ADDRESS`; there is no such
request on xHCI -- addressing is the *Address Device* command with an
Input Context, and the controller emits the wire request itself, so the
order is Enable Slot, Address Device, *then* GET_DESCRIPTOR. (2) Steps 6
and 7 predate the input core and say to feed `keyboard.c`/`mouse.c`
directly; the real work is registering an `input_source` and calling
`input_report_*`, which made both steps far smaller than estimated --
and, because `/usr/share/kbs` is keyed on evdev now, a USB keyboard needs no
layout table at all. (3) Step 8 conflates the xHCI USB Legacy Support
capability (a controller ownership semaphore) with BIOS/SMM PS/2
emulation (what actually produces ghost keys); they are unrelated and
both are hardware-only. (4) There is no PS/2 "handoff" to order against:
the input core is a multi-source registry by construction, both paths
stay registered, and Linux does the same with `atkbd` and `usbhid`.

The original plan follows.

Needs a USB host controller driver (UHCI/EHCI/xHCI, found the same way the
e1000 NIC already is, via the existing PCI enumeration) before any device
can even be enumerated. Low priority: PS/2 already covers mouse/keyboard
for every target so far, real hardware and QEMU alike. Substantially
bigger than the AHCI item above -- really two projects stacked on each
other (a host controller driver, THEN a USB device stack, THEN a HID class
driver on top of that), and xHCI (QEMU's modern default, and what most
real hardware presents) is a small scheduler in its own right -- command
ring, event ring, doorbell registers, per-device transfer descriptors --
not a simple DMA-and-interrupt device the way AHCI/legacy IDE are. Broken
into steps, each independently testable against QEMU's emulated USB
devices (`-device qemu-xhci -device usb-kbd -device usb-mouse`):

1. Host controller discovery -- find it via PCI (class 0x0C, subclass
   0x03), read the prog-if to identify UHCI/EHCI/xHCI. Test:
   `dmesg`/`lspci`-adjacent output names the right controller type,
   matching what QEMU was launched with.
2. Bring up ONE controller type (xHCI recommended, since it's QEMU's
   default and closest to real hardware; UHCI is dramatically simpler if
   the goal is first proving out the general model) -- reset it, read its
   capability registers, get it to a "running" state. No device-facing
   work yet. Test: controller reports running without hanging; capability
   register values match what's documented for QEMU's emulated
   controller.
3. Root port + device detection -- notice a device plugged into a root
   port, read its connect/enable status and negotiated speed. Test: a
   diagnostic command reports "device detected on port N" when QEMU's
   emulated `usb-kbd`/`usb-mouse` is attached.
4. Control transfers + enumeration -- implement the endpoint-0
   control-transfer pipeline (SETUP/DATA/STATUS, or the equivalent TRB
   sequence for xHCI), issue GET_DESCRIPTOR (device), SET_ADDRESS,
   GET_DESCRIPTOR (configuration), SET_CONFIGURATION. Test: the real
   vendor/product ID and descriptor strings read back match QEMU's
   emulated device identity, printed via `dmesg`.
5. HID boot-protocol interrupt transfers -- schedule a periodic interrupt
   IN transfer on the HID interface's endpoint, receive raw 8-byte
   boot-protocol reports (the fixed, simple report format -- not full HID
   report-descriptor parsing, a much bigger and unnecessary scope for
   "keyboard and mouse work"). Test: a debug command dumps raw report
   bytes when a key is pressed / the mouse is moved in the QEMU window.
6. Keyboard integration -- translate boot-protocol keyboard reports into
   real key events (feeding the existing `keyboard.c` model, or a new
   parallel event queue if that's cleaner). Test: type in a running shell
   using only the emulated USB keyboard and get correct characters,
   including modifier keys (Shift/Ctrl).
7. Mouse integration -- same for the mouse boot protocol (movement deltas
   + button bits), feeding `mouse.c`'s existing state. Test: move/click
   with the emulated USB mouse and see the GUI cursor respond, same as it
   does today via PS/2.
8. Legacy handoff -- disable BIOS/SMM's USB legacy PS/2 emulation (xHCI's
   USB Legacy Support Extended Capability) so the real driver has
   exclusive control. Test: no duplicate/ghost key events after handoff --
   a scripted keystroke sequence's event count matches expected, not
   double.

Stretch, not required for "keyboard and mouse work": hub support (device
behind a hub, not a root port), multiple simultaneous devices, anything
beyond the boot protocol (full HID report-descriptor parsing for
non-standard devices).

### exFAT writes cluster by cluster -- batch bitmap and FAT updates per sector, keep a chain cursor

Found in review (2026-10-22). Every `write_range` or grow of a chained
file re-walks its FAT chain from the start (`chain_last()` resets the
stream's cursor), so a copy into a fragmented file in 64 KiB pieces is
O(n^2) in its clusters. And `bm_put()`, `exf_fat_set()` and `to_chain()`
each write one sector per CLUSTER, synchronously: turning a 1 GiB
contiguous file into a chain is about 32 thousand single-entry FAT
writes, each a USB round trip -- tens of seconds, and flash wear. The
fix: gather bitmap bits and FAT entries per sector and write each sector
once (Linux's exfat dirties a buffer head per sector), and keep the
cursor at the chain's last cluster across calls. Correctness is not at
stake; speed on a stick is.

### A USB gamepad for DOOM -- HID's generic-desktop gamepad and joystick usages, through the input core

Put on the roadmap 2026-10-06 (not scheduled). `hid_parse.h` already walks report descriptors;
a gamepad is its axes and buttons as absolute events, and DOOM maps them
the way `doomgeneric` maps a joystick.

### Root ports driven by the hub driver, through an xHCI virtual root hub -- one port state machine, as Linux's `core/hub.c`

Agreed 2026-10-07 and NOT STARTED. There are two port state machines:
`xhci_port.c` drives the root ports (forced-reset retry, warm reset of
the USB3 companion, the Intel mux, power cycling, software replug,
controller re-init, give-up counts, the trace dump) and `usb_hub.c`
drives external hubs' ports (two reset attempts, no warm reset, USB2
only). Linux has one: the host controller presents a VIRTUAL ROOT HUB
(`xhci_hub_control()` answers GetPortStatus / Set- and ClearPortFeature
from PORTSC) and `core/hub.c` drives every hub's ports alike.

The shape: a per-hub PORT OPS table in `usb_hub.c` (status, set, clear,
attach); external hubs implement it with class requests, the root hub
with `xhci_hub_control()`; `usb_hub.c`'s change -> detach -> debounce ->
attach is shared; **the root port's recovery ladder stays the root
hub's attach op**, because every rung of it was added for a failure
measured on the laptops (`docs/roadmap/bugs.md`). What external hubs gain is the
same vocabulary, and a place for warm reset when USB3 hubs are driven.

**Why it waits**: it changes root-port behaviour, which only real
hardware can judge -- both laptops and the G6 -- and on the ASUS USB is
also the only network link, so a regression there leaves the machine
unreachable until someone is at it. Do it with both laptops up.

### Bluetooth, or a written decision against it -- the Intel cards' Bluetooth half is a USB device, Linux's `btusb`

Put on the roadmap 2026-10-06 (not scheduled). The Wi-Fi item's companion: the same Intel
cards expose Bluetooth over internal USB, which the xHCI driver already
enumerates. HCI over USB is the transport; L2CAP, pairing and a HID
profile on top are the real work, and firmware loading comes first.

### Networking

A large addition, comparable in scope to the filesystem or window manager.
Most of the infrastructure it needs has zero precedent-free work left --
PCI enumeration, a real IRQ-handler registration mechanism, contiguous/
DMA-friendly physical memory, a socket-like fd abstraction + syscalls
(`SYS_SOCKET`/`SYS_SEND`/`SYS_RECV`, currently scaffolding -- always
return -1, "no transport yet"), and a real IRQ-driven DMA transfer example
are all already done (see the commit for build 390/400/410/420/470 and
`docs/decisions.md`). What's left is the actual driver and protocol stack:

Realistic path: pick a simple NIC to target (QEMU's `rtl8139` emulation is
the classic "easy first NIC driver" choice, much simpler than
e1000/virtio-net) -> IRQ registration (mechanism already exists) -> a
minimal Ethernet/ARP/IP/UDP stack before ever touching TCP (TCP's state
machine and retransmission logic only makes sense once packets can
reliably get in and out) -> TCP + the existing socket syscalls. Two
smaller gaps along the way, both confirmed to matter beyond just
networking (not scoped to TCP specifically, even though that's where
they were first identified): there's a kernel-internal tick counter
(`coarse_ticks()`, `kernel/core/timer.c`) but nothing exposes it to ring 3
-- `SYS_GETTIME` is wall-clock/second-resolution only -- so a
millisecond-ish clock needs its own syscall before TCP's timers (or
anything else timing-sensitive in ring 3) can measure elapsed time at
all; and there's still no actual sleep/delay primitive once something
*can* measure time, needed for TCP's retransmission timeouts here and
already hit directly by `kernel/drivers/speaker.c`'s `beep` command,
which busy-waits on the tick counter instead of sleeping for exactly
this reason (see `docs/decisions.md`). The
driver-integration pattern itself is in good shape to build on --
`ata.c`'s probe/init-function/capability-header-through-`kapi.h`
structure, including its working IRQ-driven Bus-Master DMA path, is a
reasonable template, and the existing `*_test.c` diagnostic pattern is a
natural fit for early loopback/ARP verification -- but this is its own
multi-session project with its own milestones, not a single build bump.

### An update server list fetched from GitHub, with `update.server` as the override

Asked for 2026-10-05: System Update should find its servers without each
machine being told an address, while a private build PC (the dev host's
`update_server.py` today) can still be set by hand. The shape is
Windows Update's -- fixed endpoints, a WSUS server set by policy wins --
and apt's or dnf's mirror list (`mirror://`, Fedora's metalink).

- A small list over HTTPS from a fixed raw GitHub URL (the TLS client
  and CA bundle exist): one line per server, its channel (stable, dev)
  and a name System Update shows. Cached on disk, so a machine still
  updates when GitHub cannot be reached.
- `update.server`, when set, WINS over the list -- the private-network
  case, unchanged for the machines that use it today.
- System Update lists the servers to pick from; `update --server` with
  no address prints them.
- Open: a raw GitHub URL is readable without a login only for a public
  repository -- check `eveningworks/saunaos`'s visibility before choosing
  where the list lives.

**Not safe alone beyond the LAN.** Today's check is CRC32 over plain
http, integrity and not authenticity (`docs/design/update-design.md`): a list
that points machines across the internet needs the next item first.

### Signed update snapshots: `--publish` signs, `update` verifies against a key in the image

What makes a mirror list safe in every real updater: mirrors are not
trusted, the build is -- apt's signed Release files, dnf's signed
metadata, Microsoft's signed packages. Here: `update_server.py
--publish` signs a snapshot's manifest with an ed25519 key that stays on
the build host; the image carries the public key; `update` refuses a
manifest whose signature does not verify. The vendored mbedTLS should
cover ed25519, but whether SaunaOS's build enables it is not yet checked.
A choice to make when building: whether a server set by hand
(`update.server`) may stay unsigned on a private network.

### Public builds on a server the list names (GitHub Releases or similar)

Somewhere outside the LAN for the list to name, once snapshots are
signed -- GitHub Releases is the obvious host, and publishing one is a
release, confirmed with the maintainer each time. Until it exists the
list names only private servers, which `update.server` already covers.

### Remote desktop: a JPEG-sent VNC tile re-sent losslessly once the screen is still (TigerVNC's refresh)

A tile sent as JPEG keeps its artefacts until it changes. TigerVNC's
server keeps a "lossy region" and, once nothing has changed for a
moment, sends it again through a lossless encoding. Here: a per-tile
lossy flag in the session, cleared by sending the tile through Tight's
zlib path when the damage has been quiet for ~1 s.

### Remote desktop, stage 4: an RDP server -- X.224/MCS/GCC, bitmap updates and NLA, over stage 3's TLS

MS-RDPBCGR's connection sequence (X.224, MCS with GCC conference
blocks, capability exchange, licensing), fast-path input (scancodes ->
`INPUT_INJECT_SCANCODE`) and bitmap updates (interleaved RLE or planar;
RemoteFX/H.264 out of reach). The Windows client asks for NLA by
default -- CredSSP with NTLMv2 over the TLS channel -- which is its own
piece of work; without it mstsc connects only when told to skip NLA.
xrdp and FreeRDP's server are the scale to compare against.

### IPv6, or a written decision against it -- link-local, neighbour discovery and SLAAC first

The minimum is link-local addressing, neighbour discovery (IPv6's ARP,
over ICMPv6), SLAAC from router advertisements, and a second address
family through UDP, TCP and the resolver's AAAA records. Next to the
IPv4 stack that exists this is moderate, but it touches every socket
path. Whichever way it goes, the reason should be recorded in
`docs/decisions/` so it is not re-argued.

### Wi-Fi, or a written decision against it -- both laptops have an Intel card; the USB NICs stand in for it

The ASUS has an Intel Wireless 7265, the Lenovo a 3160, both unclaimed.
Linux's `iwlwifi` loads a firmware blob and still needs an 802.11 stack
(`mac80211`) for scanning, association and management frames, plus WPA2
in `wpa_supplicant`. Each of those is a project. The USB Ethernet
adapters cover the need today, so the likely entry is a decision against
it, with the reason.

### Sound

**Intel HDA, 2026-09-02.** `kernel/drivers/sound/hda.c` is the third
`struct sound_device`: the controller half (CORB/RIRB, one output
stream over the core's ring, MSI first) and a GENERIC codec walk --
pick the output pin by its default configuration, route it back to a
DAC through the connection lists, unmute what is on the way, EAPD on
every pin that has it -- with no vendor quirk table. Proven on QEMU's
`ich9-intel-hda` + `hda-output` (`tools/tests/sweep/audio_test.py --card hda`,
the same host-side oracle) and on the bare-metal laptop's Conexant
CX20751 (`14f1:510f`): speakers, and the headphone jack switching
both ways through unsolicited responses. The laptop's display-audio
controller (`8086:160c`) is claimed too and its codec answers nothing
useful without the GPU's power well, which is the HDMI item above.
**AND THAT CONTROLLER IS ALSO WHAT THE RING-3 DRIVER WORK TARGETS**
(`docs/design/umdf-design.md` stage 3): measured on the ASUS 2026-09-20,
`00:03.0` is `gcap 0x3001` with codec `8086:2808` and no analog
output, and it is the device the claim test takes precisely BECAUSE
taking it cannot silence the machine. Both cannot own it; decide which
before building either.
`hdadump` on the GRUB line prints the widget graph; `config set
kernel.hda_tone on` plays a kernel-written tone with nothing else in the
loop, which is what found the PCH's NOSNOOP bit (clean sine in, clapping
out) after two refill-path theories had been flashed and withdrawn.

BUILT through the PCM path, 2026-08-29: `kernel/drivers/sound/` holds
the class registry (`sound.c`, one exclusive stream, the shared ring of
`abi/sound_abi.h`) and the AC'97 driver; `/tests/tone` plays A440 and
`tools/tests/sweep/audio_test.py` measures it in a host-side recording. Left: the
WAV player app and a mixer UI (the `volume` setting already gives
System Settings a Sound row). The original breakdown, kept for the
items still open:

- ~~PC speaker beep~~ -- done, see the commit that added it:
  `kernel/drivers/speaker.c`'s `speaker_beep(freq_hz, duration_ms)`
  drives PIT channel 2 + port `0x61`'s gate/data bits, exposed via a
  new `beep` shell command (a fixed 800Hz/200ms tone, "simplest
  possible output" by explicit request, not a freq/duration-adjustable
  command). Blocks for the tone's duration -- no scheduler-aware
  sleep/delay primitive exists yet (same gap as Networking's own
  item), so this busy-waits on `coarse_ticks()` like everything else in
  this codebase that needs to wait a while.
- AC97 or HDA PCI audio device driver -- QEMU emulates AC97
  (`-device AC97`), the simpler of the two to target first; HDA is
  QEMU's more modern default and closer to real hardware.
- A basic mixer/volume syscall surface -- the app-facing API once a real
  device is playing samples.
- A sound-producing test app -- proves the whole path end to end, same
  `*_test.c` diagnostic-app pattern used elsewhere.

**Load the SoundFont off the caller's thread.** `usnd_open()` loads the
bank on whichever thread calls `usnd_play()` -- the Player's UI thread
-- and reads all of it, because a page fault in the mixer is a dropout.
Measured under TCG: GeneralUser GS (31 MB) took 2.8 s cold and 0.4 s
warm to open; the built-in bank opens in 15 ms on the ASUS. Browsing is
already free (`usnd_load_info()` skips the bank); what remains is the
first PLAY freezing the window for that long. The fix is the Player's
worker, or `usnd_play()` itself, doing the open and reporting back --
not mapping the bank, which moves the stall into the audio thread.

**A live MIDI output port in `soundd`.** The shape of Windows'
`midiOut`, the ALSA sequencer and CoreMIDI: a client sends channel
messages and a synth in the daemon renders them. `usnd_synth.h` already
takes channel messages and knows nothing about files, so this is a
second driver of the same calls. It is what a USB MIDI keyboard (the
USB MIDI class driver is its own item) and a Doom whose music leaves
its GPL OPL emulator would need; nothing needs it today, which is why
the file player came first.

### Dither when a 16-bit card narrows the s32 stream -- it rounds today; TPDF dither is what foobar2000 and SoX add

Put on the roadmap 2026-10-06 (not scheduled). AC97, QEMU's HDA and any
16-bit USB alternate round each s32 sample to 16 bits
(`snd_s32_to_s16()`), which adds correlated quantisation error: a fade to
silence ends in a faint buzz rather than hiss. Triangular (TPDF) dither
of +/-1 LSB before the rounding decorrelates it. It belongs where the
narrowing is -- the core's bounce, `snddrv`'s, the USB packet copy --
and needs a cheap per-sample PRNG in each; `krandom` is not that.

### Float WAV (`WAVE_FORMAT_IEEE_FLOAT`), refused by name now that the path is wide enough to carry it

Put on the roadmap 2026-10-06 (not scheduled). `usnd_wav.c` refuses it
with -ENOTSUP. Ring 3 has floating point, so this is a scale and a
clamp into s32 per sample -- the MP3 codec's `clip32()` already does it.

### An Ogg reader, for `.oga` FLAC and for Opus -- the codec table has no container layer

Put on the roadmap 2026-10-06 (not scheduled). Every row in `usnd.c` is
a container and a codec at once. Ogg wraps both FLAC (`.oga`) and
Opus/Vorbis, so the shape is a page reader under the codecs that the
FLAC frame decoder could sit on unchanged -- what libogg is to libFLAC.

### A proper resampler -- usnd interpolates linearly; windowed-sinc or polyphase, as speexdsp, soxr and PipeWire use

Put on the roadmap 2026-10-06 (not scheduled). `usnd.c` converts rates
by linear interpolation over a 16.16 phase (`usnd.h`), which dulls the
top octave and lets images fold back as aliasing. Since a card's rate
follows what plays (2026-10-06) it converts the SECOND stream of a mix
at another rate, every file on a card held at a fixed rate, and clips
and pushed audio whenever the card is not at 48 kHz. A windowed-sinc or polyphase filter (speexdsp's
quality levels, soxr, PipeWire's `resample.quality`) makes that clean;
it belongs in the same place, so every codec and both sinks get it, and
the bypass for an already-matching rate stays.

### Dynamic linking / shared libraries

New milestone, lightly scoped, deliberately placed after Runtime + interop's
real C library (a shared libc is the main reason to want this at all). A
first rough breakdown:

- A shared-object (`.so`-style) file format -- an ELF variant
  (`ET_DYN`), position-independent, distinct from today's fixed-load-
  address `ET_EXEC` binaries `elf_load()` handles.
- A userspace dynamic linker -- resolves a binary's needed libraries and
  maps them in before jumping to the real entry point; today's
  `elf_run_from_fs()` has no equivalent step at all.
- Shared libc -- the actual payoff: one mapped copy of libc instead of
  every binary statically linking its own.
- Lazy symbol binding (PLT/GOT-style) -- resolve a symbol on first call
  rather than at load time; the standard technique, not required for a
  first working version (eager binding at load time is a valid simpler
  first cut).

### Swap / paging to disk

**Designed in full in `docs/design/swap-design.md`; stages 0 and 1 are BUILT
(2026-09-06).** Read that before anything here.

This entry used to say "today's virtual memory is identity-mapped
physical RAM with no reclaim path at all" and named TFS2 as the swap
file's host. Both were stale and are corrected here rather than left to
be re-derived: demand paging landed 2026-08-18 and file-backed `mmap`
fault-in on 2026-08-28, so the fault hook swap needs already exists, and
TFS2 has been gone for months.

The three findings that shaped the design, none of them obvious from
the item list:

- **The backing store cannot go through the filesystem.** A page fault
  can happen inside an `FS_OP` -- which is exactly why
  `mmap_fault_in()` refuses a file-backed fault-in there -- so swap is
  addressed as SECTORS on a `struct block_device`. A swap FILE is the
  same thing with its blocks resolved once at swapon, which is what
  Linux's swap extents are for.
- **No reverse map is needed, and building one would be wrong.** With
  no `fork()`, no COW and no shared anonymous memory, a swappable page
  has exactly one PTE, so victims are chosen by walking a process's
  page tables FORWARD. `PAGE_BORROWED` already names the non-candidates
  exactly -- every shared, DMA and cross-process mapping in the system
  is borrowed for the reason that disqualifies it.
- **It does NOT give `/tmp` a swappable tmpfs.** ramfs file data is
  `kmalloc`'d kernel heap, and kernel heap is not swappable by any of
  this. Linux's tmpfs is swappable because its pages are shmem pages
  rather than slab. That is stage 6, and everything before it leaves
  `/tmp` exactly as unswappable as it is today.

### UTF-8 migration

**A CONCRETE CALLER EXISTS NOW: `ps --tree`.** It draws `pstree -A`'s
ASCII (`|--`, a backtick, `|`) because the box-drawing block is
unreachable in the TERMINAL and the kernel console, and the reason is
worth stating precisely rather than as "no Unicode": the console's font
is 191 slots, ASCII and Latin-1, reached through `font_ttf_slot()`
(`api/font_ttf.h`), and the terminal's cell holds one byte. GUI text
draws any character since step 1 (`ui/ugfx_glyph.c`). **The plan is
`docs/design/utf8-design.md`** (2026-10-28): its steps, and the decisions
taken.

CP437's byte positions were considered and declined (2026-09-08): they
would draw correctly on the SaunaOS console and produce mojibake
everywhere text leaves the machine -- over telnet, over serial, or
redirected to a file -- and reading `ps` over telnet is how the
bare-metal machine is checked.

SaunaOS WAS Latin-1 end to end, deliberately, and still is outside the
GUI (see `docs/decisions.md`:
one byte per character keeps the console, the font atlas, and the
filesystem's fixed-width path field all trivially indexable, and it was
enough for the six Nordic letters that motivated it). This milestone is
the exit path, for when "enough" stops being true -- a filename in a
language that isn't covered, or a text file from anywhere else.

It's a wide change rather than a deep one, which is exactly why it wants
its own milestone instead of being smuggled into a font change. Ring 3's
side is built (step 1: decode helpers in `base/uutf8.h`, the glyph cache,
the edit cores); what remains is a terminal cell and a console that
advance by codepoint, keyboard layout files that emit codepoints, and a
path field that becomes a byte budget rather than a character count.

The part that needs deciding early, not late: what happens to content
already on disk. A file whose name contains byte 0xE5 (`å` in Latin-1) is
not valid UTF-8, and pretending otherwise produces mojibake rather than
an error. Either the mount path detects and converts, or the version byte
gets bumped and it's a reformat like every other format change here.

### UEFI boot

**2026-10-29: SaunaOS BOOTS UNDER UEFI**, through GRUB's EFI build rather
than an own stub. `saunaos.iso` under OVMF reached the desktop with no
change -- stage 2 below no longer reproduces, cause of the old fault not
established -- so what was missing was a loader on the disks:
`install_grub.py` writes `EFI/BOOT/BOOTX64.EFI` into the ESP, and
`/bin/install` and `install --bootloader` write it from
`/install/bootx64.efi`. `make run UEFI=1` and `vm.py --uefi` boot OVMF on
q35 (`tools/build/ovmf.py`); `uefi_boot_test.py` and `install_test.py` (GPT and
MBR) prove it. Under UEFI GRUB's framebuffer is GOP's, so a card with no
driver here gets the monitor's native size through `toy_mode` -- the
reason it was built (the X99's RTX 2070 and its 2560x1440 monitor). The
PIIX IDE under OVMF is a separate bug (`docs/roadmap/bugs.md`).

**MEASURED 2026-08-27, so the starting point is known rather than
assumed.** Booting `saunaos.iso` under OVMF
(`/usr/share/edk2/x64/OVMF_CODE.4m.fd` as pflash) fails in two stages,
and only the first is fixed:

1. `video/video.c:grub_video_set_mode:782:no suitable video mode found`,
   because none of the `grub*.cfg` files loaded a video driver. GRUB's
   i386-pc core image has VBE built in, so a BIOS boot finds an adapter
   by luck; the EFI build reaches `efi_gop` only if something insmods
   it. **Fixed** -- `insmod all_video`. (A `set gfxpayload=auto` added
   with it did nothing -- `multiboot2` overwrites the variable -- and went
   2026-10-27.) That was a real bug on any EFI-booted medium and worth
   fixing on its own.
2. GRUB then **page-faults inside the firmware** and the kernel never
   runs -- no `kernel_main reached` on the serial line. So SaunaOS still
   does not boot under UEFI at all, and stage 1 only removed the error
   that was hiding stage 2.

Do not read "the video fix works" as "UEFI boots". It does not. What
that fix bought is a UEFI attempt that fails somewhere informative
instead of at the first mode set.

The kernel boots as a Multiboot2 image via GRUB, on BIOS/CSM. That's
fine in QEMU and increasingly not fine on real hardware, where CSM is
disappearing from firmware entirely. This milestone is about the same
kernel binary being bootable both ways, not about replacing the existing
path.

Mechanically it's a different prologue for the same kernel: a UEFI stub
that acquires a framebuffer from GOP (instead of reading GRUB's multiboot
tag), gets the memory map from `GetMemoryMap()` (instead of the multiboot
memory map `multiboot.c` parses), calls `ExitBootServices()`, and jumps
into the existing `kernel_main()` with the same information in the same
shape. The interesting design question is where the two paths converge --
ideally at a small struct that says "here's your framebuffer, here's your
memory map", with everything downstream unable to tell which firmware
produced it.

Testable entirely in QEMU with OVMF, which makes this much less scary
than it sounds. See `docs/design/arch-portability.md` for the adjacent question
of what else is x86-64-specific.

### A scripting language

Everything SaunaOS runs today it also compiles: the `/bin` binaries are
built by the same Makefile as the kernel. A scripting language is the
first thing that would let the OS run a program it wasn't built with --
you write the script *on the machine*, in `edit`, and run it.

That makes it a genuine integration test of everything else. A REPL needs
TTY / virtual terminals's line discipline to be pleasant. Reading a script file
needs the file I/O syscalls (they exist). Any non-trivial program needs a
real heap in userspace (Runtime + interop) and will find whatever is wrong
with it. And it's the first program here big enough that
`-mcmodel=large`, the stack size, and the syscall error convention all
start to matter at once.

A small Lisp is the least code by a wide margin -- an interpreter fits in
a few hundred lines, and the reader is the hard part rather than the
parser. A BASIC is more period-appropriate for a hobby OS with a text
console, and its line-numbered structure sidesteps needing a real parser
at all. Either is fine; pick on taste, but pick before starting, because
the two want different internals.

### POSIX compatibility

**Read this as a capstone, not a project.** Most of what "POSIX
compatible" means is already scheduled under other names -- this
milestone exists to name the target, own the handful of items nothing
else covers, and say plainly what is *not* being pursued. Placed last
because almost everything it needs is above it.

**Already owned by other milestones**: a TTY layer with echo control and
raw/cooked (6), `fork`/`exec`/`wait`, COW, argv/envp, a growable stack
and a real `brk` (8), signals including SIGSEGV/SIGCHLD and a userspace
handler trampoline (9), pipes, redirection, job control, globbing and
environment variables (10), an inode layer with hard links, `rename` and
unlink-while-open (11), uid/gid and mode bits (12), `mmap`, a real C
library, kernel threads, time syscalls, an `errno` convention, and the
`g_next_kernel_rsp` reentrancy fix (16), dynamic linking (28), UTF-8
(30). Nothing below duplicates those; if an item here starts growing,
it probably belongs in one of them instead.

**The full staged plan is `docs/design/libc-design.md`** -- what exists today
measured against the tree, what the three remaining syscalls are, and
six stages that each ship on their own. Read it before starting any of
this; it exists because the gap was being re-derived (and got wrong in
the same two directions) every time.

**What this milestone actually owns:**

- **The target itself, decided before any code.** Two coherent answers,
  and they lead to different kernels:
  - *Our own libc over our own syscalls* -- POSIX-*shaped*, ports get
    recompiled against it. Every syscall stays honest to this codebase's
    own design decisions (broken-down time at the ABI boundary, the
    one-active-backend probe-selected VFS, the
    fd table as it is). More work per ported program, no surprises.
  - *Linux x86-64 syscall-ABI emulation*, good enough to run statically
    linked musl binaries unmodified. A complete, real libc arrives for
    free and actual software runs much sooner -- but it binds the
    kernel's semantics to Linux's, including the places this project
    deliberately chose differently, and honest emulation is a long tail
    of syscalls rather than a fixed set. The recommendation on the table
    is the first, with the second kept as a later compatibility *shim*
    rather than the foundation -- but this is a real fork, not a
    formality.
- [x] ~~**SSE, and FPU state across a context switch.**~~ DONE, and it
  was the item most worth doing early: every real libc's
  `memcpy`/`strlen` uses SSE2 unconditionally on x86-64, so without it
  the first stock-compiled binary faults or silently corrupts another
  process's registers. `fpu_init()` clears CR0.EM and sets CR4.OSFXSR
  (`kernel/arch/x86_64/fpu.c`), `USERLAND_CFLAGS` carries no
  `-mno-sse`, and `scheduler.c` FXSAVEs/FXRSTORs EAGERLY on every switch
  -- eagerly because CVE-2018-3665 is what lazy FP restore costs, and
  Linux deleted its lazy path in 4.14. Both halves are tested:
  `/tests/fpu_test` proves FP works at all, `/tests/fpu_race` proves two
  preempted processes do not share the register file.
- **`time_t`.** Timestamps are broken-down local `struct rtc_time` with
  no stored UTC offset, on purpose (`docs/decisions.md`), which is
  exactly the field needed to convert an existing one. The conversion
  exists since TFS3: an inode layer (`tz_rtc_to_epoch()`/`tz_epoch_to_rtc()`,
  tz.c), `fs_stat()` reports epochs on both backends, and TFS3 stores
  them natively with inode room reserved -- what this item still owns
  is the STORED UTC offset and true-UTC semantics.
- **The unglamorous syscall surface**, most of which has since been
  built: `dup`/`dup2`, `pipe`, path `stat`, `getpid` (via
  `SYS_PROC_INFO`), a monotonic clock and a per-process `chdir`/`getcwd`
  all exist now. **THREE ARE STILL ABSENT, and stdio needs all three**:
  `lseek` (there is no seek at all -- file I/O is
  open-then-sequential-read), `fstat` on an open fd (only paths can be
  stat'd), and `O_APPEND` (`SYS_O_*` is WRITE/CREAT/TRUNC only).
  `isatty` is a field of `fstat`, not a call of its own.
  **All three landed** (Stage 0 of `docs/design/libc-design.md`), with
  `/tests/seek_test` as the proof and `docs/decisions.md` recording what
  giving an fd's position a meaning for WRITES changed underneath.
- [x] ~~**`crt0`.**~~ DONE -- `userland/libs/rt/crt0.asm` is shared, and a
  program is a `main()` over `userland/libs/rt/sys.h`'s typed wrappers. What
  it still hands `main()` is an envp of exactly NULL: there is no
  environment, and `SYS_SPAWN` has nowhere to put one.
- **Proof.** Build and run a program nobody working on this repo wrote.
  A test that only exercises code written to pass it proves nothing
  here -- this is the same lesson as the Nordic-character gates
  (`docs/decisions.md`), where six matching call sites were fixed and a
  seventh, worded differently, was found only by typing at the real
  keyboard.

**Deliberately not pursued, and worth writing down so it stays
decided**: formal conformance or certification (a paid process against a
test suite -- irrelevant to a hobby OS), locales, pthreads,
`select`/`poll`, terminal `ioctl` beyond what TTY / virtual terminals needs, and
shared file `mmap`. "Enough POSIX to build and run real ported C
programs" is the goal; conformance is not.

### The GUI in ring 3

**The goal**: apps as ring-3 processes talking a windowing protocol,
the way a real OS does it, instead of kernel-space C compiled straight
into `kernel.bin`.

**Three shapes were weighed. All three give ring-3 APPS** -- that is not
what separates them. The only real difference is whether the window
manager ITSELF also runs in ring 3:

- **A -- WM stays in the kernel.** Smallest change by far: the WM keeps
  calling `gfx.c`, `fs` and the keyboard driver directly, window
  syscalls get added, apps move out one at a time, every step ships.
  But ~5,000 lines of WM stay ring-0 forever (a WM bug is a panic, not
  a crashed app), and because the boundary is a pile of syscalls,
  moving the WM out later means rewriting every call site. A one-way
  door.
- **B -- WM moves to ring 3 now.** Real isolation, and what Linux does.
  But the WM currently *is* a kernel program: in ring 3 every one of
  those direct calls becomes a syscall or an IPC round trip, and it
  needs IPC, a userland C library, and a userland `gfx.c` + font before
  anything boots to a desktop again. A big-bang migration with nothing
  runnable in the middle -- the wrong shape for this project.
- **C -- build A, with B's boundary. CHOSEN.** The modularity actually
  wanted here comes from the PROTOCOL, not from the privilege level. If
  the WM and its clients only ever talk through a defined message
  protocol over a shared buffer -- never by calling into each other --
  the modules are already clean and swappable whether the server sits
  in ring 0 or ring 3. Every increment ships like A's; moving the
  server to ring 3 later becomes "swap the transport, port the gfx
  library" rather than a redesign. The extra up-front cost is one
  struct of function pointers, which is the same pattern
  `kernel/include/kernel/display.h`'s `display_driver` and the VFS
  backend probe already use here -- an applied pattern, not a new one.

**Step zero, and why it blocked everything**: `scheduler_tick()` used
to restore the kernel context only on a tick that found nothing
`SCHED_READY`, so a ready ring-3 process starved kernel code -- and
`wm_run()` is kernel code -- until every process exited. Done; see
the commit that added it and `scheduler.c`'s `ROT_KERNEL`
comment.

**What the current syscall surface is missing**, beyond that:

- **No mouse syscall at all.** The numbers stop at `SYS_CPU_INFO` (22);
  ring 3 can poll a key and nothing else. No event routing to a focused
  window either.
- ~~**No blocking wait**~~ -- done. A client parks in `SYS_WAIT_EVENT`
  and uses no timeslices at all. `SYS_READ_KEY` stays non-blocking (its
  contract is published and `echo.c` depends on it); new code should
  use the event API instead.
- ~~**One window per process at a fixed vaddr**~~ -- GONE. It survived
  as `SYS_WIN_CREATE`/`SYS_WIN_PRESENT` with one caller, its own test,
  and with the kernel compositing that window itself -- a title bar, a
  close button and a per-pixel blit through `gfx_*` from inside a
  syscall. Deleted 2026-09-08, the last GUI drawing in ring 0; the
  numbers are retired rather than reused. Clients use `SYS_WIN_REQUEST`.
- **4-process table, one 4KB stack page, no growth, no IPC, no
  `fork`/`exec`.**
- **Drawing lived in the kernel** -- half addressed. `userland/libs/ui/ugfx.c`
  now gives a client rectangles and real anti-aliased text, with the
  font mapped read-only from the kernel's own tables (`WIN_REQ_FONT`)
  rather than duplicated. What is still ring-0-only is `apps/ui/`'s
  WIDGET set, which is what a real app like Calculator is actually
  built from -- see the widget-port item above.

**ELF loader hardening belongs here**, not to a security milestone:
`elf_load()` is never told the file's size (`elf_run_from_fs()` has it
from `fs_read()` and discards it), so `p_offset + p_filesz` is
unbounded and `load_segment()` will copy out of identity-mapped
physical memory past the buffer into a page it then maps into
userland. `p_vaddr` is unrange-checked too, so a segment can claim the
stack or heap vaddr the runner maps afterwards. `PT_INTERP` is silently
ignored, and frames already mapped leak when a later segment fails.
There are no KTESTs for the loader at all. All of that is tolerable
while every ELF is one this build produced; it stops being tolerable
the moment loading ring-3 apps is the ordinary path.

### Backlog

VFS: multiple filesystem backends mounted at once, not just one chosen at
boot. **DONE 2026-08-25** -- see "Real mount points" above; the original
backlog note follows. The VFS layer supports exactly one active backend today -- a real
mount-point scheme (`/` on one backend, `/data` on another, say) is the
natural next step if a second filesystem ever actually shows up and needs
to coexist with the first, rather than replace it; deferred until then
since it's meaningfully more code (cross-mount path resolution, boundary
conflicts) for a capability nothing needs yet.

Virtio drivers (disk/net) -- QEMU's paravirtualized devices, as a modern
addition alongside the legacy ATA/e1000 paths already used.

A benchmarking harness -- so a future change that regresses boot time or a
hot path (e.g. `gfx_present()`) gets caught instead of just "feeling"
slower.

Multi-architecture support (e.g. RISC-V 64 alongside x86_64) -- assessed,
not started: roughly a tenth of the codebase is architecture-specific and
it's already well-insulated behind `kapi.h`, but boot/interrupts/paging/
port-I/O are a real per-arch project. Full breakdown, proposed
`kernel/arch/<arch>/` layout, and a phased plan in
`docs/design/arch-portability.md`.

Stretch: port a small classic game (e.g. Doom) -- **DONE 2026-08-23.**
`/bin/wm/apps/doom`, an ordinary ring-3 `uapp` client at 640x400
(doomgeneric's own 2x scale of Doom's 320x200), measured at ~34 fps
against Doom's own 35Hz target under TCG. `userland/third_party/doom/upstream/` is
doomgeneric byte for byte; `userland/third_party/doom/glue/` is the backend.

**WHAT IT ACTUALLY NEEDED, measured rather than assumed.** Three things
were built for it in advance and only one was required:

- **Key releases: REQUIRED.** `DG_GetKey()` asks for an edge, and Doom's
  stock controls put fire on Ctrl, run on Shift and strafe on Alt --
  three of five are modifiers, which produced no client-visible event at
  all until they became keys.
- **The 1 MiB image ceiling: NOT required.** 0.72 MiB after
  `--gc-sections`. The 770 KB measured while planning was the sum of the
  object files' sections, and the linker drops what nothing reaches.
- **The growable stack: NOT required.** Disabling `grow_stack()` and
  running 1,750 frames at ~34 fps produced no fault; Doom fits in the
  original four pages. This entry previously flagged the fixed stack as
  the risk and said it was "untested whether Doom's actual stack depth
  would exceed it". It does not.

**And the bug it found, which is why porting somebody else's program is
worth doing at all**: `kfmt.c` parsed `printf` precision and ignored it
for integers, so `"STCFN%.3d"` of 33 gave `STCFN33` and the game died on
a lump that does not exist. That formatter is compiled into both rings
and had tests; the tests encoded the bug. See `docs/decisions.md`.

**What is deliberately not there:** sound (`i_sound.c` resolves to
silence on its own -- an audio driver EXISTS now, and wiring Doom to
the PCM ring is its own roadmap item under Sound), mouse look (Doom aims with
relative motion and a windowed client gets position, which would need a
pointer grab TWS does not have), and resizing.

**What a port still has to decide or build:**

- **The WAD.** Doom will not run without an IWAD. The shareware
  `doom1.wad` is ~4 MB; Freedoom Phase 1 is BSD-licensed, a 23 MB zip
  holding a 28 MB `freedoom1.wad`. Where it lives (in the repo, fetched
  at build time, or supplied by the user) is a licensing question as
  much as a size one. **Settled:** fetched at build time only with
  `EXTRAS=1`, or by DOOM's own game-data card at the user's request,
  pinned by SHA-256 (`docs/decisions.md`).
- **The backend**, `DG_Init`/`DG_DrawFrame`/`DG_SleepMs`/`DG_GetTicksMs`/
  `DG_GetKey` over `uapp`, plus a palette-to-RGB conversion and an
  integer scale from 320x200.
- **Vendoring**, in `userland/third_party/doom/upstream/` beside `userland/third_party/cjson/upstream/`
  and linked per-binary through `EXTRA_OBJS_`, so nothing else in the
  tree can depend on third-party code. doomgeneric is GPL-2 in an MIT
  repo -- an aggregation, which is fine, and worth saying out loud in
  `LICENSE` rather than leaving to be inferred.
- **Frame rate under TCG**, which nothing here can predict and only a
  running port can measure. Every automated test in this repo runs TCG
  (see CLAUDE.md), so this is exactly the class of question a green
  suite says nothing about.

**Explicitly NOT required, despite sounding related:**
- Dynamic linking / shared libc (Dynamic linking / shared libraries) -- Doom can ship as one
  statically-linked ELF, same as every userland binary today.
- A real audio device (Sound's AC97/HDA item) -- a first port
  can ship silent, or use the already-done PC speaker `beep` for
  simple cues; digital sound is optional, not a blocker.
- `wintest` non-modal support (Runtime + interop) -- Doom can run in
  exclusive/fullscreen mode the same way `gui` mode already takes over
  the screen; not needing to coexist with other windows for a first
  version.

---

Deliberately left out as out of scope for SaunaOS: an own bootloader (GRUB
is fine here), a SELF-HOSTED C compiler, and additional CPU architectures
beyond the RISC-V backlog item above (SaunaOS is x86-64-first by design,
per the project description). [brutal-org/brutal](https://github.com/brutal-org/brutal)'s
own roadmap has all three as goals -- not goals here.

**Self-hosted is the operative word in the middle one**, and it is not
the same as having a compiler. `roadmap.md`'s "Programming on the
machine" plans a `cc` that compiles ordinary programs ON SaunaOS, and
this file's section of the same name has the detail; what stays out of
scope is SaunaOS rebuilding its own kernel and userland, which needs GCC
and Make -- and `nasm`, the Python under `tools/` and the ISO tools --
rather than a compiler port. `docs/design/cc-design.md` opens with
that distinction because it is the one a reader of this paragraph would
otherwise get wrong.

---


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


## A compiled index of `/etc/settings.d`, so a new process does not parse every declaration -- GSettings' `gschemas.compiled`

Every process that lists the declared settings opens all of
`/etc/settings.d` (some 150 files) to learn which ones carry `Type=`
(`list_names()` in `userland/libs/base/usetting_schema.c`). A long-running
process does that once and then keeps what it parsed, re-reading a file
only when its generation moves; a SHORT one -- `config`, run once per
command -- pays it every time. `config set` and a leaf `config get` no
longer list at all (a qualified name is looked up, 2026-10-19), but a
branch, a bare name, `config list` and System Settings' first page still
do. GSettings' answer is one compiled file every process maps
(`glib-compile-schemas` rebuilds it when the schema directory changes);
the Windows registry and macOS's `cfprefsd` keep the parsed state in one
long-lived owner instead. The SaunaOS shape would be the former: an index
file regenerated when the directory's generation moves, read with one
open. `tests/settingcost_test` holds today's ceilings.


## Translations: English and Finnish first

**What exists (2026-11-04):** UTF-8 everywhere in ring 3, fonts that draw
ä, ö and å, and Regional formats' `setlocale()`/`nl_langinfo()` over
`/etc/locales`. No string is marked for translation. A rough count of
capitalised string literals found about 2,600 distinct ones in
`userland/` outside the ports, w16 and DOOM -- `userland/apps/` the
largest share, then `lib/` and `ui/`, the window manager, Settings --
plus the labels in `/etc/settings.d` and the Start-menu entries. The
count misses lowercase and format strings, so read it as a floor.

**The shape: gettext's, smaller.** The English string is the key
(`_("Open")`), so a missing translation falls back to English with no
table to keep in sync, and the source still reads as English. Windows'
MUI -- numbered string tables, a resource DLL per language -- was the
alternative; it buys nothing here and costs an ID per string. From
Windows and KDE comes the split between DISPLAY LANGUAGE and REGION
(format), already half there since the region is its own setting. A
language change applies when a program starts, as on Windows (sign out)
and KDE (restart the app); a live switch would mean every widget
re-measuring its text.

**Out of scope:** kernel messages and `dmesg` stay English (Linux's
rule -- a log is read by whoever fixes the machine, and searched for).
w16 programs are their own world. A port's own message files (NetSurf's
`Messages`) would be a patch under `userland/third_party/<port>/patches/`.

**Traps known before starting:**
- `kfmt` has no positional arguments, and Finnish word order differs:
  `%1$s` is needed, and a sentence assembled with `snprintf()` from
  pieces is rewritten as one string.
- Finnish plurals have two forms, as English does ("1 tiedosto",
  "2 tiedostoa"), so `ngettext()`'s two-form case is enough for now;
  the catalog format should still carry gettext's plural rule so a
  third language is not a format change.
- A month has two forms: `marraskuu` standing alone, `marraskuuta` in a
  date. glibc's `alt_mon` and `%OB` are the precedent.
- Finnish runs roughly a third longer than English, in long compounds
  that do not wrap ("Näytönsäästäjä"). Layouts overflow rather than
  shrink, so the pseudo-locale is the positive control that proves the
  overflow check can see it.
- GUI tests that read a label must run in English, pinned by the image
  they boot, or a translated build turns the suite red for nothing.

**Order:** the mechanism and a vertical slice first -- Settings, the
Start menu, File Manager, Notepad in Finnish -- so the whole chain is
proven before the bulk; then the toolkit and window manager; then each
app, which splits into independent tracks. A rough size: one or two
sessions for the mechanism, three to five for marking strings, one or
two for the Finnish text plus review, one or two for layout fixes.


## Legend: the old milestone numbers

Milestones are named rather than numbered as of 2026-08-18 (see
[roadmap.md](roadmap.md) for why). This table is ONE-WAY and frozen: it
exists only to resolve `Milestone N` references in things that cannot be
rewritten -- git history, the changelogs, older source comments.

It is not an index, nothing is maintained against it, and a new
milestone does not get a number. If a reference does not appear here it
predates one of the three renumberings the old scheme went through, in
which case match it by TITLE against the list instead.

| Old number | Milestone |
|---|---|
| 1 | Async I/O to the desktop |
| 2 | Memory protection hardening |
| 3 | Storage hardening |
| 4 | Kernel test harness |
| 5 | Benchmark suite |
| 6 | Fuzzing & property-based testing |
| 7 | TTY / virtual terminals |
| 8 | Demand paging & shared memory |
| 9 | `fork()`/`exec()`-style process model |
| 10 | Signals & process control |
| 11 | Crash reporting & postmortem debugging |
| 12 | Shell pipes & job control |
| 13 | Init & service supervision |
| 14 | In-OS documentation |
| 15 | TFS3: an inode layer |
| 16 | Block integrity: checksums & scrubbing |
| 17 | Multi-user & file permissions |
| 18 | Encryption at rest |
| 19 | Desktop visual polish |
| 20 | A layout engine for the GUI |
| 21 | Runtime font loading & text metrics |
| 22 | Desktop productivity apps |
| 23 | GUI clipboard + drag-and-drop |
| 24 | Runtime + interop |
| 25 | Real mount points |
| 26 | Observability |
| 27 | AHCI/SATA driver |
| 27a | virtio, and a real GPU driver |
| 27b | other emulated hardware worth claiming |
| 28 | NVMe / modern storage |
| 29 | Data journaling & snapshots |
| 30 | ACPI + real power/timer |
| 31 | SMP |
| 32 | USB |
| 33 | Networking |
| 34 | Sound |
| 35 | Dynamic linking / shared libraries |
| 36 | Swap / paging to disk |
| 37 | UTF-8 migration |
| 38 | UEFI boot |
| 39 | A scripting language |
| 40 | POSIX compatibility |
| 41 | The GUI in ring 3 |
| 42 | Scheduler: blocking, priorities, classes |

---

# Detail moved out of the roadmap (2026-08-18)

The roadmap became one line per item, ordered by what has to be built
first. Everything it used to carry inline is below, under the same
milestone headings -- the reasoning, the measurements, the
reproductions, and any item whose full text did not fit on one line.


## Demand paging & shared memory

**Build STEP 1 first, and specifically its first two items: a per-process
region list, then `mmap(MAP_ANONYMOUS)`/`munmap` over it.** Everything
else in this milestone is written in terms of that structure, and
nothing else here can start without it.

*Listed in BUILD ORDER, not as a wish list -- reordered 2026-08-18 after
the first two items landed and made the dependencies visible. Two things
the old list hid: everything below the first heading needs per-process
address-space bookkeeping that does not exist yet, and everything under
"sharing" needs a per-frame refcount that also does not.*

**Done, and what they proved**

**STEP 1 -- address-space bookkeeping.** The keystone, and the only
item here with no prerequisite left. Today
`uheap_fault()` answers "is this address yours?" by testing ONE
hardcoded range, which is exactly enough for a single grow-only heap and
cannot express anything else. Everything after this section is written
in terms of the structure this adds.

**STEP 2 -- file backing.** Needs step 1: a region has to record what it
is backed BY before it can be backed by anything.

**STEP 3 -- sharing.** Needs step 1 for the regions and, before any of
its own items, a per-frame refcount.

**NOT PART OF THE SEQUENCE -- independent, small, and found while
measuring it.** Either can be done at any point, including first.

**Items, in full.**

- [x] ~~Page-fault-driven mapping (allocate on first touch, not up front)~~ DONE 2026-08-18, for the ring-3 HEAP. `SYS_SBRK` reserves and maps nothing; the frame arrives on touch

- [x] ~~A page-fault handler that can tell "this address is legitimately unmapped, map it now" from "this is a real fault"~~ DONE 2026-08-18 -- and the finding to carry into everything below is that the FAULT HANDLER IS NOT THE ONLY ENTRY POINT: ring 0 walks page tables rather than dereferencing user pointers, so a syscall handed an untouched buffer never faults at all. It is a registered hook with three callers; see `docs/decisions.md`

- [ ] A per-process list of mapped REGIONS with attributes (base, length, protection, backing) -- Linux's VMAs, a maple tree there since 6.1 and an rbtree before; a sorted array is plenty at this scale

- [ ] `mmap(MAP_ANONYMOUS)` and `munmap` over it. Anonymous first because it needs no filesystem and immediately gives `free()` somewhere to return memory to, which `sbrk` structurally cannot

- [ ] A `pmap`-style command showing one process's mappings. **Build it WITH this, not after** -- it is how the rest of the milestone gets debugged, and the current list had it last

- [ ] Accounting: resident vs. mapped, visible in Task Manager. Falls out of the same structure -- "mapped" is the region list, "resident" is the page tables, and having both is what makes the difference observable at all

- [ ] Lazy zero-filling: one shared zero page mapped read-only until first write. A small optimisation ON the anonymous path, so it wants the anonymous path to exist first. **Measured 2026-11-30, and the finding decides the shape**: ring-3 `calloc()` always `memset`s (`userland/libs/libc/malloc.c`), so every page a zeroed allocation covers is WRITTEN and takes a frame -- a zero page alone saves next to nothing; it pays only beside a `calloc()` that skips the memset on never-touched memory (glibc's mmapped-chunk rule), and that needs `heap_core.c` to know which blocks are fresh. The upper bound, from a throwaway count of private frames that are entirely zero (KVM, 2 GiB, `meminfo --audit` walk, threads counted once): an idle desktop held ~820 of ~3,490 (23%, ~3.2 MiB); with Notepad, Files, Task Manager, Terminal, Settings, Paint and the Web Browser open, ~2,860 of ~9,430 (30%, ~11 MiB). **Two processes are 76% of it**: Task Manager (1,778 of its 1,975 pages, 6.9 MiB -- `g_proc`/`g_prev`/`g_info` and `tm_procs.c`'s rows were `calloc`'d to `sys_proc_max()`, which grows with RAM, and the memset touched all of it) and `remoted` with no session (395 of 433, not traced). Read-only zero mappings: 0. So the cheaper win is in those two programs; the kernel half is worth it only for programs whose sparse zeroed memory is READ. Task Manager's tables now grow to what is running (2026-11-30): its own memory 16,448 K -> 9,380 K

- [ ] **Note the hazard before starting:** a fault can happen inside a syscall, and this filesystem is NOT re-entrant (`vfs.c` holds a preemption guard, and `fs_read()` refuses a nested whole-file read). Reading a page from disk on the fault path is therefore a re-entrancy question, not just an I/O one

- [x] ~~Shared read-only text pages between instances of the same binary~~ DONE 2026-11-04. The loader (`kernel/proc/elf.c`) maps a read-only PT_LOAD page of a file under `/bin`, `/lib` or `/tests` from the system image cache (`kernel/mm/imgcache.c`), BORROWED; a writable segment stays private. The cached page is keyed by (path, segment, address) and built exactly as a private one, so it covers the static `-n` binaries whose file offsets are not page-congruent. Measured under KVM: a second or third Notepad costs 858 frames where it cost 882, and `spawn hello` went from about 0.21 to 0.17 ms. On the ASUS (bare metal, `sys_bench.py --host`, 3 runs): `spawn hello` 0.49 -> 0.27 ms and `spawn ls` 1.02 -> 0.78 ms, and after three Notepads the cache held 893 pages of 43 files with 0 not shared. A Notepad's memory there is dominated by its window buffers (~1,800 frames an instance), so the code saving does not show in free-frame counts on hardware. What it costs: the text of a program that has EXITED stays cached until reboot (the cache never evicts; that needs a per-frame map count) -- an idle desktop holds about 200 KiB more than before, mostly boot-time programs. `/tests/imgshare_test` is the check, in `usertest_run.py`.

- [x] ~~Shared text pages across processes using the same library, which is most of the point~~ DONE with the `/lib` image cache (2026-08-28; `docs/decisions.md`). Until 2026-11-04 it was a fixed 512 frames, which `/lib`'s read-only pages alone outgrew after the library split -- every later page silently went private per process, with no log and no counter; it now grows to fit, looks pages up by hash, and counts and logs a page that should have been shared and was not (`meminfo`'s `not shared`).

- [ ] **A per-frame reference count.** Nothing in this kernel has one. `PAGE_BORROWED` says "somebody else frees this", NOT "count me", so it cannot express two owners -- which is what every item below needs. Roughly what Linux's `struct page` array buys, and the same structure the one-directional `meminfo audit` would need to find ordinary leaks

- [x] ~~A frame-size bound for ring 3~~ DONE 2026-08-18 (`-Wframe-larger-than=2048`). It found four oversized frames the day it landed, the worst at 20,608 bytes against a 16 KiB stack -- past the guard page entirely. Still open underneath it: the guard is ONE page, where Linux uses 256

- [x] ~~A check on the ~1 MiB between a ring-3 image and its heap~~ DONE 2026-08-18 -- an `ASSERT` in `userland/libs/rt/link.ld`, the only place that knows how big an image actually got


## Swap / paging to disk

**Needs:** Demand paging & shared memory -- swap is demand paging with a backing store.

- [ ] **An out-of-memory killer.** SaunaOS overcommits, so the machine
  running out is found at a page fault, and `map_zeroed_user_page()`
  ends THE PROCESS THAT FAULTED -- measured 2026-10-16, a page's engine
  on a 1 GiB guest; on a busy desktop it could be `toywm`. Linux picks
  the process with the highest `oom_badness()` (its resident size,
  adjusted by `oom_score_adj`, -1000 exempting one) and kills it while
  the faulter waits; a service here would want an `OOMScoreAdjust=`.
  After direct reclaim (stage 4), which is what should be tried first.
  `RLIMIT_DATA` (`docs/decisions/kernel-memory.md`, "A process's memory is
  limited where it asks") keeps a program that sets one from getting
  here; nothing else does.


## SMP

**Needs:** Scheduler: blocking, priorities, classes (a scheduler that can block), ACPI + real power/timer
(ACPI, to enumerate CPUs and program the APIC).


## Layer 2 -- Core kernel services (syscalls, processes, IPC)

The contract userland is written against. Changing it later means
changing every program that uses it, which is why these come before
anything that would.

**Items, in full.**

- [ ] A real spinlock primitive, plus an audit of everything currently assuming single-threaded: `tfs.c`'s static scratch buffers, `heap_core.c`'s free list, `vga.c`'s cursor state


## SIMD & the FPU

**Needs:** nothing. These items sat under the `fork()`/`exec()` milestone until
2026-12-01, because ring-3 floating point was first planned as part of it.

**Items, in full.**

- [x] ~~Hardware floating point / SSE for ring-3 processes~~ -- done (unplanned, asked for directly mid-session), see the commit that added it: `CR4.OSFXSR` enabled at boot, a 512-byte FXSAVE area per process saved/restored eagerly across a scheduler switch, `userland/` built without `-mno-sse`. Kernel and `apps/` stay FP-free, matching what Linux and Windows both actually do -- see `docs/decisions.md`. `fputest` proves it, including a concurrent two-process XMM race.

- [ ] A `kernel_fpu_begin()`/`kernel_fpu_end()` bracket, if kernel-side or `apps/`-side SIMD is ever genuinely wanted (that's how both Linux and Windows allow it). Deliberately not built yet -- no caller, and the standing rule is a mechanism arrives with its first real one.

- [ ] SIMD pixel loops: SSE2 first, SSE3-SSE4.2 behind a runtime CPUID check -- SSE2 is part of x86-64 itself and already enabled for ring 3, and the scheduler's FXSAVE already saves the XMM registers; GCC uses SSE2 for every float but the pixel loops are written a pixel at a time, so hand-written SSE2 does four. SSE3, SSSE3, SSE4.1 and SSE4.2 use the same registers, so the kernel needs no changes; they are not guaranteed on every x86-64 CPU, so the code checks at runtime and falls back (`api/cpu_features.h` already reads the CPU's feature flags). All three test machines have them, and so does QEMU. pixman's shape: an SSE2 path any x86-64 takes, SSSE3/AVX2 paths chosen at runtime. Candidates, MEASURED on the ASUS first (TCG emulates SIMD slowly, so a VM says nothing): `upix_over` (the layer composite), the canvas's scaled draw, gradient fills, brush coverage, the compositor's alpha blits, JPEG's IDCT. Each new path checked against the C one on the host, to the byte. **Glass and the blends DONE 2026-10-18**: `userland/libs/ui/ugfx_pix.h` is the table (C reference, SSE2), chosen once per process -- `UGFX_SIMD=off`, the `simd=off` boot word and `gui simd` select C -- and covers the blur's box passes and 2x resample, the glass tint, the see-through window fade, the glass client blit and `ugfx_blend_hspan()`. Host (Ryzen 3700X): the blur 14.6 -> 2.2 ns/px, mix 1.95 -> 0.36, blend 1.16 -> 0.36; `tools/hostchecks/ugfx_pix_hostcheck.py` holds it byte-identical. SSSE3 bought nothing these loops need, so no CPUID tier yet. Left: the candidates above outside the glass, and the box_h pass, which is still a pixel at a time (two rows a step would halve it). **The same day, two non-SIMD causes were measured and fixed**: `memcpy` was a byte loop in both rings (now `rep movsb`; glass 4.05 -> 2.32 ms on the ASUS), and the desktop stage filled the screen under an opaque wallpaper before copying it, a pixel at a time (desktop 3.9 -> 2.2 ms full, present 1.9 -> 1.2 ms with `to_screen`'s streaming stores); a dragged frame went 13.6 -> 5.9 ms damage-limited over the day. **And the chrome stage** (transparency off, Notepad dragged over File Manager) was mostly `draw_window_chrome()` filling each window's whole body under a client buffer that an opaque copy overwrites straight after: 1.03 -> 0.48 ms full, 0.61 -> 0.24 damage-limited, the dragged frame 3.6 -> 3.26 ms. What is left of an opaque frame is desktop, client and present -- `memcpy` and streamed stores now, so SIMD has little to take from them; whether they run at the ASUS's memory bandwidth is NOT measured. **Later that evening** the desktop stage turned out to be overdraw too, 40x (see "The desktop stage's overdraw under windows"): a dragged frame is 1.83 ms now, its largest parts the client copy (0.67) and the present (0.65). **And measured the same night** (`/tests/membw` against `gui compositor`'s copy counts): the ASUS copies 8 MB at 2.6 GB/s with `memcpy` (the destination's read-for-ownership costs a third pass), 4.6 GB/s streamed, and reads 9.3 / writes 8.7 GB/s; the client copy runs at 5.8 GB/s (part of a dragged window's buffer stays in the 4 MB L3) and the present at 7.1 GB/s. Both are at the memory system's limit, so no loop -- SIMD included -- has much left there: what is left is copying fewer bytes, which is the sprite plane's case ("The Broadwell sprite plane" under the GPU milestone).
- [ ] **SIMD: the blur's `box_h` pass two rows a step.** The glass blur's vertical pass and resample are SSE2 lanes; the horizontal box pass (`ugfx_pix.h`'s `box_h`) still walks one row a pixel at a time, because a running sum along a row is serial. Two rows a step puts both rows' sums in one register's lanes and halves the pass. Byte-identical to the C reference under `tools/hostchecks/ugfx_pix_hostcheck.py`; only glass pays for it, and transparency is off by default.
- [ ] **SIMD: `upix_over`.** Paint's layer composite, paste preview and text layers go through `userland/libs/media/upixel.c`'s `upix_over`, a pixel at a time with an exact divide by 255. A candidate for the `ugfx_pix` table's shape (C reference, an SSE2 row, chosen once). MEASURE it on the ASUS during a paste drag first.
- [ ] **SIMD: the scaled image draw.** `ugfx_blit_scaled_alpha()` and `uimg_scale()` serve Image Viewer, the thumbnailer and a scaled wallpaper. Measure which callers are hot before vectorising; a wallpaper scales once, a zoomed image every frame. Measured 2026-10-22: the hot caller is Image Viewer's resize, and `uimg_scale`'s opaque SHRINK is compute-bound -- reordering its loops to follow memory only won back what the per-position tap table cost, and sharing one multiply between red and blue changed nothing (the enlarge path's per-pixel divide was the one cheap win). The vertical pass, one set of weights across a whole row, is the natural vector loop; byte-identical against the scalar version on the host, as `ugfx_pix` is checked. Measured 2026-11-02, a thumbnail (1280x720 to 256x144): 17-18 ms on the ASUS, 2.8 ms on the host with the tree's flags, 75% of it `uimg_reduce_row()`'s block averaging. Two pixels a step in lanes, folded into the existing r,g,b,a,count accumulator, was exact but SLOWER for 2-wide blocks (2.77 -> 3.06 ms) and 9% faster for a 4000x2250 photo -- the per-block fold costs what the lanes save. The win needs the accumulator in lanes (BGRA u32 per output pixel, the count per column computed), which the alpha path and `emit()` share.
- [ ] **SIMD: the JPEG and MPEG-1 IDCTs.** `uimg_jpeg.c`'s `j_idct_block()` and `uvid_mpeg1.c`'s `idct()` are scalar integer IDCTs; libjpeg-turbo's SSE2 IDCT is the shape. Measured 2026-11-02: MPEG-1 640x360 decodes at 192 fps on the ASUS and MJPEG 480x270 at 214, so video does not need it. A JPEG's colour conversion and 4:2:0 upsampling were the larger cost and are SSE2 since then (d9307136; ASUS 1280x720 37 -> 16 ms); of what is left on the ASUS about 14 ms is the entropy decode and IDCT together, not yet split. Byte-identical against the scalar version on the host, as `ugfx_pix` is checked. Matters for video playback and thumbnail batches, not for the compositor.
- [ ] AVX/XSAVE support -- AVX and AVX2 (8 pixels an instruction) would fault today: the kernel saves a process's registers with FXSAVE, which covers x87 and the XMM registers but not AVX's wider YMM ones, and CR4.OSXSAVE is off, so a VEX-encoded instruction raises #UD. All three test machines (the ASUS's Broadwell, the Lenovo's, the Kaby Lake desktop) have AVX2. Enabling it is kernel work: switch the scheduler's save to XSAVE/XRSTOR, set CR4.OSXSAVE and XCR0 for the AVX state, and size each process's save area from CPUID leaf 0xD. Then the SIMD pixel loops above can grow an AVX2 path. (This entry used to say an AVX process would silently lose its upper YMM halves across a switch. The code says otherwise: with OSXSAVE off it faults first. The silent loss is what turning OSXSAVE on WITHOUT XSAVE would cause.)


## Layer 3 -- Storage

The filesystem is real and journalled already; what is left is
durability and structure -- integrity checking, snapshots, mount points
-- none of which the layers above can add for it.


## Storage hardening

**Items, in full.**

- [x] ~~Full multi-GB stress run (`stress 4200` / `stress 8192`)~~ -- done, both PASSED byte-for-byte on 2026-08-13 (4200 MB in 326 s, 8192 MB in 692 s), see the commit that added it

- [x] ~~Coalesce contiguous block writes into fewer ATA commands~~ -- done, see the commit that added it (64KB DMA buffer + run coalescing + skipping the redundant zero-fill: 18 -> 25.1 MB/s write)

- [x] ~~Journal-batched flush~~ -- done, see the commit that added it (4 flushes per metadata op -> the 2 the recovery protocol actually depends on; format 0.73s -> 0.34s)

- [x] ~~Stop treating an unreadable superblock as a foreign disk~~ -- done, see the commit that added it (this was a data-loss bug, not just hardening)

- [x] ~~An fsck-style pass to reclaim leaked blocks~~ -- done, see the commit that added it (`fsck`/`fsck repair`, plus `tools/tfs2_writer.py corrupt` to test it against known damage)

- [ ] Directory index -- lookups scan linearly on both backends (TFS2: `find()` over 256 record slots; TFS3: a dirent-chain scan per component, softened by its in-RAM name cache). The on-disk index remains open.

- [x] ~~`fs_rename()`~~ -- done on both backends, plus `mv` in the shell, see the commit that added it. One journal transaction on TFS3 (files and directories, across directories, `..` and link counts included); one record edit per descendant on TFS2, non-atomic and documented as such. No atomic replace of an existing destination, on purpose -- see `docs/decisions.md`. Note the prediction in this item was WRONG in an interesting way: it did NOT fit the 4-slot transaction (a directory changing parents needs five blocks), which is what prompted TFS3 format v2's 32-slot journal and the `txn_begin()` credit reservation.

- [x] ~~`fs_truncate()`~~ -- done on both backends, plus `truncate` in the shell, see the commit that added it. Growing is sparse (metadata only); shrinking frees the tail in two phases with a commit between them, so a crash can cost a leak but never a double allocation.

- [x] ~~TRIM/discard on delete, so freed blocks are reported to the device~~ -- done on both backends (`ata_trim()` from tfs.c's `free_block()` and tfs3.c's `trim_run()`, plus `discard=unmap` on every `-drive` line); see the git history

- [ ] Per-record checksums in the table itself -- TFS2-only now: TFS3 checksums every inode at rest (verified on each read); TFS2's records still have no at-rest integrity check


## Grow the mounted system root

`SYS_PARTEDIT` refuses the system disk, and a filesystem resize needs the
volume unmounted, so the root cannot grow into free space after it --
the case an install onto a small partition runs into. Windows' Extend
Volume and `resize2fs` both grow a mounted volume online; here it needs
the root's cached table entry (mount.c's `g_tbl`) refreshed and a TFS3
grow that runs under the live mount's lock.


## Disks' New partition still rewrites the whole table

Delete edits one entry in place (`SYS_PARTEDIT`), but New still builds a
whole table through `SYS_MKPART`: so it needs every volume on the disk
unmounted, refuses a disk with a partition type it cannot re-express,
regenerates every GUID, and caps the table at four. An ADD op beside
DELETE and RESIZE -- the first free slot, the entry's bytes written,
both CRCs resealed -- removes all four.


## Block integrity: checksums & scrubbing

*Right after the inode layer, while that on-disk format is already
open -- a checksum field wants to be designed in, not bolted on.*

**Items, in full.**

- [ ] Pick and justify one algorithm for DATA blocks -- CRC32C is the classic answer, but TFS3's metadata checksums shipped as FNV-1a-32 (docs/design/tfs3-spec.md), so this item now includes deciding whether two hashes are acceptable or FNV wins by reuse. Note the kernel's only CRC32 today is plain CRC-32, static inside the GPT parser. TFS3 already RESERVES the per-group checksum table behind superblock flags bit 0, and the kernel refuses to mount unknown flag bits -- so this milestone fills a slot that exists, it doesn't redesign the format


## TFS3: an inode layer

*Same correction as Kernel test harness above: the heading claimed completion
with three boxes unchecked (unlink-while-open, raising `FS_PATH_MAX`,
and the symlink implementation). TFS3 itself is done and is the default
format; those three are follow-ups it did not include.*

*Spec as shipped: `docs/design/tfs3-spec.md`; design record:
`docs/design/tfs3-design.md`; built in five staged commits (see
the git history). TFS2 stays in the kernel as a second
probe-selected backend, with live switching via `fsformat` -- see
`docs/decisions.md`.*

**Items, in full.**

- [x] ~~Hard links (`link()`), and the `.`/`..` entries that fall out of having them~~ -- done (`ln` shell command; first optional fs_ops op, gated by FS_CAP_HARDLINKS)

- [x] ~~`rename()` as a directory operation, atomic through the journal~~ -- done, see the commit that added it. It did NOT fit the 4-slot transaction as this item predicted: a directory changing parents needs five blocks (both dirent blocks, the child's `..`, both parents' link counts), which is what prompted format v2's 32-slot journal.

- [x] ~~Raise `FS_PATH_MAX` (64)~~ -- **4096 since 2026-09-15.** The audit was done by `-Wframe-larger-than`, which named all 47 stack sites the moment the constant moved: paths now come from `kpath_get()`/`kpath_put()` (Linux's `getname`/`putname`), `k_path_resolve()` takes the caller's scratch because `kpath.c` is shared-source and cannot allocate, and `mount_resolve()` borrows instead of copying. The bound also SPLIT three ways -- see `docs/conventions/storage.md`. `FS_MAX_FILES` is gone with TFS2 (0adce467).
- [x] ~~Report a name longer than 63 bytes from `readdir()`~~ DONE 2026-11-10. TFS3 stored 255 and `struct sys_dirent.name` was 64, so such a file existed and could not be listed; widening that record was measured out (a `DIR` from ~22 to ~72 KiB in a ring 3 whose `free()` returned nothing). Both halves of Linux's answer were built: `SYS_GETDENTS` returns variable-length records (getdents64's shape, `d_off` to resume), ring 3 reads them into `struct ulist_entry` with a fixed 256-byte name (glibc's `struct dirent`) through `base/ulistdir.h` and `uwalk.h`, and ring-3 `malloc` serves a region of 128 KiB or more from its own `mmap`, returned when free (glibc's mmap threshold; sbrk regions stay, because a process has at most `MMAP_MAX_REGIONS` mappings). `libc`'s `d_name` is 256 and `readdir()` returns a longer name whole. Tests: `getdents_test` (a 200- and a 255-byte name through readdir, ulistdir and uwalk; 300 long names paged), `fm_longname_test` (the File Manager opens a 209-byte name), `malloc_test` (a 2 MiB block goes back to the kernel).
- [x] ~~Let the GUI apps open a path longer than 63 bytes~~ DONE 2026-10-06 (256 throughout the File Manager's chain and Image Viewer; Notepad and Properties already were). What follows is the entry as written -- the kernel, VFS and syscall surface take 4096 now, but File Manager (`userland/apps/apps/files/fm_internal.h`), Notepad, Properties and Image Viewer each define a private `PATH_MAX_LEN` of 64 (the Audio Player's redesign took it to `PL_PATH_MAX`, 256) whose comment used to claim it mirrored `FS_PATH_MAX`. Raising them is per-app rather than one constant, and the sizes MULTIPLY in at least one place (`g_tree_path[TREE_MAX][PATH_MAX_LEN]`, 96 entries), so each wants its own measurement -- `filemanager_test` is sensitive to the File Manager's memory use.

- [x] ~~Room in the inode for owner/mode (for Multi-user & file permissions) and `time_t` (POSIX compatibility)~~ -- done: 128-byte inode reserves uid/mode, timestamps are epoch seconds outright

- [ ] Symlink IMPLEMENTATION (create/read, backend-internal resolve loop with an ELOOP-style hop cap) -- deliberately deferred; see the design doc's Symlinks section for where resolution has to live and why

- [x] ~~`fsck` taught to check link counts, not just block ownership~~ -- done (+ inode checksums, `.`/`..` targets, orphan reclaim, free-count recompute, backup-superblock restore on repair)

- [x] ~~A migration path (or an explicit "reformat, no migration" decision) from TFS2 v3 images~~ -- decided: no migration, and no forced reformat either -- TFS2 images keep mounting as TFS2; `make clean-disk && make iso` (or `fsformat tfs3 confirm`) is the deliberate move

- [x] ~~Host tooling for the new format~~ -- done as `tools/build/tfs3_writer.py` (tfs2_writer.py untouched; format chosen by magic probe everywhere -- kernel, `seed_disk.py`, `check_layout.py`)


## Data journaling & snapshots

**Needs:** the TFS3 inode layer's remaining items -- snapshots are a property of
the inode layer, not of the block layer under it.

**Items, in full.**

- [ ] Decide the durability contract explicitly: today's write-through is easy to reason about, and data journaling changes what a caller can assume after a write returns


## Encryption at rest

*After multi-user, which brings password hashing -- the key derivation
this needs is the same machinery, and building it twice would be silly.*


## Layer 4 -- Devices and drivers

Each of these is one file behind an existing registry (`display_driver`,
`block_device`) rather than new architecture. They are here because
everything above can be built and tested without them.


## virtio, and a real GPU driver

**Why virtio first, and why the GPU is the prize.** One transport layer
(virtqueues + the PCI capability/config negotiation) unlocks every
virtio device at once, which is a better return than any single
hand-written driver. `virtio-gpu` in particular has a proper cursor
plane and a resource/scanout model -- i.e. a hardware cursor that works
where the VMware SVGA one does, but through an interface that is
actually specified rather than reverse-engineered from a vendor header,
and that real hardware drivers resemble far more closely.

Measured 2026-08-13: `-vga virtio` boots this kernel fine at 1280x720
(GRUB sets a VBE mode and we use it), so the device is available to
develop against today with no bring-up risk.

**The GUI in ring 3's cursor requirement landed here (2026-08-17).** Stage
4a listed "the cursor over TWP" as a requirement and measuring it moved
it out: `DISPLAY_CAP_CURSOR` is declared only by `vmsvga`, which
disables it by default because a hardware cursor over a RELATIVE PS/2
mouse makes the pointer jump -- so the capability is unreachable on
every configuration this OS boots, and a protocol path to reach it
would have been worse than useless. It belongs with the two things that
make it work, both of which are on this list: an absolute pointer
(`virtio-input`) and a specified cursor plane (`virtio-gpu`). Until
then the compositor draws a software sprite, which is what every
reachable configuration already does. See `docs/decisions.md`.

**Items, in full.**

- [ ] **A live bug to fix when the hardware path is reachable**: the software cursor resolves four shapes (`enum wm_cursor_kind` -- arrow, horizontal, vertical, diagonal) and the hardware path uploads ONE sprite and ignores the kind, because `draw_cursor_at()` (`apps/wm/wm_render.c`) returns before `resolve_cursor_kind()` is consulted. So on a hw-cursor adapter a resize edge would show a plain arrow. Unnoticed because nothing reaches that path; reproduce with `tools/lib/vm.py --vga vmware` once `vmsvga.c`'s `g_cursor_enabled` is turned on.

- [ ] virtio transport: PCI capability parsing, virtqueue (descriptor table / avail / used rings), notification + ISR handling. Every item below depends only on this.

- [ ] `virtio-gpu`: resource create/attach, set_scanout, transfer + flush, and the CURSOR queue -- a hardware cursor on a specified interface, replacing the vendor-specific vmsvga path as the preferred one where both exist

- [ ] `virtio-blk`: a block device that isn't ATA -- would exercise the VFS's backend seam (already exercised once by TFS3 -- see docs/decisions.md's probe-selected-backends entry) without writing AHCI first


## other emulated hardware worth claiming

Devices QEMU already presents to this machine that nothing drives yet.
Listed with the honest reason each is or isn't attractive.

**Items, in full.**

- [ ] **e1000 ethernet** (`8086:100e`) -- ALREADY on our PCI bus and visible in `lspci` today, sitting unused. Descriptor rings, no firmware blob, thoroughly documented. The single biggest capability jump available, and the prerequisite for anything networked

- [ ] **Cirrus** -- has a hardware cursor and is the simplest register interface of any of them, but measured at only 640x480 here against 1280x720 for the others. Recorded so the option isn't re-investigated from scratch; the resolution cost rules it out


## NVMe / modern storage

**Items, in full.**

- [x] ~~The 4KB-sector question~~ -- the block layer keeps counting 512-byte sectors and a device carries its logical block size (`block.h`); misaligned transfers are refused, sub-block metadata goes through `blkdev_*_partial()`. GPT, TFS3, FAT32 and swap all run on a 4K-sector disk: `block_4k_test.c` over RAM, `tools/tests/sweep/sector4k_test.py` over a QEMU virtio disk with `logical_block_size=4096`. The decision is "LBAs stay 512-byte units" in `docs/decisions/storage.md`
- [ ] FAT32 on a 4K-sector disk does a read-modify-write per 512 bytes, because its walk is one 512-byte sector at a time. Correct, and fine for an ESP; a FAT32 DATA volume there would want the walk in FAT-sector units
- [ ] A 4K-logical SATA/IDE drive is REFUSED by `ata.c` and `ahci.c` (IDENTIFY word 106). Supporting one is dividing LBAs by 8 in the driver, but QEMU cannot present such a drive (IDE and AHCI insist on 512), so it would ship untested
- [ ] NVMe on real hardware -- the ASUS and the Lenovo both boot from SATA, so `kernel/drivers/nvme.c` has only met QEMU's controller (NVMe 1.4, MSI-X, a volatile write cache, Dataset Management). What QEMU does not model and a real drive will: a CAP.TO that means seconds, an MDTS well under 256 KiB, a controller left enabled by firmware, and an MSI-X table in a BAR above 4 GiB (`pci_msix_enable()` refuses that, and the driver falls back to INTx)
- [ ] NVMe error recovery -- a command that times out DISABLES the controller (CC.EN=0), because that is the one thing that stops a late DMA into a buffer already handed back; every namespace is then gone until reboot. Linux sends ABORT first and resets the controller only if that fails too, then re-creates its queues. Worth building once a real drive is seen to time out


## Networking

**Needs:** nothing for the next item -- the stack, both NIC drivers and `ping` are built.

**Items, in full.**

- [x] ~~NIC driver~~ -- the roadmap said "rtl8139 first", which predated anyone measuring what the emulator offers. QEMU's default `pc` machine has always attached an **e1000 with user-mode networking** when no `-net` option is given, so every guest this project ever booted had an unclaimed NIC on the bus; that made it the card a driver can assume. **virtio-net landed in the same change**, because an interface with one implementer gets shaped around that implementer and the previous four registries here all had to be re-cut for exactly that reason -- see `docs/decisions/drivers.md`.

- [x] ~~Ethernet/ARP/IP stack~~ -- `kernel/net/`, in the kernel rather than a ring-3 service: sockets would otherwise become IPC to a daemon and this OS has no IPC that can carry them (no unix sockets, `PIPE_MAX` is 8 kernel-wide, a pipe carries no credentials). Fragments are reassembled and an over-MTU datagram is split (`ipv4_frag.c`, 2026-09-30); routing is two rules per device. `docs/decisions.md` has the full argument including the case against.

- [x] ~~ICMP echo + a `ping` command~~ -- `/bin/ping` and `/bin/ifconfig`. The proof is `tools/tests/sweep/net_test.py`, whose oracles are both on the HOST: SLIRP answers the echoes and shares no code with the guest, and every frame is dumped to a pcap and decoded with the IPv4 and ICMP checksums recomputed there.

- [x] ~~**UDP**~~ -- ports, the pseudo-header checksum, an ephemeral range for unbound senders, and ICMP port unreachable for a datagram nobody wanted. The checksum is the part worth knowing about: it covers a 12-byte pseudo-header that appears in no packet, so a stack that omits it agrees with itself perfectly and is rejected by everything else -- which is why `tools/tests/sweep/net_test.py` recomputes it on the host rather than trusting a round trip.

- [x] ~~DHCP client~~ -- `/bin/dhcp`, a ring-3 program: DISCOVER/OFFER/REQUEST/ACK, applied through `SYS_NET_CONFIG` (the same call `ifconfig` uses, so it holds no privilege a person does not). It needed two things from the layers below: a socket bound to a DEVICE rather than just a port (Linux's `SO_BINDTODEVICE`, because the client broadcasts before any card has an address), and a broadcast path that works from an unaddressed device with 0.0.0.0 as its source. **The proof is a guest booted on 192.168.76.0/24** -- on QEMU's default network a working client and the hardcoded 10.0.2.15 are indistinguishable.

- [x] ~~DNS resolver~~ -- `userland/libs/net/uresolv.c`, shared by `/bin/host` and `/bin/ping`, with the server read from `/etc/resolv.conf` (Unix's path, this repo's `key=value`). The parser is the interesting half: a DNS name can end in a POINTER to an earlier offset, which lets a reply point a name at itself, so every walk carries a jump budget; and every answer is examined rather than the first, because a CNAME answers with the alias record *and* the address record.

- [x] ~~**A blocking receive**~~ -- the wakeup question is answered by having the driver's ISR wake ONE channel for the whole stack and the woken reader run `net_poll()` itself, so protocol code still never runs in interrupt context. `scheduler_block_current_until()` is the new general primitive (Linux's `schedule_timeout()`), and the deadline lives on the SOCKET because a blocking syscall here is re-run rather than resumed. Four clients lost their poll loops. It also exposed a pre-existing bug worth knowing: `fd_desc_alloc()` did not zero the slot, so `nonblock` survived a close and was inherited by the next program's socket -- see `docs/decisions.md`.

- [x] ~~**TCP**~~ -- client side. `kernel/net/tcp.c`: an active open, an in-order byte stream, retransmission with exponential backoff, and an orderly close. `/bin/wget` is the proof, and `tools/tests/sweep/net_test.py`'s tenth phase fetches from python's own `http.server` on the host -- an implementation that will not complete a handshake this OS gets wrong.

  Three things it deliberately does not do, each recorded where it happens: no listen/accept, no out-of-order reassembly (built later, 2026-09-10), and no RTT estimate. The timers ride the blocking receive, which is what a kernel with no softirq and no kernel threads has available -- and the honest gap is that a connection nobody is reading has nobody to wake it.

  It found one design bug worth recording: a closed socket's connection block outlives the socket, because the peer is still owed a FIN. With nothing to reclaim it, four dead connections held the whole pool until reboot -- the seventh KTEST got `-ENOSPC`. An orphan is now released at CLOSED or after a 2 s linger.

- [x] ~~**A passive open: listen and accept**~~ -- `SYS_LISTEN`/`SYS_ACCEPT` and `/bin/httpd`, which serves this machine's own filesystem to a browser on the host. `accept()` returns a NEW socket, a half-open connection is never offered to it, and a full backlog DROPS the SYN rather than answering with a RST (Linux's default: the client's own retransmission succeeds a moment later). It also closed a real weakness found while writing the tests -- a RST was believed without validating its sequence, which is the blind-reset attack RFC 5961 exists for.

- [x] ~~**A connection per child process**~~ DONE 2026-08-29 -- `/bin/inetd`, and the one concurrency this kernel can express without `fork`. NOT the `dup2`-before-the-spawn this entry predicted: with no fork there is no child-side window to redirect in, so the parent would have to point its OWN fd 0/1 at the connection and put them back, and anything it printed in between would go to the client. `struct spawn_msg` gained `stdin_fd` instead, and both it and `stdout_fd` accept a connected SOCKET -- posix_spawn's file_actions in miniature. A handler is now an ordinary filter (`inetd -p 7 /bin/cat` is an echo server, with no networking code in `cat`), and `/bin/httpd -1` serves one connection on fd 0/1 and exits, which is how an inetd service is written.

- [ ] A DEEPER TFTP `windowsize` (RFC 7440) -- TFTP is lock-step: the sender waits for an ACK, and the blocked server process resumes on the next 10 ms scheduler tick, so throughput is set by round trips rather than by the link. `windowsize` lets N blocks fly before an ACK, which is the one lever that attacks that directly. **THE OPTION IS NEGOTIATED ALREADY, and this entry is what is left**: `tools/dev/remote.py` requests `windowsize=3` and the guest's `tftpd.c` agrees to it (`WINDOW_MAX 3`), so three blocks fly per ACK. What remains is the SIZE of that window -- 3 is what the guest's socket can hold in flight, not what the link could carry, so the lever is only partly pulled. Raising it means buffering more datagrams in `tftpd` and handling a window the sender does not fill (a lost block must roll back to the last ACKed one, not stall).

  **Measured 2026-09-14 on the ASUS**: `flash --force` moved ~57 MiB of 240 files in 210 s -- about 280 KB/s, or ~5 ms a block at blksize 1428. That is already six times better than the 32 ms/block this repo's own comment claimed (that figure was 512-byte blocks from before `blksize` was negotiated, and `tools/dev/remote.py` has been corrected), so the case for this is "a flash is 3.5 minutes and could be well under one", not "a flash is unusable". Worth doing when deploys become frequent enough to notice.

  **`blksize` went to 8192 on 2026-09-30**, once IPv4 fragmented. Measured on the ASUS, 8 MiB from `/tmp` (a ramfs): reads 0.66 s at 8192 against 1.92 s at 1428, steady over five runs each and byte-identical; writes a median 0.85 s against 2.09 s, but BIMODAL -- 6 of 13 runs at 8192 took ~2 s longer, one `tftpd` timeout, while 0 of 5 at 1428 did. Nothing in the stack counted a drop during stalled runs (receive queue, reassembly timeout, UDP checksum and socket queue all instrumented and silent), so the lost datagram goes below IP -- the RTL8153's receive side is the suspect, NOT ESTABLISHED. A whole `flash --force` (613 files, ~75 MB) took 148 s.

- [x] ~~Out-of-order reassembly~~ **BUILT 2026-09-10.** A segment past `rcv_nxt` is copied into `rcv` at `rcv_len + (seq - rcv_nxt)` and its range recorded in `ofo[]`; the hole filling only moves the boundary, so no payload is ever copied twice and there is no second buffer to size. The advertised window IS the free space, so a byte the window admits always has an offset -- that equivalence is the whole design. What still will not fit (a sequence past the window, or a `TCP_OFO_MAX`th disjoint range) is dropped and re-acked as before. A FIN arriving over a hole is parked in `fin_seq` rather than acted on, or a lost segment near the end of a fetch would report end-of-stream in front of the data still coming.

  **Proven on the real path, not the LAN.** Six KTESTs in `kernel/net/net_test.c` (`tcp_frame_at()` gives each segment a payload naming its own stream offset, so a byte delivered in the wrong place is a wrong LETTER, not a wrong length), each with a positive control that reddened the right assertion: dropping held ranges, compacting only `rcv_len` on a read, acting on a FIN early, and absorbing a whole overlapped range instead of the part past `rcv_nxt`. End to end, a 10 MB HTTP fetch from `speedtest.tele2.net` over the passed-through RTL8156 held and reassembled three out-of-order segments and matched the host's SHA-256 exactly. **The LAN could not prove it**: a 16 MB fetch from a server on this machine produced ZERO out-of-order segments and zero window drops over three runs, because that path loses nothing.

  **What did NOT change, and the roadmap line that was wrong.** The item claimed "one loss stalls every large fetch today". Measured 2026-09-10 against the pre-change kernel (`git stash`, rebuild, same file, same adapter): the 16 MB fetch COMPLETED in ~69.6 s, against ~70.7 s after -- no stall, and no measurable difference in bytes received. Whatever wedged on 2026-09-09 did not reproduce, and this change should not be credited with fixing it. What it fixes is the class: a path that reorders no longer costs a round trip per hole.

- [ ] An RTT estimate, and Nagle -- the retransmit timeout is a fixed 200 ms floor with exponential backoff, and every write goes out at once.

- [x] ~~Run `dhcp` at boot~~ -- `data/etc/services.d/dhcp`, a `Restart=no` one-shot on every target. The three open questions all had answers already in the tree: init's `Restart=no` IS systemd's `Type=oneshot` and already released the readiness barrier for a service that has had its run; a boot with no server costs nothing on the common path, because SLIRP answers in under a second and a machine with no card finds no device at all; and the client no longer holds anything up either way, since nothing is ordered after it. What the boot-time run DID change is that an address now arrives a moment after the console prompt does rather than before it -- `tools/tests/sweep/net_test.py` waits for it, and so must anything that pings on a freshly booted guest.

- [x] ~~A link-local address when no server answers~~ -- RFC 3927 in `/bin/dhcp`, over `SYS_NET_ARP_PROBE`. The candidate is MAC-derived so it is stable across reboots, three probes go out a second apart with sender 0.0.0.0, and two announcements follow the claim. The mechanism/policy split is the same one the DHCP client already made: the kernel puts one ARP request on the wire and says whether a reply has been cached, and the counts and spacing stay in ring 3.

- [ ] Defend a link-local address -- RFC 3927 asks a host to keep watching for a conflicting ARP after it has taken an address, and either defend it once or give it up. Nothing watches: `arp_input()` learns from a conflicting frame without noticing that it conflicts, and there is no channel to tell ring 3 on. The honest scope is a kernel-side conflict counter plus something for a client to read it with, which is the same missing machinery an ICMP error queue needs.

- [ ] Renew the lease -- `/bin/dhcp` asks once and exits. A lease that expires under a long-running machine leaves it using an address the server has since given away. Renewal at T1 needs a daemon, and a daemon needs a reason to exist beyond one timer.

- [ ] An ICMP error reaching the socket that caused it -- reports are SENT (`icmp_send_error`), and one that arrives is dropped, because a socket has nowhere to put an asynchronous failure. An error queue is the same missing machinery the blocking receive needs, so the two arrive together or not at all.

- [ ] Path MTU Discovery -- RFC 1191: set DF, treat ICMP "fragmentation needed" as the next hop's MTU, cache it per destination, and size TCP's MSS and UDP's fragments from it. NOT built on purpose with fragmentation (2026-09-30), because DF without it is a black hole on any smaller link; `docs/decisions/kernel-network.md`, "IPv4 fragments are reassembled in a bitmap". Needs the ICMP error path above first: an arriving Frag Needed is dropped today.

- [ ] Download over a USB NIC -- **measured 2026-09-30** with `speedtest` (4 streams, RETN Helsinki, 7.5 ms): the ASUS over its RTL8153 downloads 199-233 Mbit/s and uploads 50, where Linux on the dev host, same line, same server, 4 `curl` streams, gets ~810 down and ~53 up. Upload is the LINE's; download is this machine's. What is known: raising `NET_RX_QUEUE` from 64 to 256 took it from 161 to ~230 and the queue's drops from 1753 to 43 a test, so the software receive queue was one limit and is no longer the main one. What is NOT established: which of the remaining suspects is -- the RTL8153's receive buffers were one (4 KiB, one frame each; receive aggregation in 48 KiB took a LAN `wget` from ~30.6 to ~38.4 MB/s on 2026-10-15), then the wake-to-run latency of the reader (a blocked process resumes at the next tick), or per-segment CPU in `tcp_input()` on one core. Measure before choosing: `ifconfig`'s drop counter after a run, and the same test with `-n 1` and `-n 6`.

  **Narrowed the same day: it is the USB adapter's path, not the stack.** The maintainer measured 907 Mbit/s down in QEMU under KVM with virtio-net, and the Lenovo's ONBOARD r8169 (booted without the kernel debugger via `reboot --entry`) did 660-667 Mbit/s with 0 drops, same server, where USB adapters stay near 230. What remains is the RTL8153/RTL8156 receive side in `rtl_usb.c`, or the xHCI completions feeding it.

- [ ] `/etc/hosts`, and a resolver cache -- every lookup goes to the wire, every time. Honest at this scale, and the first thing to revisit if anything ever resolves in a loop.

- [ ] `/bin/netctl`: one tool for the network -- there is no way to ASK `netd` for anything. It has no signal handler, no reload and no per-card lever, so the only way to make it re-lease is `service restart netd`, which re-leases every card; and the one hand tool that exists, `/bin/dhcp`, cannot be a service beside it because only one program may hold the client port (a stale `dhcp` descriptor on both laptops raced it and logged `bind: device or resource busy` on the boot it lost). Naming rules are a file `netd` reads at start and nothing can edit live.

  **`ifconfig` folds into it**, which is the part with a precedent worth copying: Linux replaced `ifconfig` with `ip` because a tool that predates the thing it configures accretes flags rather than structure, and systemd added `networkctl` for the daemon's own state and control -- `netctl` is the second of those, and takes the first's job because this system is small enough not to want both. (The name collides with Arch's retired profile manager, which is unrelated and gone; `networkctl` is the shape being copied.) Note the standing rule that a command with a READ half and a WRITE half moves as one piece or not at all: `ifconfig` both shows addresses and sets them, so it cannot be half-migrated, and its `docs/commands/` page has to go the same day the binary does.

  **SETTLED 2026-10-03: a channel.** netd serves `net/unetctl.h` over uchan (init's `service` shape) and answers "accepted" at once, because one DHCP exchange can block 4-12 s; the kernel gained an admin-down flag for `down`/`up` (`NET_IFC_DOWN`, Linux's IFF_UP). Naming rules are still the file.

  The honest question to settle first was whether `netd` gains a control channel or `netctl` writes config and restarts it. A channel means a socket or a doorbell file plus a protocol; a restart is free and loses every lease. Neither is obviously right at this size, and the answer decides how much of this is a tool at all.

- [ ] An `arp` command -- `arp_cache_at()` exists for the KTESTs and nothing exposes it to ring 3, so a resolution failure is diagnosable only by inference from `ifconfig`'s counters.

- [ ] A routing table -- today `ipv4_route()` is "an address in a device's own subnet goes to it, anything else to that device's gateway". Multi-homing works (`tools/tests/sweep/net_test.py` proves traffic follows the subnet), but a second route to the same subnet, or a metric, has nowhere to live.

- [x] ~~Ring-3-readable millisecond-ish clock~~ -- `SYS_MONOTONIC_NS` (nanoseconds since boot, monotonic) answers this; when this was written the only ring-3 time source was `SYS_GETTIME`, wall-clock and second-resolution. Monotonic time is an INTERFACE and wall clock is not one of its implementations -- see CLAUDE.md.

- [x] ~~Sleep/delay primitive (timeouts, retransmission)~~ -- `SYS_SLEEP` landed 2026-08-18 with init, which had nothing to block on. It was a general kernel gap rather than a networking one, and one caller has NOT been converted: the PC speaker's `beep` still busy-waits on the shared tick counter (`kernel/drivers/speaker.c`), which is a papercut and not a blocker for anything here.


## Sound

**A system-wide sound daemon.** The kernel hands out one exclusive PCM
stream and never mixes, so today exactly one program is audible at a
time -- the Audio Player, or Minesweeper, or `aplay`, and the second one
to ask gets -EBUSY and plays silently. `userland/libs/media/usnd_sink.h` is the
seam a daemon arrives through: a second row in that table, tried before
the device, with the device as the fallback. No app changes, which is
the move `libasound` made when PulseAudio appeared.

**Needs:** connect-by-name IPC (see Runtime + interop). Pipes here are
INHERITED, not connected, so a client the daemon did not spawn has no
way to reach it -- that rendezvous is the missing primitive, and
`PIPE_MAX` being 8 kernel-wide is a number to raise beside it.

**It does NOT need shared memory.** 48 kHz stereo s16 is 192 KB/s; at
2 KiB chunks that is ~94 messages a second per client, comfortably
inside `SYS_WRITE_MAX`, and two copies plus a scheduling hop are
nothing against a 341 ms ring. A shared-memory ring per client is what
PipeWire needs for a 2 ms target, and SaunaOS has no such target.

**Doom's sound was NOT what this file used to say it would be.** The
item read "with Doom doing its own effect mixing in userspace", which
was written before `usnd` existed and describes PrBoom+'s shape. What
landed instead maps Doom's eight channels onto `usnd` voices with a
stereo gain each -- which is what Chocolate Doom actually does, via
SDL_mixer channels and `Mix_SetPanning`, and which needed no second
mixer. The policy was never the backend's anyway: `s_sound.c` does the
attenuation and the channel stealing and hands `I_StartSound` a volume
and a separation.

**A second codec.** `usnd.c`'s table is one row today. MP3 or Vorbis is
a `.c` file and a row: the codec reports its file's native rate and
hands out s16 frames in it, and the library's conversion stage -- which
already resamples 8, 22.05 and 44.1 kHz material -- does the rest. What
a new codec must NOT do is resample; that is the split the table exists
to keep.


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


## Multi-user & file permissions

*Wants the TFS3 inode layer's inode layer first -- per-file owner/mode bits
belong on an inode, not on a path-keyed record.*

- [ ] **`service start`/`stop` and Task Manager's Services page reach init
  as any account -- gate them through privd.** Found building stage B
  (2026-11-24): init's control channel (`base/uinitctl.h`) answers START
  and STOP from whoever connects, so `user` -- and a telnet shell -- can
  stop `netd`. systemd asks polkit for `manage-units`. The shape here: init
  refuses both from euid != 0 (`-EPERM`), `sudo service stop netd` works,
  and Task Manager's Services page asks privd for a new `service` action.
  Shutting down stays the seat's.

- [ ] **A memory limit for the other parsers of untrusted input.** The
  Web Browser's engine takes `RLIMIT_DATA` from the app's `--memory`
  before its sandbox (`utils/webcontent/webcontent.c`); `/bin/fontd` and `/bin/thumb`
  parse hostile files too and take none, and a service has no way to be
  given one. systemd's `MemoryMax=` is a cgroup; here the line in
  `services.d` would be `setrlimit()` in the child before its exec,
  which init can do because it spawns it.


## Layer 6 -- Userland runtime

What a ring-3 program can assume exists. Every item above the GUI layer
that wants an allocator, a FILE, or a shared library is waiting on this
one.


## Runtime + interop

**Items, in full.**

- [ ] **A real C library.** **The staged plan is `docs/design/libc-design.md`** -- read it before starting any of this, because the gap was being re-derived from scratch every time and got wrong in the same two directions (under-counting stdio, over-counting floating point). The target is DECIDED there: our own POSIX-shaped libc, compiled against, with "a third-party C program builds and runs" as the bar. Already done and not to be re-planned: crt0 (`userland/libs/rt/crt0.asm`), the typed syscall layer (`userland/libs/rt/sys.h` -- a libc sits ON this, not instead of it), `malloc`/`free` (`kernel/lib/heap_core.c` compiled twice; `realloc` absent, and `free()` cannot return memory until `mmap` exists), `string.h`/`mem*`, `snprintf` (kfmt's formatter), **`errno`** (`abi/errno.h` + `sys_errno()` + `sys_strerror()`), and **ring-3 floating point** including context-switch save/restore. What remains, in dependency order: three syscalls (`lseek`, `fstat` on an fd, `O_APPEND`); an include root so `<stdio.h>` resolves; buffered `stdio` (the whole project -- unbuffered `printf` is one syscall per call, which is worse than the `put()`-shaped code it replaces); `strtol`/`qsort`/`realloc`/`ctype`/`assert`/`setjmp`/`dirent` and the `atexit`/`exit` split (ONE line in `crt0.asm`); `%f` via a conversion hook in kfmt rather than a second formatter; `time_t` and the calendar math; and an environment, which `SYS_SPAWN` has nowhere to put today.


## Dynamic linking / shared libraries

**Needs:** Runtime + interop (an allocator and a real ELF runtime) and
Demand paging & shared memory (mapping a library into an existing address space).


## UTF-8 migration

**Items, in full.**

- [ ] Audit every `char`-sized assumption first -- this codebase has been bitten by exactly that before (see `docs/decisions.md` on the signed-char gates), and the audit is the milestone's real work


## A scripting language

**Needs:** Runtime + interop -- a scripting language with no allocator is an
exercise in avoiding one.


## POSIX compatibility

**Needs:** `fork()`/`exec()`-style process model, 10 and 24. POSIX is mostly a promise about
those three.

Mostly a *capstone* over Fuzzing & property-based testing-16 rather than new ground -- see
its Details entry for what each of those already covers and what's left
that nothing else owns.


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


## The GUI in ring 3

Run the desktop the way a real OS does: apps as ring-3 processes talking
a windowing protocol, not kernel-space C compiled into `kernel.bin`.
Chosen shape is **"kernel compositor, userspace-server-ready protocol"**
-- see the Details entry for the three options weighed and why this one.

**The apps half is done. The WM itself is not, and
`docs/design/wm-ring3-design.md` is the staged plan for finishing it** --
written 2026-08-16, five stages, each shipping on its own. Read it
before starting any item below; it costs the four kernel capabilities
that are actually missing and records what already exists (more than
this list implies -- a ring-3 process can already map the framebuffer,
and `vmm_map_user_page()` already takes an explicit address space).

**The consequence that is easy to miss:** all 20 GUI test tools drive
the WM through `apps/wm/wm_debug.c`'s `gui` commands, over the KERNEL's
serial console. A ring-3 WM cannot answer those, so the 280 checks that
are the only proof the desktop works have to move with it. The design
doc makes that its own stage, deliberately before the WM moves.
**Stage 3 did it (2026-08-16):** those commands now travel as TWP
messages over `struct win_transport`, and the whole suite passes with no
tool edited -- so the tooling has already crossed the boundary the WM
still has to.

**Stage 4's requirements are written (2026-08-17)** -- R1-R9 in the
design doc, measured from `apps/wm/`'s own call surface rather than
estimated, plus a 4a-4d sub-staging sketch and two forks settled in
`docs/decisions.md` (the WM owns the back buffer; the kernel restores
the text console when the WM dies). **There is a second easy-to-miss
consequence, and it is R5:** `debug_console_poll()` -- the drain for
that same serial wire -- is called from `wm_run()`'s loop, so while the
desktop is up the WM is what keeps the kernel's console answering at
all. Move it to ring 3 without giving ring 0 its own drain point and
every one of the 280 checks stops arriving.

**Stage 4a has started (2026-08-17): R4 and R5 are built.**
`SYS_FS_GENERATION` gives ring 3 the filesystem's change counter
(`userland/tests/fsgen_test.c`, 8 checks), and `scheduler_idle()`
(`api/scheduler.h`) makes the kernel the owner of its own idle work, so
the WM leaving ring 3 deletes a call rather than the console. Unifying
the four hand-rolled idle loops also fixed a live bug: the poll is not
re-entrant, and `dbg_dispatch()`'s `arg` points into `line_buf`, so a
serial command typed during a long `sh` overwrote the running one's
arguments.

**R1 landed the same day, so 4a is complete except R3.** The registered
compositor can be granted a writable, write-combining mapping of the
real framebuffer (`WIN_REQ_FB_MAP`) and publish a damage rect
(`WIN_REQ_FB_PRESENT`), owned by `kernel/proc/win_surface.c` and
revoked wherever the compositor role is cleared. R3 (the hardware
cursor and mouse bounds over TWP) is deliberately deferred to 4b: the
ring-0 WM calls `gfx_hw_cursor_*` directly and cannot exercise a
protocol cursor request, so building it now would add a path whose only
caller is a test.

      **This is now the ONLY thing between here and a 4K desktop**
      (2026-08-18). The address space was sized for one in the same
      change that made the heap lazy: `WIN_BUFFER_STRIDE` is 64 MiB, so
      a 3840x2160x4 buffer (31.6 MiB) has a slot, and the compositor
      region and framebuffer moved up to clear it. What is left is this
      item plus raising `WIN_CLIENT_MAX_W/H` -- and raising the caps
      FIRST would be worse than not raising them, since it turns a hard
      limit into an intermittent silent refusal: 31.6 MiB is 8192
      contiguous frames.

**Items, in full.**

- [x] ~~The kernel context is a scheduler participant, so `wm_run()` keeps drawing while a ring-3 process runs~~ -- done, see the commit that added it. Step zero: nothing else here works until this does.

- [x] ~~A blocking wait, so a GUI client doesn't spin-poll its whole timeslice~~ -- done, see the commit that added it. Blocking syscalls DESCHEDULE rather than wait in place; the naive version hangs after one event and the reason is now in `docs/decisions.md`.

- [x] ~~An event message format, and delivery to a ring-3 process~~ -- done: `abi/win_proto.h`'s `struct win_event` plus per-process queues and `SYS_POLL_EVENT`/`SYS_WAIT_EVENT`.

- [x] ~~Event SOURCES: route real keyboard and mouse input to the client that owns the focused window~~ -- done. The WM decides WHO an event belongs to (focus, hit-testing, z-order, all unchanged); the protocol decides what it says.

- [x] ~~Client windows in the WM's own window list, with real chrome, focus, z-order and a taskbar button~~ -- done, see the git history. `SYS_WIN_REQUEST` carries typed messages; `win_server.c` owns the memory half and `wm_client.c` the presentation half.

- [x] ~~**An app model for clients (`uapp`)**~~ -- done, stages 0 through 4; see `docs/design/uapp-design.md` for the design and what each stage actually landed, and the git history. The toolkit is **Toykit** (`userland/libs/ui/`), the protocol **TWP** and the server **TWS**. A ring-3 GUI app is now one `.c` file in `userland/apps/` with no Makefile edit: a `struct uapp_desc` and callbacks, all of them optional with a library default. Window behaviour became a property of the WINDOW rather than of a kernel-side `struct gui_app`, which is what unblocked `WIN_EV_RESIZE` -- defined since the protocol was written and never sent until stage 3. All six ring-3 GUI apps run on it and all are resizable, none containing any resize code. The acceptance test held: stage 3 changed zero lines in the clients that didn't opt in.

- [x] ~~**Growable client buffers.** `win_server.c` allocates a window's pixels with `pmm_alloc_contiguous()` and maps the whole thing up front, so a window's size is capped twice over -- by `WIN_CLIENT_MAX_W/H` and by `WIN_BUFFER_STRIDE`, the per-window slot in the client's address space. `WIN_BUFFER_STRIDE` is 64 MiB, enough for a 4K window; `WIN_CLIENT_MAX_W/H` was raised to 1920x1080 alongside the `bochs` modesetting driver, which is enough for a full-screen client at every mode below 4K and makes the WM's own screen-bounds clamp the effective limit instead. **THE CONTIGUITY HALF IS DONE (2026-09-08)** -- a window's frames are a nameless shm object and every mapping on both sides was already page-granular. This entry used to say that dropping contiguity "needs a way to map scattered frames into a contiguous KERNEL virtual range", and that was wrong: the only thing wanting a linear kernel pointer was `win_server_ops`'s `window_created(..., uint32_t *buf, ...)`, the ring-0 presentation layer that nothing has registered since the WM became a process. The argument survives it -- 2025 contiguous frames was a lot to ask a fragmented allocator for, and the refusal was silent and indistinguishable from a client declining. What is still owed is the rest: the buffer is mapped UP FRONT rather than on demand, and `WIN_BUFFER_STRIDE`'s 64 MiB per-window slot still caps a window below 4K. Related to Demand paging & shared memory's demand paging, and the natural time to do that half is alongside it.~~ DONE 2026-09-08: a buffer is a nameless-then-named shm object the CLIENT creates (stages 5a/5b), nothing is contiguous, and the per-window address stride is gone with the carved regions. What is left of the cap is `WIN_CLIENT_MAX_W/H`, now checked by `uapp_resize()` where the allocation is.

- [x] ~~Multiple windows per process: the protocol already carries window ids and `win_server.c` already tracks WIN_CLIENT_MAX per client, but `userland/tests/winclient.c` only ever opens one, so the path is untested with more.~~ DONE 2026-09-09: the popup surface is the second window of a process (`WIN_REQ_POPUP`), `uapp` keeps a table of `WIN_CLIENT_MAX` (8) surfaces indexed by slot, and `popup_test.py` opens two at once. The compositor never enforced the constant; it grows its list on demand.

- [x] ~~Move the transport from one-message-per-syscall to a shared-memory ring the client maps once. The message formats are already designed for it (no pointers, fixed layout) -- this is the step that makes the syscall count stop scaling with event rate.~~ DONE 2026-09-09 (stage 6b, `base/uwmchan.h`): every client REQUEST rides a per-client shm ring; EVENTS still come through the kernel's queue because input is the kernel's (`docs/design/winserver-ring3-design.md`, Out of scope).

- [x] ~~Force-close an unresponsive client~~ -- done. Not a timeout but a PING: `WIN_EV_PING`/`WIN_REQ_PONG` (xdg_shell's shape), answered inside Toykit's loop so no app contains ping code and an app stuck in its own callback correctly fails to answer. That distinction is the substance -- a client that REFUSES to close and one that is WEDGED are the same observation to a timer. Force Quit kills the PROCESS (`scheduler_kill()`), since dropping the window alone leaves a process drawing into an unmapped buffer. Covered by `tools/tests/gui/forcequit_test.py` (15 checks), which tests `winclient` (declines, keeps answering) against `hangclient` (stops pumping).

- [x] ~~Client-side window resize~~ -- done, as a configure/ack handshake rather than a size the server imposes: `WIN_EV_RESIZE` proposes, the client reallocates and acks. Landed in uapp stage 3 and touched ZERO lines in the clients that had not opted in, which was the acceptance test. Covered by `tools/tests/gui/uapp_test.py`.

- [x] ~~**Empty ring 0 of applications first**~~ -- done 2026-08-16 (design doc's stage 0). Notepad, Calculator and Terminal DELETED from the kernel now that the ring-3 versions ship and launch from the Start menu; About and UI Demo ported to `userland/apps/`; the checkbox, dropdown, listbox and text view deleted from `apps/ui/`. The design doc's claim that `apps/ui/` ends with no callers was WRONG and is corrected there: seven files in `apps/wm/` include it, so the rest of it retires with the WM in stage 4. **Task Manager and Control Panel deliberately did NOT move**: each needs a syscall ring 3 does not have (a process list, and `etc_config`), and stage 0 is defined as the stage that adds no kernel capability -- so they move in stage 4 with the syscalls they need, not before. Proven by `gui_regress.py` 13/13 with `uidemo_test.py`'s 28 checks now driving the RING-3 widgets.

- [ ] **Restore the About window's storage line.** The kernel-side About printed the filesystem backend and whether it persists (`fs_backend_name()`/`fs_is_persistent()`). This entry used to say the ring-3 port CANNOT, for want of a syscall; that stopped being true on 2026-08-20, when `QUERY_FSINFO` was added so `df` could stop being a builtin, and `sys_query_record(QUERY_FSINFO, 0, ...)` is all it needs. What is actually left is a LAYOUT change: the window's size callback derives from the widest line, so a new line means widening the window and re-checking that callback -- worth doing deliberately rather than as a side effect. `about.c`'s own top comment says the same. `df` reports both facts meanwhile.

- [ ] **Kernel command-line switches for the protections, not just `nokaslr`.** `multiboot_cmdline()` exists and kernel ASLR is its only user; `nowx`, `nonx`, `nosmap`/`nosmep` and a heap-debug switch would join it. The argument is not convenience, it is TESTING: proving a W^X or SMAP KTEST can go red currently means editing the kernel and rebuilding (see CLAUDE.md's positive-control note, and the session that read 132/132 green off a stale ISO), and a boot flag turns that into a launch argument the suite can run both ways. Two rules it has to follow, or it makes things worse: a disabled protection must be reported loudly (`dmesg` and `about`, as `nokaslr` already does with its note), and the affected KTESTs must SKIP with a reason rather than fail -- otherwise booting with `nowx` reddens six checks and the next session "fixes" the tests. Asked for 2026-08-16.

- [x] ~~**A Live-CD boot: run from the ISO with no disk.**~~ -- done 2026-08-16, all three stages in one pass. The ISO carries a TFS3 image as a GRUB module, a block-device layer sits between the filesystems and the disk, and a RAM device mounts the module. Two GRUB entries: the default prefers a disk and falls back to the image, `SaunaOS (live)` forces the image. Proven by `tools/tests/sweep/live_boot_test.py`, which boots with NO -drive and asserts a shipped binary runs -- "it booted" proves nothing here, since the kernel degrades to an empty RAM filesystem and still reaches a shell. The ASLR blocker was real and is fixed. Costs: the ISO is ~162 MiB because TFS3's minimum volume is one 128 MiB block group. See docs/design/live-cd-design.md's "What actually shipped".

- [ ] **Let TFS3 blocks-per-group vary for small volumes.** `bpg` is already a superblock field; both the kernel (`T3_BPG`) and `tfs3_writer.py` range-check it to exactly 32768, so the smallest TFS3 volume is 128 MiB. That is what makes the live image -- and therefore the ISO -- an order of magnitude bigger than the data in it. Touches a tested filesystem's geometry validation, so it wants its own pass with `fs_switch_test.py` and `tfs3_v1_test.py`.
- [x] **toywm's fixed tables of user data, grown on demand.** DONE 2026-10-23. The convention is `docs/conventions/INDEX.md`'s "Size it to the data". The desktop-entry registry was converted 2026-10-19; then the desktop's per-icon tables (grown together by `items_reserve()`, its folder listed by `ulistdir()`), the interned program identities (`wm_client.c`), and Close all's batch with the card that names what stayed (`close_batch.c`, `crash_notice.c`) -- and with them the rubber band's selection bitset (`base/rubberband.c`, shared with the File Manager) and the Leave page's batch. The desktop's Delete and thumbnail runs go through `base/uargbatch.h`, since a selection's paths outgrow one spawn's argv.

- [x] **Fixed tables grown on demand: ttys/ptys, shm, modules, config files, tosh's jobs, seven apps' lists, three finds.** DONE 2026-10-23, under "Size it to the data" (`docs/conventions/INDEX.md`). Kernel: the tty and pty tables (`TTY_MAX` 9 and `PTY_MAX` 8, kernel-wide, so the eighth Terminal tab on the machine got no shell), shm's objects and mappings (288 and 640, where every window buffer is one object and two mappings) and the module table (8) are `kslots` now; the config-file registry (24, most of them taken by the kernel's own) and its descriptor scan (16) grow, keeping a grown table's old array as kslots does. Ring 3: the Terminal's tabs (8) and tosh's jobs (8); Image Viewer (64), Video (200), the Audio Player (128) and Crash Reports (64) list a whole folder; Help sizes its pages (256), categories (32) and folders (16) to the manual; the WM's `wm_fs` asks `sys_stat()` instead of finding a path in its parent's first 64 entries; Notepad's Find (2048 marks), the Terminal's find (512 hits) and the File Manager's search (one `SYS_LISTDIR` batch) and folder tree (96 rows, 24 open folders) grow. `tools/tests/sweep/many_files_test.py` fills each past its old cap; the KTESTs for the kernel tables sit with their code.

- [x] **The fixed tables still left.** DONE 2026-10-28, under "Size it to the data". Grown now (`base/ugrow.h` unless said): Notepad's documents and its session file; soundd's clients and its namespace snapshot (the roster stays at the ABI's `SND_ROSTER_MAX` and logs past it); the tray's items; the taskbar's buttons, the windows behind its overflow button, Close all's list and the glide cache; a context menu's rows, sized before any submenu pointer is handed out; init's services, start order, edge matrix and status file, with `service` and Task Manager reading that file at its size; ld.so's objects, in blocks that never move because a `dlopen()` handle is a pointer into them; Log Viewer's sources (its 4000 LINES stay, a retention window over a ring, and the dropped count is logged); webnet's and the browser's downloads; the File Manager's operations and the undo journal's steps (`JOB_MAX`, `UFU_STEPS`); w16's queue, timers, resources and GDI objects (blocks bounded by the 16-bit handle space); Task Manager's desktop entries, bulk rename, update channels, the Terminal's shells and schemes, Character Map's families, the disk scan's disks and RAM volumes, smbfsd's shares, the `.ora` reader's layers, the browser's http hosts and sign-ins. Mirrored rather than chosen: the keyboard layout list (the setting value bounds it; the kernel's count of 8 is gone), fontd's face name (a setting value), a crash report's file name (a listing's 64), a disk's partitions (the kernel's `PART_MAX_ENTRIES`). Kernel, kept and now said: a config descriptor's `Path=` past `CONFIG_PATH_MAX` is logged. Tests past each old cap: `notepad_client_test.py` (17 tabs), `init_test.py` (70 services), `dyn_test` (30 objects), `ufileundo_test` (70 steps), `ora_hostcheck.py` (70 layers). Bounds that are NOT caps and stay: hardware (AHCI drives, NVMe namespaces, USB slots), rings (the crash, connection and remote logs), evicting caches (ARP, fragments, thumbnails; icons until 2026-12-08, when the cache grew), and the IRQ handler table, which interrupt context reads.

- [ ] **The ring-3 tables kept for now.** Each is reported when hit, and each needs more than a grown array. GRUB's entries (`UBOOTMENU_MAX` 16) and Boot Manager's rows and problems: `struct ubootcfg` is a VALUE type -- its text, line table and entries are copied whole (`g_cfg = g_disk`, `bootcfg`'s scratch) -- so growing the entries alone would alias them; it wants an owned type with a copy function, and its text and line limits with it. It reports "more than 16 entries -- the rest cannot be chosen here". Places and pins (`UPINS_MAX` 24, `UPINS_DEV_MAX` 32, `UUI_PLACES_MAX` 48): one change across `base/upins.c`, the `uui_places` widget's own row array and three File Manager files; a full list answers `-ENOSPC`. Paint's layers (`PAINT_LAYERS_MAX` 32): every undo step holds two stacks BY VALUE, so a grown stack needs shared, counted ones; Paint says "A picture holds at most 32 layers", and an `.ora` with more is refused by name. Remote desktop's trusted viewers (`UREMOTE_TRUSTED_MAX` 16): the list is one config value and `struct uremote_conf` is copied by value; a full list refuses the add.

- [x] ~~**Paths sized to fit in Notepad, Paint, Image Viewer, Music Player and Video Player -- fixed tables round 4, A2.** Track A (2026-11-26) made the shell, `ls`, `base/upath.h`, the desktop, Task Manager and the File Manager with its widgets size every path to fit (`upath_join()`, `getcwd(NULL, 0)`). These five keep a 256-byte path of their own (`notepad.c` "path too long for this editor", Paint's, `imgview`'s, `player`'s and `video`'s open/save buffers -- about 45 sites): a file deeper than that is REFUSED, never cut, so it is loud rather than wrong. Same shape as A: heap strings, the recent-files and playlist entries included.~~ DONE 2026-11-27: every path in the five is a heap string (`upath_join()`, `upath_dirname()`, `upath_set()`), Notepad's Recent list and session lines and the Video Player's seek-preview request included, and "path too long for this editor" is gone. What stays sized is a NAME, at the listing's `ULIST_NAME_MAX` -- which the Music and Video Players' rows had at 64, so a file with a longer name was listed and then could not be opened. `deeppath_gui_test` opens a 350-byte path in each and saves back from Notepad and Paint.

- [x] ~~**App lists that stop without saying so -- fixed tables round 4, B.** Found by the 2026-11-26 sweep (memory: fixed-tables-round-4). A rename box is a `uui_textbox` of `UUI_TEXTBOX_MAX` 128 (`uui_fileview.c`, `desktop.c`, `fm_modal.c`, the file dialog): a longer name is CUT and Enter renames to the cut name. The browser's sidebar shows the first `NS_MARKS_MAX` 256 bookmarks/history (`ns_marks.h`). The Recycle Bin: `utrash.c`'s `LIMIT_ITEMS` 512 fills BEFORE sorting, so the wrong items expire and `trash restore` says "not found"; `trash.c` lists 256, Settings' `set_trash.c` 8 bins; and an item's `bin`/`orig` are `UTRASH_PATH` 256, so a deeper file cannot be binned at all (`trash: ...: path too long`, found by `deeppath_gui_test`). The taskbar's group popup stops at `TB_GROUP_ROWS` 12 with no "and N more" (`wm_taskbar.c`). Settings' `MAX_CHOICES` 128 and First-boot setup's `CHOICES_MAX` 96 (`usetting_choices()` stops silently). Remote sessions 8 (`remote_log.c`, `remote_popup.c` `LIVE_MAX`, `set_remote.c` `SESS_MAX`); the volume flyout's 6 outputs; `WIN_CLIENT_MAX` 8 dialogs and popups per process (`uapp_surface.c`, `uapp_window.c`); init's `SVC_EXEC_MAX`/`SVC_ARGS_MAX` 64 (`Args=` cut silently); privd's `pw_dir` 256 (`accounts.c`). Also: `base/uappentry.h`'s `exec[96]` (an `Exec=` past it is cut) and `uconf.c`'s 200-byte line, which cuts a desktop icon's position key past ~190 bytes. Left by track A at boundaries these own (2026-11-26): `UPINS_PATH` 256 (pins, Quick access), `URECENT_PATH` 256, `base/uarchive`'s `out[512]` extract target and utar's buffers, `struct uopen_decision`'s `exec[256]`, and `URENAME_NAME` 64 (rename-many).~~ DONE 2026-11-26 (9c9952bc2 the bin, rename boxes, pins, recents, archives; d7d9b4425 entries, uopen, init, choices, sessions, browser, windows per process; 658d1837f menus scroll, the taskbar lists every window). Left as they are: `UPINS_MAX` 24 (it answers -ENOSPC, and `uui_places`' 48 rows hold the pins and the mounts), `URECENT_MAX` 100 (a policy: the oldest go), a display copy of a Name= past 255 bytes in Task Manager. The kernel's own 8 remote sessions and ramfs's 47-byte names went to C. The "200-byte line" in `uconf.c` was wrong: those two buffers are log lines, and a 245-byte key round-trips (`listcaps_test`).

- [x] ~~**IPC and kernel caps -- fixed tables round 4, C.** Found by round B (2026-11-26): `REMOTE_SESSIONS_MAX` 8 (`kernel/lib/remote_log.c`) -- ring 3 lists every session now, the kernel keeps 8; and `RAMFS_NAME_MAX` 48 (`kernel/fs/ramfs.c`), so a name in `/tmp` stops at 47 bytes where a disk takes 255 (a test fixture with a long name goes on the disk). A uchan server's `ring[64]` (`uchan.h`, "sized to the process table", which grows now) and `UBULK_PEERS` 64 (`ubulk.h`): the 65th client of toywm, privd, netd or init is never served and nothing logs it. `TCP_BACKLOG` 2 (`kernel/include/kernel/net.h`), not taken from `listen()`. `SOCK_QUEUE` 4 datagrams (`kernel/net/socket.c`; bytes are already bounded by `SOCK_RCVBUF`). `UNVEIL_MAX` 16 (`abi/sandbox_abi.h`): past it `media/uthumb.c` falls back to `unveil("/", "r")`, WIDENING the sandbox, though the entries are already kmalloc'd. `MOUNT_POINT_MAX` 64 (`abi/mount_abi.h`, a stale FS_PATH_MAX comment; `mount_syscalls.c` cuts silently). Tab completion's 48 candidates and 64-byte names and folder (`api/completion.h`, shared with tosh). `setting.c`'s `CHOICE_FILE_MAX` 8192. The tty's `TTY_CANON_MAX` 256 (`kernel/tty/tty_internal.h`): a canonical line longer than that is DROPPED whole -- Linux's is 4096 -- found by `deeppath_test`, whose long command line was lost when typed before tosh's editor had the terminal back. And `QUERY_PROCPATH_MAX` 252 (`abi/query_abi.h`): a process spawned from a deeper path reports "" to Task Manager and `uself`. And `KPATH_MAX_DEPTH` 64 (`api/kpath.h`): `k_path_resolve()`, which every path syscall goes through, refuses a path more than 64 folders deep, so nothing can open one however short its bytes (found by the track A review; `upath_resolve()` shares it). DONE 2026-11-27: `k_path_resolve()` normalizes in place with no segment stack, so depth is bounded by bytes alone (`KPATH_MAX_DEPTH` gone); the tty's canonical line is 4096 (N_TTY's); a ramfs name is kmalloc'd to fit up to `FS_NAME_MAX`, charged to the mount's budget; `setting.c` reads a choice file into a buffer sized to it; the kernel's remote sessions are a `kslots` table; a datagram socket's queue is a list bounded by `SOCK_RCVBUF` bytes alone (header charged, as Linux's truesize); `listen()`'s backlog reaches the listener, clamped to [1, 128] (SOMAXCONN); the unveil list grows (`SYS_UNVEIL` is -ENOMEM, never -E2BIG) and `uthumb_sandbox()` names every folder, its `unveil("/")` fallback removed; `struct mount_request`'s `point` is a string pointer copied in by the kernel, refused past `FS_PATH_MAX` (-ENAMETOOLONG), never cut; a uchan server's rings and a ubulk server's peers are `UGROW()` arrays (chan_test: 70 clients); completion's candidates are allocated through the env's heap hooks (`alloc`/`release`), so names, folders and the count have no bound of their own. Kept: `QUERY_PROCPATH_MAX` 252 -- an ABI bound set by the 256-byte query record, and the query layer's only longer shape is a list of slices (`QUERY_USBDESC`), not cheap to retrofit onto a per-process lookup; `FS_CHECK_POINT_MAX` 64 in `struct fs_check_result` (an answer field, left empty rather than cut, `fsck` then names the path asked); tftpd's `WINDOW_MAX` 3 (the measured value; a receiver now holds `SOCK_RCVBUF` bytes and four reassemblies, and raising it wants the measurement again). Found and not fixed: `struct query_fsinfo`'s `point[64]` (the same record bound), which `df`, `mount` and the drive code read, so a mount deeper than 63 bytes is listed cut.

- [x] ~~**The clipboard past one 64 KiB page, data handed over as Wayland does -- fixed tables round 4, D.** `uclip_page.h`'s `CLIP_BYTES` 64 KiB and `CLIP_MAX` 64 files live in one fixed shm page; the desktop ignores `uclip_add()`'s answer (`desktop.c`'s `add_selection()` copies 64 and reports all). Wayland's `wl_data_offer` hands the data over a file descriptor with no cap and X11's INCR does it in chunks; the design is `docs/design/clipboard-design.md` (2026-11-27): the system keeps holding the data, a small payload stays in the page and a large one goes in an object clipboardd makes, in three stages; its open questions are the maintainer's.~~ DONE 2026-11-28, option B1 with every recommended answer (94dbc5862 a refused add refuses the whole set and the desktop says so, CLIP_MAX gone; d83ae8c53 a copy past the page goes in a `clipboard/<n>` object clipboardd makes over `clipboard/ctl`, a paste maps it, `uclip_free()` at every caller, the kernel's shm names take '/' as a namespace and its 32 MiB object cap went; aee3d0d07 the drag slot the same way; 700dc128e the review's fixes: an object not yet named is kept, one per process, until its process asks again or its channel closes, a copy asks once with a wait scaled to its size, and the compositor waits 250 ms). The ownership stayed Windows' (the system holds the copy), not Wayland's: what this needed from Wayland was the missing cap. remoted's VNC keeps `RD_CLIP_MAX` 256 KiB, TigerVNC's MaxCutText, since the Extended Clipboard must advertise a size. Tests: `clipobj_test` (usertest), `clipboard_test` check 5 (pci.ids byte-exact).
- [x] ~~**A clipboard per session, not per machine: clipboardd per login, as fontd.**~~ DONE 2026-11-28. clipboardd runs as the session's account (`greeter` on the login screen) and init restarts it at each sign-in and sign-out; as it stops it clears the page's magic, wipes the payload, unlinks its objects and deletes the account's pictures. The page and its objects are created `SHM_USER` (a new shm mode: the creator's euid and root may open), so another account's process -- a telnet login -- gets EPERM and no clipboard; clipboardd also refuses that account's request for an object. Pictures moved from the shared `/tmp/clipboard` to `/tmp/clipboard-<uid>`, 0700, which clipboardd and each copier refuse when another account owns the name. uclip maps the next page when the one it holds loses its magic, so root's remoted does not keep the last person's clipboard. `lsshm` gained an OPEN column. Test: `clipacct_test` (usertest_run).

- [ ] **A clipboard per session when several sessions run at once: a page name per session.** One session holds the seat at a time today (users-design, "ONE SESSION AT A TIME"), so the page keeps the one name `clipboard` and `SHM_USER` keeps other accounts out. Concurrent sessions (a second seat, an RDP-style session) need a page per session -- Windows' `\Sessions\N\BaseNamedObjects` -- which every client and the sandboxes' `unveil("shm:clipboard")` would have to follow; two sessions of ONE account would also share a page until then.

- [x] **The kernel's resource tables, grown to a ceiling sized from RAM.** DONE 2026-10-28. Each grows on demand to a ceiling computed from RAM at first use and logs ONE line when it is reached (`kernel/include/kernel/klimit.h`; docs/decisions/kernel-memory.md, "Kernel limits are sized from RAM, not settings or rlimits"): open-file descriptions and each process's descriptor table (which now grows by doubling from 64), ramfs nodes (bounded by the mount's byte budget alone), the compositor's path watches (kslots; the event queue folds watches past 16 into one overflow notice), userfs shares, and strace's traces, arms and traced address spaces (bounded by the ring memory they pin). The mmap region list keeps its fixed 1024 and now logs it -- see "mmap regions in a tree". No setting and no rlimit, by choice.

- [x] ~~**Config files read at their own size, past 4 KiB.**~~ DONE 2026-10-29. `struct etc_config_buf`'s `data` is a pointer the LOAD allocates at the file's size, through a `struct etc_config_mem` the buffer remembers (`etc_config_kmem` in the kernel, `uconf_mem` in ring 3, since the shared parser can name neither allocator), and `etc_config_buf_free()` releases it; every call site in both rings frees on every return path. `ETC_CONFIG_BUF_MAX` and `ETC_CONFIG_MAX` are gone: `ETC_CONFIG_FILE_MAX` (1 MiB) is a sanity bound, over which a load is REFUSED and logged once, and a rewrite of a file that exists but cannot be read whole now refuses rather than replacing it with one key (it used to start from an empty document). A rewrite is sized by `etc_config_buf_set_room()`, or made by `etc_config_buf_set_alloc()`, whose NULL is a refusal and whose empty buffer is an emptied file. The kernel's 8-slot load cache and ring 3's `uconf.c` cache (a table that grows with the files it holds, since 2026-11-14) keep each document at its own size under a 256 KiB total-bytes cap that evicts least-recently-used and logs the first time it is hit; the three kernel globals (`klog_config.c`, `mouse_config.c`, `storage_config.c`) were statics only for the frame budget and are locals now. `check_config_size.py` checks the shipped files against the bound. KTESTs and `etc_config_test` read 3, 5 and 64 KiB files whole, grow one with a set, refuse one past the bound, log the cap once and check the heap over N loads.

- [ ] **mmap regions in a tree, so the fixed 1024 can move.** `MMAP_MAX_REGIONS` is deliberately NOT sized from RAM: `region_of()` on every fault, `overlap_of()` on every `mmap()` and `arena_pick()`'s hops scan the list linearly, so a bigger ceiling buys slower faults. Linux keeps regions in a maple tree (an rbtree before 6.1) and `vm.max_map_count` at a fixed 65530. A sorted structure here would make a RAM-sized (or simply larger) ceiling cheap; `mmap_test` would then need to learn the ceiling rather than include the constant.

- [ ] **`sysconf(_SC_OPEN_MAX)`, now that libc's stream table grows (2026-11-08).** The stream table half is DONE: `userland/libs/libc/stdio.c`'s pool grows in blocks that never move (GCC's link needed a dozen streams; `docs/design/libc-design.md`, stage 14). `sysconf(_SC_OPEN_MAX)` still answers EINVAL: the per-process ceiling is RAM-sized now and real, but nothing in the ABI states it, and the choice of ABI (a query fact, or `getrlimit(RLIMIT_NOFILE)` read-only) was left to the maintainer, who ruled out a new rlimit as a LIMIT.

- [ ] **Raw input to the compositor.** The WM is the thing that decides focus, so it cannot receive input through the focus-routed event queue it is itself responsible for filling. Needs the raw keyboard/mouse stream exposed, running alongside today's routing until the WM actually moves.

- [ ] **A ring-3 allocator, and four smaller syscalls.** The WM's state is `kmalloc`'d and ring 3 has no `malloc` (Runtime + interop); plus `etc_config_*` for settings, a MONOTONIC tick (`sys_gettime` is RTC wall-clock, wrong for animation), and `scheduler_kill`/ `scheduler_poll` for force-quit and reaping.

- [ ] An abstract transport behind that protocol, so the server side can move to ring 3 later without rewriting every call site -- the same "one struct of function pointers" pattern `display_driver` and the VFS backend probe already use here

- [ ] A bigger process table (4 slots) -- now genuinely binding: a ring-3 terminal plus the program it spawned is already two, so two terminals running commands exhausts it.

- [ ] `tosh` improvements once the kernel supports them: pipelines (`a | b` -- the pipe primitive exists, the parsing doesn't), redirection, and Ctrl-C (see Signals & process control, whose requirements this migration is what makes achievable).

- [x] ~~A GROWABLE user stack~~ DONE 2026-08-23. Raised from 1 page to 4 after the ring-3 Notepad page-faulted opening its file dialog; the real answer was always a page-fault handler that maps another page when the faulting address is just below the stack, not a bigger constant, and that is what it is now.

- [x] ~~A userland drawing runtime, so a client can render more than flat colour~~ -- done: `userland/libs/ui/ugfx.c` (rects, anti-aliased text, metrics), with the desktop's font mapped READ-ONLY via `WIN_REQ_FONT` rather than copied into each binary. See the git history; `userland/tests/uiclient.c` is the app-shaped client built on it.

- [x] ~~Port the `apps/ui/` widgets Calculator needs to userland~~ -- done: `userland/libs/ui/uui.c` (`ui_primitives` + `ui_button` + `ui_button_group`). Statically linked per client for now, not a shared library -- see the note below on when that should change.

- [x] ~~Migrate one real app (Calculator) to `userland/`~~ -- done, see the git history. `apps/calc_engine.c` was SHARED (compiled twice, once per code model) rather than copied, so there was only ever one arithmetic implementation; it is `userland/apps/apps/calculator/` and ring 3's alone since 2026-10-07.

- [x] ~~Migrate Notepad to `userland/`~~ -- done, see the git history. Its file dialog is drawn by the APP, not the window server, which is what GTK/Qt do; the WM's own picker was a modal and was not portable (deleted 2026-09-14).

- [x] ~~Port the remaining `apps/ui/` widgets~~ -- done (`userland/libs/ui/uwidgets.c`): scrollbar, text field, checkbox, radio list, listbox, dropdown, focus ring.

- [x] ~~Migrate Terminal to `userland/`~~ -- done, and it needed new kernel machinery rather than a port: see the pipes/spawn entry in the git history. Its shell (`userland/libs/base/tosh.c`) runs in ring 3 too rather than proxying the kernel's.

- [x] ~~Geometry primitives, so a client can draw more than rectangles and text~~ -- done: `kernel/lib/geom.c` + `fixed.c` (lines, polylines, ellipses, circles, filled ellipses, rotation, both aliased and anti-aliased), wrapped as `gfx_draw_*()` in the kernel and as the `uui_canvas` widget in ring 3. Shared source compiled twice, the same pattern as `calc_engine.c`. `userland/apps/demos/gfxdemo/gfxdemo.c` ("Shapes") is the ring-3 demo; `tools/tests/gui/gfxdemo_test.py` and `kernel/lib/geom_test.c` test it.

- [x] ~~A not-responding timeout and a way to force-quit a client that ignores `WIN_EV_CLOSE`~~ -- done, see the git history. Built on a real liveness ping (`WIN_EV_PING`/`WIN_REQ_PONG`, i.e. xdg_shell's) rather than a close timeout, because a client that DECLINES and one that is WEDGED are the same observation to a timer. Force Quit terminates the process (`scheduler_kill()`), and the WM reaps the pids it launched, which is what makes it repeatable. What is still NOT built: any indication that an app is hung outside a close attempt -- the ping is only sent when the WM asks a window to close, so that is the only time the title-bar mark can appear.

- [x] ~~**`WIN_REQ_POPUP` -- a popup SURFACE, so a menu can leave its window.**~~ DONE 2026-09-09. Built as designed here, with one correction to the design: the widget is NOT handed the screen rect. A client never learns its screen position, so the COMPOSITOR resolves the positioner (anchor in the parent's content coordinates, gravity, flip/slide/clamp against the work area) and replies with where the popup landed in those same coordinates; the widget keeps its rects where they were and only its DRAWING moves onto the popup's surface. The z-order/damage/input cost predicted turned out small because a popup is a row in `windows[]` rather than a window kind outside it. `docs/decisions.md` ("A popup is a surface of its client") has the six calls; `tools/tests/gui/popup_test.py` is the check. What it was originally: **`WIN_REQ_POPUP` -- a popup SURFACE, so a menu can leave its window.** The caller now exists: `userland/libs/ui/uui_menubar.c` resolves its placement (flip / slide / clamp) against a bounds rectangle the app hands it, and today that rectangle is the client's own content area, because a TWP client can draw nowhere else. On Windows a popped-up menu is a real `HWND` of the `#32768` class in SCREEN coordinates, constrained against the monitor work area; on KDE it is a `Qt::Popup`, which under Wayland is an `xdg_popup` with a positioner the compositor resolves. Neither is bounded by its parent window. The shape here: a TWP message creating a child surface anchored to a parent rect, composited above the parent by TWS, owning an input grab, and destroyed on click-out or on the client's say-so. The widget then takes the screen rect instead of the window's and changes nothing else -- the placement maths is already the right maths. What that buys: a full menu on a window too small to hold one, which is the only case where the current behaviour is visibly not a desktop's. What it costs: z-order, damage and input routing in `wm_client.c` for a window kind that is not in the window list.
- [ ] `uui_dropdown`'s list and `uui_toolbar`'s tooltip onto popup surfaces. Both still draw in-window: the dropdown through `dd_ops_draw_overlay`, the tooltip through `tb_draw_tip` -- which flips against `s->w`/`s->h`, the surface's own size, and is the second copy of flip/clamp in the toolkit. `ui/uui_popup.h` is the seam; the menubar's `open_level()`/`draw_level_at()` pair is the pattern (rects stay in window coordinates, the draw subtracts the origin, every path that closes goes through one function). The dropdown is the more valuable of the two -- a six-row list at the bottom of a short window is clipped today.

- [ ] Fill a POLYGON, not just an ellipse. `geom_fill_ellipse()` is a scanline fill of one specific shape; the general version is an edge-list/active-edge-table scanline fill taking arbitrary points, which is what a filled triangle (and therefore any real 2D drawing) needs. Deliberately not built yet -- there is one caller's worth of demand (Shapes' vertex dots), and the bar here is a second real caller.

- [ ] Clipping RECTANGLES as a first-class concept in `ugfx`, rather than each widget wrapping the plot callback itself. `uui_canvas` clips because it owns its callback; a text widget drawing into a scrolled viewport would want the same thing and would currently have to reimplement it. The right shape is probably a clip rect on `struct ugfx_surface` that every draw call honours -- but see `docs/gui-guidelines.md` on `gfx_draw_string()` not clipping, which is the kernel-side version of the same unfinished decision.

- [ ] An animation/timer event, so a client does not have to poll. Shapes spins by looping and calling `sys_yield()`, because there is no "wake me in 16ms" event -- which means it burns its timeslice whenever it is open, and its frame rate is whatever the scheduler happens to give it. A `WIN_EV_TIMER` delivered on a client-requested interval is the fix, and it is a prerequisite for anything animated that should also be well-behaved.

- [x] ~~The toolkit as a real shared library rather than static per client~~ DONE 2026-09-04 -- `/lib/libuapp.so`; the measurement that decided it is in `docs/decisions.md` ("The toolkit is a shared library"). What follows is the note as it stood. Right now `ugfx.o` + `uui.o` are linked per binary, which is fine at two clients and wasteful at ten. The font already set the precedent for the answer (share one copy, no drift) -- but sharing CODE needs the dynamic-linking work in Dynamic linking / shared libraries, which is why this is a note and not a task yet.


## The folder tree's double-click toggle has no automated check

Double-clicking a row in the File Manager's folder tree expands or
collapses it (`files.c`'s `ID_TREE` handler), which is Explorer's and
Dolphin's behaviour and a far bigger target than the expander triangle.
The BEHAVIOUR is built; the check is not, and here is what the attempt
found so the next session does not re-derive it.

**The window is the desktop's double-click time plus 60 ticks of
slack, and the slack is measured.** The first click of the pair
navigates a pane -- which lists a directory and relayouts the window --
and the second click is not looked at until that frame is done.
Instrumented gaps between the two `on_widget` calls were 61-90 ticks in
the emulator against the fileview's cheap two, and `g_tree_click_tick`
is taken AFTER the navigation for the same reason. (It was a fixed 90
ticks until `system.double_click` became the one time, 2026-10-11.)

**The toggle reads the state the FIRST click saw**
(`g_tree_click_collapsed`), not the state at the second. Measured: a
node that was collapsed reads as EXPANDED by the time the second click
lands, so a blind toggle closes the folder the user just asked to open.

**What could not be settled** is the assertion. `l.view[4]`, the tree's
node count, never moved the way either direction predicted inside
`filemanager_test.py`: the first click's navigation changes the node set
on its own, so expanded and collapsed are not distinguishable by count
alone from the state the earlier checks leave behind. A check wants a
report of the CLICKED NODE's own collapsed state rather than a count --
`uui_tree` knows it and nothing logs it. Two checks were written, failed
for this reason, and were removed rather than shipped red or weakened
until green.


## A layout engine for the GUI

*Before the apps that would use it. Every widget position in `apps/` is
hand-computed arithmetic today, which is why no window can be resized.*

**Items worth their own note.**

- [x] ~~**A FOCUS INDICATOR for every widget that takes keys.**~~ DONE
  2026-08-27. **The item's own list of six was wrong in both
  directions**, which is the part worth recording. It named
  `uui_button`, which has no `key` op at all and was therefore never a
  tab stop that could go invisible; and it omitted `uui_listbox` and
  `uui_fileview`, which do take keys and drew nothing -- the listbox
  having declined an indicator in a comment, on the argument that its
  selection is already visible. That argument is exactly what the item
  rejects: a selected row looks identical whether or not the list is
  the control answering the arrows, so two lists side by side say
  nothing about which one is listening. The real set was seven:
  `uui_slider`, `uui_spinbox`, `uui_table`, `uui_tree`, `uui_sidebar`,
  `uui_listbox` and `uui_fileview` (which forwards to the table it
  composes).

  What landed is one helper, `uui_focus_ring()` in `uui_primitives.c`,
  drawing a 1px ring in the theme's **accent** -- the role `utheme.h`
  has named `selection / highlight / focus / checkmark` since it was
  written and which nothing had used for focus. The four that already
  drew one were converted to it, so the three geometries and one
  hover-derived tint they used between them became one answer. The
  CALLER passes the rect, because only the widget knows its own shape:
  a list rings the focused ROW and falls back to the box when the
  selection is scrolled off, and a slider rings its thumb. Proved by
  `/tests/focusring_test`, whose load-bearing checks are the row ones
  -- a ring round the whole box and a ring on the selected row both put
  accent pixels on the surface, and only the height tells them apart.

  Two things this did NOT do. `uui_button` still takes no keys, so it
  is still not a tab stop; and no app puts a table, tree or sidebar in
  a focus ring yet, which is its own item ("System Settings' focus ring
  is the PAGE's controls").
- [x] ~~**Type-ahead in `uui_table`.**~~ DONE 2026-08-27. The column a
  letter matches is DECLARED, `uui_table_set_seek_col()` --
  GtkTreeView's `search-column`, because column 0 is the name in a file
  listing and the PID in Task Manager, and Win32's always-column-0 rule
  has no way to say so. It defaults to 0 rather than to off: a table
  searching an unhelpful column says so the first time anyone types,
  while one that ignores letters fails silently. The search itself came
  out of `uui_listbox` into `userland/libs/ui/uui_seek.c` and both widgets
  call it, so there is one implementation rather than the two the item
  as written would have produced. The part that was not thirty lines
  moving over unchanged: a table's rows are PULLED and its app indices
  are not the order on screen, so the seek walks VIEW positions and
  converts back -- the same rule `uui_table_key()`'s arrows already
  followed. And the widget was only half of it: Task Manager declared
  neither `uapp_desc.focus` nor `on_key`, so no key had ever reached
  its table -- arrows included -- and the whole GUI suite passed because
  every check there drives by mouse. It forwards from `on_key` now, as
  the File Manager does.


## Runtime font loading & text metrics

**Needs:** Runtime + interop -- loading a font at runtime means allocating
for it.

*After the layout engine, which is the thing that actually needs to ask
"how wide is this string?" -- and needs a true answer, not a monospace
guess.*

**Items, in full.**

- [ ] Note the boundary: complex-script shaping (bidi, ligatures, combining marks) needs UTF-8 migration's UTF-8 work first; this milestone stops at metrics and kerning for single-byte text


## Desktop visual polish

**Items, in full.**

- [x] ~~**A cheaper `ucrt`: glow and the curve's warp cost DOOM fullscreen its 35 fps.**~~ DONE 2026-10-03. Before: the ASUS UX305FA (a low-power Core M, 1920x1080) spent 15.7 / 28.5 / 28.4 ms a frame on Subtle / Classic / Curved in DOOM's 640x480 window, holding 45 / 29 / 29 fps against 70 with the effect off. After: 2.7 / 8.4 / 8.5 ms, 70 / 58 / 57 fps. Host, 640x480: Classic 6.02 -> 1.99 ms. How: the warp's map holds a source index and two 4-bit weights, so a pixel is one lookup and a bilinear in 16-bit SSE2 lanes; the glow's blur runs two pixels at a time in 16-bit lanes with SSE2's multiply-high for the divide, on a half image padded to even sizes; the glow's strength is applied once per half pixel; the compose reads the caller's picture and writes the surface directly, two pixels a step. Output is within 1 per channel of the scalar passes (`tools/hostchecks/ucrt_hostcheck.py`, against an integer model).

- [ ] **The CRT effect fullscreen at 1080p.** 2026-11-02, measured per pass on the ASUS with `/tests/ucrt_bench` (1440x1080 into a malloc'd buffer, so not the scanout): Classic was glow 11.3 + compose 14.7 + warp 27.9 = 54.0 ms, against a plain copy of 2.0 -- COMPUTE-bound, not cache-bound, the CPU at its 1995 MHz turbo; the warp rebuilt its bilinear weight vectors per pixel (~45 dependent instructions) and the compose spread the glow and gain to lanes in scalar loops per row. Now a 256-entry weight table, two pixels a step, the glow and gain expanded inside the vector loop, an unclamped middle span in the row blur and a vector 2x2 average, all BYTE-IDENTICAL to before (`ucrt_hostcheck.py --against`): Subtle 26.5 -> 18.2 ms, Classic 54.0 -> 31.9, Curved 55.3 -> 37.0. What is left is the warp's per-pixel gather (13 ms; an SSSE3 `pmaddubsw` lerp behind ugfx_pix's dispatch is the next lever) and the glow's four box passes (10 ms). The entry as written: Measured 2026-10-03 on the ASUS, DOOM fullscreen (a 1440x1080 picture): Subtle 26.3 ms a frame (31 fps), Classic 54.9 (16.7 fps), Curved 55.9 (16.4), against 70 fps with it off. The host does 1440x1080 Classic in 10.9 ms, in proportion to its 2.0 ms at 640x480, so the effect has no pathological case -- the ASUS needs about 2x more. NOT ESTABLISHED why the ASUS scales worse than the host; the likely reason is that the buffers at that size (the scaled picture, the warp's map and composed copy, the surface: several MB each) outgrow its cache, which a band-at-a-time version would test. The levers, all fewer passes over memory: fold the glow's 2x2 average into the app's own scale (DOOM's picture is nearest-scaled from 320x200, so it could build the half image from the source), compose and warp a band of rows at a time while it is cached, or run the warp only where the curve moves a pixel.

- [x] ~~**Frame-time percentiles in `gui compositor`.**~~ DONE 2026-10-18: each bucket keeps its last 1024 frame times; `gui compositor` prints p50/p90/p99 and counts the frames past ONE 60 Hz REFRESH (16.7 ms) -- toywm does not know the mode's own rate, so that is the stand-in for a missed vblank, and the label says so. ASUS, a dragged window: p50 1.76 ms, p99 2.64, none over. The entry as written: `userland/apps/system/toywm/wm_prof.c` reports each stage's mean, which hides the one long frame a person feels during a drag. Keep a ring of recent frame times and report p50/p99/max and the frames that missed their vblank (on a page-flipping driver), as Mutter's frame clock and KWin's debug output do. Stage means stay; the percentiles say whether a mean is worth chasing.

- [x] ~~**The desktop stage's overdraw under windows.**~~ DONE 2026-10-18. Counted first, as this entry asked: during a drag of Notepad over File Manager the visible desktop was more than 4 rects in 121 of 184 frames, so the bounding-box fallback drew 126 M wallpaper pixels for 3.1 M visible (40x). Now the wallpaper is drawn rect by rect with no cap, and the icons once, each skipped when its cell misses the clip (the icon pass had cost 542 us a frame drawing icons nowhere near the damage); `gui compositor` reports the desktop's passes and pixels, and `icons` is a stage of its own. ASUS, damage-limited: desktop 1.52 -> 0.015 ms, icons 0.10 ms, the dragged frame 3.32 -> 1.83 ms; `damage_sweep.py --random 30` clean, its positive control (one wallpaper rect) red. The entry as written: after the window-body fill (26e177f7) the desktop is the largest stage of a dragged opaque frame on the ASUS: 1.54 of 3.26 ms damage-limited, 2.2 ms full. `draw_desktop_visible()` in `userland/apps/system/toywm/wm_render.c` already subtracts opaque windows from the damage box, but when what is left is more than `DESKTOP_PASS_MAX` (4) rects it draws their BOUNDING BOX instead -- which puts the wallpaper copy back under the windows -- and every pass draws every icon. NOT ESTABLISHED that the fallback fires during a drag: count passes and fallbacks in `gui compositor` first (Notepad dragged over File Manager is the measured scene), and fix only if they do -- the wallpaper per rect with icons clipped once, or a larger cap. Same family as the desktop fill (4acc2a5f) and the body fill.

- [x] ~~Full dirty-rect compositor~~ DONE 2026-12-10 -- measured: 0 full-screen frames in 1606 over a 200-step `damage_sweep.py --random` (`gui frames`). Every repaint is limited to a damage region; a window outside it is skipped, a window is drawn only inside its visible region, every overlay reports its own rect, and a client's present damages only what changed (`docs/decisions.md`, "A window is drawn only where it can be seen"). What is still wrong is damage that is MISSED rather than too wide -- the taskbar's glide after a close (`bugs.md`, the `damage_sweep.py --random` entry).

- [x] ~~Taskbar notification area (tray)~~ -- done, see the commit that added it: a dynamic `tray_register()`/ `tray_set_text()`/`tray_unregister()` API (`apps/wm/wm.h`), with the taskbar clock as its first item (`apps/wm/wm_tray.c`). No other GUI app registers a tray item yet -- the API is there for one to use next time a feature calls for it (an async job's progress, a background download, etc).

- [x] ~~**A tween/easing helper, once a second real caller exists.** Nothing in the tree interpolates anything over time: the Start menu's click flash and the tray clock are both "is the deadline reached?" checks, not motion. `kernel/include/api/fixed.h` already has what one needs (Q16.16, `fx_mul`/`fx_div`, `fx_sin` for ease-in/out), so this is small when it is wanted. Deliberately NOT built yet: the obvious consumers -- a cursor walking a path and an animated window drag -- turn out to be the same caller ("walk a point from A to B over N ms"), which fails this repo's second-real-caller bar. Build it when a genuinely different consumer turns up: a WM animation, or The GUI in ring 3's `WIN_EV_TIMER`. **Pace it by `coarse_ticks()`, not by frame count** -- `wm_run()` is a free-running loop paced only by `hlt` (`apps/wm/wm.c:592`), so it wakes on any interrupt and runs much slower under `gui damage verify on`; a frame-paced animation would silently change speed between an ordinary boot and a test run.~~ DONE 2026-09-18 -- `userland/libs/base/utween.c` (Q16.16 cubic ease-out, clock passed in, checked by `tools/hostchecks/utween_hostcheck.py`); the second caller was smooth scrolling (`ui/uui_scrollanim.h`), which paces by `sys_monotonic_ns()` as this entry asked. The WM's window effects are its next caller.


## Desktop productivity apps

**Needs:** Runtime + interop (allocator, file I/O), A layout engine for the GUI (layout) and
Runtime font loading & text metrics (fonts). This is the leaf the three of them exist for.

- [ ] **w16: popup menus at a point.** `TrackPopupMenu` is a stand-in (2026-10-21): only a menu bar's popups are drawn. A popup at a point needs the grab, the keyboard and a commit that posts WM_COMMAND to the window; `msgbox16.c`'s grabbing popup is the shape to build it on. Programs' right-click menus (and WINHELP's) never appear until then.

- [ ] **GUI: selectable, copyable text in the read-only widgets.** Rule since 2026-10-21 (`docs/conventions/INDEX.md`): text a person reads can be selected and copied. `uui_helpview` does it (reading order by line, a press that may become a drag, the widget's own `context_menu`); `uui_markdown` (Help, the docs viewer, the About pages), `uui_label` and the details panes do not. The helpview selection is the shape to lift into a shared piece once a second widget needs it.


## Running 16-bit Windows programs (w16)

The whole plan, the routes and the case against each are in `docs/design/w16-design.md`; these entries carry only what the one-line items cannot.

- [ ] **w16: Help Viewer's rest.** BUILT 2026-10-21 (History list, 2026-10-21: a popup under the History button, newest first, session only): `lib/uhlp` reads WinHelp 3.0/3.1 files (every .HLP of Windows 3.11 opens, every link resolves, ASan/UBSan clean; `tools/hostchecks/uhlp_hostcheck.py` checks it against written files and a fuzz of mutated ones), `ui/uui_helpview` draws a topic, `/bin/wm/apps/hlpview` is the A2 viewer (Contents as the links' tree, keyword Index, full-text Find, Back/Forward, browse sequence, pop-ups, zoom, copy), and `WinHelp()` opens it through `/bin/hlpbroker`. Picked 2026-10-21: everything, the setting in Retro Launcher's Options + per program, and WINHELP.EXE as an option. Windows' own WINHELP.EXE also runs under w16 now (thirty-six more calls) and is the Help setting's other choice. Macros built 2026-10-21 (`lib/uhlpmac`: jumps, pop-ups, commands, marks, `IfThen`, buttons under the contents list; the Glossary button of 28 of Windows 3.11's 41 files); not built: `Annotate`, `Print`, `SetContents`, secondary windows, menus a file adds (each says so in the log); `ExecProgram` is refused on purpose. Built 2026-10-21 from the side-by-side with WINHELP.EXE (under w16 and on the real 3.11 VM): WMF pictures (`ui/uwmf_draw`, MSMAIL.HLP's Expand/Collapse strip; sized from HIMETRIC at 96 dpi), the non-scrolling region found by record address (it was never found) and drawn in the file's main-window colour (RASPHONE.HLP's grey), window names and captions from the right offsets, a hanging header row's border from its first line, the topic's top margin, plain hidden hotspots, and a damaged last |TOPIC block kept up to the damage (the Finnish PACKAGER.HLP opened nowhere before). Still to build: bookmarks, annotations. Not built on purpose: 3.1 "new font" tables -- no 3.11 file, English or Finnish, has one to check a reader against.

- [x] ~~**Stage 1: the 16-bit CPU interpreter.** The foreign check needs the host kernel's `modify_ldt` (`CONFIG_MODIFY_LDT_SYSCALL`); a host without it skips the check and says so, it does not pass.~~ DONE 2026-10-18: about 600k random instructions match the host CPU, undefined flags masked; x87 is not emulated (a fault that says so).
- [x] ~~**Stage 2: toywm's undecorated windows and client-started move/resize.** A new layer boundary: the client, not the WM, draws the frame of such a window, and asks the WM to run the drag. The taskbar button, focus and Alt+F4 stay the WM's.~~ DONE 2026-10-18 -- `docs/decisions/gui-compositor.md`, "A client may draw its own frame and ask the compositor to run its drags".
- [x] ~~**w16: a fault or an unimplemented call as a crash report.**~~ DONE 2026-10-19: the Windows 3.1 Application Error box in the program's window, then `abort()` with `set_abort_message()` naming the call or the fault, CS:IP and the registers as the fault found them -- `docs/decisions/kernel-debugging.md`, "A program's last words are an address, read at the crash". `/usr/share/w16/fault.exe` faults on a click and calls ExitWindows on a right click.
- [x] ~~**w16: INI files on drive C:, and the Win16 Programs launcher with per-program settings.**~~ DONE 2026-10-19: the profile calls read and write real INI files below `drive_c` (`/home/user/Win16`; a bare name is in its `WINDOWS`, as 3.1 put it). `/etc/win16.conf` holds the defaults -- scale, frame, the version GetVersion answers, what a fault does, trace, drive C: and the folders the launcher looks in -- and `/etc/win16/<program>.conf` the first six for one program, keyed by its path, as Windows' compatibility settings are keyed by the executable. The launcher (`/bin/wm/apps/win16`) learns each program's description, icon and how much of what it imports `w16` has from `w16 --check`, so it parses no program itself, and shows the last run from `/var/lib/win16/<program>.last`.
- [x] ~~**w16: a program's missing calls in a window of their own, with names and kinds for every Win16 DLL.**~~ DONE 2026-10-19: `win16 --calls FILE` (the details panel's Missing calls... button) lists module, ordinal, function and kind with a chip per module (`ui/uui_chips.h`), a search, Copy, Save as text and Show all imports -- Dependency Walker's shape. The name table covers COMMDLG, SHELL, KEYBOARD, SOUND, SYSTEM, TOOLHELP, MMSYSTEM, DDEML, OLECLI, OLESVR, LZEXPAND, VER and WIN87EM beside KERNEL, USER and GDI, and KERNEL's constants; each export's kind comes from the generator's `KIND_RULES`. `uui_table` sorts any number of rows now (it stopped at 256, and Write imports 262).
- [x] ~~**w16: the menu bar from the MENU resource, accelerators, dialogs from DIALOG resources, MessageBox.**~~ DONE 2026-10-19: Minesweeper's Game and Help menus, Best Times, Custom Field and About all work; `/usr/share/w16/dialog.exe` is the committed sample `w16_gui_test.py` drives. The choices that day: a dialog is an owned window (not a toolkit popup), ShellAbout in 3.1's layout with SaunaOS where 3.1 named itself, and WinHelp saying it cannot show a .HLP file.
- [ ] **w16: the main window's paint 3.11 still has pending at a program's first GetMessage.** SkiFree 1.0 (the author's 16-bit build, local only) shows, paints and then blocks in GetMessage; any message at all lets its PeekMessage loop run the first frame, which is the start screen (logo, skier, signs). On real 3.11 that screen appears with no input; under w16 the slope stays white until a click or key. Measured 2026-11-01 on the reference VM with patched copies that drop one class of message before dispatch: dropping mouse (0x2xx) or key/timer (0x1xx) messages still draws it, dropping WM_PAINT or every message for the main window leaves it white, and never showing the status child still draws it -- so 3.11 has a WM_PAINT for the main window queued after its UpdateWindow, and w16 does not. What invalidates it there is NOT established (the program calls no InvalidateRect on that path; the Enter key's release is ruled out -- held down, the screen still drew).
- [ ] **w16: CreateFont with no face name, 14 high and 6 wide, gets the System font.** Watzee (Open Watcom's sample, built locally) asks CreateFontIndirect for lfHeight 9/10 of the system font's height and lfWidth 2/5 of its widest character, FW_NORMAL or FW_BOLD, no face name; on the reference VM (2026-11-01) its score-table labels come out in a smaller, narrower face than the BONUS and TOTAL rows' System font, and under w16 every label is System. Which face 3.11's mapper chose (MS Sans Serif's 8 point is the guess) is NOT measured -- GetTextFace on the reference is the experiment -- and a change to the mapper reaches every program, so it wants the comparison run over the others too.
- [x] **w16: a dialog placed where its template says.** DONE 2026-11-01: a popup at CreateWindow's x, y, a dialog at its template's (Wine's DIALOG_CreateIndirect: the template's x, y its CLIENT AREA's from the owner's client corner, DS_ABSALIGN from the screen's, then moved wholly onto the screen), a MoveWindow passed on; toywm keeps a placed dialog at its offset from the owner (`WIN_REQ_DIALOG_PLACE`), and a drag of it comes back as WM_MOVE. w16's own boxes (MessageBox, the common dialogs) stay centred. Before: 3.1 put a dialog at its template's x and y, in dialog units from the owner's client corner (Minesweeper's Best Times just under its counters); toywm opens an owned window centred on its owner, or on the screen when it does not fit, and has no request a client could move it with.
- [ ] **w16: a dialog template's x lands 3 px left of 3.11's.** Notepad's Page Setup (template 10,10 dialog units, 8 point: base units 7 x 13) measured 2026-11-01 against the reference VM: its frame's top-left at 20,34 from Notepad's window corner there, 17,34 under w16. y is (10 x 13 / 8 = 16) + the menu's and caption's rows - the dialog's frame and caption, to the pixel; x has 10 x 7 / 4 = 17.5 where 3.11 behaves as 20.5. Which base unit or rounding 3.11's x used is NOT established -- a second template with another x would tell.
- [x] ~~**w16: the other standard controls.** BUTTON's check box, radio button and group box styles, LISTBOX and COMBOBOX; a dialog naming one stops the program today with "a dialog control of class ... is not supported yet". Notepad's Find and Write's dialogs need them.~~ DONE: all of them are in `ctl16.c` and `list16.c` (Notepad's and Write's dialogs use them), and owner-drawn lists and combo boxes since 2026-10-21 (Character Map's font list) -- dialog.exe's Number dialog has one `w16_gui_test.py` reads by pixel.
- [ ] **w16: TrueType text hinted and drawn bilevel, as 3.1 drew it.** Side by side with the reference VM (Character Map, 2026-10-21) w16's TrueType text has grey edges where 3.1 drew solid pixels from hinted outlines. Its WEIGHT is not the gap -- measured with the cells both sides draw, w16 has about 1.0-1.2x 3.11's ink (a first measurement that said "lighter" counted a row of boxes w16 did not draw). Neither cheap fix works: a coverage threshold breaks strokes without the hints (Symbol's capitals lose parts), and darkening adds ink 3.11 does not have. The route is the TrueType bytecode interpreter -- FreeType's runs the fonts' own instructions -- then whole pixels from the hinted outline.
- [x] ~~**w16: Windows-1252's 0x80-0x9F drawn.**~~ DONE 2026-10-21: SaunaOS's shared glyph slots stop at ASCII and 0xA0-0xFF, so those bytes drew as spaces. A ring-3 `struct ugfx_font` may now carry its own cells for 0x7F-0x9F (`c1_glyphs`), and w16 fills them from the font it holds: a 3.11 .FON's own glyphs, a TrueType face through 3.1's ANSI table (Windows-1252 before the euro, Z-caron and z-caron, read off 3.11's Character Map), and the face's box where the table has no character. The shared slot ABI is unchanged, so only Windows programs gain them; a SaunaOS app showing curly quotes would still need the slots widened.
- [ ] **w16: the sound driver's voices played.** OpenSound, SetVoiceNote and StartSound answer as if the notes played; SaunaOS's sound could play them as square waves, as the PC speaker did.
- [x] ~~**w16: fractional scales (1.25x to 3x) with a choice of Sharp, Pixels or Smooth.**~~ DONE 2026-10-19 from the "Win16 fractional scale" canvas: the scale steps 1, 1.25, 1.5, 1.75, 2, 2.5 and 3 (`scale16.c`, kept in quarters so a size and a pointer convert exactly both ways); `method` -- per program and in Options -- says how a pixel spreads between whole steps: Sharp (sharp-bilinear, the default), Pixels (nearest) or Smooth (bilinear), the three DOSBox and RetroArch offer; Auto is the step nearest the screen's width over 1280, so the ASUS's 1920 screen gets 1.5x.
- [x] **w16's fixed tables grown on demand.** DONE 2026-10-28. The message queue is a ring grown when full (`w16_queue_room()`), timers and remembered resources grow, and GDI objects live in blocks of 256 that never move, since a `struct w16_gdiobj *` is held across a new object -- bounded by the handle space, `W16_GDI_BASE` + 4 * slot in a 16-bit word, which logs when it runs out. The window table and the menus were born grown, and the window classes, the atoms and the local heap's blocks and handles grow since Notepad (2026-10-19).
- [x] ~~**w16: KERNEL's constants answered from the spec's values.**~~ DONE 2026-10-19 for `__AHSHIFT`, `__AHINCR` and `__WINFLAGS`; the selector ones (`__0040H` and the rest) need real-mode memory w16 does not map. They are equates, not calls: a program imports one to have the loader patch its value in.
- [x] ~~**w16: the launcher's Run with trace.**~~ DONE 2026-11-01: the details panel's split Run button runs a program with a trace, and after a stop its footer's Open the trace opens the file in Log Viewer.
- [ ] **w16: Move and Size on the control menu.** 3.1 moved and sized a window from the keyboard after these items (arrow keys, Enter); `WIN_REQ_MOVE_START` is honoured only while a button is held, so toywm needs a keyboard-driven drag first -- KWin's and Windows' Alt+F7/Alt+F8 are the same feature. Greyed until then.
- [ ] **Several top-level windows per uapp process.** (Owned dialogs done 2026-10-19: `uapp_window_desc` gained `on_draw`, pointer hooks and `UAPP_WIN_NO_DECOR`, which is what w16's dialogs are.) `uapp_window_open()` opens only widget dialogs owned by the main window, one level deep, with no pixel `on_draw`; a Win16 program may create any number of top-level windows and owned popups.
- [ ] **w16: Lighthouse playable.** Sierra's 1996 adventure (the user's CDs, local only) installs with its own Setup and plays its intro since 2026-11-14 (`docs/design/w16-design.md`, stage 4). **2026-11-15: the JIT (`docs/design/w16-jit-design.md`, stage 1) runs it 53 MIPS on the ASUS (19 interpreted), its recommended machine's range; whether its rooms play well there is the open part.** What is left was measured, not guessed: the interpreter ran 20 MIPS under KVM on the dev host (`--trace`'s every-16M-instructions line gives the rate), ~29 after the descriptor cache. **On the ASUS, 2026-11-15** (a timing build: wall time, and time inside each module's calls): ~11 MIPS, ~90% of it the program's own code; the scheduler then gave a lone busy process half the CPU, `PeekMessage` slept 1 ms per empty answer and the CPU's small copies were calls -- all three fixed the same day, and it runs ~21 MIPS. The rest is the interpreter: `docs/design/w16-jit-design.md`. SCI decodes its Robot and VMD videos and its pictures in its own 32-bit code, so scene changes take seconds. It runs fullscreen, fitted at 4:3 (`docs/decisions.md`). The intro is drawn interlaced (alternate rows black) -- most likely SCI32's own "black-lined" video, which ScummVM offers as an option; NOT established against the real thing. Disc 2 needs a CD change (its own item). Test with `../saunaos-other/scripts/lhvm.py` (slot 6, both images staged in seconds now that `tfs3_writer` writes a file in one pass): `start`, `game`, `qclick X Y` (the REAL pointer: the debug console's injected click is gone after one event, and the game follows the pointer), `shot NAME`.
- [x] ~~**`mprotect()` and W^X for anonymous memory, with a `prot_exec` pledge promise.**~~ DONE 2026-11-15: `SYS_MPROTECT` (anonymous memory only; regions split as `munmap` does and fold back when a run of one protection rejoins), PROT_WRITE with PROT_EXEC refused with -EACCES by `SYS_MMAP`, `SYS_MPROTECT` and the ELF loader (a W+X segment; none of the 3,786 ELFs the build stages has one), and the `prot_exec` promise for executable memory a program could have written -- anonymous, or a file outside `/bin`, `/lib` and `/tests` (`docs/decisions/kernel-memory.md`, "W^X for every mapping, and executable memory a program wrote needs `prot_exec`"). `PROT_NONE` followed on 2026-11-19 (`docs/decisions/kernel-memory.md`, "`PROT_NONE` keeps the data, costs nothing until made accessible, and the arena is 64 TiB"). KTESTs in `kernel/mm/mprotect_test.c`, ring 3 in `mmap_test.c` and `sandbox_test.c`. Found 2026-11-15: `SYS_MMAP` (2026-08-28, after the W^X work above) takes `PROT_WRITE | PROT_EXEC` together on an anonymous mapping and the fault path maps the page writable AND executable, so W^X does not hold for anonymous memory -- in any process, sandboxed ones included; there is no `mprotect()` and no promise covering exec. The plan: `SYS_MPROTECT` on anonymous regions (split as `munmap` does, rewrite W/NX, flush), W|X refused by both calls (-EACCES, OpenBSD's), a promise for `PROT_EXEC` on anonymous memory, KTESTs (W|X refused, RW->RX runs, RX->write faults, a pledged process without the promise refused). Check first that nothing maps W|X today (the dynamic loader maps file segments R+X).
- [x] ~~**w16: a JIT for 32-bit code.**~~ DONE 2026-11-15, stage 1 of `docs/design/w16-jit-design.md`: blocks of a Win386 program's 32-bit flat code re-emitted as x86-64 with lazy flags, every access checked before it acts, what the translator lacks called out to the interpreter from inside the block, stores into translated code dropping it by 64-byte line; one arena flushed when full, W^X by `mprotect` under `prot_exec`. The `jit` setting, `--no-jit`, `--jit-threshold`, `--stats`. Lighthouse 19.3 -> 53.3 MIPS over its own time on the ASUS (61 -> 159 under KVM on the dev host); `cpu16_hostcheck.py` runs the 32-bit cases and sequences of them through it against the interpreter.
- [x] ~~**w16: the JIT's blocks chained.**~~ DONE 2026-12-06, stage 2 of `docs/design/w16-jit-design.md`, in QEMU's shape: a direct exit's JMP patched to the next block's body (each block keeps the exits linked into it, pointed back by the dispatcher when it is dropped -- never from inside a call-out), an indirect one (RET, JMP and CALL r/m) through a 4096-entry jump cache looked up from the block, the budget checked at every exit; port I/O called out with the run's count added to `c->steps` first. Quake's timedemo 14.3 s -> 9.5 s on the dev host, the dispatcher's runs ~600 million -> 7.1 million. Its smallest case, a block branching back to its own start, BUILT 2026-12-04. Measured 2026-11-15: blocks average ~5.3 instructions and the ASUS ran 680 million of them in 75 s of Lighthouse, a table lookup and a guard check between every two.
- [ ] **w16: an installer's Program Manager groups as Retro Launcher entries.** Picked 2026-11-14: w16 answers PROGMAN's DDE commands (`[CreateGroup(...)]`, `[AddItem(cmd,title,icon)]`) by adding the programs to Retro Launcher's list, as Wine's Program Manager DDE server turned them into menu entries. Sierra's Setup now shows a "DdeConnect returned 400A" box per item and goes on.


## Running DOS programs (the DOS layer)

The plan and what each stage built are in `docs/design/dos-design.md`; these entries carry only what the one-line items cannot.

- [ ] **Windows 3.11 never returns to DOS: Exit Windows stops in WIN386's real-mode loader** (`docs/roadmap/bugs.md`). Repro, local only: a batch of `C:`, `CD \WINDOWS`, `WIN`, `ECHO BACK` on the reference VM's WINDOWS folder, `dos16_check run B.BAT --manager himem --mem 16 --ms 30000 --keys '{w24000}{alt}{f4}{w2000}\r' --trace`: after `INT 2Fh AX=1609`, XMS frees (0Ah), closes (3Eh), `4100h C:\WINDOWS\WIN386.SWP`, `INT 10h AX=0003`, then INT 21h 02h with 0Dh and 0Ah and nothing more; CS:IP stays at the loader's 5F1h (`WIN386.EXE` offset 7EAh, its MZ header 200h), `[cs:1Ah]` with bit 0 set, which only the protected-mode half writes. The message buffer at the loader's 1Dh is empty. Next: find which VxD's exit path calls Fatal_Error_Handler -- a trace of the last ring-0 call-outs before the switch back to real mode.
- [ ] **DOS: the video BIOS's and line editor's BDA fields are the physical BDA's, not the running VM's.** Found 2026-12-14 with the windowed prompt's lost keys (`kbd16.c`, fixed). `conline16.c` (the cursor shape at 40:60, the rows at 40:84), `vbe16.c` (a VESA mode's 40:4A-40:86, 4F03h's 40:49), `mouse16.c` (the mode and rows its range comes from) and `vgacard16.c`'s `vga16_text_cell_h()` and graphics-text paths read or write `d->mem` at the BDA, where the convention (`docs/conventions/gui-desktop.md`, page tables) says `dos16_rd8()`/`dos16_wr8()`. Harmless outside WIN386; inside it they read another VM's fields. The screen snapshot's own reads may stay physical only if they run where the page tables are not the CPU thread's -- check each.
- [x] **Windows 3.11's own enhanced mode: a DOS prompt in a window -- Alt+Enter opens it, and it paints black.** Found 2026-12-14 (the full-screen prompt built that day: `docs/design/dos-design.md`, "Windows 3.11's DOS prompt as built"). Repro, local only: `dos16_check run` a batch with `C:`, `CD \WINDOWS`, `WIN DOSPRMPT.PIF` on the reference VM's WINDOWS folder, `--mem 16 --ms 18000 --keys '{w9000}ver\r{w1000}{alt}\r{w4000}dir /w\r'`, `--ppm F --every 2000`: the "MS-DOS Prompt" window has its frame, its scroll bars and a cursor that moves, and black inside; nothing typed after appears; Alt+Enter back to full screen shows only what was written after it. RULED OUT: the attributes (a VM's screen was cleared to 00h by the mode set's physical write -- fixed, it goes through the page tables); DOS's text drawn over Windows' desktop (the BIOS took graphics from the card's registers -- fixed, 40:49); VDD reading text through planes 0 and 1 (a trace of the planar window shows it reads only plane 2 while saving -- it takes B8000 directly; the plane copy written for it was reverted). NOT KNOWN: what WINOLDAP's grabber (VGA.3GR) gets from VDD for the window. The next experiment: dump the VM's B8000 through its own page tables while it is windowed, and VDD's view of its mode (the trapped CRTC and GC writes), to see whether the text ever reaches the copy the grabber paints from. Our INT 10h's cursor is written straight into the card's CRTC (`bios16.c`'s `cursor_set_on()`), which VDD does not trap either. **Built 2026-12-14.** The ruled-out "takes B8000 directly" was wrong: VDD saves the text with the graphics controller's register 6 at 07h -- A000's 64 KiB, odd/even still on -- and reads it through its own linear alias of A000 (4A0000h), which the plane trace never saw because our VGA had no window there; it copied the arena's stale bytes (00 00 00 FF: black, and white 8-pixel stripes once anything was drawn). Found by watching the frame VDD maps at the VM's B800 for writes (a REP MOVSD from 4A0000h) and logging the VGA's register writes before it. Fixed in `vgacard16.c` (`is_text_at_a000()`, the window's `planar` 3). Typing in the window then lost every other key: `kbd16.c` kept the BIOS's buffer and shift states in the physical BDA, not the VM's; it goes through the page tables now. Tests: `tools/w16/dos/oddeven.asm`, `pgmon.asm`'s last step, and locally `wfw_real()`'s prompt into a window and back.
- [x] **Windows 3.11's own enhanced mode, stage 2: paging and CONFIG.SYS's DEVICE= -- the real EMM386.EXE running a DOS game.** BUILT 2026-12-12: `docs/design/dos-design.md`, "Stage 2 as built". Why the three go together (found 2026-12-12, planning stage 1): EMM386 turns paging on whatever its switches, to map UMBs and the EMS frame, and it is a device driver loaded by `DEVICE=`, which our DOS has never read. Paging in `cpu16`'s interpreter is a soft TLB in front of the arena (#PF with CR2, INVLPG, CR3 reloads; the JIT off while CR0.PG is set until stage 4). The trap is the C side: DOS's calls reach guest buffers as `seg << 4` in the arena (`cpu16_ptr*()`), so under paging a file read into the EMS frame would land in the wrong place -- every such pointer must go through the page tables, a buffer crossing pages that are not adjacent bounced or taken page by page. `DEVICE=`: the INIT request packet, the device header chain (EMMXXXX0 is how programs find EMS), the driver's resident size. Fixture: `EMM386.EXE` from the local Workgroups 3.11 and MS-DOS 6.22 sets (local only), checked against the reference VM. The plan: `docs/design/dos-design.md`, "Windows 3.11's own enhanced mode".

- [ ] **The DOS Sound Blaster lacks the MPU-401's intelligent mode, MIDI input, E2h's DMA identification and the ASP; recording gives silence.** Left from the leftovers batch (2026-12-04, `userland/utils/w16/sb16.c`): the MPU-401 acknowledges intelligent mode's commands (and answers ACh/ADh) but has no sequencer -- tracks, conductor, timer -- which some pre-General-MIDI games drive (DOSBox's `mpu401=intelligent`); nothing reads MIDI in (the DSP's 30h/31h, the MPU's input); E2h is left out because its only source is DOSBox's reverse-engineered increment table, GPL-2.0+, which the maintainer chose not to take into w16 (2026-12-04); the ASP (0Fh, F9h); and recording writes silence through DMA. No MT-32: MIDI plays General MIDI through the SoundFont.

- [ ] **DOS snapshots survive a w16 update: named fields with versions, QEMU's VMState shape (picked 2026-12-07).** Today (`userland/utils/w16/dossnap16.c`) a snapshot holds each struct as raw bytes checked only by its size, so a field added anywhere in the CPU or a device makes every older snapshot "Older w16" -- and `dos16.h` and `cpu16.h` changed 23 and 19 times in the week before snapshots shipped. Real systems: QEMU's VM snapshots and live migration survive upgrades because each device describes its state as a `VMStateDescription` -- named fields, a `version_id` and `minimum_version_id`, optional subsections -- while DOSBox-X and RetroArch tie save states to the emulator's version and warn they may not load after an update. Picked: QEMU's shape, roadmapped rather than built at once. Each struct a snapshot holds (struct dos16 and the structs inside it, cpu16 and its descriptors, the private ones: the DPMI client, XMS, EMS, a shell, a batch file) gets ONE table of `{name, offset, size}` built by a macro next to it, and a section version; the file writes a field as its name, length and bytes; a load matches by name, a field the file lacks keeps the fresh machine's power-on value, one it has that this w16 no longer has is skipped, an integer whose width changed is widened or narrowed, and only a section whose version is past what this w16 reads (a change of MEANING: a field's units, a mode's encoding) refuses the snapshot. A build check (beside `tools/checks/`) fails when a struct gains a field its table does not list -- comparing the table's covered bytes with the struct's, padding allowed -- so the convention "A DOS machine's new state goes in its snapshot" (`docs/conventions/gui-desktop.md`) is enforced, not remembered. The pointer handling, sections and order stay as they are; the OPL3's bytes stay opaque, versioned by `uopl_state_size()`. Test: a snapshot written by the commit before a field is added restores on the commit after (the host check builds both, as `bisect_build` does), plus the existing snapshot section.

- [ ] **DOS has no drive C: of its own: a DOS C: setting with stage 5's panel, and DOSBox's MOUNT at the prompt.** Today DOS programs and the DOS Prompt share Windows programs' drive C: (`drive_c`, `/home/user/Win16`); `w16 --prompt FOLDER` starts in FOLDER but shows it on the drive that holds it (Z:, or D:-Y: when one maps it), and a per-program `.conf` can override `drive_c`. Picked 2026-12-04: wait for stage 5 -- a DOS drive C: setting there, the default when unset still Windows' C: -- and with it DOSBox's `MOUNT X folder` / `MOUNT -u X` at the prompt, for that window's session (no arguments: list the drives). Real systems: DOSBox mounts C: per configuration (`mount c` in `[autoexec]`), Boxer gives each game bundle its own C:, NTVDM used the real C: with a PIF's start folder.

- [x] ~~**The JIT for 16-bit protected-mode code: Tyrian lags and its music crackles on the ASUS.**~~ DONE 2026-12-04, stage 3 of `docs/design/w16-jit-design.md`: every protected-mode code segment is translated -- Win16 programs' and Borland RTM programs' 16-bit code (16-bit operands and ModRM, addresses and IP wrapping at 64 KiB, SP not ESP), its blocks reading each segment's base and reach from `c->jseg` at run time so a called-out LES or POP ES does not end them, keyed on CS alone; a block that branches back to its own start loops inside itself up to the step budget. Measured on the ASUS (`w16 --stats`, Tyrian's demo through a batch file that sets the DOS date to November, since December's question waits for a key): the emulated clock was at 55% of real time and the picture changed 12.9 times a second; after, 88% and 20.7 over the whole 90 s, and exactly real time from 30 s on. THE CAUSE WAS MOSTLY THE PACING, NOT THE INTERPRETER: max speed scaled each emulated millisecond's count toward that millisecond's own cost, which in a game differs by far more than its count (a wait loop vs a frame drawn through far calls), so emulated time fell behind with the JIT or without; it now paces on a 32 ms window (`dosapp16.c`'s `max_pace()`), and the interpreter alone keeps real time in the demo too. What the JIT adds is headroom: ~340,000 instructions an emulated millisecond against ~30,000. Also: INT 33h's calls without a pointer answered in protected mode (Tyrian polls the mouse ~300 times an emulated millisecond; each had been two mode switches), and `--stats` for DOS programs. Tests: `cpu16_hostcheck.py`'s `16 jit` and `16 jit seq` (instruction counts compared too) with six controls, Tyrian's picture through the JIT against the interpreter's in `dos16_hostcheck.py`, gdi.exe's in `w16_gui_test.py`'s `jit_picture`.

- [x] **Unreal mode: a program's own switch to protected mode and back, keeping 4 GiB segment limits in real mode -- Ultima VII and Comanche.** Asked for 2026-12-06. UNREAL (flat or big real) MODE is a 386 trick: switch to protected mode (LGDT, CR0.PE), load DS/ES/FS/GS from descriptors with a 4 GiB limit, clear CR0.PE without reloading them, and real-mode code then reaches all memory through 32-bit offsets (67h), DOS and the BIOS still called directly -- a segment load in real mode rewrites only the hidden base, never the limit. Origin's Voodoo memory manager (Ultima VII: The Black Gate, Serpent Isle) and Comanche: Maximum Overkill run so; they refuse EMM386, since V86 mode cannot set CR0.PE, which is the `HIMEM only: real mode` memory manager here. What it takes: (1) under `dos_manager=himem`, a program's own LGDT, MOV CR0 and far jump honoured -- a minimal protected mode of the program's GDT entries, not the DPMI host's -- where `cpu16` now stops at the LGDT (the line above); (2) real mode KEEPING each segment register's cached limit across loads, as a 386 does, where `cpu16.c`'s `rm_fill()` resets it to FFFFh; (3) the JIT reading that limit: `jit16_x86.c`'s `real_sreg()` writes a constant 64 KiB reach, and `jseg_fill()` would take it from the cache; (4) A20 on, which it is. DOSBox models the hidden cache this way and runs both games. Ultima VII is the fixture to bring (it needs its own sound setup and a HIMEM-only machine); test against the reference VM booted HIMEM-only. **Built 2026-12-07**: `docs/design/dos-design.md`, "The program's own protected mode as built" -- the whole of it, raw switch included, at CPL 0; Ultima VII plays.
- [x] **The JIT does not translate a DOS program's own protected mode: DOOM under DOS/32A's raw switch, ~0.65 of real time.** Found 2026-12-07 building the raw switch. `jit16_run()` refuses `c->gpm`. The protected-mode translator keys a block on its selectors and `desc_gen`, and compiles 32-bit blocks' segments in, which holds for w16's own table because w16 bumps `desc_gen` whenever it changes a descriptor; the program's own tables change by the program's stores, and its loads of one selector value after rewriting the GDT entry would meet a stale block. The likely shape: bump `desc_gen` when a load reads a descriptor different from the register's last one (`gpm_load()`), and measure whether an extender that reloads segments in its hot loops then retranslates too often -- QEMU keys its blocks on the hidden descriptors' flags (CS base and D bit) instead. Measure with `dos16_check run DOOM.exe --manager himem --jit-stats` in a folder with DOOM rebound by DOS/32A's `SB.EXE /R /O DOOM.EXE`. **Built 2026-12-07** in that shape: `docs/design/w16-jit-design.md`, "The program's own protected mode" -- DOOM's 30 emulated s 42.1 -> 4.7 s on the dev host, 95% translated.

- [ ] **w16's JIT does not chain a direct far CALL or JMP in 16-bit protected mode: each goes through jit16_far_to() and the jump cache.** Measured 2026-12-10 on Jazz Jackrabbit's intro (20 emulated s, dev host, 8.5 s): 22 million far CALLs with an immediate selector (9A), each a call into `jit16_far_to()` and a jump-cache lookup where a near direct exit is a patched JMP; an estimated 3% of the time. QEMU chains across a CS change with `goto_tb` when the target is known; here an exit would carry its target's CS, `link()` would check that CS's descriptor against the target block's, and the block would load CS and its `c->jseg` entry inline (both fixed while `desc_gen` stands). The rest of Jazz's far transfers (RETF, CALL and JMP FAR [m]: 111 million) are indirect and already take the jump cache. Larger shares left in the same profile: the jump cache's lookups (~11%) and INT n's delivery, the stub's BOP and its IRET through the interpreter (~15%). `docs/design/w16-jit-design.md`, "The DPMI host's stubs inside a block".


## Layer 8 -- Tooling, observability and docs

Cross-cutting, and cheap relative to what they save. They are listed
last because they gate nothing -- not because they matter least; this
repo's test tooling has repeatedly been what turned a mystery into a
measurement.

**Items, in full.**

- [ ] Real RING-3 filesystem API surface (list/stat/create/delete/ seek -- the KERNEL-side fs API grew stat-with-ino, hardlinks and capability queries at TFS3: an inode layer, but the syscall surface is still `SYS_OPEN`/`SYS_READ`/`SYS_CLOSE` sequential-read-only; no `SYS_SEEK`/lseek-equivalent exists at all)

- [x] ~~Control panel with pluggable applets~~ -- done, see the commit that added it (icon-grid chooser + drill-in, with Date & Time and System Info applets)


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


## Not built yet, and deliberately so


## Known issues and papercuts (unscheduled)

### The in-kernel test suite is ~30% of `.text` and ships in release images

Measured: `.text` is 365.9 KiB, of which **108.9 KiB (29.8%) comes from
`*_test.o`** -- re-measure with `size -A build/kernel.bin` and
`find build/kernel -name '*_test.o' -exec size -A {} \;`, since both
figures are a snapshot of one build. Every ISO ever cut -- including the v0.2.0 release people
downloaded -- contains all 285 tests, their fixtures and their assertion
strings.

**This is a deliberate trade, not an oversight**, and the trade is good:
`ktest` runs inside the LIVE booted kernel, which is what makes the tests
meaningful. They run against a real heap and a real mounted filesystem,
and that is precisely how three `heap-debug` tests were caught assuming a
quiescent heap once a desktop was always running. A suite that could only
run in a stripped-down test build would not have found that.

The registry costs almost nothing on top: `.ktests` is 9,120 bytes for 285
tests, **exactly 32.0 bytes each** -- one `struct ktest_case` per test,
dropped in by `__attribute__((used, section(".ktests")))` and bracketed by
`__ktests_start`/`__ktests_end`. There is no registry file and no init
call to forget, because the linker IS the registry.

So the item is not "remove it". It is: **decide whether a release build
should differ from a dev build at all, and write the decision down.**
Today they are byte-identical, which has a real virtue -- the thing users
run is the thing that was tested, and a user can run `ktest` on their own
hardware and send you the output, which has already been useful for
CPU-dependent paths this environment cannot reach (SMEP/SMAP, the
invariant TSC).

If it is ever taken: a `-DNO_KTEST` that compiles the `KTEST()` macro to
nothing is the cheap version, and the thing to verify is that
`__ktests_start == __ktests_end` leaves `ktest_run_all()` reporting "0
tests" rather than walking a null range. The 100 KiB is the cheapest
saving available in the image, and it is still probably not worth losing
the ability to test a shipped one.

### Two win-server KTESTs only run on a `target=text` boot, since a live desktop removes what they test

`win_server`'s "requests are refused when no server is registered" and
`winshare`'s "claiming needs no registered presentation layer" both
assert what happens with NO window server present. Since init started
the desktop at boot (2026-08-18) the default boot always has one, so
both skip -- `make test` and CI report 3 skipped where they used to
report 1.

They are not dead, and that was checked rather than assumed:

    make iso KCMDLINE="target=text" && python3 tools/tests/gate/ktest_run.py

reports 284 passed / 1 skipped, i.e. both run and both pass. Rebuild the
plain ISO afterwards.

The reason this is recorded rather than fixed: the honest alternatives
are all worse. Evicting the live compositor inside a KTEST would tear
down the user's desktop to test a refusal path. Faking "no server" needs
a way to lie to `win_server_request()` about global state, which is a
test hook in production code. Leaving the guard off -- which is how they
were until this was found -- meant they silently asserted the opposite
of what they were written for.

The right fix is probably that these two belong to a boot-mode-specific
suite that `ktest_run.py` runs in a second, `target=text` VM. That is a
harness change, not a kernel one, and it is worth doing once a third
test wants the same regime.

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

### Intel modesetting: external outputs on DDI B-D, a second EDID and hotplug

Runtime mode switching above it landed on 2026-09-02. The staged plan,
each stage a flash the maintainer can look at:

1. **EDID over the eDP AUX channel, read-only.** BUILT 2026-09-03:
   `intel_aux.c` speaks native AUX and I2C-over-AUX on DDI A, the
   display layer parses and logs it (`docs/conventions/INDEX.md`, the
   EDID entry), `lsdisplay` prints it.
2. **Read out what the firmware programmed and compare it with the
   EDID.** BUILT 2026-09-03: `intel_readout.c`, logged as `MATCHES` or
   `DIFFERS FROM`.
3. **Re-program the native mode** through the full sequence (panel
   power down, pipe off, PLL, timings, DDI, pipe on, panel power up,
   backlight) and confirm the panel comes back identical. Only then is
   a DIFFERENT mode a register change rather than a design change.
4. **A smaller mode on the panel**, which needs the panel fitter
   (`PF_CTL`) since an eDP panel shows one native timing; and after
   that HDMI/DP on DDI B-D for an external monitor, which is where EDID
   readout of a second display and hotplug arrive.

**What stages 1 and 2 measured on the laptop (2026-09-03), which is
the input to stage 3:**

- The panel is an AUO B133HAN02.1 (0x212d), 293x165 mm, one detailed timing:
  1920x1080 at 60.00 Hz, 138.53 MHz, h 1920 48 32 160, v 1080 8 14 30,
  -hsync -vsync. Its name is in a 0xFE descriptor, not a 0xFC one.
- The AUX channel: the firmware's control word was `0x4423010e`
  (divider 270, precharge 3), and the CDCLK-derived divider agreed
  (540 MHz / 2000). Every request succeeded first time; no DEFERs seen.
- DPCD: rev 1.1, max link 2.70 Gbps, max 2 lanes, enhanced framing,
  eDP configuration cap 0x0b, training AUX read interval 0 (100 us).
  The trained link is 2.70 Gbps x2, pattern 0 (normal), lane status
  0x77 0x00, align 0x01 -- both lanes clock-recovered, equalised and
  symbol-locked.
- The firmware drives the EDP transcoder from pipe A: `HTOTAL`
  `0x81f077f`, `HSYNC` `0x7cf07af`, `VTOTAL` `0x4550437`, `VSYNC`
  `0x44d043f`, DDI function control `0x82200002` (DP SST, 6 bpc,
  2 lanes), `PORT_CLK_SEL_A` = LCPLL 1350 (0x20000000), `DDI_BUF_CTL_A`
  `0x80000013` (enabled, 2 lanes, DDI_A_4_LANES), `DP_TP_CTL_A`
  `0x80040300` (normal pattern, enhanced framing), `PIPEMISC` `0x50`.
  Link M/N `0x41ac6/0x80000` gives 138530 kHz, equal to the EDID's.
  Data M/N `0x7e49e1f6/0x800000`, TU 64.
- **The panel fitter is ON in pass-through**: `PF_CTL` `0x80800000`
  with a 1920x1080 window at 0,0 -- so stage 4's fitter is a size
  change on an already-enabled block, not an enable.
- The panel power sequencer: `PP_ON_DELAYS` 0, `PP_OFF_DELAYS`
  `0x1f40000`, `PP_DIVISOR` `0x4af06`; `PP_CONTROL` 0x7, status
  `0x80000008`. `LCPLL_CTL` `0x44000000` (540 MHz CDCLK).

**Stage 3 progress (2026-09-03), one mechanism per flash behind
`config set kernel.intel_cycle <word>`:**

- `pipe` -- planes, the EDP transcoder and the DDI function off and
  back on, the link and panel power untouched. The frame counter moves
  again and the lane status still reads 0x77; nothing visible on the
  panel, at most a blink (three runs).
- `link` -- the above plus `DDI_BUF_CTL` and `DP_TP_CTL` down and DP
  link training from scratch. Clock recovery completes on the second
  100 us poll at swing 0 / pre-emphasis 0, equalisation on the first
  400 us poll; the port comes back with the firmware's exact register
  values; a very brief flicker on the panel (three runs). The
  firmware's `DDI_BUF_TRANS` table for port A reads identical to
  i915's Broadwell eDP table (`0xffffff/0x12, 0xebafff/0x20011, ...`).
- `native` -- the whole sequence, and what `set_mode` runs now:
  backlight off, pipe off, port down, panel power off (status
  `0x8000001`, the cycle delay bit set), `PORT_CLK_SEL` none, the cycle
  delay waited out, clock back, panel on (status `0x80000008`), 210 ms,
  link training, the timings and M/N from the EDID, pipe on, T8,
  backlight. The computed registers reproduce the firmware's to the bit
  (`0x81f077f 0x81f077f 0x7cf07af 0x4550437 0x4550437 0x44d043f`, data
  M/N `0x49e1f6/0x800000`, link `0x41ac6/0x80000`). About a second
  dark, then the desktop back intact (the maintainer's eye).
  **The one thing that failed on the way**: AUX answers 30 ms after
  panel-on and training started then fails with lane status 00 and no
  adjust request; waiting the spec's 210 ms T1+T3 fixed it. The DPCD
  0x100..0x10F block and 0x600 read identical before and after the
  power cycle, so the panel's reset does not clear them (they are
  rewritten anyway, as i915 does).

**Stage 4a, the panel fitter (2026-09-03):** the mode list is the
native size plus every ladder entry below it; `set_mode` is a pipe
cycle around `PIPESRC` and the fitter window (`intel_modeset_fit`),
the link and panel power untouched, a blink on the panel.
`system.scaling` = aspect | full | center chooses the window
(`intel_display_fit_window`, KTESTed). Three flashes went to the
fitter appearing inert -- every register read back as written and the
source sat unscaled at the top-left, even its position ignored -- and
the cause was the write order: `PF_WIN_SZ` arms the fitter, so it goes
last (`PF_CTL`, `PF_WIN_POS`, `PF_WIN_SZ`, i915's `ilk_pfit_enable`).
Confirmed by eye at 1600x900 filling the panel. The next day 1366x768
centred came up SKEWED: the window's position and size were each
rounded to even, which left it two pixels narrower than the pipe's
active area, and the hardware rule (i915's
`intel_pch_pfit_check_dst_window`) is `panel = 2 * position + size`
exactly. Fixed in `intel_display_fit_window()` and held by a KTEST
over every ladder mode and policy. Still to do in stage 4:
external outputs on DDI B-D -- deferred on 2026-09-03 because the test
laptop's only external connector is micro-HDMI with no adapter to hand;
the maintainer has a second Broadwell laptop it can be done on later.

**Stage 3, sized from that.** It is DP link training, not just a
register sequence: after `DDI_BUF_CTL` goes down the panel must be
retrained -- native AUX WRITES to DPCD 0x100..0x103 (link rate, lane
count, training pattern), `DP_TP_CTL` patterns 1 then 2 with the
lane status read back at each step and the voltage swing/pre-emphasis
loop (`DDI_BUF_TRANS` entries for eDP on BDW), then the normal pattern.
Around it: the pipe/transcoder disable order from the PRM, `PP_CONTROL`
with the sequencer's own delays honoured by iteration-bounded spins
(this runs inside a syscall on the laptop -- no `coarse_ticks()`), and the
backlight last. Every wait is bounded, every step logs its readback,
and the exit criterion is the readout above reporting `MATCHES` after
the driver's own programming. Only the laptop can show any of it, with
`reboot` over `tools/dev/remote.py` as the recovery.

The QEMU suite can cover none of stages 3-4; what it covers is the
EDID parser, the readout's decoders, and the `resolution` setting's
plumbing when the Intel driver starts listing more than one mode.

### GPU compositing, route 1: every display plane the pipe has, one window each

KWin's and Mutter's GPU compositing stands on Mesa and the kernel's
i915 driver; SaunaOS's Intel driver is display-only (modesetting, the
cursor plane, page flips). The four routes below are what that leaves,
smallest first, and were set out on 2026-10-18 after `gui compositor`
first split a frame by stage on the ASUS (1920x1080, transparency on: a
full frame 29.5 ms, 18.2 ms of it glass; off: 8.3 ms, the wallpaper 3.9
and the present 1.9). This route is the first: a gen8 pipe has a
primary, a sprite and the cursor plane, gen9 three universal planes, so
a few windows can be handed to the display hardware and composited by
it -- no command submission at all. It follows the sprite-plane stage of
`docs/design/scanout-design.md` and generalises it from the maximized window to
the top few. Weeks.

### GPU compositing, route 2: a minimal render path on the Intel 3D engine

Batch buffers and execlists on the render ring, a GGTT/PPGTT mapping per
client buffer, and hand-written 3D state for textured, alpha-blended
quads (and a blur pass) -- the part of Mesa's Intel driver a compositor
needs, done by hand for gen8 (the ASUS's Broadwell) and gen9 (the Kaby
Lake desktop). Many months, and specific to those two generations.

### GPU compositing, route 3: a Mesa port

Mesa with its Intel driver over libdrm: needs the kernel's i915 uAPI
(GEM objects, execbuffer, contexts), threads, a dynamic linker and a far
larger POSIX surface than tolibc has. Likely the longest of the four,
and a port Mesa's pace would keep moving.

### GPU compositing, route 4: virtio-gpu 3D (virgl)

The virtio-gpu 3D commands, rendered by the host's GPU through
virglrenderer. Within reach of the existing virtio-gpu driver, but it
runs only under QEMU, so it speeds up no real machine -- a test bed for
routes 2 and 3 at most.

### Intel blitter acceleration on the BCS ring

A ring buffer or execlist context on the blitter engine and
`XY_SRC_COPY_BLT`/`XY_COLOR_BLT` commands. The display interface
already has the two capability bits and `gfx.c` falls back to its own
loops without them. The compositor blits a frame in a few milliseconds
in software, so this is a measurement first: `gfxbench` on the laptop
before and after is the case for it or against it.

**Measured 2026-09-03 on the laptop** (`gfxbench 20`, 1920x1080, PAT
write-combining), before and after the write-combining split fix
(`docs/decisions.md`):

| | before | after |
|---|---|---|
| full-screen fill | 1.0 ms (7828 MB/s) | 1.0 ms (7813 MB/s) |
| console scroll, one text line | 36.7 ms | 1.8 ms |
| one-row move (a full-screen copy) | 37.2 ms | 1.6 ms |

The 37 ms was the bug, not the CPU: reads from RAM that had been typed
write-combined by accident. With it fixed, a software fill or copy of
the whole screen is about a millisecond and a half against a 16.7 ms
frame, so a blitter would recover at most a tenth of a frame per
present -- and the compositor already copies only the damaged union.
Not worth the ring, the context and the GGTT mapping of every source
buffer at this resolution; revisit if a 4K panel or a measured
compositor frame time says otherwise.

**THE COMPOSITOR FRAME TIME IS MEASURED NOW, AND IT IS 4.5x THE FIGURE
ABOVE.** `gui compositor` reports what a frame cost as of 2026-09-17
(`userland/apps/system/toywm/wm_render.c`), full-screen and damage-limited kept apart.
On the laptop at 1920x1080:

| | average | worst | samples |
|---|---|---|---|
| full-screen composite | **7.3 ms** | 16.3 ms | 29 |
| damage-limited (the clock tick) | 0.66 ms | 0.70 ms | 5 |

Two readings of that, and they pull in opposite directions. **The
revisit condition named above is MET**: 7.3 ms against a 16.7 ms frame
is 44% of the budget, and the worst frame spends all of it -- so the
1.6 ms number this entry was decided on was measuring a raw framebuffer
copy (`gfx_bench_fill`/`_scroll`), not a composite. **But a blitter
cannot recover most of it**: a composite is text, icons and alpha
blending as well as copies, and `XY_SRC_COPY_BLT` accelerates only the
last. What the number actually argues for is the scanout plane, which
removes a window's content from the composite altogether rather than
copying it faster.

**And the cheapest win it found is not GPU work at all.** A full-screen
repaint happens whenever an overlay is up, because `wm_render_frame()`
discards the damage box for the calendar, the context menu and the
confirm dialog (the Start menu was taken off that list when it learned
to declare its own damage, and `wm_render.c` records that this is what
had made the cursor crawl while it was open). So those three overlays
cost 7.3 ms a frame for as long as they are on screen, and the fix is
the same three steps the Start menu already went through -- no ring, no
context, no GGTT mapping.

Method, so the numbers can be reproduced: `gui compositor reset`, click
the tray clock to raise the calendar (which forces a full repaint every
frame), wait, `gui compositor`. The first frame of a session is excluded
from any conclusion -- it measured 675 ms, because it decodes the
wallpaper, the icons and the font.

### Keyboard console echo and LED writes run from a bottom half, not with interrupts off

`keyboard.c`'s `key_event()` runs whole with interrupts off -- that is
what serialises the IRQ drivers (PS/2, virtio-input) with the polled
one (USB HID) over the modifier state, the dead-key composer, the key
streams and the console terminal. Two slow things ride inside it: the
terminal's ECHO, which can scroll a 1080p console, and the Caps Lock
LED, whose i8042 write busy-waits. Deferring them to just after
`irq_restore()` was tried and rejected in review: an IRQ key could then
re-enter `tty_input()` on the same terminal mid-echo, bytes reordered
around a dead key, and PS/2 and virtio gain nothing (their handler is an
interrupt gate). Linux's shape is a bottom half: atkbd sets LEDs from a
workqueue, and the tty layer pushes input from a work item
(`tty_flip_buffer_push()`). **Measure first, on the laptop**: how long
interrupts stay off for one echoed key at 1080p, and whether that shows
as input latency, before building a work-item mechanism this kernel does
not have yet.

### PS/2 LED writes with no 8042 busy-wait per Caps Lock -- probe like Linux's i8042 (retried CTR read, process context)

`i8042.c`'s `kbd_write()` waits for the controller's input buffer with a
bounded loop of status reads, and `key_event()` runs with interrupts off
-- so on a machine whose firmware decodes no 8042 at all, every Caps Lock
spends that whole loop with interrupts off. Two more costs of the same
missing probe: `mouse.c`'s `mouse_init()` runs its full PS/2 handshake
-- every step its own bounded wait, with interrupts off -- on the first
`win_input_poll()`; and a `kbd_write()` that times out leaves the LED
exchange (`g_led_state`) waiting for an ACK that never comes, so the
next stray ACK is taken as its reply.

A first fix (fad8259c, 72f47ac2, reverted) decided absence from one
write timeout and from a single command-byte probe with a time budget,
and was rejected in review: with the PIT as clocksource there is no time
bound with interrupts off; a controller slow at boot became a
permanently absent keyboard; a key byte landing during the probe could
leave the output buffer full and the keyboard dead; and a wedged
controller cost the whole budget inside IRQ1. Linux's i8042 is the shape
to copy: probe from process context, before the IRQs are wired, with a
RETRIED control-register read and the output buffer flushed around it;
register the ports only then; and return the LED exchange to idle when a
write fails. Not measured on a machine without a controller -- none of
the test machines lacks one.

### Directory lookup is O(n)

Measured 2026-08-20 with `/bin/mkfiles`, on TFS3, 5,000 files in one
directory:

- **Creating is flat.** 2,500 ms per 250 files for all twenty batches,
  first to last -- 10 ms per file, with no visible dependence on how
  many entries the directory already had. The per-file cost is the
  journal and the write-back, not the directory.
- **Looking up is not.** The verify pass, which opens each file by
  name in order, went from 80 ms per 250 at index 3,000 to 150 ms per
  250 at index 5,000 -- time per lookup growing with position, which
  is a linear scan of the directory.

It is invisible at the ~300 entries anything else in this repo creates
and obvious at 5,000, which is the argument for the tool existing: this
was not reachable by typing `touch`.

Not yet a bug entry because nothing is misbehaving -- it is a design
limitation with a measurement attached. What it costs is any workload
that opens many files in a large directory. The usual answers are a
hashed directory (ext4's htree, NTFS's B+ tree) or keeping directories
small; TFS3 has neither today.

(`ls` on such a directory stopped at `SYS_LISTDIR_MAX` (256) until
2026-10-14; it pages now, through `base/ulistdir.h`.)


## The toolkit repaints only INVALIDATED widgets, and a present's damage comes from that, not a frame diff

`uapp` repaints a client's whole buffer every frame and keeps no record of
what changed, so the present's damage rects (`struct win_damage`) are found
by comparing the new buffer against the last presented one row by row
(`uregion_diff()`). That is correct by construction, but it costs a pass over
the buffer per present on top of the full repaint itself.

What Qt (`QWidget::update(rect)`) and GTK (`gtk_widget_queue_draw_area()`)
do instead: a widget INVALIDATES the area it needs redrawn, the next frame
repaints only the invalid region, and the damage handed to the compositor
(`wl_surface.damage_buffer`, DXGI `Present1`'s dirty rects) is that region --
a by-product of repainting less rather than a second thing to keep true.
Declaring damage without that would be an unchecked claim: one missed call
leaves stale pixels with nothing failing.

So the shape is: `uui_widget` ops gain an invalidate path (the caret, a
hovered row, a text edit), the router repaints only invalid widgets, and the
frame diff stays behind as a DEBUG verifier the way the WM's damage verifier
checks the compositor. The trigger is a measurement, not this entry: after
the compositor's visible-region change is on the laptop, time a typed key in
a large Notepad from repaint to present; if the client side dominates, this
is next.


## `Terminal=true` on a `.desktop` entry

Every `.desktop` entry today is a GUI program: `Exec=` names a binary
that opens its own window. A genuinely terminal-shaped program -- `edit`,
`tosh`, `less` -- has no way to appear in the Start menu, because
launching it would spawn a process with no window and stdout going to a
console nobody can see.

freedesktop's answer is a `Terminal=` key: `false` (the default) means
"GUI program, launch it directly", `true` means "this is a terminal
program -- run it inside a terminal emulator". SaunaOS has the emulator
already (`/bin/wm/apps/terminal` runs `/bin/tosh` on a pty), so the work
is the key, the parse, and having the desktop spawn the Terminal with a
command to run instead of the shell.

**This is NOT how a GUI app's diagnostics should be shown.** The question
came up as "should DOOM open a terminal to show its startup text?", and
the answer is no -- no desktop does that, and it would put a window in
front of the user on every launch to show `Z_Init:` lines nobody asked
for. DOOM's output goes to the console like any other program's and is
readable after `Exit to shell`. `Terminal=` is for programs whose
INTERFACE is a terminal, which is a different thing.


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


## Nothing automated covers stdio's flush-before-a-blocking-read

`flush_stdout_for_read()` in `userland/libs/libc/stdio.c` is what makes
`printf("Enter a number: "); scanf("%d", ...)` show its prompt before
the program blocks -- C11 7.21.3p3, and what glibc and MSVC both do.
`docs/decisions/build.md` has why it exists.

The only demonstrator was `/bin/sum` when that was a two-number scanf
demo; it is a checksum calculator now. `userland/tests/stdio_test.c`
covers buffering, `ftell` across a buffer boundary and the exit-time
flush, and cannot cover this: observing it needs a stream whose reader
BLOCKS and a `stdout` the test can read back afterwards, and the console
is neither -- reading it back would mean OCR on a framebuffer.

**The manual reproduction**, at a `$` prompt, is a four-line program:

    #include <stdio.h>
    int main(void) { int n = 0; printf("Enter a number: ");
                     scanf("%d", &n); printf("got %d\n", n); return 0; }

Correct: the prompt appears, then the program waits. Broken: a blank
screen while it waits, and both lines together at exit.

What would close it: a pty. `SYS_OPENPTY` exists, so a test could put a
child on one, read the master, and require the prompt to arrive before
the child's read returns -- which is the real shape of the property and
is a test worth having for more than this one flush.


## `/bin`'s output moves from `sys_print` to stdio

**Deferred deliberately on 2026-09-01, with the analysis done.** The
work is small and the risk is not, so it wants its own change rather
than riding on another.

`sys_print(s)` is `strlen` plus `write(1, s, n)` (`userland/libs/rt/sys.c`).
`fputs(s, stdout)` is the same thing under the name every C programmer
knows, which is what CLAUDE.md's "write C library names" rule asks for.

**The size of it**, measured rather than guessed: 212 `sys_print` calls
across 34 programs in `userland/utils/` -- 106 passing a string literal,
97 passing a variable -- plus 283 `snprintf` calls across 44 programs,
most of them formatting into a buffer that is then printed. That second
pattern is the interesting one:

    char line[96];
    snprintf(line, sizeof line, "  inode:    %llu\n", n);
    sys_print(line);

collapses into one `printf()` **and deletes the scratch buffer**, which
is a frame-size win as well as a readability one -- `/bin/wget` is
already over the 2 KiB ring-3 budget.

**WHY IT IS NOT A BLIND SWEEP.** tolibc's stdout is line-buffered on a
terminal and FULLY buffered otherwise (`userland/libs/libc/stdio.c`'s
`decide_buffering`). Four consequences, and the last two are why this
waits:

- On a terminal: identical, since every one of these lines ends in
  `\n`.
- Through a pipe: output batches and flushes at `exit()`. That is MORE
  correct, not less -- coreutils behaves exactly this way -- and it
  turns hundreds of syscalls into a handful.
- **A fault before `exit()` loses buffered output.** With `sys_print`
  it is already on the wire. That matters most for the message printed
  just before something goes wrong, which is the one worth having.
- **Ordering against fd 2 changes.** fd 2 is the kernel log for a
  process with no terminal, so such a program's stdout can appear after
  kernel lines written during it. Several test tools read both.

**The shape to build**, when it is built: convert ordinary output, keep
`base/cmd.h`'s `cmd_fail`/`cmd_usage` on the raw unbuffered write with a
stated reason beside the stream reason already there, and leave
`userland/apps`, `wm` and `fm` alone -- their 25 calls are diagnostics
from processes with no terminal on stdout, so stdio's tty detection
picks full buffering and the readability payoff is not there.

**How to verify it**, and this is the part that makes it a change of its
own: every tool that parses the serial console has to be re-run, not
just the build. `preflight.sh`, then `gui_regress.py`, then the
console-driven half of `ondemand_sweep.py` (`ls`, `grep`, `stdin`,
`jobs`, `ctrlc`, `console`) -- an ordering change shows up there and
nowhere else.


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


## `uapp_relayout()`: invalidate the layout and flush ONE pass before the next paint, as `uapp_redraw()` already does for painting

`uapp` runs `uui_layout_run()` on exactly three events: the window
opening, a resize, and a font change. An app that MUTATES its own layout
tree gets nothing -- swapping which widget a container holds, or changing
a `uui_layout.count`, leaves every affected widget with the zero geometry
it was born with. `uui_meter_draw()` and friends return early on a
zero-sized box, so the page simply does not appear.

**It has bitten twice.** System Settings re-runs the layout by hand in
`apply_split()`. Task Manager's Overview tab drew nothing at all the
first time it was built, for the same reason, and now carries the same
manual call. A workaround being copied between apps is the signal.

**The fix is NOT to relayout every frame.** `natural_size()` measures
text, which measures glyphs, and a terminal repainting at speed would
pay that on every paint. Every comparable toolkit invalidates and
flushes once instead: Qt's `updateGeometry()`, GTK's
`gtk_widget_queue_resize()` against the frame clock, Cocoa's
`setNeedsLayout` plus `layoutIfNeeded`, and the browser's layout flush
before paint.

Toykit already has this shape for painting -- `uapp_redraw()` sets
`a->dirty` and one place clears it, and `uapp.h` describes the
coalescing as the point. The layout twin is a second flag, an
`uapp_relayout()` beside `uapp_redraw()`, and one `uui_layout_run()` in
the paint path guarded by it. Both existing manual calls then go away.

**The test that would have caught the original bug**: swap a container's
child, paint, and assert the new child reports a non-zero rect through
its `bounds` op.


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


## A transmit the driver refuses is a DROPPED frame

Measured 2026-09-09 on the RTL8156 bring-up: `net_device.transmit()`
returns -ENOSPC when every transmit buffer is still on the wire, and
the stack has no queue behind it, so the frame is simply gone --
`ifconfig` counts it as `tx … dropped`. With four buffers a 2.5 Gb/s
download refused a third of its own ACKs (654 of 2155 transmits for
1 MB), the peer read that as loss and retransmitted 40% of the data,
and a 16 MB fetch wedged. Sixteen buffers took the count to zero for
that load, which is a bigger bucket, not a fix: a burst larger than the
ring drops again, silently except for the counter. What a real stack
does is queue -- Linux's `qdisc` in front of the driver, and the driver
stopping the queue (`netif_stop_queue`) until a completion frees a
slot. The shape for SaunaOS is a small per-device transmit queue in
`net.c` drained on completion, so a refusal is a wait rather than a
loss; `e1000` and `r8169` have the same seam.


## Protecting kernel memory from device DMA

A device reads and writes PHYSICAL addresses. It never walks a page
table, so unmapping a page does not stop a DMA into it and the kernel's
own address space protects nothing — which is why FireWire and
Thunderbolt DMA attacks worked, and why Linux ships `intel_iommu=on` by
default on most distributions and Windows calls its equivalent Kernel
DMA Protection. Ordered cheapest first, and the split worth keeping in
mind is that **the first two DETECT a scribble after the fact; only the
third prevents one.**

- **DMA guard canaries.** A poison word either side of every DMA region,
  checked after the transfer that used it. Cheap, and it is the idiom
  this kernel already uses for kernel stacks (a guard page plus a
  canary), so it adds a mechanism nobody has to learn. What it cannot do
  is stop the write: by the time the canary is wrong the memory is
  already gone. Its value is turning a corruption that surfaces
  somewhere else entirely into a named fault at the moment it happens.

- **A DMA region registry.** Every `pmm_alloc_contiguous(...,
  PMM_ZONE_DMA32)` taken for a device records its owner and range, and
  the allocator refuses an overlap. This catches the ALLOCATOR handing
  the same physical range to two drivers, not a driver programming a
  device with a wrong address — a narrower fault than the canaries, and
  detected before any transfer rather than after. It is the shape
  `meminfo audit` already has for page-tables-against-allocator.

- **An IOMMU (Intel VT-d).** The actual prevention: parse the ACPI DMAR
  table, build per-device page tables, and map only what a driver
  explicitly hands the device, so a DMA outside that mapping raises a
  fault instead of corrupting RAM. The scaffolding is in place —
  `kernel/acpi/` walks tables already and the PCI layer names every
  device — and QEMU emulates one (`-device intel-iommu`), so it is
  testable headlessly rather than being hardware-only. The cost is that
  every driver's buffer has to go through a map/unmap seam, which is the
  DMA API Linux grew for exactly this reason.

**Why this is on the list.** A 16 MB download to disk comes back corrupt
about half the time (`docs/roadmap/bugs.md`), and the search for it spent a
session eliminating suspects one 16 MB fetch at a time. Any of the three
above would have answered "is something scribbling on memory it does not
own?" directly. Note the honest caveat: DMA overlap was suspected and
then RULED OUT for that bug, so this is not its fix — it is the
instrument whose absence made the question expensive to ask.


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


## An active overlay owns the CURSOR in the toolkit, so Notepad's per-app I-beam gate can go

The symptom: with Notepad's *Unsaved changes* modal up, the pointer over
the document behind it is still the text caret. A dialog that cannot be
clicked past must not leave the I-beam of the thing it is covering.

**IT BELONGS IN THE TOOLKIT, NOT IN THE COMPOSITOR, and the reason is
where a modal lives.** `uui_dialog` is drawn INSIDE the app's own window
-- a TWP client draws into its own buffer and nothing else, so there is
no such thing as a dialog window the compositor could see. The WM
therefore cannot know a client has a modal up; all it gets is a
`WIN_REQ_CURSOR` naming a shape. Only the client's own widget tree knows,
which is why this is `uui_route.c` and `uapp.c` and not `userland/apps/system/toywm/`.
X11 gets this for free because a cursor is a per-WINDOW attribute and a
modal is a window; Wayland pushes it to the client for the same reason
saunaos has to.

Three axes make a modal modal, and only two are wired: the CLICK (the
scrim answers `hit`, fixed 2026-09-14) and the KEY (`dlg_key` returns 1
for everything). The CURSOR is the third. `uui_router_cursor()` walks
straight through an active overlay to the widgets behind it, so a text
field nobody can reach still answers the I-beam.

The shape of the fix, from the attempt that was withdrawn (see
`docs/decisions.md`, kept and marked WITHDRAWN): stop the cursor
walk at an active overlay rather than falling through, and have `uapp`
keep what the app ASKED for separate from what the compositor was TOLD,
re-resolving the two every frame. **Per frame rather than per motion**
is load-bearing -- an app may name its cursor once and never again, and
a modal opening moves no pointer. `WIN_CURSOR_WAIT` must stay exempt: it
is an override rather than a property of what the pointer is over, so an
app that goes busy behind its own dialog can still say so.

**THAT ATTEMPT CRASH-LOOPED `toywm` ON THE BARE-METAL LAPTOP** and is
the entry in `docs/roadmap/bugs.md` -- read it first. It never misbehaved in
QEMU across seven GUI suites, and the open question is whether the
change caused the fault at all or merely perturbed a pre-existing
overflow in `render_scene` into firing.

Until it lands, Notepad gates its own I-beam on `uui_dialog_is_open()`
in `on_motion`, plus a `uapp_set_cursor()` where the dialog opens
(Alt+F4 and the X move no pointer, so a motion-only gate would leave the
caret until the mouse happened to move). **DELETE THAT WORKAROUND when
this lands** -- a per-app gate that outlives the general fix is how the
next app to draw its own region gets it wrong again. The Terminal is NOT
a second caller waiting on this: its I-beam is already gone before any
modal appears, which is its own entry in `docs/roadmap/bugs.md`.

`tools/tests/gui/notepad_client_test.py` asserts the BEHAVIOUR rather than the
mechanism -- the arrow over the modal, the I-beam back after Cancel --
so those two checks go green either way and are what should be run
against the next attempt.


## An automated check that ld-toy.so REFUSES an ABI mismatch

The refusal is real and was verified end to end, but BY HAND, and this
project's own rule is that a check nobody runs is a check that does not
exist. What was done once, and what the tool should do:

1. build normally, then copy a small dynamic binary (`hello` is ideal --
   it links libc and does nothing else)
2. find `__toy_abi_required` with `nm`, convert its vaddr to a file
   offset through the program headers, and patch the version dword to
   something the system does not provide
3. write it into a COPY of `disk.img` with `tools/build/tfs3_writer.py write
   <img> <file> /bin/hello_bad --at-lba 135168 --sectors 18739167`
   (there is no way to put a file into a running guest -- see the
   `vm.py` item)
4. boot that copy and run both: the patched one must exit 127 with
   `ld-toy: built for userland ABI N, this system provides M`, and the
   unpatched one must still run

Measured 2026-09-16: patched exits 127 with exactly that line, unpatched
prints its greeting. The second half is the part that matters -- a
refusal that also refuses good binaries is not a check, it is an outage.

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


## Close-all follow-ups: dialogs-first in close_batch, deferred close order, refusal logging, sweep skips

Left from the review of the Close-all / close-while-asking work
(2026-10-05), none of them a regression:

- **Dialogs first in `close_batch`.** End Task (`wm_end_task()`) asks a
  window's modal dialogs before their owner, so the owner is not refused
  for a dialog on its way out. Close all and the Leave page ask the
  listed (owner) windows only; they should ask each one's dialogs first
  the same way.
- **Deferred close order.** A close the event queue cannot take is
  parked (`WM_PEND_CLOSE`) and flushed by `wm_client_flush_pending()` in
  `windows[]` order -- owner before its dialog. Flush dialogs first, or
  hold an owner's close while its dialog's is still pending.
- **Refusal logging.** uapp logs `close refused -- a question is open`
  only for its own default refusal; an app's `on_close` refusal logs
  nothing. Log both, distinguishably (`devmgr_test` keys on the first).
- **Sweep skip reporting.** `gui_regress.py`'s "all clear" names a
  skipped tool with the literal "nothing judged" rather than the tool's
  own SKIP reason; `ondemand_sweep.py` should count a `DIRTIES_IMAGE`
  tool that exited 77 as having dirtied the image.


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


## Fullscreen savers draw on the display's own buffers (`UAPP_SCANOUT`), skipping the compositor's copy

A fullscreen client that never reads its surface back may set
`UAPP_SCANOUT` and be lent the display's buffers (`docs/design/scanout-design.md`),
so the compositor stops copying its window every frame. Desktop cube only
writes -- it restores its backdrop from its own copy -- so it qualifies;
the other savers probably do too, but each must be checked, since one that
blends reads the destination. The lease needs a cursor
plane today; a saver hides the pointer anyway, which is worth checking
against the lease policy before assuming it applies. Measure first:
`guictl compositor` on the ASUS at 1920x1080 with Desktop cube up, then
with the flag.


## A saver can animate out on wake -- asked to end with a deadline instead of killed, so Desktop cube can unfold

`wm_idle.c`'s `stop_saver()` sends SIGKILL on purpose: a saver that could
refuse would be a way to lose the machine, and Windows and XScreenSaver
both kill theirs. macOS fades out. The shape that keeps the guarantee is
ASK, THEN KILL: a close event the saver may answer with a short animation,
and a kill after a fixed deadline (around 300 ms) whatever it does -- the
same pattern as the Leave page's refusal handling, with no way to refuse.
Input during the animation must still reach nothing behind it.

### The File Manager lists a share on its UI thread, so a server that stops mid-listing freezes the window until the request times out

`uui_fileview_set_dir()` lists synchronously, as it does on a disk. On a
network share each listing is a round trip through smbfsd, and a server
that stops answering MID-listing holds the window for up to
`USERFS_WAIT_MS` (30 s). The common cases are covered: a share that is
not connected and whose server is down fails its connect in a few
seconds (smbfsd's `CONNECT_MS`) and the "not answering" dialog says so,
and smbfsd answers from memory for a few seconds after a failed connect.
Explorer has the same freeze on a dead mapped drive; Dolphin avoids it
by listing through KIO asynchronously. The fix here is the fileview
listing on a worker, as fm_search.c already walks.

### A share that needs a password asks only in the File Manager -- another app opening a file there gets an error, with no prompt

The Sign-in dialog is the File Manager's (`fm_network.c` over
`ui/uui_netshare.h`): it sees the share's state and asks. An Image
Viewer opening `/net/photos/x.jpg` before anyone has signed in gets
`no such file`. GNOME has the same split (gvfs asks the CLIENT app
through GMountOperation); a system-wide answer is a session agent that
smbfsd asks, as polkit's agent works. `smb login NAME` covers it from a
shell.

### Artwork visual styles

Scope C of the theming choice (2026-10-12; the maintainer: "B for now, but
add C to roadmap after done"). Colour themes (`docs/design/theme-design.md`) set
every role and a few frame styles drawn in code; a VISUAL STYLE would draw
the widgets and the window frame from the theme's own artwork --
nine-slice images per part and state, KDE's Aurorae (SVG window
decorations) and Windows' `.msstyles`. Every widget's draw path gains an
image path beside its colour path, the preview (`uui_themepreview`) learns
to draw from parts, and a theme file names a directory of them. The cost
Windows guards against by signing styles is real here too: a broken
artwork set is the part of a theme that breaks drawing rather than
colours, so a missing or bad part must fall back to the code-drawn look.

### Audit every app for square controls -- the rounded look of Paint's New picture dialog is the default

Asked for 2026-10-14. Paint's New picture dialog is the reference:
every control's corners follow the Corners setting
(`uui_control_radius()`), a spinbox is ONE rounded frame with a
frameless field inside, dialog buttons and the focus ring are rounded
(`uui_stroke_round_rect()`, which the focus ring now uses everywhere).
The audit walks each app and the toolkit for a control frame drawn with
`ugfx_draw_rect` or a hard-coded radius -- the dialog box's own 8 px,
swatch cells, colour wells, table and list selections -- and moves it
onto the shared frame. Screenshot each app at the default Corners and at
Large, and read the corner pixels rather than judging by eye.

**The theme sets the DEFAULT, and an app may still choose square.**
The radius a widget draws with comes from the theme and the Corners
setting unless the APP set one on that widget -- the shape colours
already have (`UUI_COLOR_UNSET` = the theme's). So each control gains a
corner field whose unset value means "the theme's", and an app that
wants a sharp-cornered control sets it to 0 and keeps it whatever the
theme says. A theme with square corners makes every UNSET control
square; it never rounds what an app made square on purpose.


## ARP entries that age out

From the 2026-10-04 network review, still true on 2026-10-15: `arp.c`
keeps every resolved entry ("NO RESOLVED ENTRY EXPIRES"), so a peer that
changes its MAC under an IP -- a replaced router, a VM moved between
hosts -- is unreachable until the cache is flushed by a reconfiguration.
Linux ages an entry to STALE and revalidates on use (neighbour
reachability); the smallest shape here is an age and one re-ARP before
trusting an entry older than it. The remaining review items that were
not fixed on 2026-10-15 are the four below and three entries in
`docs/roadmap/bugs.md` (NET-05, NET-08, NET-09 in the review's numbering).


## A network timer service

`tcp.c`'s header says it: retransmission and orphan reclaim run from
`tcp_tick()` inside `net_poll()`, which a blocked reader or the idle loop
calls. A busy machine with nobody reading a connection delays both.
Linux runs them from timers in softirq context. Not measured under load.


## A work budget for receive drains

`e1000.c`'s `drain_rx()`, `r8169.c`, `virtio_net_drain()` and
`net_poll()` drain until empty, so a queue refilled as fast as it drains
holds the interrupt or idle path. Linux's NAPI gives each poll a budget
and reschedules. No saturation test has been run.


## `SYS_SEND`/`SYS_RECV` on a stream socket, and `sendto` refused on one

`net_syscalls.c`'s `send_recv` rejects every `SYS_SEND`/`SYS_RECV`,
even on an established TCP socket, while `read`/`write` and stream
`recvfrom` work; and `net_sock_sendto()` falls past the ICMP case into
UDP output for a TCP socket. Dispatch stream calls to the stream helpers
and refuse `sendto` on a stream socket (`-EISCONN`/`-EOPNOTSUPP`).


## `net_register()` refuses an MTU the stack's 1500-byte frame and datagram buffers cannot carry

`net_register()` defaults a zero MTU and accepts anything else, while
`ipv4.c`'s datagram buffer is 1500 bytes and `eth.c`'s frame 1518. No
driver exceeds them today (CDC-ECM clamps to `NET_MTU`), so this is
hardening, not a live overflow.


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


## Count what every `/bin` command and daemon start costs (`strace -c`), and fix what reads far more than its job needs

Found by accident on 2026-10-19: one `config set` made 2,968 syscalls --
it enumerated the whole settings registry, reading every declaration,
twice -- and a GUI test timed out on it at a rate that moved with
unrelated binaries' sizes. The fix brought it to 51. The method that
found it is cheap and repeatable: `strace -c PROGRAM` gives an exact
count per syscall, so a command's cost can be compared with what its
job plausibly needs (one setting: a handful of files, not 150). Walk
`/bin` and the services init starts, record each count, and look hard at
anything that opens or lists far more than it names. Candidates already
seen: System Settings' first page lists every declaration; netd re-reads
`/etc/net.conf` on every pass; `config get` of a branch builds the whole
tree. A compiled settings index (its own item, under Runtime + interop)
is the structural fix for the first.


## Count what the idle desktop does per second -- disk reads, file opens, syscalls, wakes -- and make every poll earn its place

toywm wakes for the clock, the tray polls, the pings and its clients'
timers; each per-second poll is cheap alone and they add up, and some
read FILES (the tray's visibility re-reads `/etc/desktop.conf` on a
settings change). Measure an idle desktop -- syscalls and file opens per
second by source, `idle_cpu.py` for the CPU -- and turn a poll into a
generation compare or an event wherever the state can say it changed.
`docs/conventions` already prefers a generation compare to a poll; this
checks the code against it.


## A ceiling test for each hot path found, as `tests/settingcost_test` does for one setting -- counted, never timed

A time wobbles with whatever else the machine is doing, so a time-based
ceiling either flakes or is set so loose it catches nothing. A syscall
count of one command is exact. Each path the audit fixes gets a ceiling
several times its new count and far below its old one, in a `/tests`
program preflight already runs.


## The adapter switch on the Realtek USB NICs, as r8152 takes the chip down and up -- a PHY power-down left the 8153 dead

`net_device.set_admin` takes the PHY down on `r8169`, `aq` and `e1000`.
`rtl_usb.c` had one for a day (2026-10-19): it wrote BMCR's power-down
bit from its poll and restarted autonegotiation on the way back, and on
the ASUS's UE300 (RTL8153) the link came back UP at 1000M but no frame
passed -- DHCP unanswered through a `devctl disable`/`enable` rebind,
cured only by a replug. So the chip needs more than its PHY: Linux's
r8152 brings it down with `rtl8153_down()` (RX/TX off, the FIFO
drained, its own power sequence) and back with `rtl8153_up()`, and
FreeBSD's ure(4) re-enables RX/TX on every link-up, which the 8153 chip
file does not do today (the 8156's `link_changed` does). Proving it
needs the adapter in reach of hands: switching it off cuts any remote
session through it, so test it with a detached script that rebinds the
device if no traffic returns (`devctl`) -- and keep a replug ready.

- [x] ~~File Manager virtual folders (Trash, Recent, search, ZIP, folder sizes) still hold 256 entries each (`PANE_FILES`).~~ DONE 2026-11-04 (675c4d3f): the bin, an archive's folder and folder sizes grow to fit, search already did, and Recent lists its store's own bound (`URECENT_MAX`). The entry as written: A real folder lists whole since `uui_fileview` pages `SYS_LISTDIR_AT` into its own array (the File Manager once said "256 items (more)" for a copied Windows folder of 570 files). The virtual folders keep static arrays sized `PANE_FILES` in `fm_trash.c`, `fm_recent.c`, `fm_search.c`, `fm_archive.c` and `fm_sizes.c`; their `list` callbacks are now handed a growing buffer but stop at their own bound. Uncapping each means a growing array in its source (`docs/conventions/INDEX.md`, allocate and grow).

### Retro Launcher: a CD-ROM drive's walk off the window's thread -- a whole disc's tree, and a quadratic dedup

Found by the code review of 2026-11-01: `find_programs()` walks every
CD-ROM drive's whole tree on the window's thread at start, after a
folder change, on Options' OK and on F5, and `drive_entry()` compares
each .exe found against every program already listed. DK's disc (a few
hundred files) is quick; a full disc of thousands of files and hundreds
of programs is not measured. The shape: the walk where `w16 --check`
already runs, in the background, and the listed paths in a hash.


## Inflate straight into the output, libdeflate's shape -- a 1080p PNG is 142 ms on the ASUS (2026-11-02), Paeth and the byte sink left

Measured 2026-11-02 after 5377c7b0 took a 1920x1080 PNG from 371 to 142 ms
on the ASUS (bulk checksums, a loop per filter, a straight 8-bit path).
On the host with the tree's flags (25.8 ms) what is left is about a third
Paeth unfiltering, which is serial per pixel (libpng does it with SSSE3
across one pixel's bytes), and about two fifths inflate: `sink_byte()`
writes every byte to the 32 KiB window and the chunk buffer, and the
Huffman decode reads a bit at a time (puff.c's shape). `uinflate_into()`
already knows the whole output buffer, so it can decode into it and use
it as the window -- libdeflate's design -- with a table-driven decode.
Exactness is easy to hold: old and new must produce identical bytes, and
corrupt streams must still be refused (archive_hostcheck.py,
uimg_codec_hostcheck.py, the 305-file PNG corpus).

### w16: the Windows Tutorial traced on 3.11 itself -- what lights its photographed Open dialog (pages 33-37, docs/roadmap/bugs.md)

**Repro:** `wb_walk.py w16 start` and 32 `next` (saunaos-other/scripts/compare), then `shot`:
page 33's Open dialog is a photograph whose caption is white; the same walk on the
reference (`wb_walk.py ref ...`) shows it navy, and a click on it reaches the
Tutorial's "Click the Continue button" tip, so it is the photograph there too.

**What is established (2026-11-16).** w16's trace of the turn: CreateDialog
(template 100, parent `tutclient` 2003, owner `tutor` 2001), a posted
WM_USER to 2001, whose handler photographs Write, calls UpdateWindow(2003),
**SetFocus(2001)**, hides Write, then UpdateWindow(2017) and photographs
the dialog. 3.11's USER.EXE: SetFocus (internal 0x381d) activates the
top-level window through 0x3514, which sends WM_NCACTIVATE(FALSE) to the
dialog; DefDlgProc (USER.308) hands WM_NCACTIVATE to DefWindowProc. Six
probes on the reference VM read the dialog's caption white after
SetFocus(owner), the last a replica: a captionless WS_POPUP main window, a
child client as the dialog's parent, the Tutorial's template style and
font, Write's stand-in shown and hidden, the photograph routine's calls
in order from a posted WM_USER. The Tutorial's dialog procedure returns 0
for WM_NCACTIVATE, its CBT hook (0037:167d) allows HCBT_ACTIVATE and
HCBT_SETFOCUS, and no journal hook is in at the time.

**So the Tutorial runs a different path on 3.11** than w16's trace records
-- which photograph is taken when, or what precedes it -- and no probe
shows it. The next step is a trace on 3.11 itself: a copy of WINTUTOR.EXE
patched to log its photograph routine's steps (WritePrivateProfileString
spliced in), run on the reference VM.


## w16: the VB3 runtime's missing calls

WinTune 2.0 (Windows Magazine, 1995) is a Visual Basic 3 program. Its
VBRUN300.DLL imports 300 calls; on 2026-11-15 w16 lacked 19 (WaitMessage,
GetClassLong, GetMenuString, EndMenu, GetTabbedTextExtent, Get/
SetKeyboardState, GetUpdateRgn, CreateIcon, RemoveMenu, DestroyCursor,
GetCurrentPDB, FreeModule, GetCodeHandle, CreatePenIndirect, CopyMetaFile,
EnumMetaFile, PlayMetaFileRecord and CreateBrushIndirect, since written)
and its DLLs and VBX controls ~15 more (seven TOOLHELP calls,
ChooseColor, SetParent, ShowOwnedPopups, SetMenuItemBitmaps...). Before
those it stopped at start-up: its last resource runs 217 bytes past the end
of WT20.EXE (padding, accepted since), and VBRUN300 grows the program's own
DGROUP, makes local heaps in global blocks and reads the program's p-code
through AccessResource (all answered since). **It now stops at its Graphics
Server**: WTGRAPH.VBX's GSWDLL.DLL starts GSW.EXE with WinExec and then
looks in its own data segment for GSW.EXE's registration -- Windows 3.1
kept ONE copy of a DLL's data for every program using it, and each w16
program has its own. Two programs sharing one DLL instance is a design
question (several tasks in one w16), not a missing call.


## w16: count 3.1's HC_GETNEXT asks per event on real 3.11

**Modelled 2026-11-15 as two asks an event while the menus have the
keyboard** (input16.c's w16_journal_play(): 3.1's menu loop peeked, then
removed; the second answer plays, and a wait is asked again first) --
read off the Tutorial's hook and both of its outcomes on 3.11, not
counted there. Found on Windows Basics' page 30 ("When you open a menu, you
see a list of commands"). The Tutorial's journal hook (WINTUTOR.EXE
segment 19 at 0x3aa) moves to its next table entry on EVERY HC_GETNEXT,
not on HC_SKIP -- the docs say a hook should answer the same event until
it is skipped, and this one does not. Its table after Alt down and up is
Down, Down, Down-up, Down, Down (350 ms first), Down, and it unhooks at
the HC_SKIP after the seventh ask. w16 asks once per event, so every
Down lands and File's popup ends on Exit; 3.11's ends on Open..., so 3.1
asked more than once per event while its menu loop ran. Playing the
FIRST of every two asks fits (Down drops on New, the release, the Down
after the 350 ms wait reaches Open). The same model explains the page
lag found next: asked once, the hook ends at its seventh ask and posts
WM_USER+1, which turns no page; asked twice, it plays a Down up past its
table, marks itself done and posts the WM_USER that re-runs the page
script -- the page turns with the menu open, as on 3.11. To measure: a program of ours on real 3.11 counting the
asks per HC_SKIP with a menu open -- which needs "w16: the NASM samples
start on real 3.11" first.

- [x] ~~**A kernel fault on an AP is reported like one on the boot core.**~~ DONE 2026-11-20. `isr_dispatch()` sends a ring-0 exception on any core straight to `isr_dispatch_body()`'s report with no kernel lock, and `panic_begin()` stops every other core by NMI before the first line (`smp_stop_others()`, `CPU_STOPPED`); the panic store keeps the record. A core retaking its own spinlock panics on any core too. Proven by `panic_store_test.py --kind ap-gp-fault --cpus 3`, with and without `--boot-word smp=park`: before it, a parked core halted with no report, and a scheduling one reported while core 0 logged on through the countdown.
- [x] ~~**A `cpus` debug command.**~~ DONE 2026-11-20. `QUERY_CPUSTATE` (`kernel/arch/x86_64/smp_query.c`) is a record per known core -- state, the pid it runs, its kernel-lock depth and whether it holds the lock, its last tick's age, address and ring, the vector that wedged it, stray NMIs, and its calls and shootdowns with one pending flagged; the boot core's tick is its last clock event. `/bin/cpus [-v]` prints it (`docs/commands/cpus.md`), and the debug console's own `cpus` prints the same fill from the kernel for a guest where no program can start. KTESTs in `smp_query_test.c`.
- [x] ~~**A preemption-safety check on per-core reads (Linux's CONFIG_DEBUG_PREEMPT).**~~ DONE 2026-11-20. `make DEBUG_PREEMPT=1` makes `this_cpu()` and `spin_cpu_index()` log each call site that reads with interrupts on, the guard down, a process running and the APs scheduling (`kernel/proc/preempt_debug.c`); `this_cpu_raw()`/`spin_cpu_index_raw()` are the unchecked reads. Its first boot (KTEST on 4 cores) named nine sites. Fixed: `tlb_load_cr3()` recorded the space on the core it had left (a shootdown could then miss the core really running it), `sched_on_other_core()` could call a sibling on the core the caller had just left "not on another core" (the free-in-place case), and the wake path and `sched_kick_core()` compared against one core and flagged another. The two in `isr_dispatch()` are right on either core and read raw. After: no report in KTEST or the ring-3 suite (137/137) on a 4-core guest.
- [ ] **exec frees its other threads in place with no mid-call check.** `scheduler_exec()` waits only for siblings on other cores (`group_wait_off_cores()`), then `group_release_threads()` frees the rest where they stand -- a thread parked mid-call, or one holding an open-file description for a read (4d3f32c7's case), loses its frame: the hold leaks and the description never closes (a socket never sends its FIN). Older than tonight, found by the 2026-11-20 night's code review; not measured. `slot_free()` now logs "freed holding N open-file description(s)" when it happens. Linux's `de_thread()` kills the others and waits for them to leave; here that needs a death that ends a thread without ending the group, which SIGKILL to a thread does not do today.
- [ ] **A thread with a live syscall frame is mid-call to exit and kill (an in-call depth), not per resource.** Since `block_common()` switches inside the call (blocking stage 3) even a park at a call's entry keeps C frames, so anything a call takes before it parks leaks when the thread is freed in place. 4d3f32c7 counts open-file holds (`fd_holds`); the review's point (2026-11-20) is that the next per-call reference -- a path, a buffer, a mount -- would leak the same way. Linux never frees a task in place. An in-call depth set at entry and cleared on the way out, read by `group_parked()`, would cover them all and exec too; it makes every exit with a blocked sibling a deferred one, which wants measuring first.

- [x] ~~**SMP review minor findings.**~~ DONE 2026-11-20. (1) `mmap_fault_in()`'s and `uheap_fault()`'s "not served" line is one function, `mm_fault_unserved()`, at most a line a second with a count of what it held back; (2) `mmap_fault_try()` hands back the reason for each 0 it answers (out of memory, a shared object with no such page, an FS_OP, a file gone or unread, a region changed) instead of a global read after the unlock; (3) `acpi` says `(smp=park)` only when the command line has it, and otherwise that the kernel could not start the other cores scheduling; (4) `bkl_enter()` stores the slot it ran from its own struct (`bkl_slot`), resolved to a pid only by a lockup report or `cpus`; (5) `this_cpu_read()`/`this_cpu_write()` in `percpu.h`, which `SCHED_HERE_GET/SET`, `spin_cpu_index()` and `this_cpu_raw()` use. KTESTs in `mm_test.c` for (1) and (2), each red with its fix taken out; (3) was checked by hand on a default and an `smp=park` boot -- no QEMU setup parks a core under `smp=run`, so its third case has no test.

- [x] ~~**The ATA fault-injection KTESTs leak a failed write into the NEXT test.**~~ DONE 2026-11-21 -- there was no leak. `[atac]`'s injected failure recovers and passes; the later `atac: FLUSH FAILED` was a REAL cache flush that outran its bound. A flush from a caller that cannot park (the kernel context -- the failing run's was `service stop logd` from the debug console) got -1 from `sleep_dma_irq()` at once, and the poll after it had only `wait_not_busy()`'s 1 s pre-command bound, while a guest flush is a host `fdatasync` on a zstd-compressed btrfs `disk.img` (no `+C`, whatever `ata.c` claimed). tfs3 then stops `/` on the failed flush, as it should. Reproduced on the first `ktest_run.py --suite fs` run with a host `dd ... conv=fsync` loop on the same volume (`ata: cache flush FAILED after 101 ticks (still busy, status 0xc0, slept)`); with `FLUSH_WAIT_TICKS` (15 s, one deadline whether it slept or polled; libata's flush bound) 6 of 6 stressed runs passed, two of them with flushes of 104 and 116 ticks that the old bound would have failed. `ata: cache flush took N ticks` now names a slow one. The other two kernel-suite reds of those 20 preflights were not this (a spin lockup and a poll-for-exit check).


## A disk file's `read` that misses the cache, and its `write`, without the kernel lock: a lock-free handler that sleeps mid-call

What is left after the cached read went lock-free (2026-11-30,
`docs/design/smp-design.md` stage 7): a read the disk cache cannot answer
declines to the kernel lock, as every tfs3 and FAT32 write does. Both
sleep -- a disk wait, a commit wait, an inode lock -- so the caller needs
a real mid-call park without the kernel lock, at depth 0, with the
lock-free park's take-first hand-over the first shape to try, and the
block layer and each driver's submit and completion off the kernel lock
under it (FreeBSD's Giant removal went driver by driver). A write also
stages into the running transaction, allocates, and owes fswatch, image
cache and dirgen notes, each to audit. Still declining for every file,
too: strace and a sandboxed process, and the stall and kstack tables are
written under the kernel lock.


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


## The disk cache's one lock split -- 39-74% of its takes wait under four cached readers

`block_cache.c`'s spinlock (2026-11-30, `bcache` in `lockstat`) is taken
per 4 KiB page, twice for a hit (the page, then the counters), and moves
an inactive page to the active list on its second use. Under four copies
of `syscall_bench dir /var/tmp reads` on KVM's four vCPUs 39-74% of its
takes waited, the busiest run 30% held; on the ASUS 42-48%, 25-27% held. Linux's page cache looks pages up
in an xarray under RCU and takes no lock for a hit; the smaller step here
is a lock per hash bucket with the counters per core, and the LRU move
batched or skipped for a page already active.


## FAT32 and exFAT answering a cached read lock-free as tfs3 does (`read_range_nowait()`)

Only tfs3 sets `fs_ops.read_range_nowait`; `/boot` and a stick's files
still read through the kernel lock. The rules are the convention's
(`docs/conventions/storage.md`, "A `read_range_nowait()` writes nothing
of its volume"): `blkdev_read_cached()` for every sector, per-core scratch
in place of the mount's sector buffer, no FAT-chain cache filled.


## A lock-free scheduler event switching into a context that holds the kernel lock

An AP's lock-free scheduler event (`scheduler_ap_event_lockless()`,
`docs/design/smp-design.md` stage 7) switches only into a context saved at
kernel-lock depth 0 and declines otherwise, so with spinners shared with
the boot core only about 38% of an AP's events stay lock-free (KVM, four
vCPUs). Built 2026-11-21: switch in anyway, let the run-queue lock go,
then take the kernel lock for the incoming context (`bkl_switch_in()`).
Every AP event then went lock-free, and the KTEST suite panicked 2 runs
in 2 on core 1 during the `kmutex` tests -- `bkl: return to ring 3 still
holding it (depth 1)`, then RIP 0 -- and passed 2 in 2 with it taken
out. What differs: the core waits for the kernel lock on the OUTGOING
context's stack for as long as the holder keeps it, with the incoming
context already RUNNING. Which reader that breaks is not established.
To come back to with the wait widened on purpose and a KTEST that turns
red on it, as the interrupts-in-syscalls audit proved its windows.

**The candidate shape, 2026-11-22**: the lock-free pipe park met the same
wall (it never parked once while it declined, every next context being
at depth 1) and takes the kernel lock FIRST, on its own stack, before
anything is picked or marked, then picks again; the parker is saved at
depth 0 and `bkl_load_depth()` hands the lock on (`bkl_take_for_switch()`).
29760 of 32768 parks then went lock-free, KTEST and the ring-3 suite
clean. An event could do the same; what it must settle first is the
tick's acknowledgement (`ack`), which the event path sends before a
switch that may now wait for the lock.


## `SYS_PROC_INFO` takes the caller's size -- an older binary's buffer is overrun by an appended field

Found in review, 2026-11-27, when the login session's `session` grew the
struct to 136 bytes. The call takes no length, so the kernel copies
`sizeof` of ITS struct into the caller's buffer; each append since `ready`
has done the same. A program built against the SDK before an append --
nothing in the tree, which is rebuilt whole -- gets the bytes after its
struct overwritten on every call. `spawn_msg` has the mirror problem the
other way and was gated with a flag (`SPAWN_SESSION`). The shape that
removes it is Linux's `statx`-style: the caller passes its size and the
kernel copies the smaller (a new call number, since an old binary's RDX
is not a size).


## A release's upstream GPL source kept once, in one shared source Release, not re-uploaded per release

Maintainer's pick, 2026-11-26. v0.6.0 carries its GPL-3 binaries' upstream
tarballs -- GCC, binutils, GMP/MPFR/MPC, GNU make, ScummVM and its libraries,
about 357 MB, ScummVM 213 MB and GCC 103 MB of it -- as a dozen assets beside
its images (`tools/build/release_sources.py`), and every release would upload
the same files again. Picked: Debian's pool -- ONE long-lived GitHub Release
(a tag such as `third-party-source`) holds each tarball once per upstream
version; each SaunaOS release's notes list the files its images need and link
there, and `release_assets.sh` uploads only the ones missing. The tag's own
Source code archive keeps carrying the patches and build scripts. v0.6.0 is
left as it is. Declined: one bundle per release (one row, but the full size
again every time) and a sources git repository (GitHub refuses files over
100 MB in plain git, and ScummVM's and GCC's are both). Creating the Release
is outward-facing: confirm its tag name with the maintainer first.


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


## Firefox: what a port needs

Surveyed 2026-12-01, against the code rather than the docs. The C++
side is not the obstacle any more: GCC with libstdc++ shared, `dlopen`
with TLS in libraries (`userland/libs/ldso/ldso.c`), pthreads on
futexes, `fork`/`exec`/`posix_spawn`, shared-memory objects, SMP and
more than 4 GiB. What stands in the way is three projects, each large
on its own:

1. **Rust.** Mandatory for Firefox. A tier-3 target, a `libc` crate
   binding and a `std` port (threads, files, net, time) -- what Redox
   and Haiku each did.
2. **The POSIX depth a large port assumes**, all listed under Runtime +
   interop. The one that blocks the most is `poll()`: `sys/select.h`
   says the kernel cannot wait on several descriptors at once, and
   NSPR's `PR_Poll`, Necko's socket thread and the IPC layer's libevent
   loop are all built on it. Next is AF_UNIX `socketpair()` with
   `SCM_RIGHTS`: the parent and content processes talk over a socket
   pair and send each other shared-memory descriptors. Firefox's
   single-process mode is test-only, so this is not optional.
   mozjemalloc wants `madvise` and `MAP_FIXED` over a reservation;
   SpiderMonkey's WebAssembly traps out-of-bounds access in a SIGSEGV
   handler that rewrites the faulting context.
3. **A front end.** Firefox's widget layer has GTK, Cocoa, Windows,
   Android, UIKit and headless backends. Porting GTK3 means glib, cairo,
   pango, fontconfig and a Wayland or X11 GDK backend; a native
   `widget/saunaos` over the toolkit is smaller and is what an OS that
   is not Linux-shaped does. Software WebRender (SWGL) is what Firefox
   already runs on an unsupported GPU, so no GL is needed.

**What real systems do.** FreeBSD and OpenBSD run Firefox because they
are near-Linux: POSIX, X11/Wayland and GTK already there. The hobby
systems mostly took another road: Haiku ported WebKit, SerenityOS wrote
LibWeb (now Ladybird), Redox runs NetSurf. SaunaOS follows NetSurf for
now (`docs/design/browser-design.md`); this section records what the
other road costs, so it is chosen with the size known.

**Order.** The kernel and libc items first -- `poll()` and AF_UNIX pay
for themselves in every other port. Then the Rust target, proven with
small programs. Then SpiderMonkey's shell with the JIT off, the cheapest
check of the C++ and libc coverage. Then headless Firefox loading a
page, then the widget backend. Firefox is cross-built on the host;
building it on SaunaOS is not a goal.
