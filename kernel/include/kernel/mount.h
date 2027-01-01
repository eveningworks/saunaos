#ifndef MOUNT_H
#define MOUNT_H

#include <stdint.h>
#include "fs.h"     // FS_PATH_MAX
#include "fs_ops.h" // struct fs_ops
#include "kmutex.h" // struct mount's lock

struct block_device;

// THE MOUNT TABLE: which filesystem answers for which part of the path
// tree. vfs.c used to hold one `g_fs` pointer and hand every call to
// it; this is what replaced it, and the reason is `/boot` -- a FAT32
// partition GRUB wrote, sitting on the same disk as a TFS3 root, which
// no amount of single-backend dispatch can make readable.
//
// WHAT REAL SYSTEMS DO. Linux keeps a tree of `struct mount`, looks up
// per path component while walking, and crosses a mount point when a
// dentry is one; the ESP is an ordinary FAT mount at /boot/efi with
// nothing in the driver aware it holds a bootloader. Windows makes a
// volume an object in the NT namespace and mounts it by drive letter or
// reparse point; its ESP is a real volume that simply has no letter.
// SaunaOS follows the SHAPE of the first -- a table, a longest-prefix
// lookup, a generic FAT driver -- and none of the size: no per-process
// namespaces, no bind mounts, no automounts, no fstab.
//
// THE FIVE RULES, decided up front because getting them wrong is
// silent (docs/decisions/storage.md carries the reasoning):
//
//  1. LONGEST PREFIX WINS, at a COMPONENT BOUNDARY. `/boot` claims
//     `/boot` and `/boot/grub/x`; it does NOT claim `/bootloader`.
//     Matching on a bare string prefix is the bug that would give one
//     filesystem another's files.
//  2. THE BACKEND IS HANDED A ROOT-RELATIVE PATH. `/boot/grub/x` on a
//     mount at `/boot` arrives as `/grub/x`, and the mount point
//     itself as `/`. A backend never learns where it is mounted, which
//     is what lets the same driver serve `/` and `/boot`.
//  3. MOUNTING OVER A NON-EMPTY DIRECTORY IS ALLOWED, AND HIDES IT --
//     Unix's rule. The directory must EXIST and be a directory (which
//     is Linux's rule, and the reason `ensure_layout()` creates
//     `/boot`); what was in it is untouched and comes back on umount.
//  4. AN OPERATION MAY NOT CROSS A MOUNT. rename() and link() take two
//     paths, and if they resolve to different mounts the call is
//     REFUSED rather than silently doing something else -- Unix's
//     EXDEV, and the reason `cp` exists.
//  5. `..` CANNOT ESCAPE A MOUNT ROOT, and costs no code: every path
//     reaching fs_* is already normalized with no `.`/`..` components
//     (see api/fs.h), so `/boot/..` is `/` before any mount is
//     consulted. That is a property to keep, not a check to add --
//     a backend that started accepting `..` would break it.
// THE MOUNT TABLE GROWS -- every stick plugged in can add a mount per
// partition. A backend with no limit of its own declares FS_MOUNTS_ANY.

// Per-mount flags. Read-only first, because it is the one every real
// system has and the one `/boot` genuinely wants.
#define MNT_RDONLY (1u << 0)
// Its disk went away (blk_device_gone()): read-only, every read reaches a
// driver that fails at once, and only unmounting is left to do -- which
// is what lets the block layer release the device.
#define MNT_GONE   (1u << 1)

struct mount {
    int used;
    char point[FS_PATH_MAX];        // "/" for the root, else "/boot" (no trailing slash)
    int point_len;                  // strlen(point); 1 for the root
    const struct fs_ops *fs;
    const struct block_device *dev; // NULL for a backend with no volume (ramfs)
    unsigned flags;                 // MNT_*
    int persistent;

    // This mount's backend state (fs_ops.h's state_alloc), or NULL for
    // a backend that declares none. It is what makes two mounts of one
    // backend two filesystems rather than one read twice.
    void *state;

