# fsck

**a `/bin` program.**

**Category:** Disk and filesystem maintenance

## Synopsis

```
fsck [-r] [PATH]
```

## Options

- `PATH` -- any path on the volume to check; the default is `/`. A
  relative path is resolved against the current directory, so `cd /boot`
  then `fsck .` checks the ESP. A path that does not exist is refused
  (exit 8) -- not a partition name: `fsck usb0p2` is `/usb0p2`, and
  `mount` shows where `usb0p2` is mounted.
- `-r`, `--repair` -- also fix what can be fixed without guessing.
  `fsck repair` means the same, the spelling the kernel's own messages
  use.
- `-h`, `--help` -- the options.

## Description

Walks every file's block tree against the free-block bitmap. On TFS3 it
also verifies inode checksums, link counts, `.`/`..` and every copy of
the superblock, and with `-r` reclaims files no name reaches and writes a
damaged or out-of-date superblock copy again. exFAT is checked for damaged
folders and for cross-linked and lost clusters, and never repaired. FAT32 (`/boot`, a USB stick) is checked for cross-linked
clusters and FAT entries pointing off the volume -- the two FAT copies
are NOT compared -- and is never repaired: a half-repair on the
partition holding the bootloader is worse than a report. What it finds
is reported as problems, not as an error. Read-only
unless `-r` is passed.

```
/$ fsck /boot
fsck: checked (read-only) fat32 on /boot
  records in use:        0
  blocks referenced:     7661
  ...
fsck: clean.
```

**THE CHECK RUNS IN THE KERNEL** (`SYS_FS_CHECK`), against the MOUNTED
volume, and this program prints it -- XFS's online scrub and `btrfs
scrub`, not e2fsck. The checker walks the backend's live state and
repairs through its journal, which a program reading the raw device
could only do on an unmounted volume, and the root is never unmounted.
It holds the volume's lock for the whole pass, so other programs'
reads and writes on that volume wait it out.

**On a terminal it shows how far the pass has got**, one line redrawn
in place and cleared before the result, e2fsck `-C`'s shape:

```
fsck: stage 2 of 3, compare the allocation maps: 18 of 28 groups (64%)
```

TFS3 reports three stages (walk every file, compare the allocation
maps, check link counts), FAT32 one; a captured stderr gets no line.

**Ctrl-C stops a read-only check part way**, with nothing changed and
exit status `32`. A repair is never stopped: `fsck -r` says so and runs
to the end, because half a repair is a volume in a state nobody chose.

**A repair takes back only what it could see.** If part of the tree will
not read -- a pointer table, a directory block, the inode a name points
to, the rest of a directory block after a broken entry, or a block a
directory's pointer no longer names -- the files behind it look leaked, so
the pass reports them and reclaims nothing, and changes no link count.
What would not read is the summary's `could not be read`, which is never
"clean"; `dmesg` says where. Nothing is reclaimed beside a double
allocation either: what looks leaked may be the damaged file's only copy. A bitmap that will not read stops the pass
(`8`) -- a repair reads them all before it changes anything. A check waits until nothing else holds a
file on the volume open mid-operation, so it can start a moment late.

**An out-of-range pointer to a file's data is cleared; one in a directory
or to a pointer table never is.** What it lost -- names, or up to 4 MiB of a
file -- is whole on the disk and would look leaked. `dmesg` names the inode:
copy what still reads, and delete the file. Pointer tables
are left alone while any block is double-allocated: a "table" shared
with another file is that file's data.

**Double-allocated blocks are reported, never repaired**: choosing
which of two files keeps a shared block destroys the other's data.
Delete one of the files instead.

**Every kind of problem is a line of the summary, and "clean" means all
of them are zero**: besides the block counts, free counts that disagree
with the bitmaps and link counts that disagree with the names found
(both fixed by `-r`), and names that reach a record failing its
checksum or a broken directory (`.`/`..` wrong, a corrupt entry chain,
a name holding `/`, a directory with two names or with no `.` or `..`, a
hole among a directory's blocks -- the names past it are found by nothing but
fsck). A `..` that names the wrong parent is put right (`directory
errors fixed`), unless some directory has two names: which parent is
real is then not known, so no `..` and no directory's link count is
changed. The rest are never repaired -- each fix deletes a name -- and
`dmesg` lists every one.

## Exit status

e2fsck's: `0` clean, `1` problems were found and all of them fixed, `4`
problems are left (always, for a double allocation, a damaged name,
leaks a partial pass would not take back, a part that would not read, an
out-of-range pointer in a directory or to a table, or a directory error other than a wrong `..`), `8` the check
itself failed -- a repair of a read-only mount, one that went read-only
after a disk error included (mount it again, or restart, and its journal is
replayed first), or a filesystem that can only report (`ramfs`, `fat32`,
`exfat`), `32` stopped by Ctrl-C (e2fsck's "canceled
by user request"). `2` is a usage error.

## When /bin is damaged

The kernel shell keeps its own copy, for the root only: `rescue fsck`
and `rescue fsck repair` ([`rescue`](rescue.md)). When no check runs it
says why -- a read-only root (`fsck: the volume is mounted read-only --
it can be checked, not repaired`), or that the check could not run,
with the reason in `dmesg`.

## See also

[`df`](df.md) for what is mounted where, [`sync`](sync.md) to flush the
disk cache, and [`dmesg`](dmesg.md) for what a check logged.
