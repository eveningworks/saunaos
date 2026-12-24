#ifndef KERNEL_FS_TFS3_INTERNAL_H
#define KERNEL_FS_TFS3_INTERNAL_H

// TFS3's on-disk format and per-mount state, shared by the files that
// make up the backend and by nothing else -- the userland/apps/system/toywm/ pattern
// (docs/decisions.md). Split along ext4's lines:
//
//   tfs3.c          volume I/O, caches, superblock, the read path, inode
//                   locks, probe/format/mount, the read ops, mount state
//   tfs3_alloc.c    bitmaps, the rollback log, TRIM, write-side block map
//   tfs3_journal.c  the transaction, the deferred transaction, inode staging
//   tfs3_write.c    write core, truncation, dirents, the mutating ops
//   tfs3_fsck.c     fsck
//   tfs3_resize.c   growing and shrinking an unmounted volume (ext4's resize.c)
//
// **EVERY FUNCTION HERE RUNS UNDER THE MOUNT'S LOCK**, exactly as it did
// as one file -- kernel/fs/CLAUDE.md has the rules; which file a helper
// lives in changes none of them. Helpers shared across files carry a
// t3_ prefix, since they are kernel-global now.

#include "fs.h"
#include "fs_ops.h"    // struct fs_check_live and the fsck_* progress helpers
#include "block.h"
#include "kpath_buf.h" // KPATH_SCRATCH_FOR -- t3_state's path scratch
#include <stddef.h>
#include <stdint.h>

// ---- format constants (docs/design/tfs3-design.md; tfs3_writer.py mirrors) ----

#define T3_BLOCK        4096u
// sectors per block. 64-BIT ON PURPOSE: `block * T3_SPB` is a sector
// number, and a 32-bit product wraps at 2 TiB though a block number
// (32 bits of 4 KiB) reaches 16 TiB.
#define T3_SPB          8ull
// The block layer's ADDRESSING unit, not the device's: a 4K-sector disk
// is still eight of these per block (block.h). Sub-block I/O below goes
// through blkdev_*_partial(), which is what keeps that true.
#define T3_SECTOR       512u
#define T3_SB_BLOCK     8u
#define T3_JH_BLOCK     9u
#define T3_GDT_BLOCKS   16u             // v1/v2's fixed table, and v3's floor (t3_v3_gdt_blocks())
#define T3_BPG          32768u          // blocks per group (one 4 KiB bitmap)

// The smallest a group may be. Every group is T3_BPG blocks except
// possibly the last, which may be SHORT -- ext2/3/4's rule, and what
// makes a filesystem smaller than 128 MiB possible at all. This floor is
// generous: one group's metadata is two bitmaps plus an inode table
// (~130 blocks at the default inode density), and a volume that cannot
// hold that plus a root directory is not a filesystem.
#define T3_MIN_GROUP_BLOCKS 512u
#define T3_INODE_SIZE   128u
#define T3_INODES_PER_SECTOR (T3_SECTOR / T3_INODE_SIZE)
// A backup region is one superblock copy plus a snapshot of the whole
// descriptor table: t3_backup_blocks(sbi) -- the table is volume-sized in v3.
#define T3_PTRS_PER_BLOCK (T3_BLOCK / 4u)

// THE ONE STATED MAXIMUM FILE SIZE. The format addresses 12 direct
// blocks plus one single, one double and one triple indirect table and
// nothing past that -- so an index beyond this made
// t3_map_get_or_alloc_tables() take the triple branch anyway and index a
// 4096-byte table with a slot number it has not got, and a big enough
// offset wrapped when narrowed to the uint32_t block index. Checked at
// every door rather than in one of them: write, truncate, the stepped
// write, the two mapping helpers, and an inode's own recorded size,
// since a corrupt inode must not be able to drive the walk either.
#define T3_MAX_FILE_BLOCKS ((uint64_t)12u + T3_PTRS_PER_BLOCK + \
                            (uint64_t)T3_PTRS_PER_BLOCK * T3_PTRS_PER_BLOCK + \
                            (uint64_t)T3_PTRS_PER_BLOCK * T3_PTRS_PER_BLOCK * \
                            T3_PTRS_PER_BLOCK)
#define T3_MAX_FILE_SIZE   (T3_MAX_FILE_BLOCKS * (uint64_t)T3_BLOCK)

// Does [offset, offset+len) fit? Written so `offset + len` is never
// evaluated: at these magnitudes it is the addition that overflows.
static inline int t3_range_fits(uint64_t offset, uint64_t len) {
    return offset <= T3_MAX_FILE_SIZE && len <= T3_MAX_FILE_SIZE - offset;
}

// ---- the two journal geometries -------------------------------------------
//
// The journal is a fixed region between the superblock and the group
// descriptors, so its size is a LAYOUT choice, not a tunable: growing
// it pushes the GDT and group 0 outward, which moves every block group.
// Hence a version, and hence two complete constant sets rather than
// free parameters in the superblock.
//
// Keeping each version's geometry constant is what preserves the
// property the fixed-size GDT exists for -- a reader whose primary
// superblock is unreadable can still find the backups, because there
// are only two possible values of group0_start to try (see
// load_superblock()). A superblock DOES carry the journal/GDT/group0
// offsets, but only as fields a mount VALIDATES against the version's
// constants; they are never believed on their own.
//
// v1 (Milestone 15) held four 4 KiB slots, which is enough for every
// operation that touches at most two dirents and two inodes. A rename
// that MOVES a directory needs five (both dirents, the child's "..",
// and both parents' link counts) and so could not be expressed at all.
// v2 gives 32 -- 128 KiB of journal, a rounding error against a 9 GiB
// volume -- so slot pressure stops being a design constraint on
// operations for the foreseeable future. See docs/decisions.md on why
// this is not ext4's circular log.
#define T3_V1_JDATA     10u
#define T3_V1_JSLOTS     4u
#define T3_V1_GDT       14u
#define T3_V1_GROUP0    30u

#define T3_V2_JDATA     10u
#define T3_V2_JSLOTS    32u
#define T3_V2_GDT       (T3_V2_JDATA + T3_V2_JSLOTS)      // 42
#define T3_V2_GROUP0    (T3_V2_GDT + T3_GDT_BLOCKS)       // 58