    // ONE BACKEND CALL ON THIS VOLUME AT A TIME (vfs.c's FS_OP), and
    // never one lock for all of them: a /tmp call does not wait behind a
    // disk wait on /. Held across the call, which may sleep.
    //
    // THE SLOT OUTLIVES THE MOUNT, and both fields below are why. The
    // lock is never zeroed (a caller may be queued on it); `gen` changes
    // whenever the slot is emptied, so a caller that resolved a path
    // before an unmount -- and perhaps a remount into the same slot --
    // finds a different generation once it has the lock, and fails.
    struct kmutex lock;
    uint32_t gen;

    // Backend calls on this mount that are doing DEVICE I/O with the lock
    // dropped (mount_io_begin() below). Written with atomics, read by
    // mount_io_drain().
    int io_gaps;

    // Lock-free NOWAIT READS inside this mount right now, holding its lock
    // SHARED (mount_read_trylock()). One starts only while `lock` is free,
    // and every take of `lock` waits for them to leave -- they never sleep.
    int readers;

    // The op running under the lock asked FS_OP to run it again: it had
    // to wait for a per-object lock (mount_wait()), and waiting released
    // the volume lock, so what it looked up may have changed.
    int restart;

    // How far a check of this volume has got, and a stop asked of it --
    // written under the lock, READ WITHOUT IT (fs_ops.h).
    struct fs_check_live check;

    // A PASS OVER THE WHOLE VOLUME is running (a check or a repair): it
    // holds the lock for its whole length, which on a USB stick is most
    // of a minute. Raised BEFORE the lock is taken (atomics), so a
    // listing that sees it does not queue behind the pass.
    int long_ops;
    // The last usage fs_mount_usage() computed, which a listing reports
    // while `long_ops` is up rather than waiting -- a mount list is what
    // the compositor's drive tray polls, and it froze the desktop for the
    // length of a check (the ASUS, 2026-10-23). Written under the lock.
    uint64_t usage_used, usage_total;
    int usage_known;

    // On a REMOVABLE disk: the coarse tick at which a change made through
    // an open file first went unsettled (vfs.c's owe()), 0 when nothing
    // is owed, and the tick the last settle ended. Written under the lock.
    // Whose changes they are: stick_writers.h.
    uint64_t settle_owed, settle_last;

    // The FILE this mount reads its volume from (a disc image), "" when
    // it has a device or none. A struct's path: FS_PATH_STORED_MAX.
    char backing[FS_PATH_STORED_MAX];
    // And the same file by identity -- its volume and inode at mount time
    // -- for a name that ignores case (mount_backing_under()).
    const struct mount *backing_mount;
    uint64_t backing_ino;

    // WHO OWNS THIS MOUNT (users stage C): its ROOT's owner and mode and,
    // on a backend without FS_CAP_OWNER, every file's owner (Linux's FAT
    // `uid=`/`gid=`). Set at mount to the mounting process's effective
    // ids, 0755; changed by a chown/chmod of the mount point, in memory
    // only (a service re-applies it at every boot: tmpfs's 1777). THE ONE
    // EXCEPTION IS `/`: read from tfs3's root inode at mount, and a
    // chown/chmod of it is written there too.
    // Written under the mount's lock, read without it -- each is one
    // aligned word.
    uint32_t uid, gid;
    uint16_t root_mode;
};

// Lock one mount for a backend call; its state is behind it.
void mount_lock(const struct mount *m);
void mount_unlock(const struct mount *m);
// Takes it only if that needs no wait (kmutex_trylock()). For IDLE work,
// which must never wait: the kernel context cannot sleep, so a blocking
// take there spins behind a holder in a disk wait.
int mount_trylock(const struct mount *m);
// The lock SHARED, for a backend's read_range_nowait() (fs_ops.h): only if
// it is free -- no holder, none handed on -- and then every exclusive take
// waits until mount_read_unlock(). **INTERRUPTS OFF FROM ONE TO THE
// OTHER**, and refused (0, logged once) when they are on: a holder
// switched out would leave a taker spinning for it, perhaps holding the
// kernel lock the holder needs to run again. It
// neither sleeps nor writes any of the backend's volume state, and is
// invisible to lockdep. FreeBSD's shared vnode lock, at mount size.
int mount_read_trylock(const struct mount *m);
void mount_read_unlock(const struct mount *m);

