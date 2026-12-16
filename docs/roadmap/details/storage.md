# Roadmap details: Storage

The long form of the open items in [roadmap.md](../roadmap.md)'s **Storage**
section, each under a heading that is its item's title. A new item's details go
here too; [roadmap-details.md](../roadmap-details.md) is the index over this folder.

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


## Translations: English and Finnish first

**What exists (2026-11-04):** UTF-8 everywhere in ring 3, fonts that draw
ä, ö and å, and Regional formats' `setlocale()`/`nl_langinfo()` over
`/etc/locales`. No string is marked for translation. A rough count of
capitalised string literals found about 2,600 distinct ones in
`userland/` outside the ports, w16 and DOOM -- `userland/apps/` the
largest share, then `lib/` and `ui/`, the window manager, Settings --
plus the labels in `/usr/share/settings` and the Start-menu entries. The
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