// v3 (2026-10-20) keeps v2's journal and makes the descriptor table as
// big as the volume needs: v2's fixed 16 blocks hold 4096 groups, 512
// GiB, and format() silently left the rest of a larger disk unused. The
// table's size is a function of the VOLUME SIZE alone
// (t3_v3_gdt_blocks()), so the positions still derive with no superblock
// in hand -- and up to 512 GiB it is 16, v2's exact geometry.
//
// v3 also stops formatting what nothing uses yet (ext4's uninit_bg +
// lazy_itable_init): a group descriptor can say its bitmaps were never
// written (T3_BG_*_UNINIT -- they are then DERIVED: metadata in use, the
// rest free) and how much of its inode table has been zeroed
// (itable_used). A format writes the superblock, journal, descriptors,
// group 0 and the backups -- a few MiB on any size of disk.
#define T3_V3_JDATA     T3_V2_JDATA
#define T3_V3_JSLOTS    T3_V2_JSLOTS
#define T3_V3_GDT       T3_V2_GDT

#define T3_BG_BLOCK_UNINIT 0x1u  // block bitmap never written: derive it
#define T3_BG_INODE_UNINIT 0x2u  // inode bitmap never written: all free

#define T3_JSLOTS_MAX   T3_V2_JSLOTS

#define T3_VERSION      3u  // what format() writes
#define T3_VERSION_MIN  1u  // oldest version this kernel still mounts
#define T3_INO_ROOT     1u

#define T3_TYPE_FILE    0u
#define T3_TYPE_DIR     1u
#define T3_TYPE_SYMLINK 2u

// What a mode of zero means -- an inode written before this field
// existed, which is most of them on any disk that predates it.
//
// **0755 FOR EVERYTHING, INCLUDING PLAIN FILES, AND THE REASON IS A
// MEASUREMENT RATHER THAN A PREFERENCE.** It was 0644 for files, which
// is what a Unix umask of 022 produces -- and on real hardware that
// made dash unable to run ANY external command. The laptop's files are
// written by `remote.py sync` THROUGH THIS KERNEL rather than by the
// host seeder, so every one of them got 0644, and dash's exec path
// stats a candidate and refuses a file with no execute bit (EACCES).
// QEMU never showed it: there the seeder sets /bin to 0755.
//
// So the default is the permissive one. A single-user system with no
// login has no one to withhold execute FROM, and the alternative --
// a default that makes half the binaries on a machine unrunnable
// depending on how they got there -- is the "wrong answer is worse
// than an absent one" failure this field was added to avoid.
// `chmod` is what sets anything narrower, and the seeder still marks
// data files 0644 where it knows better.
#define T3_MODE_DEFAULT(type) ((void)(type), 0755u)
// A mode SET ON PURPOSE, kept in the stored word's top bit: a stored 0
// reads as "never set" (T3_MODE_DEFAULT), so without the mark a
// `chmod 000` read back as 0755 -- a file nobody may open that everyone
// could. An older kernel reads the bit as part of the mode and masks
// it off at 07777, as every caller does.
#define T3_MODE_SET 0x8000u

// Deeper than any caller can currently express (every fs.h caller
// holds FS_PATH_MAX=64 buffers), but the format has no path cap, so
// this backend's own working buffer is roomier on purpose.
#define T3_PATH_BUF     FS_PATH_MAX
#define T3_NAME_MAX     255
#define T3_LINK_MAX     0xffffu   // the inode's links field is 16 bits: EMLINK past it

#define T3_SB_READ_RETRIES 3 // same transient-DMA-miss reasoning as TFS2's

// Bytes-per-inode for format(): mke2fs.conf's ratios -- 16 KiB, 32 KiB
// ("big") from 4 TiB, 64 KiB ("huge") from 16 TiB. tfs3_writer.py uses the
// first; it never writes a volume that big.
#define T3_BYTES_PER_INODE 16384u
static inline uint32_t t3_bytes_per_inode(uint64_t vol_blocks) {
    uint64_t bytes = vol_blocks * T3_BLOCK;
    return bytes >= (16ull << 40) ? 65536u : bytes >= (4ull << 40) ? 32768u : T3_BYTES_PER_INODE;
}

// v3's descriptor table, in blocks: enough for every group a volume of
// `vol_blocks` can hold (counted as if group 0 started right after a
// table of zero size, an upper bound), never fewer than v2's 16.
// Groups covering blocks [from, blocks), rounded up. IN 64 BITS: a 16 TiB
// volume is 0xFFFFFFFF blocks, and the rounding wrapped it to 0 groups.
static inline uint32_t t3_groups_over(uint32_t blocks, uint32_t from) {
    return (uint32_t)(((uint64_t)blocks - from + T3_BPG - 1) / T3_BPG);
}

static inline uint32_t t3_v3_gdt_blocks(uint32_t vol_blocks) {
    if (vol_blocks <= T3_V3_GDT) return T3_GDT_BLOCKS;
    uint32_t gc = t3_groups_over(vol_blocks, T3_V3_GDT);
    uint32_t n = (gc + T3_BLOCK / 16 - 1) / (T3_BLOCK / 16);
    return n > T3_GDT_BLOCKS ? n : T3_GDT_BLOCKS;
}

// ---- state --------------------------------------------------------------

struct t3_vol {
    // THE DEVICE, not "the active device". TFS3 is handed its volume by
    // fs_ops.init() now, because with a mount table there is no single
    // active device it could correctly assume -- a TFS3 root reading
    // blk_root() while /boot is mounted reads the ESP. Linux's
    // super_block->s_bdev. The base_lba stays 0 in practice (the
    // partition window is in the device, block_part.c), and the field
    // survives because a flat volume seam is what makes a KTEST able to
    // point this backend at a slice of anything.
    const struct block_device *dev;
    uint64_t base_lba;
    uint64_t sector_count;
};

// A descriptor in RAM. On disk (16 bytes): free blocks, free inodes,
// then -- v3 only, zero in v1/v2 -- flags (16 bits) and itable_used (16
// bits), and a checksum over the first 12.
struct t3_gd {
    uint32_t free_blocks, free_inodes;
    uint32_t flags;        // T3_BG_*
    // Inode slots below this are zeroed or real; above it the table was
    // never written and may hold anything (a previous filesystem's bytes).
    // A multiple of a table block's slots; sb.ipg for v1/v2.
    uint32_t itable_used;
};