// ---- device I/O without the mount's lock (fslock stage 3) ------------
//
// A backend may drop its mount's lock around a stretch of PURE device
// I/O -- a transfer into or out of the caller's own buffer that touches
// no per-mount state -- so other calls on the volume run meanwhile.
// Linux's direct I/O does the same without i_rwsem, counted by
// inode_dio_begin()/_end(), and truncate waits in inode_dio_wait().
//
//   struct mount_io g;
//   if (mount_io_begin(sbi, &g)) {        // the lock is dropped
//       ok = blkdev_read_sectors(dev, lba, n, buf);   // no sbi in here
//       if (!mount_io_end(&g)) return;    // the mount went: touch NOTHING
//   } else { ... the same I/O, still locked ... }
//
// begin() declines (returns 0, lock still held) unless the lock is held
// exactly ONCE by this caller and not under fs_exclusive_begin() -- a
// nested or excluded caller keeps it. end() retakes the lock and returns
// 0 if the mount was unmounted meanwhile; the backend must then return
// without touching its state, which is freed.
//
// **WHAT MAY NOT HAPPEN WHILE A GAP IS OPEN** is anything that would
// make its I/O wrong: freeing a block (a reader would return whatever
// the next owner writes there), unmounting, and exclusion's "nothing is
// at the disk". Each of those calls mount_io_drain() first -- it waits,
// holding the lock, for this mount's gaps to close. A gap decrements
// BEFORE it retakes the lock, which is what lets a lock holder wait for
// it without deadlock.
struct mount_io {
    struct mount *m;
    uint32_t gen;
};

int mount_io_begin(void *st, struct mount_io *g);
int mount_io_end(struct mount_io *g);
void mount_io_drain(void *st);

// ---- calling ANOTHER filesystem from inside a backend ------------------
//
// A backend that reads a FILE rather than a device (iso9660: its image)
// must not hold its own lock while it does: the file's mount is usually
// its parent, and parent-before-child is the order. NOT a mount_io gap:
// exclusion drains those while holding every lock, and this one needs a
// lock to finish. So exclusion does not wait for it -- the call simply
// queues on the other mount's lock like anyone else.
//
// begin(): 1 the lock is dropped; 0 there is no mount (a volume being
// opened, nothing to drop); -1 it cannot be dropped (held more than once,
// or under exclusion) and the caller reads only if it holds the other
// mount's lock already (fs_lock_owner_at()). end() retakes it, 0 when the
// mount went meanwhile -- touch NOTHING of its state then. Nothing of the
// state may be USED across the gap either: copy what the call needs.
struct mount_drop {
    struct mount *m;
    uint32_t gen;
};
int mount_drop_begin(void *st, struct mount_drop *g);
int mount_drop_end(struct mount_drop *g);

// ---- waiting for a backend's own lock (fslock stage 4) ---------------
//
// A backend whose per-object lock is busy must not wait holding the
// mount's lock -- the holder may need it to finish. mount_wait() drops
// it, parks until scheduler_wake(chan), retakes it: 1 waited (and the op
// must now RETURN; mount_op_restart() makes FS_OP call it again), 0 it
// could not drop (nested, or under exclusion -- decide without waiting),
// -1 the mount went away meanwhile (touch nothing). mount_op_depth() is
// how deep the calling op holds the lock, which tags what it takes.
int mount_wait(void *st, const void *chan);
// The same, released by the timer at `wake_at_ns` if nothing wakes it
// first -- the caller re-tests its condition and its own deadline.
int mount_wait_until(void *st, const void *chan, uint64_t wake_at_ns);
int mount_can_wait(void *st);   // would mount_wait() be able to drop the lock?
void mount_op_restart(void *st);
int mount_op_depth(void *st);

// A backend that released per-object locks says so, which is what a
// waiting fs_exclusive_begin() parks on.
void mount_locks_released(void);

// A SCRATCH state, for an operation on a volume nothing has mounted:
// probe, format, wipe -- pass `st` to the op. Returns 0 only when the
// backend could not allocate one. This is what lets `mkfs` point a
// backend at a foreign device without a mounted one noticing: nobody
// else's state is involved. Holds the filesystem lock from begin to
// end, because backends' per-call scratch is still module-level.
struct fs_scratch {
    const struct fs_ops *fs;
    void *st;
    int excl;        // mount_scratch_begin() took every mount's lock
};