#define T3_BMAP_BLOCK 0u
#define T3_BMAP_INODE 1u
#define T3_BMAP_KEEP  32u   // clean bitmaps kept per mount: 128 KiB
struct t3_bmap {
    uint32_t g, kind;          // which group, T3_BMAP_*
    uint32_t used;             // bm_tick at the last lookup
    int dirty;
    int bad;                   // would not read: the group counts as full, and is not re-read per bit
    uint64_t bad_at;           // coarse_ticks() of that read; retried a second later
    uint8_t *data;             // T3_BLOCK bytes
};

// ---- PER-MOUNT STATE -----------------------------------------------
//
// Everything that describes ONE VOLUME lives in here. The mount table
// allocates one per mount (fs_ops.h's state_alloc/state_free) and every
// op is handed it; inside, it travels as `sbi`, Linux's name for a
// superblock's private info.
//
// WHAT MUST STAY TRUE: a per-volume field belongs IN here. One left
// outside is shared by every mount, and the symptom is one filesystem's
// metadata written onto another with no error anywhere. The scratch
// below is the deliberate exception, and says why.
#define T3_NCACHE 16
#define T3_NCACHE_NAME 48

struct t3_inode {
    uint8_t type;
    uint16_t links;
    uint64_t size;
    uint64_t created, modified;
    uint32_t ptrs[15]; // 12 direct + single + double + triple
    // **PERMISSION BITS, AND ZERO MEANS "NOT SET" RATHER THAN "NO
    // ACCESS".** Stored at offset 92, inside the range the checksum has
    // always covered (bytes 0..87 and 92..127) and which every version
    // of this format has written as zero. That is what makes this an
    // extension and not a format revision: an inode written by an older
    // kernel reads back mode 0, and an inode written with a mode still
    // validates against an older kernel's checksum, because that kernel
    // already folds 92..127 in. No version bump, no migration, and
    // T3_VERSION_MIN is untouched.
    //
    // A zero is answered with mode_default() at read time, so a disk
    // that predates this field behaves exactly as it did.
    uint16_t mode;
    // `modified`'s NANOSECONDS, at offset 96 -- `mode`'s trick again: in
    // the checksummed range every version has written as zero, so an
    // older kernel validates the inode and reads whole seconds, and an
    // inode it rewrites comes back with 0 here, a time a little earlier
    // than it was and never a wrong one. No version bump. make orders a
    // header edited in the same second as its object by this field.
    uint32_t modified_ns;
    // THE OWNER AND GROUP (users stage C), at 100 and 104 -- `mode`'s
    // trick a third time: zero is what every older kernel wrote there,
    // and zero is root, so a disk from before is root's and boots.
    uint32_t uid, gid;
};

// THE DIRECTORY INODE CACHE (Linux's icache, for directories only):
// every path walk reads an inode per component, and a create walked its
// path five times, re-reading the root and its parent from disk each
// time. Kept coherent by rule, not by snooping writes: an inode is only
// ever CHANGED through t3_txn_stage_inode(), which forgets its entry
// and records it, and the transaction forgets every inode it staged
// AGAIN when it ends -- committed or not -- because a read in between
// sees the OLD disk copy (only a deferred transaction's images are
// visible to reads) and may have cached it. Nothing else is evicted, so
// the root and a parent survive a create's commit; a failed commit and
// a mount drop everything. A file's inode is not cached: it changes on
// every write.
#define T3_ICACHE 8
#define T3_TXN_INO 16   // inodes one transaction remembers; past it, drop all

// THE RESOLVED-PATH CACHE. Sized 64 bytes because `fs.h`'s FS_PATH_MAX
// is 64, so every path arriving through the VFS fits; a longer one
// (T3_PATH_BUF is 256, for internal use) is simply not cached, which is
// correct and merely not fast. 16 entries at 72 bytes is ~1.2 KiB per
// mount, against a mount that costs ~7 KiB.
#define T3_LCACHE 16
#define T3_LCACHE_PATH 64

#define T3_RCACHE_LEVELS 3
#define TRIM_QUEUE 64

// The allocation rollback log (t3_alog_begin()): one per mount, armed
// around one op; an op that drops the lock with it armed parks it.
// `tbl` is every pointer table the op wrote back while armed: a table
// that already belonged to the file can be on disk pointing at blocks
// the rollback frees, and t3_alog_rollback() scrubs those pointers.
struct t3_alog {
    uint32_t *v;
    uint32_t n, cap;
    uint32_t *tbl;
    uint32_t tn, tcap;
    uint32_t nospace0;   // nospace_gen at the begin: did this op run out?
    int active;
    int overflow;
};

// WHAT A BATCHED DELETE WILL FREE, once the transaction it staged into
// has committed (jbd2's "freed blocks wait for the commit"; ext4 keeps
// the same list per transaction in mballoc). Until then the bitmap still
// marks every block and the inode used, so nothing can reuse them -- a
// crash before the commit replays a volume where the file is still there.
// The blocks are listed at delete time, so releasing them reads nothing.
struct t3_frun { uint32_t start, len; };
struct t3_pfree {
    struct t3_pfree *next;
    uint64_t ino;              // 0: blocks only (a rewrite's old blocks)
    uint32_t n, cap, blocks;   // runs used, allocated; blocks in them
    uint32_t limit;            // the most blocks it may list (the volume's), 0 = no limit
    struct t3_frun *runs;
};
// One transaction's list. A record is linked in only once whole, so
// moving, splicing and dropping a list never allocate.
struct t3_pflist { struct t3_pfree *head, *tail; };

struct t3_state {
    struct t3_vol vol;
    int mounted;

    // THE VOLUME IS IN ERROR AND MAY NOT BE WRITTEN. Set when a
    // committed journal transaction could not be applied, and when a
    // replay left one outstanding: in both cases the journal names
    // blocks that a further write could reuse, and the next mount has
    // to be able to replay it. ext4's errors=remount-ro.
    int readonly;

    struct {
        uint8_t version;
        uint8_t flags;
        uint32_t total_blocks;
        uint32_t bpg, ipg, gc;
    } sb;

    // The active format version's geometry, set by
    // set_geometry_version() before anything reads a structure whose
    // position depends on it. All four are constants per version (see
    // the T3_V1_*/T3_V2_* sets above); they are variables only because
    // two versions are mountable. state_alloc() seeds them with v1's.
    uint32_t group0, gdt_block, jdata_block, jslots;
    uint32_t gdt_blocks;       // the descriptor table's size: 16, or v3's t3_v3_gdt_blocks()

    uint32_t itb;              // inode-table blocks per group
    int mounted_from_backup;   // primary superblock was bad at mount; fsck repair restores it
    uint32_t meta_off;         // first data-ish block offset within a group (2 [+cksum] + itb)
    struct t3_gd *gd;          // free-count caches, sb.gc entries

    // THE BITMAPS ARE CACHED, NOT RESIDENT: a group's block or inode
    // bitmap is read when an allocation, a free or fsck first touches it,
    // and a clean one is dropped once T3_BMAP_KEEP are held -- ext2/3's
    // shape, where only the descriptors stay in memory. Holding every
    // bitmap was 8 KiB per 128 MiB group, 466 MiB for an 8 TB volume.
    // Changed bitmaps are written through, UNJOURNALED, with the
    // set-before-use / clear-after-persist ordering that makes a crash
    // cost a leak, never a double allocation -- TFS2's exact discipline,
    // inherited deliberately (see the journal section). The "before" holds
    // only across a BARRIER: a drive may write the committed journal
    // header ahead of a bitmap it was handed first (alloc_unfenced). So a
    // DIRTY entry is never evicted -- only t3_flush_alloc_state() writes
    // one -- and the cache grows past T3_BMAP_KEEP rather than break that.
    struct t3_bmap *bm;
    uint32_t bm_n, bm_cap;     // entries in use, and allocated
    uint32_t bm_tick;          // LRU clock
    uint32_t bm_last;          // the entry the last lookup hit: a scan stays in one group
    uint32_t *rotor;           // per-group scan start (ext2's trick)
    uint8_t *gdt_dirty;        // one bit per group: its descriptor needs writing

    uint32_t jrn_seq;          // this volume's journal sequence number

    // Bumped by every block free. A read that dropped the mount's lock
    // for its device I/O compares it afterwards: if any block was freed
    // meanwhile, the file's mapping may have changed under the inode copy
    // it is walking, so it stops short (vol_read_run()).
    uint64_t free_gen;
    // Bumped by every inode STAGED for update (t3_txn_stage_inode()): an
    // overwrite whose copy is still current -- nothing staged meanwhile --
    // skips re-reading it, which on a 4 KiB random write is a disk read.
    uint64_t ino_gen;

    // ---- INODE LOCKS (fslock stage 4) ----
    //
    // One entry per lock HELD, never per inode: a table, not a cache, the
    // shape of a futex hash. An entry is an op's -- its pid and the depth
    // at which it holds the mount's lock -- and op_end releases the op's
    // entries when FS_OP's call returns, so no op unlocks by hand. Readers
    // take an inode SHARED, writers and namespace changes EXCLUSIVE (the
    // parent directory too). NO OP WAITS HOLDING ANOTHER: a busy lock
    // makes it release all of its own, wait with the volume lock dropped,
    // and be run again (t3_lock()) -- so there is no lock order to keep.
    // A directory moving between parents also takes T3_LOCK_DIRMOVE here.
    struct {
        uint64_t ino;
        int pid;
        int depth;
        uint8_t excl;
        uint8_t used;
    } holds[64];
    char ilock_chan;           // an address to park on; any release wakes it
    // Open stepped writes: between two steps their blocks are allocated
    // and named only by the stream's inode copy, which fsck walks too.
    struct t3_write_step *wsteps;

    // Tiny name-lookup cache (dir ino + name -> child ino): path walks
    // are the hot loop, and every component is otherwise a dirent scan.
    // Invalidated wholesale on any mutation -- cheap and obviously
    // correct; per-directory invalidation is a later refinement if it
    // ever shows up in profiles.
    struct {
        uint64_t dir, ino;
        uint8_t len;
        char name[T3_NCACHE_NAME];
    } ncache[T3_NCACHE];
    int ncache_next;

    // WHOLE PATH -> INODE, so a read or write does not walk the path
    // from the root again. `ncache` above caches ONE COMPONENT's
    // name->inode within a directory, which still leaves t3_resolve()
    // reading an inode per component; this caches the whole answer.
    //
    // Measured before building: path resolution was a fifth to two
    // thirds of every block read this filesystem issued
    // (docs/design/pagecache-design.md).
    struct {
        char path[T3_LCACHE_PATH];  // normalized; "" = empty slot
        uint64_t ino;
    } lcache[T3_LCACHE];
    int lcache_next;

    // A big directory's names, indexed (tfs3_dirhash.c): every one this
    // mount has built, least recently used found by `used`.
    struct t3_dirhash *dh;
    uint32_t dh_tick;

    struct {
        uint64_t ino;               // 0 = empty slot
        struct t3_inode node;
    } icache[T3_ICACHE];
    int icache_next;
    uint64_t txn_ino[T3_TXN_INO];   // what the open transaction staged
    int txn_nino;                   // may exceed T3_TXN_INO: then drop all

    // One-deep cache of the last-level pointer block being filled, so a
    // long sequential write patches it in RAM and writes it once per
    // 1024 data blocks instead of read-modify-writing 4 KiB per block.
    struct {
        uint32_t blk;   // 0 = empty
        int dirty;
        uint32_t fresh; // the alog epoch that allocated it (table_write())
        uint8_t buf[T3_BLOCK];
    } pcache;