int mount_scratch_begin(const struct fs_ops *fs, struct fs_scratch *sc);
// The same with NO lock, for a whole-volume job (a format, a resize) on
// a volume vfs.c has CLAIMED: nothing mounted on it, and nothing may
// mount it until the job ends (fs_volume_busy()).
int mount_scratch_own(const struct fs_ops *fs, struct fs_scratch *sc);
void mount_scratch_end(struct fs_scratch *sc);
// A format or resize holds this volume: mount_add() refuses it.
int fs_volume_busy(const struct block_device *dev);

// Which mount answers for `path`, and what the backend should be
// handed: `*out_sub` gets the root-relative path (rule 2), a pointer
// INTO `path` (or the literal "/" for the mount point itself), so it
// needs no buffer and is valid only as long as `path` is. Returns NULL
// only when nothing at all is mounted, which is a machine with no
// filesystem.
const struct mount *mount_resolve(const char *path, const char **out_sub);
// mount_resolve() for a caller holding NO kernel lock, which is what
// keeps a mount or unmount out of the table mid-walk: the walk sits
// inside the table's sequence count (Linux's mount_lock seqlock), and a
// change during it answers NULL -- decline, never "nothing mounted".
// `*gen` is the mount's generation, read inside the same window.
const struct mount *mount_resolve_lockless(const char *path, const char **out_sub,
                                           uint32_t *gen);
// For a KTEST: hold the table's count odd, as a writer of a slot does.
void mount_table_write_begin(void);
void mount_table_write_end(void);

// A mount's number, from 1: its slot's, so it is given again once the slot is
// empty, as Linux's anonymous st_dev is. 0 for NULL.
uint32_t mount_number(const struct mount *m);

// The root mount, or NULL. What fs_backend_name()/fs_is_persistent()
// answer for, since every caller that predates mounts means the root.
const struct mount *mount_root(void);

// Bumped by every mount and unmount; folded into fs_generation_of().
uint32_t mount_epoch(void);

// Iteration, for `df`, `/bin/mount` and the QUERY_FSINFO provider.
// mount_at() returns NULL past the end; the order is the order they
// were mounted, root first.
int mount_count(void);
const struct mount *mount_at(int index);

// ---- mounting and unmounting ---------------------------------------
//
// Both set *why to a short reason on failure -- a refusal a user can
// act on ("not a directory", "already mounted", "in use") is the whole
// point of a mount command, and a bare 0 would make every one of them
// read the same.

// `dev` may be NULL for a backend that needs no volume (ramfs).
// `fstype` names a backend, or is NULL to probe every one that could
// claim the device. `point` is a normalized absolute path that must
// already exist as a directory on whatever currently answers for it.
// `size_bytes` caps what the mount may hold, 0 meaning the backend
// decides. Only ramfs has anything to do with it (fs_ops.h's init).
int mount_add(const struct block_device *dev, const char *fstype,
              const char *point, unsigned flags, uint64_t size_bytes,
              const char **why);

// A no-volume backend that nothing probes for (userfs), with the state
// its owner already built. 1, or 0 and *why -- the caller keeps `state`.
// `backing` is the FILE it reads its volume from (iso9660's image), or
// NULL: while it is mounted that file cannot be deleted or renamed, its
// mount cannot be unmounted, and nothing may be mounted over it.
int mount_add_nodev(const struct fs_ops *fs, void *state, const char *point,
                    unsigned flags, const char *backing, const char **why);

// mount_add() of a device READ FROM A FILE (kernel/loop.h), probed like
// any volume, with `backing` -- that file -- held as mount_add_nodev()
// holds an image's.
int mount_add_image(const struct block_device *dev, const char *point, unsigned flags,
                    const char *backing, const char **why);

// Is `path`, or anything under it, the file a mount reads its volume
// from? Names that mount's point into `point` (cap bytes) when it is.
int mount_backing_under(const char *path, char *point, int cap);

// Refuses the root, and refuses a mount with an open file under it.
int mount_remove(const char *point, const char **why);

// A partition of the boot disk, by its 1-based number -- what
// `/bin/mount`'s device argument names, since this OS has no /dev.
// NULL if there is no such partition.
const struct block_device *mount_partition_device(int number);