    // ---- THE JOURNAL, and everything a call uses as scratch --------
    //
    // PER MOUNT since stage 2 of docs/design/fslock-design.md: two volumes'
    // operations must be able to run at once, so nothing one call
    // leaves here may be another volume's. Still ONE call per volume at
    // a time -- the mount's lock -- which is what lets the scratch be
    // per mount rather than per call. ~250 KiB, half of it journal.
    uint8_t txn_img[T3_JSLOTS_MAX][T3_BLOCK];   // staged images (see txn_commit)
    uint32_t txn_target[T3_JSLOTS_MAX];
    struct blk_io txn_io[T3_JSLOTS_MAX];        // the targets, as one batch
    int txn_count;
    int txn_credits;             // what t3_txn_begin() promised; see t3_txn_stage()
    int txn_deferred;            // stopped handles' work is staged (t3_txn_stop())
    // The open HANDLE (tfs3_journal.c): its own slots are [txn_hbase,
    // txn_count), and txn_undo[i] keeps an earlier op's image of slot i
    // from before this handle's first change to it.
    // txn_hnoundo: the caller promised its staging cannot be followed by a
    // failure, so t3_txn_stage() takes no undo copy (a write's inode).
    int txn_hopen, txn_hbase, txn_hnino, txn_hcredits_prev, txn_hnoundo;
    uint8_t *txn_undo[T3_JSLOTS_MAX];
    // THE COMMITTING SET (tfs3_journal.c, "one commit in flight"): the
    // images a commit in a lock gap writes, read by every read while
    // `committing` is non-zero. cimg is jslots blocks, allocated at the
    // first such commit.
    uint8_t (*cimg)[T3_BLOCK];
    uint32_t ctarget[T3_JSLOTS_MAX];
    int ccount;
    int committing;              // 0 idle, 1 in flight, 2 done, not yet finished
    int commit_result;           // enum t3_commit, written by the gap
    // AN OP'S OWN commit in the gap (t3_txn_commit_last()): cown says the
    // set holds an op's handle, its slots from chbase on; cundo[] are its
    // undo copies of earlier ops' blocks; commit_out is where the result
    // goes, whoever finishes the commit (the op is parked until then).
    int cown, chbase;
    uint8_t *cundo[T3_JSLOTS_MAX];
    int *commit_out;
    // PENDING FREES (struct t3_pfree): `pf` belongs to the running
    // transaction and moves to `cpf` with its images when a commit takes
    // them into the committing set, so a free staged into the NEXT
    // transaction during a gap is never released by the commit in flight.
    // pf_blocks counts every list (df reports them free, as ext4 does);
    // pf_released moves at every release; nospace_gen at every allocation
    // that found nothing -- together, the ENOSPC retry's test.
    // DURABLE BUT NOT YET FREE (XFS's busy extents): `dpf` waits for the
    // commit thread to TRIM it with the lock dropped (t3_pf_durable());
    // `dbusy` is the list whose TRIM is in flight or done, released by
    // whoever holds the lock next -- after mount_io_drain(), never trimmed.
    struct t3_pflist pf, cpf, dpf, dbusy;
    uint64_t pf_blocks, pf_released;
    uint32_t nospace_gen;
    char commit_chan;            // where commit_wait() parks
    uint32_t commit_waits;       // times commit_wait() has had to park (KTESTs)
    int alloc_unfenced;          // bitmap/GDT, or data a commit depends on, written since the last barrier
    // Device writes issued, and how many of them the last REAL flush
    // covered: equal means tfs3_sync() can answer FS_SYNC_FENCED. Counted
    // after each write, atomically -- an overwrite runs with the lock
    // dropped (t3_vol_write_run()).
    uint32_t dev_writes, fenced_writes;
    uint64_t txn_staged_tick;    // when the running transaction first took stopped work

    struct {
        uint32_t blk;            // 0 = empty
        uint8_t buf[T3_BLOCK];
    } rcache[T3_RCACHE_LEVELS];  // read-side pointer tables (rcache_get())
    struct {
        uint32_t blk;            // 0 = empty
        int dirty;
        uint32_t fresh;          // the alog epoch that allocated it (table_write())
        uint8_t buf[T3_BLOCK];
    } mcache[2];                 // write-walk mid/top tables (mcache_load())
    struct t3_alog alog;         // allocation rollback (t3_alog_begin())
    uint32_t alog_epoch;         // moves at every t3_alog_begin(): "allocated by THIS op"
    int txn_htables;             // the open handle was opened to stage a pointer table
    struct blk_range trim_q[TRIM_QUEUE];
    int trim_n;

    uint8_t blk[T3_BLOCK];       // general block scratch
    uint8_t ptr_blk[T3_BLOCK];   // indirect-pointer scratch, kept apart from blk
    uint8_t dirblk[T3_BLOCK];    // tfs3_list's copy of a dirent block
    char norm_scratch[KPATH_SCRATCH_FOR(T3_PATH_BUF)];   // t3_normalize()'s
    // ONE PATH BUFFER PER FUNCTION, never shared: these calls nest
    // (tfs3_is_dir -> lookup -> normalize) and none recurses.
    struct {
        char lookup_norm[T3_PATH_BUF];
        char split_parent_parent[T3_PATH_BUF];
        char tfs3_is_dir_norm[T3_PATH_BUF];
        char tfs3_exists_norm[T3_PATH_BUF];
        char tfs3_list_norm[T3_PATH_BUF];
        char tfs3_chmod_norm[T3_PATH_BUF];
        char tfs3_chown_norm[T3_PATH_BUF];
        char tfs3_set_mtime_norm[T3_PATH_BUF];
        char tfs3_stat_norm[T3_PATH_BUF];
        char create_entry_inner_norm[T3_PATH_BUF];
        char tfs3_touch_norm[T3_PATH_BUF];
        char tfs3_create_excl_norm[T3_PATH_BUF];
        char tfs3_mkdir_norm[T3_PATH_BUF];
        char tfs3_write_range_norm[T3_PATH_BUF];
        char tfs3_write_norm[T3_PATH_BUF];
        char tfs3_delete_norm[T3_PATH_BUF];
        char tfs3_link_norm[T3_PATH_BUF];
        char tfs3_link_newnorm[T3_PATH_BUF];
        char tfs3_rename_oldn[T3_PATH_BUF];
        char tfs3_rename_newn[T3_PATH_BUF];
        char tfs3_truncate_norm[T3_PATH_BUF];
        char tfs3_write_range_begin_norm[T3_PATH_BUF];
    } pb;

    // Open stepped reads: their inode NUMBERS are not handed out again,
    // so a delete and a create between two steps cannot pass for the
    // same file (the inode has no generation number on disk).
    struct t3_read_step *rsteps;
    // THE LAST COMMIT'S TARGETS, while its cleared header may not be on
    // the media (jclear_gen != jclear_fenced): a crash then replays them,
    // so one of them freed and reused would get its old image back. No
    // revoke records -- a free of one waits for a flush (t3_jlast_fence()).
    uint32_t jlast[T3_JSLOTS_MAX];
    int jlast_n;
    uint32_t jclear_gen, jclear_fenced;   // atomics: a gap commit writes them
    // The cleared header did not write: the media still holds the last
    // commit COMMITTED, so its targets cannot be freed at all -- they leak
    // -- until a later header lands over it (an atomic, as above).
    uint32_t jclear_lost;
    // STICKY: durability can no longer be promised -- a flush failed (a
    // drive may drop its cache then, taking writes before it), or an error
    // took the volume read-only and dropped staged work. sync() fails while
    // it is set; it is set by txn_barrier() and t3_vol_go_readonly().
    int lost;
};

// The volume's size in 4 KiB blocks, SATURATED at what a 32-bit block
// number reaches (16 TiB): a bigger volume is formatted to that size
// rather than wrapping.
static inline uint32_t t3_vol_blocks(const struct t3_state *sbi) {
    uint64_t b = sbi->vol.sector_count / T3_SPB;
    return b > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)b;
}

// ---- little-endian field access (hand-serialized on disk) ---------------

// THE BLOCKS A DIRECTORY'S SIZE CLAIMS, capped where the write side stops
// growing one (dirent_insert()): a crafted size would otherwise walk ~10^9
// blocks with the volume's lock held.
#define T3_DIR_MAX_BLOCKS (12u + T3_PTRS_PER_BLOCK)
static inline uint32_t t3_dir_blocks(uint64_t size) {
    uint64_t n = (size + T3_BLOCK - 1) / T3_BLOCK;
    return n > T3_DIR_MAX_BLOCKS ? T3_DIR_MAX_BLOCKS : (uint32_t)n;
}

// A dirent at `off` that cannot be walked: a record shorter than its
// header, one that runs off the block, or a name longer than its record
// (a crafted image's way to read past the block).
static inline int t3_dirent_bad(uint32_t off, uint16_t rec_len, uint8_t nl) {
    // Every record is 4-aligned: an insert rounds the name up to 4 inside it.
    return rec_len < 8 || (rec_len & 3) || off + rec_len > T3_BLOCK || 7u + nl > rec_len;
}
// A name no path can reach: it holds '/' or NUL (a crafted image). Never
// listed -- a caller joining it to a path would leave the folder.
static inline int t3_name_bad(const uint8_t *name, uint8_t nl) {
    for (uint8_t i = 0; i < nl; i++) if (name[i] == '/' || !name[i]) return 1;
    return 0;
}

static inline uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}
static inline uint16_t rd16(const uint8_t *p) { return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8)); }
static inline void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline void wr64(uint8_t *p, uint64_t v) { wr32(p, (uint32_t)v); wr32(p + 4, (uint32_t)(v >> 32)); }
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }


// ---- shared helpers ---------------------------------------------------

// tfs3.c
int t3_backup_groups(uint32_t gc, uint32_t out[2]);
int t3_block_for_index(struct t3_state *sbi, const struct t3_inode *node, uint32_t idx,
                       uint32_t *out_blk);
uint32_t t3_group_base(struct t3_state *sbi, uint32_t g);
uint32_t t3_group_span(struct t3_state *sbi, uint32_t g);
int t3_inode_pos(struct t3_state *sbi, uint64_t ino, uint64_t *out_lba, uint32_t *out_off);
void t3_ncache_flush(struct t3_state *sbi);

// tfs3_dirhash.c -- a directory of T3_DH_MIN_BLOCKS or more, indexed in
// memory: where each name is, and how much room each block has.
// FreeBSD's UFS dirhash. A slot says WHERE, never WHAT: the inode is read
// from the block after its name compares equal, so a stale slot cannot
// hand back another file. But a name the index lacks is answered "no
// such file" -- so EVERY dirent staged into or out of a directory goes
// through t3_dh_add()/t3_dh_remove(), and anything that changes a
// directory block another way calls t3_dh_drop_all().
#define T3_DH_MIN_BLOCKS 3u
#define T3_DH_NO_ROOM_KNOWN 0xFFFFu
struct t3_dh_slot { uint32_t hash; uint16_t blk, off; };   // off == 0xFFFF: empty
struct t3_dirhash {
    struct t3_dirhash *next;
    uint64_t dir;
    uint32_t used;             // dh_tick at the last use
    uint32_t cap, count;       // slots (a power of two) and names held
    uint32_t nblk;             // blocks indexed: the directory's, or the index is stale
    uint32_t room_cap;
    uint32_t charged;          // slots' worth counted against the budget
    struct t3_dh_slot *slot;
    uint16_t *room;            // per block: the longest dirent a new name could take
};
// The directory's index, built if `may_write` (never on the nowait path,
// which writes nothing of the volume's). 0: too small, refused, or stale
// and not rebuildable here -- the caller scans. `scratch`: T3_BLOCK bytes.
struct t3_dirhash *t3_dh_get(struct t3_state *sbi, uint64_t dir_ino, const struct t3_inode *dir,
                             int may_write, uint8_t *scratch);
// 1 found (*out_ino, *out_blk, *out_off), 0 not in the directory, -1 the
// index disagreed with the block (dropped if `may_write`): scan instead.
// The block is left in `scratch`.
int t3_dh_lookup(struct t3_state *sbi, struct t3_dirhash *dh, const struct t3_inode *dir,
                 const char *name, uint32_t len, int may_write, uint8_t *scratch,
                 uint64_t *out_ino, uint32_t *out_blk, uint32_t *out_off);
// A dirent staged into block `blk` (index in the directory) at `off`;
// `img` is that block as staged, which the block's room is read from.
void t3_dh_add(struct t3_state *sbi, uint64_t dir_ino, const char *name, uint32_t len,
               uint32_t blk, uint32_t off, const uint8_t *img);
void t3_dh_remove(struct t3_state *sbi, uint64_t dir_ino, const char *name, uint32_t len,
                  uint32_t blk, uint32_t off, const uint8_t *img);