// Boot-time, in two halves, and the ORDER is the point: the root has
// to be mounted before fs_init() can create `/boot` on it, and `/boot`
// has to exist before anything can be mounted over it (rule 3). So
// fs_init() runs mount_boot_root(), then its layout pass, then
// mount_boot_auto().
void mount_boot_root(void);

// Mounts what mounts itself: today, the boot disk's FAT32 ESP at
// `/boot`. Silent and harmless when there is no such partition, no FAT
// backend claims it, or `/boot` does not exist.
void mount_boot_auto(void);

// Re-read one disk's partition table and NAME the windows it describes,
// so `<disk>p<n>` becomes a device something can format and mount.
// Returns how many were named. Linux's BLKRRPART, and the same rule
// applies: the CALLER decides whether the disk is busy -- rescanning a
// disk the machine is running from would hand out windows over a
// filesystem in use, which is why sys_mkpart() only does it for a disk
// nothing is mounted from.
//
// IT REPLACES this disk's windows rather than adding to them: any that
// nothing is mounted from are released first. Adding was the original
// behaviour and it was wrong in a way that booted -- a partition that
// changed SIZE got a second window with the same name, and the stale one
// answered `blk_device_by_name()`, so `install` formatted the old window
// and left a 119 GB partition holding a 441 MB filesystem.
//
// A window something IS mounted from is kept, and then the table has a
// name that no longer describes what is on the disk -- which is why
// sys_mkpart() only rescans a disk nothing is mounted from.
// A BACKEND THAT HAS FOUND ITS VOLUME INCONSISTENT TAKES IT READ-ONLY.
// ext4's errors=remount-ro: once a journal holds work that could not
// be applied, a further write could reuse a block the journal still
// names, and only the next mount's replay can finish the job. The
// backend enforces its own refusal (it is the only writer); this is
// what makes the state VISIBLE -- df and mount report MNT_RDONLY.
// Silent about a device nothing is mounted from, which is the case at
// init() time, before the mount table has an entry.
void mount_force_readonly(const struct block_device *dev, const char *why);

int mount_rescan_disk(const struct block_device *disk);

// Re-run the boot probe after a format wrote a new filesystem.
// Returns 1 if `expect` ended up as the root backend. Drops every
// mount first: a reformat invalidates the root, and anything mounted
// under it was reached through a path the root owns.
int mount_reprobe_root(const struct fs_ops *expect);

// The ON-DISK backend registry, reached by name -- what `fsformat`
// resolves its argument through. ramfs is deliberately NOT in it (see
// mount.c), so `fsformat ramfs` finds nothing and refuses.
const struct fs_ops *mount_backend_named(const char *name);

// Which on-disk backend's probe claims `dev`, asked on a scratch state as
// the mount path asks; NULL when none does (or one that might is at its
// mount limit). For an operation on a volume nothing has mounted.
const struct fs_ops *mount_probe_volume(const struct block_device *dev);

// The wipefs rule: erase every OTHER backend's signatures from `dev`
// before formatting it with `target`, so nothing stale -- a primary
// the new format does not happen to overwrite, or a far-away backup
// superblock -- can outclaim the freshly written filesystem at the
// next probe.
int mount_wipe_others(const struct fs_ops *target, const struct block_device *dev);

// Hold EVERY mount's lock across a stretch that is not one fs_* call:
// a raw partition-table write, a KTEST that must see nothing else reach
// the disk, a legacy `run`, a change to the mount table itself.
// RECURSIVE, so fs_* inside it nests. Linux's freeze_super(), applied to
// every superblock at once.
//
// **THIS, NOT scheduler_preempt_disable(), IS WHAT KEEPS THE DISK
// QUIET.** A holder may be asleep in a disk wait, so the guard stops
// nobody who already got in -- and a guarded caller that then contends
// the lock spins forever (kmutex.c's might_sleep()).
//
// **THE LOCK ORDER IS PARENT MOUNT BEFORE CHILD**, and this takes them
// in that order. It is the order FS_OP calls nest in: an fs_list()
// callback on `/` may stat `/boot`, never the reverse, because a path
// under a mount point resolves to that mount or a deeper one.
void fs_exclusive_begin(void);
void fs_exclusive_end(void);

#endif