// The room in block `blk` as of `img` (a walk found nothing that fits).
void t3_dh_note_room(struct t3_dirhash *dh, uint32_t blk, const uint8_t *img);
// The longest record block `blk` can take, or T3_DH_NO_ROOM_KNOWN.
uint32_t t3_dh_room(const struct t3_dirhash *dh, uint32_t blk);
void t3_dh_forget(struct t3_state *sbi, uint64_t dir_ino);   // its inode is freed
void t3_dh_drop_all(struct t3_state *sbi);
// FOR A KTEST: the live index matches one built from the blocks now.
// 1 yes (or no index), 0 no.
int t3_dh_check(struct t3_state *sbi, uint64_t dir_ino, uint8_t *scratch);
uint32_t t3_dh_count(struct t3_state *sbi);   // indexes held by this mount
uint32_t t3_dh_test_budget(uint32_t slots);   // FOR A KTEST: klimit_test_set() on the budget
void t3_icache_drop(struct t3_state *sbi);              // every entry
void t3_icache_forget(struct t3_state *sbi, uint64_t ino); // one inode
int t3_normalize(struct t3_state *sbi, const char *path, char *out /* T3_PATH_BUF */);
void t3_rcache_drop(struct t3_state *sbi);
int t3_read_block(struct t3_state *sbi, uint32_t blk, void *buf);
// 1 read, 0 failed, -1 the mount went while unlocked (touch nothing).
int t3_read_block_unlocked(struct t3_state *sbi, uint32_t blk, void *buf);
int t3_read_inode(struct t3_state *sbi, uint64_t ino, struct t3_inode *out);
int t3_resolve(struct t3_state *sbi, const char *norm, uint64_t *out_ino);
int t3_lock(struct t3_state *sbi, uint64_t ino, int excl);
// A free slot in the lock table, or -- as t3_lock() -- 0: return at once.
// Taken before allocating an inode the op then locks, which cannot wait.
int t3_lock_room(struct t3_state *sbi);
// THE CROSS-DIRECTORY MOVE LOCK, a lock-table entry no inode can name: a
// directory moving between parents holds it across its gaps, so no other
// such move changes the ancestry its check read (Linux's
// s_vfs_rename_mutex, without the hold-and-wait).
#define T3_LOCK_DIRMOVE (~0ull)
void t3_vol_go_readonly(struct t3_state *sbi, const char *why);
int t3_vol_read_sectors(struct t3_state *sbi, uint64_t lba, int count, void *buf);
int t3_vol_write_run(struct t3_state *sbi, uint64_t lba, int count, const void *buf);
int t3_vol_write_sectors(struct t3_state *sbi, uint64_t lba, int count, const void *buf);
// Every device write tfs3 issues counts here once it is done (dev_writes).
static inline void t3_note_write(struct t3_state *sbi) {
    __atomic_add_fetch(&sbi->dev_writes, 1, __ATOMIC_ACQ_REL);
}
int t3_write_block(struct t3_state *sbi, uint32_t blk, const void *buf);
int t3_write_superblock_everywhere(struct t3_state *sbi);
#define T3_SB_BYTES 48   // the superblock's fields and their checksum; zeros follow
uint32_t t3_superblocks_wrong(struct t3_state *sbi, int *primary);
void t3_pack_superblock(struct t3_state *sbi, uint8_t *blk);   // sbi->sb as its on-disk block
int t3_open_volume(struct t3_state *sbi, const struct block_device *dev);   // 1 mounted
void t3_close_volume(struct t3_state *sbi);
int tfs3_disk_usage(void *st, uint64_t *out_used, uint64_t *out_total);

// tfs3_alloc.c
uint32_t t3_alloc_block(struct t3_state *sbi, uint32_t prefer_group, uint32_t adjacent_to);
uint64_t t3_alloc_inode(struct t3_state *sbi, uint32_t prefer_group);
// An inode number that must not be handed out: an open stream's (a read's
// or a write's), or one an op still holds locked.
int t3_ino_busy(struct t3_state *sbi, uint64_t ino);
int t3_wstep_has(struct t3_state *sbi, uint64_t ino);   // tfs3_write.c
void t3_wsteps_free(struct t3_state *sbi);              // tfs3_write.c
void t3_steps_free(struct t3_state *sbi);               // unmount: both stream lists
void t3_alog_begin(struct t3_state *sbi);
void t3_alog_cancel(struct t3_state *sbi);
void t3_alog_commit(struct t3_state *sbi);
void t3_alog_forget(struct t3_state *sbi, uint32_t blk);
int t3_alog_rollback(struct t3_state *sbi);
void t3_steps_each(struct t3_state *sbi,
                   void (*fn)(struct t3_state *, uint64_t, const struct t3_inode *, void *), void *ctx);
int tfs3_locks_held(void *st);
void t3_alog_note_table(struct t3_state *sbi, uint32_t blk);
void t3_alog_park(struct t3_state *sbi, struct t3_alog *saved);
void t3_alog_unpark(struct t3_state *sbi, struct t3_alog *saved);
void t3_alog_free(struct t3_alog *log);
void t3_bbm_set(struct t3_state *sbi, uint32_t g, uint32_t i, int v);
int t3_bbm_test(struct t3_state *sbi, uint32_t g, uint32_t i);
int t3_bmap_readable(struct t3_state *sbi, uint32_t g, uint32_t kind);
int t3_flush_alloc_state(struct t3_state *sbi);
int t3_alloc_dirty_blocks(struct t3_state *sbi);
int t3_alloc_dirty_if(struct t3_state *sbi, uint32_t g, uint32_t kind);
int t3_txn_stage_alloc(struct t3_state *sbi);
void t3_alloc_committed(struct t3_state *sbi);
int t3_free_block_bit(struct t3_state *sbi, uint32_t blk);   // 1 freed, 0 leaked, -1 a damaged tree: stop its walk
// [start, start+len) in order, each block as t3_free_block_bit() would, and
// what it freed queued for TRIM unless !trim. 1 at the end; -1 at the first damaged
// block, *bad naming it, the ones before it freed.
int t3_free_run(struct t3_state *sbi, uint32_t start, uint32_t len, uint32_t *bad, int trim);
void t3_free_inode_bit(struct t3_state *sbi, uint64_t ino);
uint32_t t3_group_data_end(struct t3_state *sbi, uint32_t g);
static inline uint32_t t3_backup_blocks(const struct t3_state *sbi) { return sbi->gdt_blocks + 1; }
// THE SHORTEST LAST GROUP a volume may end in: its metadata, a backup
// region, and some data -- or format's floor, whichever is more. mke2fs
// drops a shorter one the same way. On a big volume the metadata alone
// passes 512 blocks, and a shorter last group underflowed every
// "data blocks = end - meta_off" sum.
static inline uint32_t t3_min_last_group(const struct t3_state *sbi) {
    uint32_t need = sbi->meta_off + t3_backup_blocks(sbi) + 16;
    return need > T3_MIN_GROUP_BLOCKS ? need : T3_MIN_GROUP_BLOCKS;
}
void t3_bbm_default(struct t3_state *sbi, uint32_t g, uint8_t *bm);
void t3_gd_pack(struct t3_state *sbi, uint32_t g, uint8_t *e);
int t3_itable_reserve(struct t3_state *sbi, uint32_t g, uint32_t i);
void t3_ibm_set(struct t3_state *sbi, uint32_t g, uint32_t i, int v);
int t3_ibm_test(struct t3_state *sbi, uint32_t g, uint32_t i);
void t3_map_cache_forget(struct t3_state *sbi, uint32_t blk);
void t3_map_cache_forget_run(struct t3_state *sbi, uint32_t start, uint32_t len);
int t3_map_get_or_alloc_tables(struct t3_state *sbi, struct t3_inode *node, uint32_t idx,
                               uint32_t prefer_group, uint32_t *out_leaf_blk,
                               uint32_t *out_leaf_slot, uint32_t *out_existing);
void t3_map_set_block(struct t3_state *sbi, struct t3_inode *node, uint32_t leaf_blk,
                      uint32_t leaf_slot, uint32_t data_blk);
void t3_mark_dirty(uint8_t *set, uint32_t g);
void t3_bmap_drop(struct t3_state *sbi);
void t3_pcache_drop(struct t3_state *sbi);
int t3_pcache_flush(struct t3_state *sbi);
void t3_trim_flush(struct t3_state *sbi);
void t3_trim_run(struct t3_state *sbi, uint32_t first_blk, uint32_t count);
// Pending frees (struct t3_pfree). Release and drop run under the lock
// and never drop it; release is for a list whose commit is DURABLE, drop
// for one whose delete never happened (or whose blocks may only leak).
struct t3_pfree *t3_pf_new(uint64_t ino);
int t3_pf_add(struct t3_pfree *rec, uint32_t blk);   // 0: out of memory
void t3_pf_free(struct t3_pfree *rec);               // the record only
void t3_pf_queue(struct t3_state *sbi, struct t3_pfree *rec);   // onto the running list
void t3_pf_release(struct t3_state *sbi, struct t3_pflist *l, int trim);
void t3_pf_drop(struct t3_state *sbi, struct t3_pflist *l);
void t3_pf_splice(struct t3_pflist *into, struct t3_pflist *from);
void t3_pf_durable(struct t3_state *sbi, struct t3_pflist *l);   // a commit landed: free l
int t3_pf_settle(struct t3_state *sbi, int may_gap);   // dpf and dbusy freed now; -1: the mount went
static inline int t3_pf_pending(const struct t3_state *sbi) {
    return sbi->pf.head || sbi->cpf.head || sbi->dpf.head || sbi->dbusy.head;
}

// tfs3_journal.c
uint32_t t3_jh_cksum_off(uint32_t version);
uint32_t t3_jh_slots_off(uint32_t version);
uint64_t t3_now_epoch(void);
// Stamps `modified` (and its nanoseconds) with now: every write's,
// create's and rename's time, from the one clock.
void t3_touch(struct t3_inode *n);
int t3_replay_journal(struct t3_state *sbi, int *wrote);
int t3_txn_begin(struct t3_state *sbi, int credits);
int t3_txn_commit(struct t3_state *sbi);
// An op's LAST commit: the same answer, but run with the lock dropped when
// the op holds an inode lock. Its caller touches no per-mount scratch after.
int t3_txn_commit_last(struct t3_state *sbi);
#define T3_TABLE_CREDITS 8   // a write's journaled pointer tables, its inode's credit included
int t3_txn_stage_table(struct t3_state *sbi, uint32_t blk, const uint8_t *buf);
int t3_txn_begin_or_join(struct t3_state *sbi, int credits);
int t3_txn_barrier(struct t3_state *sbi);
int t3_txn_has(struct t3_state *sbi, uint32_t blk);
int t3_jlast_fence(struct t3_state *sbi, uint32_t blk);   // 0: the flush failed, do not free
int t3_jlast_fence_run(struct t3_state *sbi, uint32_t start, uint32_t len);   // 0: fence each block
int t3_txn_flush_deferred(struct t3_state *sbi);
int t3_txn_stop(struct t3_state *sbi);
// ENOSPC with frees pending: commit so they release. 1 if any did -- then
// the caller, with no handle open and nothing half-built, may retry once.
int t3_pf_reclaim(struct t3_state *sbi, uint32_t nospace_before);
int t3_txn_commit_staged(struct t3_state *sbi);   // 1, 0, or -1: the mount went away
void t3_commit_kick(void);
int t3_commit_thread_running(void);
// tfs3.c, for the commit thread
int t3_commit_due(struct t3_state *sbi);
void t3_note_idle_commit(void);
void t3_txn_reset(struct t3_state *sbi);
void t3_txn_discard(struct t3_state *sbi);
uint8_t *t3_txn_stage(struct t3_state *sbi, uint32_t blk);
int t3_txn_stage_inode(struct t3_state *sbi, uint64_t ino, const struct t3_inode *node);

// tfs3_write.c
int t3_stage_inode_update(struct t3_state *sbi, uint64_t ino, struct t3_inode *node);
int tfs3_delete(void *st, const char *path);
int tfs3_link(void *st, const char *existing, const char *newpath);
int tfs3_mkdir(void *st, const char *path);
int tfs3_rename(void *st, const char *oldpath, const char *newpath);
int tfs3_rename_replace(void *st, const char *oldpath, const char *newpath);
int tfs3_touch(void *st, const char *path);
int tfs3_create_excl(void *st, const char *path);
int tfs3_truncate(void *st, const char *path, uint64_t size);
int tfs3_write(void *st, const char *path, const char *data, int append);
int tfs3_write_range(void *st, const char *path, uint64_t offset, const void *buf,
                     uint32_t len);
void *tfs3_write_range_begin(void *st, const char *path, uint64_t offset,
                             const void *buf, uint32_t len);
int tfs3_write_range_step(void *st, void *handle);

// tfs3_fsck.c
int tfs3_check(void *st, int repair, struct fs_check_result *out, struct fs_check_live *live);

// tfs3_resize.c
int tfs3_resize(void *st, const struct block_device *dev, uint64_t sectors,
                struct fs_resize_info *out);
int t3_move_inode_to_group(struct t3_state *sbi, uint64_t ino, uint32_t g);   // KTEST

#endif
