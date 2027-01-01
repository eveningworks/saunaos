// FAT32 -- the format GRUB can read, and therefore the format `/boot`
// is in.
//
// WHY THIS EXISTS. SaunaOS's own disk is GPT: a BIOS boot partition
// holding GRUB's core.img, a FAT32 ESP holding /boot/kernel.bin and
// /boot/grub, then TFS3. Everything past the bootloader was written by
// host tools (mtools, tools/build/install_grub.py) and was unreadable from
// inside the machine -- `ls /boot` on the running OS showed an empty
// directory, because there was nothing there to show. This is the
// driver that closes that, and Real mount points (kernel/mount.h) is
// what attaches it at /boot.
//
// WHAT REAL SYSTEMS DO. Linux's `fs/fat/` is one driver serving
// msdos/vfat, generic over FAT12/16/32, with the ESP as an ordinary
// mount at /boot/efi and nothing in the driver aware of what it holds.
// Windows' FASTFAT is the same shape. SaunaOS follows that -- this file
// contains no mention of a bootloader, and the read-only default lives
// in the MOUNT POLICY (mount.c) where a policy belongs.
//
// FAT12 AND FAT16 TOO (2026-12-08, for DOS's floppy images), under their
// own backend name, fat_ops. The two differences are kept at the edges:
// their entries are read and written in a whole in-memory copy of the
// first FAT (fat_get()/fat_set()), and widened to FAT32's values there, so
// every chain test below compares one set of numbers; their root is a
// fixed run of sectors that cannot grow, reached through the pseudo
// cluster FAT_ROOT_FIXED (walk_load(), dir_step(), dir_find_run()). The
// type is the cluster count's, as Microsoft's spec decides it -- never
// the BPB's advisory "FAT12   " string.
//
// WHAT IT DELIBERATELY IS NOT:
//
//  * NOT A FORMATTER OF FAT12/16, nor a resizer of them: format() and
//    resize() are FAT32's alone.
//  * NOT A READER OF BPB-LESS DISKS (DOS 1.x's 160/180 KiB floppies,
//    known by their media byte alone). Refused at probe().
//  * NOT ADDRESSED IN ITS OWN SECTORS. Every sector number in this file
//    is the block layer's 512 bytes (block.h). fat32_parse_bpb() SCALES the
//    BPB's fields by bytes_per_sector / 512, so a 4K-sector volume
//    (bytes_per_sector = 4096, what a 4K-sector disk needs) runs through
//    the same code with sub-block I/O going through blkdev_*_partial().
//    That is correct and slow -- one 512-byte sector per transfer --
//    which is fine for an ESP and would not be for a data volume.
//  * NOT CASE-FOLDING PAST ASCII. Long names are UTF-16 on the disk and
//    UTF-8 here (api/kutf8.h's converters, shared with exFAT and SMB):
//    read with surrogate pairs, an unpaired one as U+FFFD; created only
//    from valid UTF-8, as exFAT refuses. Lookups fold ASCII case and
//    compare every other byte exactly -- Windows folds through its
//    up-case table, and inventing a partial Unicode fold here would make
//    two names equal on one side and different on the other. Linux's
//    vfat with `utf8` does the same. A SHORT name with bytes past ASCII
//    (a DOS-era code-page name, no long name) is passed through as bytes.
//  * NOT JOURNALLED, because FAT is not. TFS3's credit-counted
//    transactions have no analogue here: an interrupted write leaves
//    the volume in whatever state the last completed sector left it,
//    which is what FAT has always been. That is a genuine reason to
//    prefer TFS3 for anything that matters, and a genuine reason /boot
//    is mounted read-only by default.
//
// THE ONE ORDERING RULE THAT MATTERS FOR CORRUPTION: when a file grows,
// the FAT chain is extended and FLUSHED before the directory entry's
// size is updated. The other order -- size first -- publishes a length
// that reaches into clusters the FAT does not yet link, which reads as
// garbage. When a file SHRINKS the order reverses: the directory entry
// stops referencing the clusters before they are freed, which is the
// same rule tfs3.c's truncate follows and the same one
// docs/conventions/storage.md states. A NEW NAME follows it too: its
// entry is written once and whole, over clusters already on the disk --
// an entry filled in by a second write is an empty file between the two.
#include "fs.h"
#include "fs_ops.h"
#include "errno.h"   // ECANCELED, a check stopped on request
#include "fat32.h"
#include "ktime.h"
#include "caltime.h"
#include "mount.h"
#include "block.h"
#include "string.h"
#include "klog.h"
#include "kfmt.h"
#include "heap.h"
#include "tz.h"
#include "timer.h"
#include "kutf8.h"
#include "ratelimit.h"
#include "kpath.h"   // k_path_component_from_disk
#include "fat32_internal.h" // the state, the BPB parse and the FAT scan fat32_resize.c shares
#include <stddef.h>

// Directory-entry attributes.
#define ATTR_READ_ONLY 0x01
#define ATTR_HIDDEN    0x02
#define ATTR_SYSTEM    0x04
#define ATTR_VOLUME_ID 0x08
#define ATTR_DIRECTORY 0x10
#define ATTR_ARCHIVE   0x20
#define ATTR_LFN       (ATTR_READ_ONLY | ATTR_HIDDEN | ATTR_SYSTEM | ATTR_VOLUME_ID)

#define DIRENT_SIZE 32
// The specification's ceiling on one directory, 65536 entries (Linux's
// FAT_MAX_DIR_SIZE): a walk past it is following a looping chain.
#define FAT_DIR_MAX_BYTES (65536u * DIRENT_SIZE)
#define DIRENT_FREE 0xE5
#define DIRENT_END  0x00

// Longest single path component this driver will create or report, in
// BYTES of UTF-8. FAT allows 255 UTF-16 units; a listing hands ring 3 at
// most 63 bytes (struct sys_dirent's name), so a longer name could be
// created and never listed whole. One stored longer -- by another OS --
// is reported by its 8.3 name instead, which still names it.
#define FAT_NAME_MAX 63

// LFN carries 13 UTF-16 code units per entry, and a set at most 20
// (255 units, the format's limit) -- read whole, so a name too long for
// FAT_NAME_MAX is recognised as one rather than cut.
#define LFN_CHARS 13
#define LFN_MAX_ENTRIES 20

// ---- volume I/O ------------------------------------------------------

// Partial, because a 512-byte sector is less than a block on a 4K-sector
// disk. The read-modify-write that implies is safe here: every call runs
// under the mount's lock, and FAT32 never drops it for I/O.
static int held_in(const struct fat32_state *sbi, uint32_t lba, int count) {
    return sbi->held && sbi->held_lba >= lba && sbi->held_lba < lba + (uint32_t)count;
}

static int vol_read(struct fat32_state *sbi, uint32_t lba, int count, void *buf) {
    if ((uint64_t)lba + (uint64_t)count > (uint64_t)sbi->v.total_sectors) return 0;
    if (!blkdev_read_partial(sbi->v.dev, lba, count, buf)) return 0;
    if (held_in(sbi, lba, count))
        k_memcpy((uint8_t *)buf + (sbi->held_lba - lba) * SECTOR, sbi->heldsec, SECTOR);
    return 1;
}

static int vol_write(struct fat32_state *sbi, uint32_t lba, int count, const void *buf) {
    if ((uint64_t)lba + (uint64_t)count > (uint64_t)sbi->v.total_sectors) return 0;
    if (held_in(sbi, lba, count)) sbi->held = 0;   // superseded, whole
    return blkdev_write_partial(sbi->v.dev, lba, count, buf);
}

// The held directory sector to the device. Before anything that must
// find it there: the settle, an unmount, another directory sector.
//
// THE FAT'S EDITS GO FIRST: an entry on the stick never leads to a cluster
// the FAT there does not link. That is what lets a removable disk hold both
// (fat_order()).
static int fat_flush(struct fat32_state *sbi);
static int held_out(struct fat32_state *sbi) {
    if (!sbi->held) return 1;
    if (!fat_flush(sbi)) return 0;
    // KEPT WHEN IT FAILS: it holds the names of every file closed since the
    // last settle, not only the caller's.
    if (!blkdev_write_partial(sbi->v.dev, sbi->held_lba, 1, sbi->heldsec)) return 0;
    sbi->held = 0;
    return 1;
}

// A DIRECTORY sector's write. On a removable disk it is held, so the
// entry a create writes and the size its write patches in are one write
// at the settle; elsewhere it goes straight out, except inside a rename.
static int dir_put(struct fat32_state *sbi, uint32_t lba, const void *buf) {
    if (!sbi->v.dev->removable && !sbi->renaming) return vol_write(sbi, lba, 1, buf);
    if ((uint64_t)lba >= (uint64_t)sbi->v.total_sectors) return 0;
    if (sbi->held && sbi->held_lba != lba && !held_out(sbi)) return 0;
    k_memcpy(sbi->heldsec, buf, SECTOR);
    sbi->held_lba = lba;
    sbi->held = 1;
    return 1;
}

static uint32_t cluster_first_sector(struct fat32_state *sbi, uint32_t clus) {
    return sbi->v.first_data_sector + (clus - 2) * sbi->v.sectors_per_cluster;
}

static int cluster_valid(struct fat32_state *sbi, uint32_t clus) {
    return clus >= 2 && clus < sbi->v.cluster_count + 2;
}

static int is_fixed_root(struct fat32_state *sbi, uint32_t clus) {
    return clus == FAT_ROOT_FIXED && sbi->v.root_sectors;
}

// A directory's first "cluster": a real one, or FAT12/16's fixed root.
static int dir_valid(struct fat32_state *sbi, uint32_t clus) {
    return cluster_valid(sbi, clus) || is_fixed_root(sbi, clus);
}

static int in_fixed_root(struct fat32_state *sbi, uint32_t lba) {
    return sbi->v.root_sectors && lba >= sbi->v.root_sector && lba < sbi->v.root_sector + sbi->v.root_sectors;
}

// ---- the FAT ---------------------------------------------------------
//
// A ONE-SECTOR WRITE-BACK CACHE, because a chain walk reads 128
// consecutive entries out of the same sector and a per-entry read would
// be 128 disk transfers for one file. Written back on eviction and at
// every fat_sync(), which every mutating op ends with.

static int fat_load(struct fat32_state *sbi, uint32_t lba);

// FAT12/16's in-memory FAT: each dirty sector to every copy.
static int fat_mem_flush(struct fat32_state *sbi) {
    int ok = 1;
    for (uint32_t s = 0; s < sbi->v.fat_sectors; s++) {
        if (!sbi->fat_dirty[s]) continue;
        for (uint32_t i = 0; i < sbi->v.num_fats; i++)
            if (!vol_write(sbi, sbi->v.reserved + i * sbi->v.fat_sectors + s, 1, sbi->fat_mem + s * SECTOR)) ok = 0;
        if (ok) sbi->fat_dirty[s] = 0;
    }
    return ok;
}

static int fat_flush(struct fat32_state *sbi) {
    if (sbi->fat_mem) return fat_mem_flush(sbi);
    if (!sbi->fatsec_dirty || !sbi->fatsec_lba) return 1;
    // EVERY COPY OF THE FAT, not just the first. mkfs writes two by
    // default and a repair tool compares them; leaving the second stale
    // is a filesystem that fsck calls corrupt and other drivers may
    // read from instead.
    int ok = 1;
    for (uint32_t i = 0; i < sbi->v.num_fats; i++) {
        uint32_t lba = sbi->fatsec_lba + i * sbi->v.fat_sectors;
        if (!vol_write(sbi, lba, 1, sbi->fatsec)) ok = 0;
    }
    // Still dirty when a copy did not take it, or the entry waiting for it
    // (held_out()) goes out on clusters the stick says are free.
    if (ok) sbi->fatsec_dirty = 0;
    return ok;
}

// The chain before the name or the size that needs it. On a removable disk
// that entry is held, and held_out() writes the FAT ahead of it.
static int fat_order(struct fat32_state *sbi) { return sbi->v.dev->removable ? 1 : fat_flush(sbi); }

static int fat_load(struct fat32_state *sbi, uint32_t lba) {
    if (sbi->fatsec_lba == lba) return 1;
    if (!fat_flush(sbi)) return 0;
    if (!vol_read(sbi, lba, 1, sbi->fatsec)) { sbi->fatsec_lba = 0; return 0; }
    sbi->fatsec_lba = lba;
    return 1;
}

// The FAT sector holding `clus`, expressed as an offset from the FIRST
// FAT -- fat_flush() adds the per-copy stride, so the cache key is the
// same whichever copy is being written.
static int fat_locate(struct fat32_state *sbi, uint32_t clus, uint32_t *out_lba, uint32_t *out_off) {
    if (clus > sbi->v.cluster_count + 1) return 0;
    uint32_t byte = clus * 4;
    *out_lba = sbi->v.reserved + byte / SECTOR;
    *out_off = byte % SECTOR;
    return 1;
}

// A FAT12/16 entry, WIDENED to FAT32's numbers: 0xFF7/0xFFF7 and up
// become FAT_BAD and the end-of-chain range, so no caller tests a width.
static uint32_t fat_mem_get(const struct fat32_state *sbi, uint32_t clus) {
    if (sbi->v.bits == 12) {
        uint32_t off = clus + clus / 2;
        uint32_t v = rd16(sbi->fat_mem + off);
        v = (clus & 1) ? v >> 4 : v & 0xFFFu;
        return v >= 0xFF7u ? v | 0x0FFFF000u : v;
    }
    uint32_t v = rd16(sbi->fat_mem + clus * 2);
    return v >= 0xFFF7u ? v | 0x0FFF0000u : v;
}

static void fat_mem_set(struct fat32_state *sbi, uint32_t clus, uint32_t val) {
    uint32_t off;
    if (sbi->v.bits == 12) {
        off = clus + clus / 2;
        uint8_t *p = sbi->fat_mem + off;
        val &= 0xFFFu;
        if (clus & 1) {
            p[0] = (uint8_t)((p[0] & 0x0F) | (val << 4));
            p[1] = (uint8_t)(val >> 4);
        } else {
            p[0] = (uint8_t)val;
            p[1] = (uint8_t)((p[1] & 0xF0) | (val >> 8));
        }
    } else {
        off = clus * 2;
        wr16(sbi->fat_mem + off, (uint16_t)val);
    }
    sbi->fat_dirty[off / SECTOR] = 1;
    sbi->fat_dirty[(off + 1) / SECTOR] = 1;   // a FAT12 entry across two sectors
}

static int fat_get(struct fat32_state *sbi, uint32_t clus, uint32_t *out) {
    if (sbi->fat_mem) {
        if (clus > sbi->v.cluster_count + 1) return 0;
        *out = fat_mem_get(sbi, clus);
        return 1;
    }
    uint32_t lba, off;
    if (!fat_locate(sbi, clus, &lba, &off)) return 0;
    if (!fat_load(sbi, lba)) return 0;
    *out = rd32(sbi->fatsec + off) & FAT_MASK;
    return 1;
}

// EVERY CLUSTER'S ENTRY, IN BIG READS, for a pass over the whole FAT.
// Through fat_get() that is one sector a read, and on a USB stick each
// read is a whole bulk-only command: a 32 GB stick's check took 48 s on
// the ASUS (2026-10-23), against about one second in 64 KiB reads.
// `fn` sees each cluster from 2 up; a non-zero return stops the walk and
// is returned. 0 when every entry was seen, -1 when a read failed.
#define FAT_SCAN_SECTORS 128u
int fat32_scan(struct fat32_state *sbi, int (*fn)(void *ctx, uint32_t clus, uint32_t val),
                    void *ctx) {
    if (!fat_flush(sbi)) return -1;   // the cached sector's edits first
    if (sbi->fat_mem) {
        for (uint32_t c = 2; c <= sbi->v.cluster_count + 1; c++) {
            int rc = fn(ctx, c, fat_mem_get(sbi, c));
            if (rc) return rc;
        }
        return 0;
    }
    uint8_t *buf = kmalloc(FAT_SCAN_SECTORS * SECTOR);
    if (!buf) return -1;
    const uint32_t per = SECTOR / 4, last = sbi->v.cluster_count + 1;
    int rc = 0;
    for (uint32_t s = 0; rc == 0 && s * per <= last; s += FAT_SCAN_SECTORS) {
        uint32_t n = (last - s * per) / per + 1;   // sectors still holding entries
        if (n > FAT_SCAN_SECTORS) n = FAT_SCAN_SECTORS;
        if (!vol_read(sbi, sbi->v.reserved + s, (int)n, buf)) { rc = -1; break; }
        for (uint32_t i = 0; i < n * per && rc == 0; i++) {
            uint32_t c = s * per + i;
            if (c < 2) continue;
            if (c > last) break;
            rc = fn(ctx, c, rd32(buf + i * 4) & FAT_MASK);
        }
    }
    kfree(buf);
    return rc;
}

// THE TOP FOUR BITS ARE RESERVED AND ARE PRESERVED. Microsoft's spec
// says so, and a driver that writes a bare 32-bit value silently
// changes bits another implementation may be using.
static int fat_set(struct fat32_state *sbi, uint32_t clus, uint32_t val) {
    if (sbi->fat_mem) {
        if (clus < 2 || clus > sbi->v.cluster_count + 1) return 0;
        fat_mem_set(sbi, clus, val);
        return 1;
    }
    uint32_t lba, off;
    if (!fat_locate(sbi, clus, &lba, &off)) return 0;
    if (!fat_load(sbi, lba)) return 0;
    uint32_t old = rd32(sbi->fatsec + off);
    wr32(sbi->fatsec + off, (old & 0xF0000000u) | (val & FAT_MASK));
    sbi->fatsec_dirty = 1;
    return 1;
}

static int fat_is_eoc(uint32_t v) { return v >= FAT_EOC_MIN; }

// ---- FSInfo ----------------------------------------------------------
//
// A HINT, NOT A FACT. FSInfo's free count and next-free cluster are
// explicitly advisory in the spec, and a volume left dirty by another
// OS routinely has both wrong. So: read them at mount, USE the next-free
// hint as a search start (it is only ever an optimisation), and treat
// the free count as unknown until something asks -- at which point the
// FAT itself is counted and the answer cached. `df` reporting a stale
// number it read off a hint would be worse than reading nothing.

static void fsinfo_load(struct fat32_state *sbi) {
    sbi->v.free_hint = 0xFFFFFFFFu;
    sbi->v.free_count = 0xFFFFFFFFu;
    if (!sbi->v.fsinfo_sector) return;
    if (!vol_read(sbi, sbi->v.fsinfo_sector, 1, sbi->tmpsec)) return;
    if (rd32(sbi->tmpsec) != 0x41615252u) return;          // "RRaA"
    if (rd32(sbi->tmpsec + 484) != 0x61417272u) return;    // "rrAa"
    if (rd16(sbi->tmpsec + 510) != 0xAA55) return;
    uint32_t free_count = rd32(sbi->tmpsec + 488);
    uint32_t next_free = rd32(sbi->tmpsec + 492);
    sbi->fsinfo_free = free_count;
    sbi->fsinfo_hint = next_free;
    sbi->fsinfo_known = 1;
    if (next_free >= 2 && next_free < sbi->v.cluster_count + 2) sbi->v.free_hint = next_free;
    if (free_count <= sbi->v.cluster_count) sbi->v.free_count = free_count;
}

static void fsinfo_store(struct fat32_state *sbi) {
    if (!sbi->v.fsinfo_sector) return;
    if (sbi->fsinfo_known && sbi->fsinfo_free == sbi->v.free_count &&
        sbi->fsinfo_hint == sbi->v.free_hint) return;
    if (!vol_read(sbi, sbi->v.fsinfo_sector, 1, sbi->tmpsec)) return;
    if (rd32(sbi->tmpsec) != 0x41615252u) return;
    wr32(sbi->tmpsec + 488, sbi->v.free_count);
    wr32(sbi->tmpsec + 492, sbi->v.free_hint);
    sbi->fsinfo_known = vol_write(sbi, sbi->v.fsinfo_sector, 1, sbi->tmpsec) ? 1 : 0;
    sbi->fsinfo_free = sbi->v.free_count;
    sbi->fsinfo_hint = sbi->v.free_hint;
}

// BEFORE ANY CLUSTER IS FREED: the name that let go of it is on the disk,
// not held. The other way round a crash leaves a name on clusters the next
// file is given.
static int names_out(struct fat32_state *sbi) {
    int ok = fat_flush(sbi);
    return held_out(sbi) && ok;
}

static int chain_free(struct fat32_state *sbi, uint32_t start);

// The clusters of every delete since the settle, freed: names_out() ONCE for
// all of them, which is what makes a tree of small files one write per
// directory sector rather than four per file.
static int frees_out(struct fat32_state *sbi) {
    if (!sbi->nlater) return 1;
    if (!names_out(sbi)) return 0;   // kept: a name on the disk may still lead there
    // OFF THE LIST FIRST: one that fails half way is lost space, where a
    // second try could free a cluster the next file has been given.
    int ok = 1;
    while (sbi->nlater)
        if (!chain_free(sbi, sbi->later[--sbi->nlater])) ok = 0;
    return ok;
}

// `start`'s chain freed at the settle. 0 when it must be done now.
static int free_later(struct fat32_state *sbi, uint32_t start) {
    if (!sbi->v.dev->removable) return 0;
    if (sbi->nlater == sbi->later_cap) {
        int cap = sbi->later_cap ? sbi->later_cap * 2 : 32;
        uint32_t *more = kmalloc((size_t)cap * sizeof *more);
        if (!more) return 0;
        if (sbi->nlater) k_memcpy(more, sbi->later, (size_t)sbi->nlater * sizeof *more);
        kfree(sbi->later);
        sbi->later = more;
        sbi->later_cap = cap;
    }
    sbi->later[sbi->nlater++] = start;
    return 1;
}

// The FAT cache written back and FSInfo refreshed, then the DEVICE
// flushed. Without the flush a write-back cache holds the change until
// something else evicts it, which is a durable-looking write that is not.
static int fat_sync_durable(struct fat32_state *sbi) {
    int ok = held_out(sbi) && frees_out(sbi);
    if (!fat_flush(sbi)) ok = 0;
    fsinfo_store(sbi);
    if (!blkdev_flush(sbi->v.dev)) ok = 0;
    return ok;
}

// Every mutating operation ends here. On a REMOVABLE disk all of it is
// vfs.c's settle(), which every call there ends in or owes: two FATs and
// FSInfo written per file were most of what a copy of small files cost.
static int fat_sync(struct fat32_state *sbi) {
    return sbi->v.dev->removable ? 1 : fat_sync_durable(sbi);
}

// ---- cluster chains --------------------------------------------------

static int chain_next(struct fat32_state *sbi, uint32_t clus, uint32_t *out) {
    uint32_t v;
    if (!fat_get(sbi, clus, &v)) return 0;
    *out = v;
    return 1;
}

// The nth cluster of a chain, or 0 if the chain is shorter than that.
static uint32_t chain_nth(struct fat32_state *sbi, uint32_t start, uint32_t n) {
    uint32_t c = start;
    while (n--) {
        uint32_t next;
        if (!cluster_valid(sbi, c) || !chain_next(sbi, c, &next)) return 0;
        if (!cluster_valid(sbi, next)) return 0;
        c = next;
    }
    return cluster_valid(sbi, c) ? c : 0;
}

// Finds a free cluster, marks it as the end of a chain, and links it to
// `prev` when prev is a real cluster. Returns 0 when the volume is full.
//
// THE SEARCH STARTS AT THE HINT AND WRAPS, which is what stops a volume
// that has been written to for a while re-scanning from cluster 2 on
// every allocation. The hint is advisory (see fsinfo_load), so a wrong
// one costs a longer search and never a wrong answer.
static uint32_t cluster_alloc(struct fat32_state *sbi, uint32_t prev) {
    uint32_t total = sbi->v.cluster_count;
    uint32_t start = (sbi->v.free_hint >= 2 && sbi->v.free_hint < total + 2) ? sbi->v.free_hint : 2;
    for (uint32_t i = 0; i < total; i++) {
        uint32_t c = start + i;
        if (c >= total + 2) c -= total; // wrap, staying in [2, total+2)
        uint32_t v;
        if (!fat_get(sbi, c, &v)) return 0;
        if (v != FAT_FREE) continue;
        if (!fat_set(sbi, c, FAT_EOC)) return 0;
        if (cluster_valid(sbi, prev) && !fat_set(sbi, prev, c)) return 0;
        sbi->v.free_hint = (c + 1 < total + 2) ? c + 1 : 2;
        if (sbi->v.free_count != 0xFFFFFFFFu && sbi->v.free_count) sbi->v.free_count--;
        return c;
    }
    // Full, but for what was deleted since the settle.
    return sbi->nlater && frees_out(sbi) ? cluster_alloc(sbi, prev) : 0;
}

static int cluster_zero(struct fat32_state *sbi, uint32_t clus) {
    uint32_t base = cluster_first_sector(sbi, clus);
    uint32_t spc = sbi->v.sectors_per_cluster;
    // One transfer where the device takes the cluster in one (every disk
    // but legacy PIO ATA); per sector only when the heap says no.
    uint8_t *zeros = spc <= (uint32_t)blkdev_max_sectors_per_xfer(sbi->v.dev)
                   ? kzalloc((size_t)spc * SECTOR) : NULL;
    if (zeros) {
        int ok = vol_write(sbi, base, (int)spc, zeros);
        kfree(zeros);
        return ok;
    }
    k_memset(sbi->datasec, 0, SECTOR);
    for (uint32_t i = 0; i < spc; i++) {
        if (!vol_write(sbi, base + i, 1, sbi->datasec)) return 0;
    }
    return 1;
}

// Frees a whole chain from `start`. Walks first, frees as it goes; a
// cycle (a corrupt FAT pointing back at itself) would otherwise be an
// infinite loop in the kernel, so the walk is bounded by the cluster
// count.
static int chain_free(struct fat32_state *sbi, uint32_t start) {
    if (!cluster_valid(sbi, start)) return 1;
    uint32_t c = start;
    uint32_t guard = sbi->v.cluster_count + 2;
    while (cluster_valid(sbi, c) && guard--) {
        uint32_t next;
        if (!chain_next(sbi, c, &next)) return 0;
        if (!fat_set(sbi, c, FAT_FREE)) return 0;
        if (sbi->v.free_count != 0xFFFFFFFFu) sbi->v.free_count++;
        if (sbi->v.free_hint > c) sbi->v.free_hint = c;
        c = next;
    }
    return 1;
}

// ---- names ------------------------------------------------------------

static char up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c; }
static char down(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }

// FAT IS CASE-INSENSITIVE AND CASE-PRESERVING, which is not a quirk to
// paper over: it is the format's rule, other operating systems rely on
// it, and a driver that compared case-sensitively would fail to find
// GRUB's own files. ASCII ONLY: a byte past ASCII is compared exactly
// (the top comment says why there is no Unicode fold).
static int name_eq(const char *a, const char *b) {
    while (*a && *b) {
        if (up(*a) != up(*b)) return 0;
        a++; b++;
    }
    return *a == *b;
}

// Unpack an 8.3 name into "name.ext", honouring the NT case bits (0x08
// = base is lowercase, 0x10 = extension is lowercase) that Windows
// writes so a short name like "grub.cfg" round-trips without an LFN.
static void short_name_unpack(const uint8_t *raw, uint8_t nt_flags, char *out) {
    int n = 0;
    for (int i = 0; i < 8 && raw[i] != ' '; i++) {
        char c = (char)raw[i];
        out[n++] = (nt_flags & 0x08) ? down(c) : c;
    }
    int has_ext = 0;
    for (int i = 8; i < 11; i++) if (raw[i] != ' ') has_ext = 1;
    if (has_ext) {
        out[n++] = '.';
        for (int i = 8; i < 11 && raw[i] != ' '; i++) {
            char c = (char)raw[i];
            out[n++] = (nt_flags & 0x10) ? down(c) : c;
        }
    }
    out[n] = '\0';
    // 0x05 is a real 0xE5 first byte, escaped because 0xE5 means
    // "deleted" in that position. Undo it, or a legitimately named file
    // reads back with the wrong first character.
    if (raw[0] == 0x05) out[0] = (char)0xE5;
}

static int is_shortname_char(char c) {
    if (c >= 'A' && c <= 'Z') return 1;
    if (c >= '0' && c <= '9') return 1;
    if (c >= 'a' && c <= 'z') return 1;
    return k_strchr("$%'-_@~`!(){}^#& ", c) != 0;
}

// Can `name` be stored as a plain 8.3 entry with no LFN? Returns the
// packed form in `out11` when it can. The CASE rules are the subtle
// part: a name that is all-lowercase or all-uppercase in each of its
// two halves fits with an NT case bit; a MIXED-case name does not, and
// needs an LFN to preserve what the user typed.
static int short_name_pack(const char *name, uint8_t *out11, uint8_t *out_nt) {
    k_memset(out11, ' ', 11);
    *out_nt = 0;
    int len = (int)k_strlen(name);
    if (len == 0 || len > 12) return 0;
    if (k_strcmp(name, ".") == 0 || k_strcmp(name, "..") == 0) return 0;

    const char *dot = 0;
    for (const char *p = name; *p; p++) if (*p == '.') { if (dot) return 0; dot = p; }

    int base_len = dot ? (int)(dot - name) : len;
    int ext_len = dot ? len - base_len - 1 : 0;
    if (base_len < 1 || base_len > 8 || ext_len > 3) return 0;

    int base_lower = 0, base_upper = 0, ext_lower = 0, ext_upper = 0;
    for (int i = 0; i < base_len; i++) {
        char c = name[i];
        if (!is_shortname_char(c) || c == ' ') return 0;
        if (c >= 'a' && c <= 'z') base_lower = 1;
        if (c >= 'A' && c <= 'Z') base_upper = 1;
        out11[i] = (uint8_t)up(c);
    }
    for (int i = 0; i < ext_len; i++) {
        char c = name[base_len + 1 + i];
        if (!is_shortname_char(c) || c == ' ') return 0;
        if (c >= 'a' && c <= 'z') ext_lower = 1;
        if (c >= 'A' && c <= 'Z') ext_upper = 1;
        out11[8 + i] = (uint8_t)up(c);
    }
    if (base_lower && base_upper) return 0;
    if (ext_lower && ext_upper) return 0;
    if (base_lower) *out_nt |= 0x08;
    if (ext_lower) *out_nt |= 0x10;
    if (out11[0] == 0xE5) out11[0] = 0x05;
    return 1;
}

// The checksum every LFN entry of a set carries, computed over the 8.3
// name it belongs to. It is what ties a run of LFN entries to their
// short entry: a set whose checksum does not match is ORPHANED and must
// be ignored, which is how a directory edited by a driver that does not
// understand LFN still reads correctly.
static uint8_t short_name_checksum(const uint8_t *raw11) {
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++) sum = (uint8_t)(((sum & 1) ? 0x80 : 0) + (sum >> 1) + raw11[i]);
    return sum;
}

// ---- directory entries -------------------------------------------------

// Where an entry lives, so a caller can rewrite it without walking
// again. `lfn_count` is how many LFN entries precede it -- deleting the
// entry has to delete those too, or the next driver to read the
// directory sees a name attached to nothing.
struct dirloc {
    uint32_t sector;
    uint32_t offset;    // byte offset within that sector
    uint32_t lfn_start_sector;
    uint32_t lfn_start_offset;
    int lfn_count;
};

struct dirent_info {
    char name[FAT_NAME_MAX + 1];
    uint8_t attr;
    uint32_t cluster;
    uint32_t size;
    uint16_t wrt_date, wrt_time;
    uint16_t crt_date, crt_time;
    struct dirloc loc;
};

// THE HIGH WORD (bytes 20-21) IS FAT32's ALONE: on FAT12/16 it is reserved, and OS/2 and NT keep an EA
// handle there, DR-DOS access rights -- read as a cluster it puts the file past the volume. So it is
// neither read nor written there (Linux's fat_get_start()).
static uint32_t ent_cluster(const struct fat32_state *sbi, const uint8_t *e) {
    return (sbi->v.bits == 32 ? (uint32_t)rd16(e + 20) << 16 : 0) | rd16(e + 26);
}

static void ent_set_cluster(const struct fat32_state *sbi, uint8_t *e, uint32_t c) {
    if (sbi->v.bits == 32) wr16(e + 20, (uint16_t)(c >> 16));
    wr16(e + 26, (uint16_t)(c & 0xFFFF));
}

// Copies one LFN entry's 13 UTF-16 slots into `dst`, as code units.
// Returns how many were real (a set's last entry is padded with a NUL
// then 0xFFFF). A surrogate pair may straddle two entries, so pairing
// waits for the whole set (walk_next()).
static int lfn_chars(const uint8_t *e, uint16_t *dst) {
    static const int offs[LFN_CHARS] = {1,3,5,7,9, 14,16,18,20,22,24, 28,30};
    int n = 0;
    for (int i = 0; i < LFN_CHARS; i++) {
        uint16_t u = rd16(e + offs[i]);
        if (u == 0x0000 || u == 0xFFFF) break;
        dst[n++] = u;
    }
    return n;
}

// Iterates a directory's entries, assembling LFN sets. `state` is the
// caller's cursor; start it zeroed. Returns 1 and fills `out` for each
// real entry, 0 at the end of the directory.
struct dirwalk {
    uint32_t cluster;      // current cluster (0 = not started)
    uint32_t start;        // the directory's first cluster
    uint32_t sec_in_clus;
    uint32_t hops;         // clusters followed, bounded by FAT_DIR_MAX_BYTES
    uint32_t off;          // byte offset in the loaded sector
    uint32_t cur_sector;   // the LBA currently in dirsec
    int loaded;
    // LFN accumulation, in UTF-16 code units
    uint16_t lfn[LFN_MAX_ENTRIES * LFN_CHARS];
    int lfn_len;
    uint8_t lfn_sum;
    int lfn_total;         // the set's entry count, from its first (0x40) entry
    int lfn_count;
    uint32_t lfn_sector, lfn_offset;
    int done;
};

static void walk_begin(struct dirwalk *w, uint32_t start_cluster) {
    k_memset(w, 0, sizeof *w);
    w->start = start_cluster;
    w->cluster = start_cluster;
}

// Loads the sector the cursor points at, advancing clusters as needed.
// Returns 0 at the end of the chain.
static int walk_load(struct fat32_state *sbi, struct dirwalk *w) {
    if (w->done || !dir_valid(sbi, w->cluster)) return 0;
    if (is_fixed_root(sbi, w->cluster)) {
        if (w->sec_in_clus >= sbi->v.root_sectors) { w->done = 1; return 0; }
    } else if (w->sec_in_clus >= sbi->v.sectors_per_cluster) {
        uint32_t next;
        if (!chain_next(sbi, w->cluster, &next) || !cluster_valid(sbi, next)) { w->done = 1; return 0; }
        if (++w->hops >= FAT_DIR_MAX_BYTES / (sbi->v.sectors_per_cluster * SECTOR)) {
            static struct ratelimit rl;
            unsigned held;
            if (ratelimit_ok(&rl, &held))
                klog_printf("fat32: directory at cluster %u runs past 65536 entries -- a looping "
                            "chain, read no further (%u more)\n", w->start, held);
            w->done = 1;
            return 0;
        }
        w->cluster = next;
        w->sec_in_clus = 0;
    }
    uint32_t lba = (is_fixed_root(sbi, w->cluster) ? sbi->v.root_sector : cluster_first_sector(sbi, w->cluster))
                 + w->sec_in_clus;
    if (w->loaded && w->cur_sector == lba) return 1;
    if (!vol_read(sbi, lba, 1, sbi->dirsec)) { w->done = 1; return 0; }
    w->cur_sector = lba;
    w->loaded = 1;
    return 1;
}

static void walk_advance(struct dirwalk *w) {
    w->off += DIRENT_SIZE;
    if (w->off >= SECTOR) {
        w->off = 0;
        w->sec_in_clus++;
        w->loaded = 0;
    }
}

// The next real entry. A DELETED entry, a VOLUME LABEL and the `.`/`..`
// links are skipped -- the first two are not files, and the last two
// are handled by path resolution rather than being offered as names
// (fs.h's paths are normalized and never contain them).
static int walk_next(struct fat32_state *sbi, struct dirwalk *w, struct dirent_info *out) {
    for (;;) {
        if (!walk_load(sbi, w)) return 0;
        uint8_t *e = sbi->dirsec + w->off;

        if (e[0] == DIRENT_END) { w->done = 1; return 0; }
        if (e[0] == DIRENT_FREE) {
            w->lfn_len = 0; w->lfn_count = 0;
            walk_advance(w);
            continue;
        }

        uint8_t attr = e[11];
        if ((attr & ATTR_LFN) == ATTR_LFN) {
            uint8_t order = e[0];
            int index = (order & 0x3F);
            // 0x40 marks the set's HIGHEST-numbered entry, which is the
            // one stored FIRST -- so this is where a set begins on
            // disk, and where ent_erase() has to start deleting.
            if (order & 0x40) {
                w->lfn_len = 0;
                w->lfn_count = 0;
                w->lfn_sum = e[13];
                w->lfn_total = index;
                w->lfn_sector = w->cur_sector;
                w->lfn_offset = w->off;
            }
            if (index >= 1 && index <= LFN_MAX_ENTRIES && e[13] == w->lfn_sum) {
                int at = (index - 1) * LFN_CHARS;
                int n = lfn_chars(e, w->lfn + at);
                if (at + n > w->lfn_len) w->lfn_len = at + n;
                w->lfn_count++;
            } else {
                w->lfn_len = 0; w->lfn_count = 0; // orphaned or too long -- ignore the set
            }
            walk_advance(w);
            continue;
        }

        if (attr & ATTR_VOLUME_ID) { w->lfn_len = 0; w->lfn_count = 0; walk_advance(w); continue; }

        k_memset(out, 0, sizeof *out);
        out->attr = attr;
        out->cluster = ent_cluster(sbi, e);
        out->size = rd32(e + 28);
        out->crt_time = rd16(e + 14);
        out->crt_date = rd16(e + 16);
        out->wrt_time = rd16(e + 22);
        out->wrt_date = rd16(e + 24);
        out->loc.sector = w->cur_sector;
        out->loc.offset = w->off;

        // A LONG NAME IS ONLY THIS ENTRY'S IF ITS CHECKSUM MATCHES.
        // Otherwise the set belongs to something that was deleted and
        // this entry's real name is its 8.3 one.
        // A long name too long for FAT_NAME_MAX in UTF-8 is reported by
        // the short name -- but the set is still this entry's, so a
        // delete or rename removes it with the entry.
        // A set missing an entry has a hole in the middle of its name.
        if (w->lfn_len > 0 && w->lfn_sum == short_name_checksum(e) &&
            w->lfn_count == w->lfn_total) {
            if (kutf8_from_utf16le(w->lfn, w->lfn_len, out->name, FAT_NAME_MAX + 1) < 0)
                short_name_unpack(e, e[12], out->name);
            out->loc.lfn_count = w->lfn_count;
            out->loc.lfn_start_sector = w->lfn_sector;
            out->loc.lfn_start_offset = w->lfn_offset;
        } else {
            short_name_unpack(e, e[12], out->name);
            out->loc.lfn_count = 0;
        }

        w->lfn_len = 0; w->lfn_count = 0;
        walk_advance(w);
        // A `.` or `..` short entry is a directory's own links, not a
        // name anything here should see; A NAMELESS ENTRY IS NOT A FILE
        // (eleven spaces unpack to "", which no path can name); and a
        // '/' from the disk would make one name two components.
        if (!k_path_component_from_disk(out->name)) continue;
        return 1;
    }
}

static int dir_find(struct fat32_state *sbi, uint32_t dir_cluster, const char *name, struct dirent_info *out) {
    struct dirwalk w;
    walk_begin(&w, dir_cluster);
    struct dirent_info e;
    while (walk_next(sbi, &w, &e)) {
        if (name_eq(e.name, name)) { *out = e; return 1; }
    }
    return 0;
}

// ---- path resolution ---------------------------------------------------

static int same_loc(const struct dirent_info *a, const struct dirent_info *b) {
    return a->loc.sector == b->loc.sector && a->loc.offset == b->loc.offset;
}

// Splits `path` into the parent's cluster and the final component.
// Returns 0 if any intermediate component is missing or is not a
// directory. `path` is a normalized absolute path (see api/fs.h), so
// there are no `.`/`..` components to handle. A path that goes through the
// entry `outside` (or 0) is refused: a folder is not moved into itself, and
// only the entry says so where names fold case.
static int resolve_outside(struct fat32_state *sbi, const char *path, const struct dirent_info *outside,
                           uint32_t *out_dir, const char **out_leaf) {
    if (!path || path[0] != '/') return 0;
    const char *p = path + 1;
    uint32_t dir = sbi->v.root_cluster;

    for (;;) {
        const char *slash = k_strchr(p, '/');
        if (!slash) break;
        int len = (int)(slash - p);
        if (len == 0 || len > FAT_NAME_MAX) return 0;
        char seg[FAT_NAME_MAX + 1];
        k_memcpy(seg, p, (uint32_t)len);
        seg[len] = '\0';
        struct dirent_info e;
        if (!dir_find(sbi, dir, seg, &e)) return 0;
        if (!(e.attr & ATTR_DIRECTORY) || (outside && same_loc(&e, outside))) return 0;
        // A subdirectory whose first cluster is 0 is `..` pointing at
        // the root, which FAT encodes as 0 rather than as the root's
        // real cluster number.
        if (e.cluster && !cluster_valid(sbi, e.cluster)) return 0;   // below the data region is the FAT
        dir = e.cluster ? e.cluster : sbi->v.root_cluster;
        p = slash + 1;
    }
    *out_dir = dir;
    *out_leaf = p;
    return 1;
}

static int resolve_parent(struct fat32_state *sbi, const char *path, uint32_t *out_dir, const char **out_leaf) {
    return resolve_outside(sbi, path, 0, out_dir, out_leaf);
}

// The entry `path` names. Returns 0 for the root, which has no entry of
// its own -- callers that care about the root handle it before asking.
static int lookup(struct fat32_state *sbi, const char *path, struct dirent_info *out) {
    uint32_t dir;
    const char *leaf;
    if (!sbi->v.mounted) return 0;
    if (!path || k_strcmp(path, "/") == 0) return 0;
    if (!resolve_parent(sbi, path, &dir, &leaf)) return 0;
    if (leaf[0] == '\0' || k_strlen(leaf) > FAT_NAME_MAX) return 0;
    return dir_find(sbi, dir, leaf, out);
}

// ---- timestamps ---------------------------------------------------------
//
// FAT stores LOCAL time with two-second resolution and no timezone. The
// rest of this OS speaks epoch seconds (fs_stat_info), so the
// conversion happens here -- which is exactly what FS_CAP_EPOCH_TIME
// says a backend NOT declaring it does, and why fat32_ops does not
// declare it.

// FAT's fields are LOCAL time by specification, and this writes UTC --
// the kernel has no local time to write since the zone left ring 3
// (api/tz.h). That is Linux's `tz=UTC` vfat mount option, made the only
// behaviour rather than an option: the alternative is asking a ring-3
// service for an offset from inside a filesystem write.
static void rtc_to_fat(const struct rtc_time *t, uint16_t *out_date, uint16_t *out_time) {
    uint32_t year = t->year;
    if (year < 1980) year = 1980;
    if (year > 2107) year = 2107; // FAT's 7-bit year field ends here
    *out_date = (uint16_t)(((year - 1980) << 9) | ((uint32_t)t->month << 5) | t->day);
    *out_time = (uint16_t)(((uint32_t)t->hour << 11) | ((uint32_t)t->minute << 5) | (t->second / 2));
}

static void now_fat(uint16_t *out_date, uint16_t *out_time) {
    struct rtc_time t;
    ktime_read(&t);
    rtc_to_fat(&t, out_date, out_time);
}

static uint64_t fat_to_epoch(uint16_t date, uint16_t time) {
    if (date == 0) return 0;
    struct rtc_time t;
    t.year = (uint16_t)(1980 + ((date >> 9) & 0x7F));
    t.month = (uint8_t)((date >> 5) & 0x0F);
    t.day = (uint8_t)(date & 0x1F);
    t.hour = (uint8_t)((time >> 11) & 0x1F);
    t.minute = (uint8_t)((time >> 5) & 0x3F);
    t.second = (uint8_t)((time & 0x1F) * 2);
    if (t.month < 1 || t.month > 12 || t.day < 1 || t.day > 31) return 0;
    return cal_rtc_to_epoch(&t);
}

// ---- writing directory entries -------------------------------------------

// Rewrites the 32 bytes at `loc`. Reads the sector, patches, writes it
// back -- a read-modify-write, because a directory sector holds sixteen
// entries and fifteen of them belong to somebody else.
static int ent_patch(struct fat32_state *sbi, const struct dirloc *loc, uint32_t cluster, uint32_t size,
                     const uint16_t *wrt_date, const uint16_t *wrt_time) {
    if (!vol_read(sbi, loc->sector, 1, sbi->tmpsec)) return 0;
    uint8_t *e = sbi->tmpsec + loc->offset;
    ent_set_cluster(sbi, e, cluster);
    wr32(e + 28, size);
    if (wrt_date) wr16(e + 24, *wrt_date);
    if (wrt_time) wr16(e + 22, *wrt_time);
    return dir_put(sbi, loc->sector, sbi->tmpsec);
}

// Advances a directory cursor by one 32-byte entry, following the
// cluster chain when it runs off the end of one. Its own function
// because three callers need it and each got it slightly different.
static int dir_step(struct fat32_state *sbi, uint32_t *sector, uint32_t *off) {
    *off += DIRENT_SIZE;
    if (*off < SECTOR) return 1;
    *off = 0;
    // The fixed root's sectors run on to its end, and no further.
    if (in_fixed_root(sbi, *sector)) {
        if (*sector + 1 >= sbi->v.root_sector + sbi->v.root_sectors) return 0;
        (*sector)++;
        return 1;
    }
    // Recovering the cluster from the sector is exact, because a
    // cluster IS a run of contiguous sectors.
    uint32_t clus = (*sector - sbi->v.first_data_sector) / sbi->v.sectors_per_cluster + 2;
    uint32_t sec_in = (*sector - sbi->v.first_data_sector) % sbi->v.sectors_per_cluster;
    if (sec_in + 1 < sbi->v.sectors_per_cluster) { (*sector)++; return 1; }
    uint32_t next;
    if (!chain_next(sbi, clus, &next) || !cluster_valid(sbi, next)) return 0;
    *sector = cluster_first_sector(sbi, next);
    return 1;
}

// Marks an entry and its LFN set deleted. Walks FORWARD from the LFN
// start to the short entry, which is the order they sit on disk.
static int ent_erase(struct fat32_state *sbi, const struct dirloc *loc) {
    uint32_t sector = loc->lfn_count ? loc->lfn_start_sector : loc->sector;
    uint32_t off = loc->lfn_count ? loc->lfn_start_offset : loc->offset;
    int remaining = loc->lfn_count + 1;

    // The LFN set and its short entry are contiguous in the directory,
    // but may straddle a sector (and a cluster) boundary. Rather than
    // re-deriving the chain, this walks the directory again from the
    // known start sector -- the set is at most LFN_MAX_ENTRIES + 1
    // entries, so at most two sectors are involved in practice.
    while (remaining > 0) {
        if (!vol_read(sbi, sector, 1, sbi->tmpsec)) return 0;
        int dirty = 0;
        while (remaining > 0 && off < SECTOR) {
            sbi->tmpsec[off] = DIRENT_FREE;
            dirty = 1;
            off += DIRENT_SIZE;
            remaining--;
        }
        if (dirty && !dir_put(sbi, sector, sbi->tmpsec)) return 0;
        if (remaining <= 0) break;
        // off has run past the sector; dir_step from the last entry
        // walks to the next sector (and the next cluster, if this was
        // the last sector of one).
        off -= DIRENT_SIZE;
        if (!dir_step(sbi, &sector, &off)) return 0;
    }
    return 1;
}

// Finds `need` consecutive free entries in a directory, growing it by a
// cluster if there is no such run. Returns the sector/offset of the
// first, or 0.
//
// GROWING A DIRECTORY IS WHY THIS RETURNS A SECTOR RATHER THAN AN
// INDEX: a directory is a cluster chain, so entry N and entry N+1 can
// be a cluster apart, and an index would have to be re-walked to be
// used.
static int dir_find_run(struct fat32_state *sbi, uint32_t dir_cluster, int need, uint32_t *out_sector, uint32_t *out_off) {
    uint32_t clus = dir_cluster;
    uint32_t run_sector = 0, run_off = 0;
    int run = 0;
    uint32_t guard = sbi->v.cluster_count + 2;
    if (!dir_valid(sbi, clus)) return 0;
    int fixed = is_fixed_root(sbi, clus);

    for (;;) {
        uint32_t span = fixed ? sbi->v.root_sectors : sbi->v.sectors_per_cluster;
        uint32_t base = fixed ? sbi->v.root_sector : cluster_first_sector(sbi, clus);
        for (uint32_t s = 0; s < span; s++) {
            uint32_t lba = base + s;
            if (!vol_read(sbi, lba, 1, sbi->dirsec)) return 0;
            for (uint32_t o = 0; o < SECTOR; o += DIRENT_SIZE) {
                uint8_t first = sbi->dirsec[o];
                if (first == DIRENT_END || first == DIRENT_FREE) {
                    if (run == 0) { run_sector = lba; run_off = o; }
                    if (++run == need) { *out_sector = run_sector; *out_off = run_off; return 1; }
                } else {
                    run = 0;
                }
            }
        }
        if (fixed) return 0;   // FAT12/16's root is full: it cannot grow
        uint32_t next;
        if (!chain_next(sbi, clus, &next)) return 0;
        if (cluster_valid(sbi, next)) {
            if (!guard--) return 0;
            clus = next;
            continue;
        }
        // Out of directory. Extend it by one cluster and zero it, which
        // makes every entry in it DIRENT_END -- so the run continues
        // into it rather than restarting.
        uint32_t fresh = cluster_alloc(sbi, clus);
        if (!fresh) return 0;
        if (!cluster_zero(sbi, fresh)) return 0;
        clus = fresh;
    }
}

// Writes an LFN set plus its short entry at a located run.
//
// THE SET IS STORED IN REVERSE: the HIGHEST-numbered LFN entry comes
// FIRST on disk and carries the 0x40 "last" bit, then they count down,
// and the 8.3 entry is last. Writing them the other way round produces
// a name every other driver reads backwards -- which is exactly what
// this did on its first outing, and what mtools would have shown.
//
// `moved` is the file a rename gives this name to: its write time.
static int dir_write_set(struct fat32_state *sbi, uint32_t sector, uint32_t off, const uint8_t *raw11,
                         uint8_t nt_flags, const uint16_t *longname, int namelen, int lfn_entries,
                         uint8_t attr, uint32_t cluster, uint32_t size, const struct dirent_info *moved) {
    uint8_t sum = short_name_checksum(raw11);
    uint16_t date, time;
    now_fat(&date, &time);
    static const int offs[LFN_CHARS] = {1,3,5,7,9, 14,16,18,20,22,24, 28,30};

    for (int index = lfn_entries; index >= 1; index--) {
        if (!vol_read(sbi, sector, 1, sbi->tmpsec)) return 0;
        uint8_t *e = sbi->tmpsec + off;
        k_memset(e, 0, DIRENT_SIZE);
        e[0] = (uint8_t)(index | ((index == lfn_entries) ? 0x40 : 0));
        e[11] = ATTR_LFN;
        e[12] = 0;
        e[13] = sum;
        wr16(e + 26, 0);
        for (int c = 0; c < LFN_CHARS; c++) {
            int at = (index - 1) * LFN_CHARS + c;
            uint16_t u;
            // The character AFTER the name is a NUL and everything past
            // that is 0xFFFF -- padding a set with zeroes instead makes
            // the name look 13 characters long to a reader that stops
            // at the first NUL and finds none.
            if (at < namelen) u = longname[at];
            else if (at == namelen) u = 0x0000;
            else u = 0xFFFF;
            wr16(e + offs[c], u);
        }
        if (!dir_put(sbi, sector, sbi->tmpsec)) return 0;
        if (!dir_step(sbi, &sector, &off)) return 0;
    }

    if (!vol_read(sbi, sector, 1, sbi->tmpsec)) return 0;
    uint8_t *e = sbi->tmpsec + off;
    k_memset(e, 0, DIRENT_SIZE);
    k_memcpy(e, raw11, 11);
    e[11] = attr;
    e[12] = nt_flags;
    wr16(e + 14, time);
    wr16(e + 16, date);
    wr16(e + 18, date);   // last-access date
    wr16(e + 22, moved ? moved->wrt_time : time);
    wr16(e + 24, moved ? moved->wrt_date : date);
    ent_set_cluster(sbi, e, cluster);
    wr32(e + 28, size);
    return dir_put(sbi, sector, sbi->tmpsec) ? 1 : 0;
}

// Marks `count` entries from (sector, off) free. What dir_create() uses
// to clean up after a half-written set: a run of LFN entries with no
// short entry behind them is an ORPHAN, which every other driver
// silently ignores and this one used to report as a nameless file.
static int dir_free_run(struct fat32_state *sbi, uint32_t sector, uint32_t off, int count) {
    while (count-- > 0) {
        if (!vol_read(sbi, sector, 1, sbi->tmpsec)) return 0;
        sbi->tmpsec[off] = DIRENT_FREE;
        if (!dir_put(sbi, sector, sbi->tmpsec)) return 0;
        if (count && !dir_step(sbi, &sector, &off)) return 0;
    }
    return 1;
}

// Makes an 8.3 alias for a long name: the first six acceptable
// characters, "~N", and the first three extension characters. N counts
// up until nothing in the directory collides -- Windows' rule, and the
// reason two long names starting the same way do not overwrite one
// another's short entry.
//
// ONE '_' PER CHARACTER past ASCII, not per byte: "Käse.txt" is
// "K_SE~1.TXT", as Windows writes it when the character has no
// equivalent short-name character (this driver keeps no OEM code page).
static int alias_char(const char **p) {
    int len;
    uint32_t cp = kutf8_decode(*p, -1, &len);
    *p += len > 0 ? len : 1;
    char c = cp < 0x80 ? up((char)cp) : '_';
    if (!is_shortname_char(c) || c == ' ' || c == '.') c = '_';
    return c;
}

static int make_alias(struct fat32_state *sbi, uint32_t dir_cluster, const char *name, uint8_t *out11) {
    const char *dot = 0;
    for (const char *p = name; *p; p++) if (*p == '.') dot = p;

    for (int n = 1; n <= 99; n++) {
        k_memset(out11, ' ', 11);
        int base_len = (n < 10) ? 6 : 5;
        int w = 0;
        for (const char *p = name; *p && p != dot && w < base_len;)
            out11[w++] = (uint8_t)alias_char(&p);
        if (w == 0) out11[w++] = '_';
        out11[w++] = '~';
        if (n >= 10) out11[w++] = (uint8_t)('0' + n / 10);
        out11[w++] = (uint8_t)('0' + n % 10);
        if (dot) {
            const char *p = dot + 1;
            for (int i = 0; i < 3 && *p; i++) out11[8 + i] = (uint8_t)alias_char(&p);
        }

        // Collision check against every SHORT name in the directory.
        struct dirwalk w2;
        walk_begin(&w2, dir_cluster);
        struct dirent_info e;
        int clash = 0;
        char candidate[13];
        short_name_unpack(out11, 0, candidate);
        while (walk_next(sbi, &w2, &e)) {
            char theirs[13];
            // Compare against the entry's own SHORT name, which is what
            // the alias must not duplicate -- two entries may have
            // different long names and the same 8.3 alias.
            //
            // INTO tmpsec, NOT dirsec. dirsec is the WALK's
            // sector and re-reading into it mid-walk is the
            // shared-scratch bug this file's state comment warns about:
            // the walk kept its "loaded" flag, carried on over the
            // other sector's bytes, and produced a directory full of
            // nonsense -- which surfaced as a create that failed and
            // left a nameless entry behind.
            if (!vol_read(sbi, e.loc.sector, 1, sbi->tmpsec)) break;
            short_name_unpack(sbi->tmpsec + e.loc.offset, 0, theirs);
            if (name_eq(theirs, candidate)) { clash = 1; break; }
        }
        if (!clash) return 1;
    }
    return 0;
}

// Creates an entry. `attr` is ATTR_DIRECTORY for a directory (whose
// first cluster is allocated and seeded with `.`/`..` here) or
// ATTR_ARCHIVE for a file (which starts with no clusters at all --
// FAT's own representation of an empty file, and what makes `touch`
// free). With `moved`, a second name for that file or directory instead,
// complete from its first write.
static int dir_create(struct fat32_state *sbi, uint32_t dir_cluster, const char *name, uint8_t attr,
                      const struct dirent_info *moved) {
    if (!name || !name[0]) return 0;
    int namelen = (int)k_strlen(name);
    if (namelen > FAT_NAME_MAX) return 0;
    for (int i = 0; i < namelen; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20) return 0;
        if (k_strchr("\\/:*?\"<>|", (char)c)) return 0;
    }
    // INVALID UTF-8 IS REFUSED, as exFAT refuses it: the long name is
    // UTF-16, and a byte with no character to stand for could only be
    // written as a guess that never matches on lookup again.
    uint16_t name16[FAT_NAME_MAX];
    int units = kutf8_to_utf16le(name, namelen, name16, FAT_NAME_MAX);
    if (units <= 0) return 0;

    uint8_t raw11[11], nt_flags = 0;
    int lfn_entries = 0;
    if (!short_name_pack(name, raw11, &nt_flags)) {
        if (!make_alias(sbi, dir_cluster, name, raw11)) return 0;
        nt_flags = 0;
        lfn_entries = (units + LFN_CHARS - 1) / LFN_CHARS;
    }

    uint32_t first = 0;
    if ((attr & ATTR_DIRECTORY) && !moved) {
        first = cluster_alloc(sbi, 0);
        if (!first) return 0;
        if (!cluster_zero(sbi, first)) return 0;
        // `.` and `..`, which every FAT directory but the root carries.
        // `..` pointing at the root is stored as 0, not as the root's
        // cluster number -- a rule that exists because FAT12/16 roots
        // have no cluster number at all.
        k_memset(sbi->tmpsec, 0, SECTOR);
        uint16_t date, time;
        now_fat(&date, &time);
        uint8_t *dot = sbi->tmpsec;
        k_memset(dot, ' ', 11);
        dot[0] = '.';
        dot[11] = ATTR_DIRECTORY;
        wr16(dot + 22, time); wr16(dot + 24, date);
        ent_set_cluster(sbi, dot, first);
        uint8_t *dotdot = sbi->tmpsec + DIRENT_SIZE;
        k_memset(dotdot, ' ', 11);
        dotdot[0] = '.'; dotdot[1] = '.';
        dotdot[11] = ATTR_DIRECTORY;
        wr16(dotdot + 22, time); wr16(dotdot + 24, date);
        ent_set_cluster(sbi, dotdot, dir_cluster == sbi->v.root_cluster ? 0 : dir_cluster);
        if (!dir_put(sbi, cluster_first_sector(sbi, first), sbi->tmpsec)) return 0;
    }

    uint32_t sector, off;
    if (!dir_find_run(sbi, dir_cluster, lfn_entries + 1, &sector, &off)) {
        if (first) chain_free(sbi, first);
        return 0;
    }
    // The new directory's cluster is marked used before a name leads to it:
    // the other way round a crash gives the next file the same cluster.
    if (first && !fat_order(sbi)) return 0;
    if (!dir_write_set(sbi, sector, off, raw11, nt_flags, name16, units, lfn_entries, attr,
                       moved ? moved->cluster : first, moved ? moved->size : 0, moved)) {
        // A HALF-WRITTEN SET IS WORSE THAN NO SET: the LFN entries
        // without their short entry are an orphan run that every reader
        // has to skip, and this one reported as a nameless file.
        dir_free_run(sbi, sector, off, lfn_entries + 1);
        if (first) chain_free(sbi, first);
        return 0;
    }

    // CREATED MEANS FINDABLE, and it is worth reading back to say so: a
    // rename erases the old name next.
    struct dirent_info again;
    if (!dir_find(sbi, dir_cluster, name, &again)) {
        dir_free_run(sbi, sector, off, lfn_entries + 1);
        if (first) chain_free(sbi, first);
        return 0;
    }
    return 1;
}

// ---- file data ----------------------------------------------------------

// THE WHOLE SECTORS FROM `sec_in` OF `clus` ON THAT ARE ONE TRANSFER: to
// the end of the cluster, then on through each next cluster that follows
// it on disk, at most `want` and one command's worth. Sector by sector, a
// 32 MiB copy to a USB stick was 65536 commands and three minutes. `grow`
// allocates a missing next cluster (a write past the end) -- linked into
// the chain, so the caller's own step finds it even when it is not
// adjacent and ends the run.
static uint32_t data_run(struct fat32_state *sbi, uint32_t clus, uint32_t sec_in,
                         uint32_t want, int grow) {
    uint32_t spc = sbi->v.sectors_per_cluster;
    uint32_t most = (uint32_t)blkdev_max_sectors_per_xfer(sbi->v.dev);
    uint32_t spb = blkdev_block_sectors(sbi->v.dev);
    // On a 4K-sector disk an unaligned run bounces through a span up to a
    // block longer at each end, and that span must fit one transfer too.
    if (spb > 1) most = most > 2 * spb ? most - 2 * spb : 1;
    if (want > most) want = most;
    uint32_t n = spc - sec_in;
    while (n < want) {
        uint32_t next;
        if (!chain_next(sbi, clus, &next)) break;
        if (!cluster_valid(sbi, next) && (!grow || !(next = cluster_alloc(sbi, clus)))) break;
        if (next != clus + 1) break;
        clus = next;
        n += spc;
    }
    return n < want ? n : want;
}

// Reads up to `len` bytes at `offset` from a chain. Short at EOF, which
// fs_read_range()'s contract allows.
static uint32_t chain_read(struct fat32_state *sbi, uint32_t start, uint32_t size, uint64_t offset,
                           void *buf, uint32_t len) {
    if (offset >= size) return 0;
    if (offset + len > size) len = (uint32_t)(size - offset);
    if (!len) return 0;

    uint32_t cluster_bytes = sbi->v.sectors_per_cluster * SECTOR;
    uint32_t got = 0;
    uint8_t *dst = buf;

    uint32_t clus = chain_nth(sbi, start, (uint32_t)(offset / cluster_bytes));
    uint32_t within = (uint32_t)(offset % cluster_bytes);

    while (got < len && cluster_valid(sbi, clus)) {
        uint32_t sec_in = within / SECTOR;
        uint32_t sec_off = within % SECTOR;
        uint32_t lba = cluster_first_sector(sbi, clus) + sec_in;

        uint32_t take = SECTOR - sec_off;
        if (take > len - got) take = len - got;

        if (sec_off == 0 && take == SECTOR) {
            // Whole sectors go straight to the caller's buffer, as many
            // as are contiguous on disk (data_run()), no bounce.
            uint32_t n = data_run(sbi, clus, sec_in, (len - got) / SECTOR, 0);
            if (!vol_read(sbi, lba, (int)n, dst + got)) break;
            take = n * SECTOR;
        } else {
            if (!vol_read(sbi, lba, 1, sbi->datasec)) break;
            k_memcpy(dst + got, sbi->datasec + sec_off, take);
        }
        got += take;
        within += take;
        int stepped = 1;
        while (within >= cluster_bytes && stepped) {
            uint32_t next;
            stepped = chain_next(sbi, clus, &next);
            if (stepped) { clus = next; within -= cluster_bytes; }
        }
        if (!stepped) break;
    }
    return got;
}

// Writes `len` bytes at `offset`, extending the chain as needed.
// `*io_start` is the file's first cluster and is UPDATED when a file
// that had none gets its first. Returns 1 on success.
// `size` is the file's length on disk: a cluster missing INSIDE it is a
// chain shorter than its entry says, refused rather than zero-filled --
// a crafted 2 GiB size on a one-cluster file would otherwise fill the
// volume with zeros on the first append (Linux's "invalid FAT chain").
static int chain_short(uint64_t at, uint64_t size) {
    if (at >= size) return 0;
    static struct ratelimit rl;
    unsigned held;
    if (ratelimit_ok(&rl, &held))
        klog_printf("fat32: a file's chain ends before its size -- not written (%u more)\n", held);
    return 1;
}

// `n` sectors at `lba` from `src`, of which the last holds only `tail` bytes
// of it; the rest of that one is zeroed. ONE COMMAND for the end of a file,
// where its odd bytes used to be a read and a small write of their own --
// tens of milliseconds a file on a stick. -1: no memory, nothing written.
#define TAIL_SECTORS 64u
static int write_with_tail(struct fat32_state *sbi, uint32_t lba, uint32_t n, const uint8_t *src, uint32_t tail) {
    uint32_t last = n < TAIL_SECTORS ? n : TAIL_SECTORS, head = n - last;
    uint8_t *b = kmalloc(last * SECTOR);
    if (!b) return -1;
    k_memcpy(b, src + head * SECTOR, (last - 1) * SECTOR + tail);
    k_memset(b + (last - 1) * SECTOR + tail, 0, SECTOR - tail);
    int ok = (!head || vol_write(sbi, lba, (int)head, src)) && vol_write(sbi, lba + head, (int)last, b);
    kfree(b);
    return ok;
}

static int chain_write(struct fat32_state *sbi, uint32_t *io_start, uint64_t size, uint64_t offset,
                       const void *buf, uint32_t len) {
    uint32_t cluster_bytes = sbi->v.sectors_per_cluster * SECTOR;
    const uint8_t *src = buf;
    uint32_t done = 0;

    if (!cluster_valid(sbi, *io_start)) {
        if (chain_short(0, size)) return 0;
        uint32_t c = cluster_alloc(sbi, 0);
        if (!c) return 0;
        // ZEROED ONLY WHERE THIS WRITE DOES NOT REACH: a first write that
        // covers the cluster needs none, and a smaller one goes out with
        // its zeroed tail as ONE command -- on a stick each small write is
        // tens of milliseconds, and the zeroing was one more per file.
        uint32_t spc = sbi->v.sectors_per_cluster;
        int covered = offset == 0 && len >= cluster_bytes;
        uint8_t *whole = !covered && offset == 0 &&
                         spc <= (uint32_t)blkdev_max_sectors_per_xfer(sbi->v.dev)
                       ? kzalloc(cluster_bytes) : NULL;
        if (whole) {
            k_memcpy(whole, buf, len);
            int ok = vol_write(sbi, cluster_first_sector(sbi, c), (int)spc, whole);
            kfree(whole);
            if (ok) *io_start = c;
            return ok;
        }
        if (!covered && !cluster_zero(sbi, c)) return 0;
        *io_start = c;
    }

    uint32_t want_index = (uint32_t)(offset / cluster_bytes);
    uint32_t clus = *io_start;
    for (uint32_t i = 0; i < want_index; i++) {
        uint32_t next;
        if (!chain_next(sbi, clus, &next)) return 0;
        if (!cluster_valid(sbi, next)) {
            // A WRITE PAST THE END GROWS THE FILE, and the clusters in
            // the gap are ZEROED -- a sparse hole reading as whatever
            // was there before is somebody else's deleted data.
            if (chain_short((uint64_t)(i + 1) * cluster_bytes, size)) return 0;
            next = cluster_alloc(sbi, clus);
            if (!next) return 0;
            if (!cluster_zero(sbi, next)) return 0;
        }
        clus = next;
    }

    uint32_t within = (uint32_t)(offset % cluster_bytes);
    while (done < len) {
        uint32_t sec_in = within / SECTOR;
        uint32_t sec_off = within % SECTOR;
        uint32_t lba = cluster_first_sector(sbi, clus) + sec_in;
        uint32_t take = SECTOR - sec_off;
        if (take > len - done) take = len - done;

        if (sec_off == 0 && take == SECTOR) {
            // The odd bytes at the end go along when no byte of the file
            // follows them in their sector.
            uint32_t full = (len - done) / SECTOR, tail = (len - done) % SECTOR;
            int pad = tail && offset + len >= size;
            uint32_t n = data_run(sbi, clus, sec_in, full + (uint32_t)pad, 1);
            int ends = n > full ? write_with_tail(sbi, lba, n, src + done, tail) : -1;
            if (ends == 0) return 0;
            if (ends > 0) break;   // all of it is out
            if (n > full) n = full;
            if (!vol_write(sbi, lba, (int)n, src + done)) return 0;
            take = n * SECTOR;
        } else {
            // Read-modify-write: the rest of the sector belongs to this
            // file's other bytes, which a blind write would zero.
            if (!vol_read(sbi, lba, 1, sbi->datasec)) return 0;
            k_memcpy(sbi->datasec + sec_off, src + done, take);
            if (!vol_write(sbi, lba, 1, sbi->datasec)) return 0;
        }
        done += take;
        within += take;
        while (within >= cluster_bytes && done < len) {
            uint32_t next;
            if (!chain_next(sbi, clus, &next)) return 0;
            if (!cluster_valid(sbi, next)) {
                next = cluster_alloc(sbi, clus);
                if (!next) return 0;
            }
            clus = next;
            within -= cluster_bytes;
        }
    }
    return 1;
}

// ---- fs_ops: identity ----------------------------------------------------

// FAT12/16's BPB, its numbers already in 512-byte sectors' units where `k`
// scales them. The width is the CLUSTER COUNT's (Microsoft's spec: under
// 4085 FAT12, under 65525 FAT16); a count past that with this layout is
// no FAT anybody wrote, and refused.
static int parse_small(struct fat32_state *sbi, const struct block_device *dev, uint32_t k, uint32_t bps,
                       uint32_t spc, uint32_t reserved, uint32_t nfats, uint32_t root_entries,
                       uint32_t total, uint32_t fatsz) {
    if (!root_entries || !fatsz || !total) return 0;
    uint64_t total64 = (uint64_t)total * k;
    if (total64 > blkdev_sector_count(dev)) return 0;
    uint32_t root_sectors = (root_entries * DIRENT_SIZE + bps - 1) / bps * k;
    uint64_t root_at = (uint64_t)reserved * k + (uint64_t)nfats * fatsz * k;
    uint64_t first_data = root_at + root_sectors;
    if (first_data >= total64) return 0;
    uint32_t clusters = (uint32_t)((total64 - first_data) / ((uint64_t)spc * k));
    if (clusters < 1 || clusters >= 65525) return 0;
    uint32_t bits = clusters < 4085 ? 12 : 16;
    uint64_t fat_bytes = (uint64_t)fatsz * k * SECTOR;
    uint64_t need = bits == 12 ? ((uint64_t)(clusters + 2) * 3 + 1) / 2 : (uint64_t)(clusters + 2) * 2;
    if (need > fat_bytes) return 0;

    sbi->v.k = k;
    sbi->v.sectors_per_cluster = spc * k;
    sbi->v.reserved = reserved * k;
    sbi->v.num_fats = nfats;
    sbi->v.fat_sectors = fatsz * k;
    sbi->v.total_sectors = (uint32_t)total64;
    sbi->v.root_cluster = FAT_ROOT_FIXED;
    sbi->v.root_sector = (uint32_t)root_at;
    sbi->v.root_sectors = root_sectors;
    sbi->v.first_data_sector = (uint32_t)first_data;
    sbi->v.cluster_count = clusters;
    sbi->v.fsinfo_sector = 0;
    sbi->v.bits = bits;
    return 1;
}

// Reads a BPB and decides whether it is a FAT this driver can serve.
// Fills sbi->v on success -- probe() and init() both need every field, and
// deriving them twice is how the two answers drift apart.
int fat32_parse_bpb(struct fat32_state *sbi, const struct block_device *dev) {
    k_memset(&sbi->v, 0, sizeof sbi->v);
    sbi->v.dev = dev;
    // Provisional, for vol_read's bound -- and saturated: FAT32 counts in
    // 32 bits, so past that the BPB's own total is what decides.
    uint64_t dev_sectors = blkdev_sector_count(dev);
    sbi->v.total_sectors = dev_sectors > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)dev_sectors;
    if (sbi->v.total_sectors < 8) return 0;
    if (!blkdev_read_partial(dev, 0, 1, sbi->tmpsec)) return -1;

    // The signature, or -- on FAT12/16 only, as DOS before 4.0 wrote some
    // floppies without one -- a boot jump and a media byte (Linux's
    // fat_valid_media(): F0h or F8h-FFh).
    int signed_ = rd16(sbi->tmpsec + 510) == 0xAA55;
    uint8_t media = sbi->tmpsec[21];
    int jump = sbi->tmpsec[0] == 0xEB || sbi->tmpsec[0] == 0xE9;
    if (!signed_ && !(jump && (media == 0xF0 || media >= 0xF8))) return 0;

    uint32_t bps = rd16(sbi->tmpsec + 11);
    uint32_t spc = sbi->tmpsec[13];
    uint32_t reserved = rd16(sbi->tmpsec + 14);
    uint8_t nfats = sbi->tmpsec[16];
    uint16_t root_entries = rd16(sbi->tmpsec + 17);
    uint16_t tot16 = rd16(sbi->tmpsec + 19);
    uint16_t fatsz16 = rd16(sbi->tmpsec + 22);
    uint32_t tot32 = rd32(sbi->tmpsec + 32);
    uint32_t fatsz32 = rd32(sbi->tmpsec + 36);
    uint32_t root_clus = rd32(sbi->tmpsec + 44);
    uint32_t fsinfo = rd16(sbi->tmpsec + 48);

    // 512 to 4096 bytes per sector, and never smaller than the DEVICE's
    // block -- Linux's vfat rule: a 512-byte FAT on a 4K-sector disk
    // would make every write a read-modify-write of its neighbours.
    if (bps < SECTOR || bps > 4096 || (bps & (bps - 1)) != 0) return 0;
    if (bps < blkdev_block_size(dev)) return 0;
    if (spc == 0 || (spc & (spc - 1)) != 0 || spc > 128) return 0;
    if (reserved == 0 || nfats == 0) return 0;
    // Everything below is in the block layer's 512-byte sectors.
    uint32_t k = bps / SECTOR;
    if (root_entries != 0 || fatsz16 != 0)
        return parse_small(sbi, dev, k, bps, spc, reserved, nfats, root_entries,
                           tot16 ? tot16 : tot32, fatsz16);
    if (!signed_) return 0;
    if ((uint64_t)tot32 * k > 0xFFFFFFFFull || (uint64_t)fatsz32 * k > 0xFFFFFFFFull) return 0;
    spc *= k; reserved *= k; tot32 *= k; fatsz32 *= k; fsinfo *= k;

    // THE FAT32 LAYOUT: no fat_size_16 and no root_entry_count (those
    // are parse_small()'s), a fat_size_32 instead. Its cluster count is
    // not held to 65525 -- this driver's own format() and resize() keep
    // to it, and a smaller FAT32 another OS wrote reads the same.
    if (fatsz32 == 0) return 0;
    if (tot16 != 0) return 0;
    if (tot32 == 0) return 0;
    if (tot32 > blkdev_sector_count(dev)) return 0; // a BPB claiming more than the volume holds

    // In 64 bits: two FATs of 2^31 sectors wrap a 32-bit sum to a data
    // region inside the FAT.
    uint64_t first_data64 = (uint64_t)reserved + (uint64_t)nfats * fatsz32;
    if (first_data64 >= tot32) return 0;
    uint32_t first_data = (uint32_t)first_data64;
    uint32_t data_sectors = tot32 - first_data;
    uint32_t clusters = data_sectors / spc;
    // Past FAT32_MAX_CLUSTERS a cluster number reaches the bad and
    // end-of-chain markers, and cluster_valid() would follow them.
    if (clusters < 1 || clusters > FAT32_MAX_CLUSTERS) return 0;
    // The FAT has to be able to describe every cluster it claims: four
    // bytes each, plus the two reserved entries.
    if ((uint64_t)(clusters + 2) * 4 > (uint64_t)fatsz32 * SECTOR) return 0;
    if (root_clus < 2 || root_clus >= clusters + 2) return 0;

    sbi->v.k = k;
    sbi->v.sectors_per_cluster = spc;
    sbi->v.reserved = reserved;
    sbi->v.num_fats = nfats;
    sbi->v.fat_sectors = fatsz32;
    sbi->v.total_sectors = tot32;
    sbi->v.root_cluster = root_clus;
    sbi->v.first_data_sector = first_data;
    sbi->v.cluster_count = clusters;
    sbi->v.fsinfo_sector = (fsinfo && fsinfo < reserved) ? fsinfo : 0;
    sbi->v.bits = 32;
    return 1;
}

// A PROBE MUST NOT DISTURB A MOUNT -- fat32_parse_bpb() fills sbi->v, which IS
// the mounted volume. It cannot any more: mount.c hands a probe a
// SCRATCH state, so what this fills belongs to nobody.
// EACH TABLE CLAIMS ITS OWN WIDTHS: fat32_ops FAT32, fat_ops FAT12/16.
static int probe_width(struct fat32_state *sbi, const struct block_device *dev, int small) {
    if (!dev) return 0;
    int r = fat32_parse_bpb(sbi, dev);
    sbi->v.mounted = 0; // init() re-parses from scratch either way
    if (r == 1 && (sbi->v.bits != 32) != small) return 0;
    return r;
}

static int fat32_probe(void *st, const struct block_device *dev) { return probe_width(st, dev, 0); }
static int fat_probe(void *st, const struct block_device *dev) { return probe_width(st, dev, 1); }

// Erase the signature the probe recognises: the boot sector's 0xAA55
// and the FAT32 fields behind it, plus the backup boot sector at LBA 6
// that mkfs writes. See fs_ops.h's wipe contract.
static int fat32_wipe(void *st, const struct block_device *dev) {
    struct fat32_state *sbi = st;
    if (!dev) return 1;
    uint64_t sectors = blkdev_sector_count(dev);
    if (sectors < 1) return 1;
    k_memset(sbi->tmpsec, 0, SECTOR);
    int ok = blkdev_write_partial(dev, 0, 1, sbi->tmpsec) ? 1 : 0;
    // The conventional backup location -- FAT sector 6, which is a
    // different 512-byte sector on a 4K-sector volume. Harmless to zero
    // on a volume that has none, and a real signature to a probe that
    // finds one.
    uint32_t backup = 6 * blkdev_block_sectors(dev);
    if (sectors > backup) {
        if (!blkdev_write_partial(dev, backup, 1, sbi->tmpsec)) ok = 0;
    }
    return ok;
}

// How many sectors per cluster a volume of this size should use. The
// thresholds are mkfs.fat's, which keeps a SaunaOS-formatted volume
// looking ordinary to every other tool -- and keeps the cluster count
// above FAT32's 65525 floor wherever the volume is big enough for that
// to be possible.
static uint32_t pick_spc(uint32_t sectors) {
    if (sectors <= 532480u) return 1;      // <= 260 MiB
    if (sectors <= 16777216u) return 8;    // <= 8 GiB
    if (sectors <= 33554432u) return 16;
    if (sectors <= 67108864u) return 32;
    return 64;
}

// Zeroes `n` sectors from `lba` in transfers of `chunk`. Whole blocks
// on any disk: every caller's run and `chunk` are multiples of the block.
static int zero_run(const struct block_device *dev, uint32_t lba, uint32_t n,
                    uint32_t chunk, const uint8_t *zeros) {
    for (uint32_t s = 0; s < n; ) {
        uint32_t c = n - s < chunk ? n - s : chunk;
        if (!blkdev_write_sectors(dev, lba + s, (int)c, zeros)) return 0;
        s += c;
    }
    return 1;
}

static int fat32_format(void *st, const struct block_device *dev) {
    struct fat32_state *sbi = st;
    if (!dev) return 0;
    // THE LAYOUT IS WORKED OUT IN FAT SECTORS, which are the device's
    // blocks (bytes_per_sector = the block size, the rule fat32_parse_bpb()
    // enforces), and scaled by `k` to the block layer's 512 at each write.
    uint32_t k = blkdev_block_sectors(dev);
    uint32_t bps = k * SECTOR;
    uint64_t total64 = blkdev_sector_count(dev) / k;
    // FAT32 counts its sectors in 32 bits (BPB_TotSec32): a bigger volume
    // is refused, not formatted to a truncated size.
    if (total64 > 0xFFFFFFFFull) {
        klog_printf("fat32: volume too large to format (%llu %u-byte sectors; FAT32 holds 2^32)\n",
                    (unsigned long long)total64, bps);
        return 0;
    }
    uint32_t total = (uint32_t)total64;
    if (total * k < 128) {
        klog_write("fat32: volume too small to format\n");
        return 0;
    }

    uint32_t spc = pick_spc(total * k) / k;   // the same cluster BYTES as at 512
    if (spc == 0) spc = 1;
    uint32_t reserved = 32;   // mkfs.fat's FAT32 default: room for the backup at 6 and FSInfo at 1
    uint32_t nfats = 2;

    // Solve for the FAT size: every cluster needs four bytes, and the
    // FATs themselves take sectors away from the data area.
    uint32_t fatsz = 1;
    for (int pass = 0; pass < 8; pass++) {
        uint32_t data = total - reserved - nfats * fatsz;
        uint32_t clusters = data / spc;
        uint32_t need = ((clusters + 2) * 4 + bps - 1) / bps;
        if (need == fatsz) break;
        fatsz = need;
    }

    // THE ITERATION ABOVE DOES NOT ALWAYS CONVERGE, AND FALLING OUT OF
    // IT LEAVES A VOLUME THIS DRIVER'S OWN PROBE REFUSES. It can
    // oscillate between two adjacent sizes -- a bigger FAT leaves fewer
    // clusters, which needs a smaller FAT, which leaves more -- and the
    // loop then ends on whichever it happened to be holding, which is
    // the SMALLER one half the time. A FAT one sector short describes
    // eight bytes fewer than the layout's cluster count, so fat32_parse_bpb()
    // rejects it: a 64 MiB volume formatted and then unmountable, which
    // is what an installer's ESP is.
    //
    // The invariant is one-directional, so enforce it directly rather
    // than hoping for a fixed point: the FAT must describe every cluster
    // the resulting layout has. Growing it only ever removes clusters,
    // so this terminates.
    for (int pass = 0; pass < 4; pass++) {
        uint32_t first = reserved + nfats * fatsz;
        if (first + spc > total) break;   // caught by the check below
        uint32_t cl = (total - first) / spc;
        if ((uint64_t)(cl + 2) * 4 <= (uint64_t)fatsz * bps) break;
        fatsz++;
    }

    uint32_t first_data = reserved + nfats * fatsz;
    if (first_data + spc > total) {
        klog_write("fat32: volume too small for a FAT32 layout\n");
        return 0;
    }
    uint32_t clusters = (total - first_data) / spc;
    if (clusters < 2) return 0;
    // FAT32 by the BPB's own fields, which is what this driver and Linux
    // go by; Windows goes by the count, and reads this as FAT16. At 4K
    // sectors a volume needs ~260 MiB to reach it.
    if (clusters < 65525)
        klog_printf("fat32: only %u clusters -- Windows reads fewer than 65525 as FAT16\n", clusters);

    // Every write below is a whole block or a partial one; the reserved
    // area is zeroed first so a 4K boot sector's tail is not whatever the
    // disk held.
    uint32_t chunk = (uint32_t)blkdev_max_sectors_per_xfer(dev);
    if (chunk > 8) chunk = 8;
    static const uint8_t zeros[8 * SECTOR];   // never written
    if (!zero_run(dev, 0, reserved * k, chunk, zeros)) return 0;

    // ---- boot sector ----
    k_memset(sbi->tmpsec, 0, SECTOR);
    sbi->tmpsec[0] = 0xEB; sbi->tmpsec[1] = 0x58; sbi->tmpsec[2] = 0x90; // the jump mkfs writes
    k_memcpy(sbi->tmpsec + 3, "SaunaOS ", 8);
    wr16(sbi->tmpsec + 11, (uint16_t)bps);
    sbi->tmpsec[13] = (uint8_t)spc;
    wr16(sbi->tmpsec + 14, (uint16_t)reserved);
    sbi->tmpsec[16] = (uint8_t)nfats;
    wr16(sbi->tmpsec + 17, 0);      // root_entry_count -- 0 marks FAT32
    wr16(sbi->tmpsec + 19, 0);      // total_sectors_16
    sbi->tmpsec[21] = 0xF8;         // media: fixed disk
    wr16(sbi->tmpsec + 22, 0);      // fat_size_16 -- 0 marks FAT32
    wr16(sbi->tmpsec + 24, 63);     // sectors per track, cosmetic
    wr16(sbi->tmpsec + 26, 255);    // heads, cosmetic
    wr32(sbi->tmpsec + 28, 0);      // hidden sectors: this is a VOLUME, offset 0
    wr32(sbi->tmpsec + 32, total);
    wr32(sbi->tmpsec + 36, fatsz);
    wr16(sbi->tmpsec + 40, 0);      // ext_flags: all FATs mirrored
    wr16(sbi->tmpsec + 42, 0);      // version
    wr32(sbi->tmpsec + 44, 2);      // root cluster
    wr16(sbi->tmpsec + 48, 1);      // FSInfo sector
    wr16(sbi->tmpsec + 50, 6);      // backup boot sector
    sbi->tmpsec[64] = 0x80;         // drive number
    sbi->tmpsec[66] = 0x29;         // extended boot signature
    wr32(sbi->tmpsec + 67, 0x544F5900u);
    k_memcpy(sbi->tmpsec + 71, "NO NAME    ", 11);
    k_memcpy(sbi->tmpsec + 82, "FAT32   ", 8);
    wr16(sbi->tmpsec + 510, 0xAA55);
    if (!blkdev_write_partial(dev, 0, 1, sbi->tmpsec)) return 0;
    if (!blkdev_write_partial(dev, 6 * k, 1, sbi->tmpsec)) return 0;

    // ---- FSInfo ----
    k_memset(sbi->tmpsec, 0, SECTOR);
    wr32(sbi->tmpsec, 0x41615252u);
    wr32(sbi->tmpsec + 484, 0x61417272u);
    wr32(sbi->tmpsec + 488, clusters - 1); // the root's cluster is taken
    wr32(sbi->tmpsec + 492, 3);
    wr16(sbi->tmpsec + 510, 0xAA55);
    if (!blkdev_write_partial(dev, 1 * k, 1, sbi->tmpsec)) return 0;
    if (!blkdev_write_partial(dev, 7 * k, 1, sbi->tmpsec)) return 0;

    // ---- the FATs ----
    //
    // Zeroing a FAT is the slow part of a format: a 64 MiB volume's FAT
    // is 1024 sectors and there are two of them. Written in chunks the
    // device will actually take in one transfer rather than a sector at
    // a time.
    for (uint32_t f = 0; f < nfats; f++) {
        uint32_t base = (reserved + f * fatsz) * k;
        if (!zero_run(dev, base, fatsz * k, chunk, zeros)) return 0;
        // The first two entries are reserved: the media byte in entry 0
        // and an end-of-chain in entry 1, then the root's own chain
        // terminator in entry 2.
        k_memset(sbi->tmpsec, 0, SECTOR);
        wr32(sbi->tmpsec, 0x0FFFFFF8u);
        wr32(sbi->tmpsec + 4, 0x0FFFFFFFu);
        wr32(sbi->tmpsec + 8, 0x0FFFFFFFu);
        if (!blkdev_write_partial(dev, base, 1, sbi->tmpsec)) return 0;
    }

    // ---- the root directory ----
    if (!zero_run(dev, first_data * k, spc * k, chunk, zeros)) return 0;

    blkdev_flush(dev);
    klog_printf("fat32: formatted %u %u-byte sectors, %u clusters of %u sectors\n",
                total, bps, clusters, spc);
    return 1;
}

static void fat_mem_free(struct fat32_state *sbi) {
    kfree(sbi->fat_mem);
    kfree(sbi->fat_dirty);
    sbi->fat_mem = 0;
    sbi->fat_dirty = 0;
}

// FAT12/16's whole first FAT, read once at mount.
static int fat_mem_load(struct fat32_state *sbi) {
    uint32_t n = sbi->v.fat_sectors;
    sbi->fat_mem = kmalloc((size_t)n * SECTOR);
    sbi->fat_dirty = kzalloc(n);
    if (!sbi->fat_mem || !sbi->fat_dirty) { fat_mem_free(sbi); return 0; }
    uint32_t step = (uint32_t)blkdev_max_sectors_per_xfer(sbi->v.dev);
    if (step < 1) step = 1;
    for (uint32_t s = 0; s < n; s += step) {
        uint32_t c = n - s < step ? n - s : step;
        if (!vol_read(sbi, sbi->v.reserved + s, (int)c, sbi->fat_mem + (size_t)s * SECTOR)) {
            fat_mem_free(sbi);
            return 0;
        }
    }
    return 1;
}

static int init_width(void *st, const struct block_device *dev, int small) {
    struct fat32_state *sbi = st;
    sbi->v.mounted = 0;
    sbi->fatsec_lba = 0;
    sbi->fatsec_dirty = 0;

    if (!dev) {
        // FAT32 has no RAM-only mode -- that is ramfs's job. -1, not 0:
        // 0 would mean "mounted, but not persistent", which is the
        // fiction fs_ops.h's three-valued init() exists to stop.
        klog_write(KLOG_ERR "fat32: no volume -- cannot mount\n");
        return -1;
    }
    fat_mem_free(sbi);
    int r = fat32_parse_bpb(sbi, dev);
    if (r != 1 || (sbi->v.bits != 32) != small) {
        klog_printf("fat32: not a %s volume this kernel can read -- not mounted\n", small ? "FAT12/16" : "FAT32");
        return -1;
    }
    if (small && !fat_mem_load(sbi)) {
        klog_write("fat32: its FAT could not be read -- not mounted\n");
        return -1;
    }
    fsinfo_load(sbi);
    sbi->v.mounted = 1;
    if (small)
        klog_printf("fat32: FAT%u, %u clusters of %u bytes, a root of %u sectors\n", sbi->v.bits,
                    sbi->v.cluster_count, sbi->v.sectors_per_cluster * SECTOR, sbi->v.root_sectors);
    else
        klog_printf("fat32: %u clusters of %u bytes, root at cluster %u\n",
                    sbi->v.cluster_count, sbi->v.sectors_per_cluster * SECTOR,
                    sbi->v.root_cluster);
    // 1: everything written here goes to the device. Whether the DEVICE
    // survives a power cycle is the block layer's answer, which the
    // mount records separately.
    return 1;
}

static int fat32_init(void *st, const struct block_device *dev, uint64_t size_bytes) {
    (void)size_bytes;   // a volume's capacity is the volume's (fs_ops.h)
    return init_width(st, dev, 0);
}

static int fat_init(void *st, const struct block_device *dev, uint64_t size_bytes) {
    (void)size_bytes;
    return init_width(st, dev, 1);
}

// What a removable disk's settle lands before its flush: the held
// directory sector, the FAT cache, FSInfo. On a fixed disk every call
// already ended in all three.
static int fat32_sync(void *st) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted) return 1;
    int ok = held_out(sbi) && frees_out(sbi);
    if (!fat_flush(sbi)) ok = 0;
    fsinfo_store(sbi);
    return ok;
}

static void fat32_umount(void *st, const struct block_device *dev) {
    struct fat32_state *sbi = st;
    (void)dev;
    if (sbi->v.mounted) fat_sync_durable(sbi);
    sbi->fatsec_lba = 0;
    sbi->fatsec_dirty = 0;
    sbi->held = 0;
    sbi->nlater = 0;
    sbi->v.mounted = 0;
    fat_mem_free(sbi);
}

// ---- fs_ops: reading -----------------------------------------------------

static int fat32_exists(void *st, const char *path) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted) return 0;
    if (path && k_strcmp(path, "/") == 0) return 1;
    struct dirent_info e;
    return lookup(sbi, path, &e);
}

static int fat32_is_dir(void *st, const char *path) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted) return 0;
    if (path && k_strcmp(path, "/") == 0) return 1;
    struct dirent_info e;
    if (!lookup(sbi, path, &e)) return 0;
    return (e.attr & ATTR_DIRECTORY) != 0;
}

static uint64_t fat32_size(void *st, const char *path) {
    struct fat32_state *sbi = st;
    struct dirent_info e;
    if (!lookup(sbi, path, &e)) return 0;
    if (e.attr & ATTR_DIRECTORY) return 0;
    return e.size;
}

static uint32_t fat32_read_range(void *st, const char *path, uint64_t offset, void *buf, uint32_t len) {
    struct fat32_state *sbi = st;
    struct dirent_info e;
    if (!lookup(sbi, path, &e)) return 0;
    if (e.attr & ATTR_DIRECTORY) return 0;
    if (!cluster_valid(sbi, e.cluster)) return 0; // an empty file has no chain at all
    return chain_read(sbi, e.cluster, e.size, offset, buf, len);
}

// The whole file into one staging buffer -- the same shape every
// backend here has, and the same hazard: vfs.c refuses a NESTED call
// because the buffer is freed and reallocated per read.
static void fat32_list(void *st, const char *dir_path, fs_list_cb cb, void *ctx) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted || !cb) return;
    uint32_t dir;
    if (dir_path && k_strcmp(dir_path, "/") == 0) {
        dir = sbi->v.root_cluster;
    } else {
        struct dirent_info e;
        if (!lookup(sbi, dir_path, &e)) return;
        if (!(e.attr & ATTR_DIRECTORY)) return;
        dir = e.cluster ? e.cluster : sbi->v.root_cluster;
    }
    struct dirwalk w;
    walk_begin(&w, dir);
    struct dirent_info e;
    while (walk_next(sbi, &w, &e)) {
        cb(ctx, e.name, e.size, (e.attr & ATTR_DIRECTORY) ? 1 : 0);
    }
}

static int fat32_stat(void *st, const char *path, struct fs_stat_info *out) {
    struct fat32_state *sbi = st;
    struct dirent_info e;
    if (!lookup(sbi, path, &e)) return 0;
    if (!out) return 1;
    // NO REAL INODES (hence no FS_CAP_INODES): FAT has no inode number,
    // so the first cluster is used as a stable-enough identity. An empty
    // file has none: where its entry is stands in (Linux's i_pos), above
    // any cluster number, until its first byte -- so the capability is
    // not claimed.
    out->ino = e.cluster ? e.cluster : ~((uint64_t)e.loc.sector << 32 | e.loc.offset);
    out->created = fat_to_epoch(e.crt_date, e.crt_time);
    out->modified = fat_to_epoch(e.wrt_date, e.wrt_time);
    // NO PERMISSION BITS (hence no FS_CAP_MODE), but FAT does carry a
    // READ-ONLY attribute, and reporting it is strictly better than
    // ignoring it: a caller asking "may I write this" gets the real
    // answer where FAT has one. Everything else is the default for the
    // type, the same shape Linux's vfat driver takes with its `fmask`
    // and `dmask` mount options.
    int ro = (e.attr & ATTR_READ_ONLY) != 0;
    if (e.attr & ATTR_DIRECTORY) out->mode = ro ? 0555 : 0755;
    else                             out->mode = ro ? 0444 : 0644;
    out->nlink = 1;
    out->is_dir = (e.attr & ATTR_DIRECTORY) ? 1 : 0;
    out->size = out->is_dir ? 0 : e.size;
    return 1;
}

// ---- fs_ops: writing -----------------------------------------------------

static int fat32_touch(void *st, const char *path) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted) return 0;
    uint32_t dir;
    const char *leaf;
    if (!resolve_parent(sbi, path, &dir, &leaf) || !leaf[0]) return 0;
    struct dirent_info e;
    if (dir_find(sbi, dir, leaf, &e)) {
        // Already there: update the modification time, which is what
        // touch means on every other system.
        uint16_t date, time;
        now_fat(&date, &time);
        if (!ent_patch(sbi, &e.loc, e.cluster, e.size, &date, &time)) return 0;
        return fat_sync(sbi);
    }
    if (!dir_create(sbi, dir, leaf, ATTR_ARCHIVE, 0)) return 0;
    return fat_sync(sbi);
}

static int fat32_create_excl(void *st, const char *path) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted) return 0;
    uint32_t dir;
    const char *leaf;
    if (!resolve_parent(sbi, path, &dir, &leaf) || !leaf[0]) return 0;
    struct dirent_info e;
    if (dir_find(sbi, dir, leaf, &e)) return -EEXIST;
    if (!dir_create(sbi, dir, leaf, ATTR_ARCHIVE, 0)) return 0;
    return fat_sync(sbi);
}

static int fat32_mkdir(void *st, const char *path) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted) return 0;
    uint32_t dir;
    const char *leaf;
    if (!resolve_parent(sbi, path, &dir, &leaf) || !leaf[0]) return 0;
    struct dirent_info e;
    if (dir_find(sbi, dir, leaf, &e)) return (e.attr & ATTR_DIRECTORY) ? 1 : 0;
    if (!dir_create(sbi, dir, leaf, ATTR_DIRECTORY, 0)) return 0;
    return fat_sync(sbi);
}

// THE TAIL OF THE LAST CLUSTER IS NOT ZERO: bytes past EOF there are
// whatever the cluster held -- this file's old data after a shrink, or
// what an earlier write's sector left. A file growing over them (a
// write past the end, a truncate up) zeroes [size, upto) first, as
// Linux's vfat does in cont_write_begin(); the clusters beyond are new
// and already zeroed.
static int zero_past_eof(struct fat32_state *sbi, const struct dirent_info *e, uint64_t upto) {
    uint32_t cluster_bytes = sbi->v.sectors_per_cluster * SECTOR;
    uint32_t in = e->size % cluster_bytes;
    if (!in || upto <= e->size || !cluster_valid(sbi, e->cluster)) return 1;
    uint32_t n = cluster_bytes - in;
    if (upto - e->size < n) n = (uint32_t)(upto - e->size);
    uint8_t *zeros = kzalloc(n);
    if (!zeros) return 0;
    uint32_t start = e->cluster;
    int ok = chain_write(sbi, &start, e->size, e->size, zeros, n);
    kfree(zeros);
    return ok;
}

static int fat32_write_range(void *st, const char *path, uint64_t offset, const void *buf, uint32_t len) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted) return 0;
    struct dirent_info e;
    if (!lookup(sbi, path, &e)) {
        if (!fat32_touch(st, path)) return 0;
        if (!lookup(sbi, path, &e)) return 0;
    }
    if (e.attr & ATTR_DIRECTORY) return 0;
    if (offset == FS_OFFSET_END) offset = e.size;   // under the mount's lock
    if (offset + len > 0xFFFFFFFFull) return 0; // FAT's size field is 32 bits

    if (!zero_past_eof(sbi, &e, offset)) return 0;
    uint32_t start = e.cluster;
    if (!chain_write(sbi, &start, e.size, offset, buf, len)) return 0;

    // THE ORDER: the chain is on disk and flushed BEFORE the size grows.
    // The other way round publishes a length reaching into clusters the
    // FAT does not link yet.
    if (!fat_order(sbi)) return 0;

    uint32_t newsize = e.size;
    if (offset + len > newsize) newsize = (uint32_t)(offset + len);
    uint16_t date, time;
    now_fat(&date, &time);
    if (!ent_patch(sbi, &e.loc, start, newsize, &date, &time)) return 0;
    return fat_sync(sbi);
}

static int fat32_write(void *st, const char *path, const char *data, int append) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted) return 0;
    uint32_t len = data ? (uint32_t)k_strlen(data) : 0;
    struct dirent_info e;
    if (!lookup(sbi, path, &e)) {
        if (!fat32_touch(st, path)) return 0;
        if (!lookup(sbi, path, &e)) return 0;
    }
    if (e.attr & ATTR_DIRECTORY) return 0;
    uint64_t at = append ? e.size : 0;
    if (!append && e.size) {
        // Overwrite means the old contents go, not "the first N bytes
        // change and the tail survives".
        uint16_t date, time;
        now_fat(&date, &time);
        if (!ent_patch(sbi, &e.loc, 0, 0, &date, &time) || !names_out(sbi)) return 0;
        if (!chain_free(sbi, e.cluster)) return 0;
        if (!fat_flush(sbi)) return 0;
        if (!lookup(sbi, path, &e)) return 0;
    }
    if (!len) return fat_sync(sbi);
    return fat32_write_range(st, path, at, data, len);
}

static int fat32_truncate(void *st, const char *path, uint64_t size) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted) return 0;
    struct dirent_info e;
    if (!lookup(sbi, path, &e)) return 0;
    if (e.attr & ATTR_DIRECTORY) return 0;
    if (size > 0xFFFFFFFFull) return 0;

    uint32_t cluster_bytes = sbi->v.sectors_per_cluster * SECTOR;

    if (size > e.size) {
        // GROWING BY TRUNCATE ZEROES THE GAP, same rule as a write past
        // the end: whatever those clusters held belongs to whoever
        // deleted them.
        if (!zero_past_eof(sbi, &e, size)) return 0;
        uint32_t start = e.cluster;
        uint32_t want = (uint32_t)((size + cluster_bytes - 1) / cluster_bytes);
        if (want) {
            if (!cluster_valid(sbi, start)) {
                if (chain_short(0, e.size)) return 0;
                start = cluster_alloc(sbi, 0);
                if (!start || !cluster_zero(sbi, start)) return 0;
            }
            // Walk to the end of the chain, counting, then extend from
            // there. The guard is not decoration: a corrupt FAT whose
            // chain points back at itself would otherwise spin in the
            // kernel with interrupts on and nothing to notice.
            uint32_t have = 1, last = start;
            for (;;) {
                uint32_t next;
                if (!chain_next(sbi, last, &next)) return 0;
                if (!cluster_valid(sbi, next)) break;
                last = next;
                if (++have > sbi->v.cluster_count) return 0;
            }
            if (chain_short((uint64_t)have * cluster_bytes, e.size)) return 0;
            while (have < want) {
                uint32_t c = cluster_alloc(sbi, last);
                if (!c || !cluster_zero(sbi, c)) return 0;
                last = c;
                have++;
            }
        }
        if (!fat_order(sbi)) return 0;
        uint16_t date, time;
        now_fat(&date, &time);
        if (!ent_patch(sbi, &e.loc, start, (uint32_t)size, &date, &time)) return 0;
        return fat_sync(sbi);
    }

    // SHRINKING: the entry stops referencing the clusters BEFORE they
    // are freed. The other order leaves a window where a crash has the
    // file pointing at blocks the allocator has handed out again --
    // docs/conventions/storage.md's rule, and TFS3 follows it too.
    uint32_t keep = (uint32_t)((size + cluster_bytes - 1) / cluster_bytes);
    uint16_t date, time;
    now_fat(&date, &time);
    uint32_t new_start = keep ? e.cluster : 0;
    if (!ent_patch(sbi, &e.loc, new_start, (uint32_t)size, &date, &time)) return 0;
    if (!names_out(sbi)) return 0;

    if (!keep) {
        if (!chain_free(sbi, e.cluster)) return 0;
    } else if (cluster_valid(sbi, e.cluster)) {
        uint32_t last = chain_nth(sbi, e.cluster, keep - 1);
        if (last) {
            uint32_t rest;
            if (!chain_next(sbi, last, &rest)) return 0;
            if (!fat_set(sbi, last, FAT_EOC)) return 0;
            if (cluster_valid(sbi, rest) && !chain_free(sbi, rest)) return 0;
        }
    }
    return fat_sync(sbi);
}

static int fat32_del(void *st, const char *path) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted) return 0;
    struct dirent_info e;
    if (!lookup(sbi, path, &e)) return 0;

    if (e.attr & ATTR_DIRECTORY) {
        // A NON-EMPTY DIRECTORY IS REFUSED, which is fs.h's contract and
        // what every other backend here does. `rm -r` is a program.
        uint32_t dir = e.cluster ? e.cluster : sbi->v.root_cluster;
        struct dirwalk w;
        walk_begin(&w, dir);
        struct dirent_info child;
        if (walk_next(sbi, &w, &child)) return 0;
    }

    // The entry goes first, then the data -- the shrink rule again.
    if (!ent_erase(sbi, &e.loc)) return 0;
    if (!cluster_valid(sbi, e.cluster) || free_later(sbi, e.cluster)) return fat_sync(sbi);
    if (!names_out(sbi) || !chain_free(sbi, e.cluster)) return 0;
    return fat_sync(sbi);
}

// fs_ops.set_mtime, to the two seconds the format keeps.
static int fat32_set_mtime(void *st, const char *path, uint64_t epoch, uint32_t nsec) {
    struct fat32_state *sbi = st;
    struct dirent_info e;
    (void)nsec;
    if (path[0] == '\0' || k_strcmp(path, "/") == 0) return -ENOTSUP;   // the root: no entry, so no date
    if (!sbi->v.mounted || !lookup(sbi, path, &e)) return -ENOENT;
    uint16_t date, time;
    if (epoch == FS_MTIME_NOW) {
        now_fat(&date, &time);
    } else {
        struct rtc_time t;
        cal_epoch_to_rtc(epoch, &t);
        rtc_to_fat(&t, &date, &time);
    }
    if (!ent_patch(sbi, &e.loc, e.cluster, e.size, &date, &time)) return -EIO;
    return fat_sync(sbi) ? 0 : -EIO;
}

static int fat32_same_entry(void *st, const char *a, const char *b) {
    struct fat32_state *sbi = st;
    struct dirent_info ea, eb;
    return sbi->v.mounted && lookup(sbi, a, &ea) && lookup(sbi, b, &eb) && same_loc(&ea, &eb);
}

// The entry `leaf` in `dir` that is NOT the one at `but`.
static int lookup_other(struct fat32_state *sbi, uint32_t dir, const char *leaf, const struct dirloc *but,
                        struct dirent_info *out) {
    return dir_find(sbi, dir, leaf, out) && (out->loc.sector != but->sector || out->loc.offset != but->offset);
}

// `src` gets the name `leaf` in `dir`, where nothing else has it.
static int move_entry(struct fat32_state *sbi, const struct dirent_info *src, uint32_t dir, const char *leaf) {
    // CREATE THE NEW NAME FIRST, then remove the old one: a failure
    // halfway leaves the file with two names, never with none. Two names
    // are one chain, so deleting either then frees the other's clusters --
    // no such moment when both are in one sector (sbi->renaming), and
    // FAT has no journal to close it when they are not.
    if (!dir_create(sbi, dir, leaf, src->attr, src)) return 0;
    // The folder's new cluster, if the name needed one, is linked before
    // the old name goes.
    int ok = fat_order(sbi) && ent_erase(sbi, &src->loc) && names_out(sbi);
    if (!ok) {   // the old name stayed: the caller may delete either
        struct dirent_info made;
        sbi->held = 0;
        if (lookup_other(sbi, dir, leaf, &src->loc, &made)) ent_erase(sbi, &made.loc);
        return 0;
    }

    // A MOVED DIRECTORY'S `..` MUST FOLLOW IT. Without this the tree
    // has a child whose parent link points somewhere it no longer
    // lives, which every other FAT driver will believe.
    if ((src->attr & ATTR_DIRECTORY) && cluster_valid(sbi, src->cluster)) {
        if (vol_read(sbi, cluster_first_sector(sbi, src->cluster), 1, sbi->tmpsec)) {
            uint8_t *dd = sbi->tmpsec + DIRENT_SIZE;
            if (dd[0] == '.' && dd[1] == '.') {
                ent_set_cluster(sbi, dd, dir == sbi->v.root_cluster ? 0 : dir);
                dir_put(sbi, cluster_first_sector(sbi, src->cluster), sbi->tmpsec);
            }
        }
    }
    return 1;
}

// `dst`'s entry, its name kept, becomes `src`'s in ONE sector write; then
// src's name goes, then dst's old clusters. Linux's vfat_rename() does the
// same. Every byte but the name and its case flags (12) is src's.
//
// A WRITE THAT FAILS PUTS `dst` BACK: the caller, told the replace failed,
// deletes its temporary file -- whose clusters `dst` would be on.
static int replace_entry(struct fat32_state *sbi, const struct dirent_info *src, const struct dirent_info *dst) {
    uint8_t raw[DIRENT_SIZE], was[DIRENT_SIZE];
    if (!vol_read(sbi, src->loc.sector, 1, sbi->tmpsec)) return 0;
    k_memcpy(raw, sbi->tmpsec + src->loc.offset, DIRENT_SIZE);
    if (!vol_read(sbi, dst->loc.sector, 1, sbi->tmpsec)) return 0;
    uint8_t *e = sbi->tmpsec + dst->loc.offset;
    k_memcpy(was, e, DIRENT_SIZE);
    e[11] = raw[11];
    k_memcpy(e + 13, raw + 13, DIRENT_SIZE - 13);
    if (!dir_put(sbi, dst->loc.sector, sbi->tmpsec) || !ent_erase(sbi, &src->loc) || !names_out(sbi)) {
        sbi->held = 0;
        if (vol_read(sbi, dst->loc.sector, 1, sbi->tmpsec)) {
            k_memcpy(sbi->tmpsec + dst->loc.offset, was, DIRENT_SIZE);
            dir_put(sbi, dst->loc.sector, sbi->tmpsec);
        }
        return 0;
    }
    // ONE CHAIN UNDER BOTH NAMES is what a power cut in an earlier rename
    // leaves: it is the file, and nothing is free.
    if (dst->cluster == src->cluster) return 1;
    // The file is replaced whatever the free does: failing now would tell
    // the caller its new file is not there. The clusters are only lost space.
    if (cluster_valid(sbi, dst->cluster) && !chain_free(sbi, dst->cluster))
        klog_write(KLOG_ERR "fat32: a replaced file's clusters could not be freed\n");
    return 1;
}

static int rename_common(struct fat32_state *sbi, const char *oldpath, const char *newpath, int replace) {
    if (!sbi->v.mounted) return 0;
    struct dirent_info src, dst;
    if (!lookup(sbi, oldpath, &src)) return 0;
    uint32_t newdir;
    const char *newleaf;
    if (!resolve_outside(sbi, newpath, &src, &newdir, &newleaf) || !newleaf[0]) return 0;

    int taken = dir_find(sbi, newdir, newleaf, &dst);
    // The same file by another spelling (`readme` over `README`): a move.
    int same = taken && same_loc(&dst, &src);
    if (taken && !same && !replace) return 0;
    if (taken && !same && ((src.attr | dst.attr) & ATTR_DIRECTORY)) return 0;

    // A failed rename drops the held sector (sbi->held = 0): first let go of
    // other files' names in it.
    if (!names_out(sbi)) return 0;
    sbi->renaming = 1;
    int ok = taken && !same ? replace_entry(sbi, &src, &dst) : move_entry(sbi, &src, newdir, newleaf);
    sbi->renaming = 0;
    // A failure too: what was held must not wait for some later call.
    if (!held_out(sbi)) ok = 0;
    return ok && fat_sync(sbi);
}

static int fat32_rename(void *st, const char *oldpath, const char *newpath) {
    return rename_common(st, oldpath, newpath, 0);
}

static int fat32_rename_replace(void *st, const char *oldpath, const char *newpath) {
    return rename_common(st, oldpath, newpath, 1);
}

// ---- fs_ops: steppable I/O -----------------------------------------------
//
// FAT32 does what ramfs does: the whole operation runs in begin() and
// the single step reports the result. The steppable pair exists so a
// caller can advance a long write without blocking (fs.h's async-I/O
// staging), and TFS3 genuinely implements it that way -- doing the same
// here would mean a second write path through the chain walker for a
// mount that is read-only by default and holds a bootloader. The handle
// is still allocated and freed on the terminal result, because that is
// the contract callers are written against.
struct fat_step { int ok; uint32_t total; };

static void *fat32_write_range_begin(void *st, const char *path, uint64_t offset,
                                     const void *buf, uint32_t len) {
    struct fat_step *h = kmalloc(sizeof *h);
    if (!h) return 0;
    h->ok = fat32_write_range(st, path, offset, buf, len);
    h->total = h->ok ? len : 0;
    return h;
}

static int fat32_write_range_step(void *st, void *handle) {
    (void)st;
    struct fat_step *h = handle;
    if (!h) return FS_STEP_FAILED;
    int ok = h->ok;
    kfree(h);
    return ok ? FS_STEP_DONE : FS_STEP_FAILED;
}

static void *fat32_read_range_begin(void *st, const char *path, uint64_t offset,
                                    void *buf, uint32_t len) {
    struct fat_step *h = kmalloc(sizeof *h);
    if (!h) return 0;
    h->total = fat32_read_range(st, path, offset, buf, len);
    h->ok = 1; // a short read at EOF is a success, same as fs_read_range()
    return h;
}

static int fat32_read_range_step(void *st, void *handle, uint32_t *out_total) {
    (void)st;
    struct fat_step *h = handle;
    if (!h) return FS_STEP_FAILED;
    if (out_total) *out_total = h->total;
    kfree(h);
    return FS_STEP_DONE;
}

// ---- fs_ops: reporting ---------------------------------------------------

// Counts free clusters by reading the FAT, and caches the answer.
// FSInfo's count is a HINT and is not trusted for this (see
// fsinfo_load) -- `df` printing a number another OS left stale would be
// worse than the scan's cost, which is one pass over the FAT.
static int count_free(void *ctx, uint32_t clus, uint32_t val) {
    (void)clus;
    if (val == FAT_FREE) ++*(uint32_t *)ctx;
    return 0;
}

static int fat32_disk_usage(void *st, uint64_t *out_used, uint64_t *out_total) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted) return 0;
    frees_out(sbi);   // a delete just made is space already
    uint64_t cluster_bytes = (uint64_t)sbi->v.sectors_per_cluster * SECTOR;
    uint64_t total = (uint64_t)sbi->v.cluster_count * cluster_bytes;

    if (sbi->v.free_count == 0xFFFFFFFFu) {
        uint32_t free = 0;
        if (fat32_scan(sbi, count_free, &free) < 0) return 0;
        sbi->v.free_count = free;
        fsinfo_store(sbi);
    }
    if (out_total) *out_total = total;
    if (out_used) *out_used = total - (uint64_t)sbi->v.free_count * cluster_bytes;
    return 1;
}

// REPORT-ONLY, and that is the honest scope. A FAT repair means
// rebuilding a lost-cluster list and reconciling two FAT copies, which
// is `fsck.vfat`'s whole job; a half-repair on the partition holding
// the bootloader is worse than a clear report. What this DOES check is
// what one pass over the first FAT can be sure about: that no cluster
// is claimed by two chains, and that no entry points off the volume. The
// copies are NOT compared.
static const struct fsck_stage_desc FAT_STAGES[] = { { "Read the allocation table", "clusters" } };

// One cluster of the check's pass (fat32_scan()'s callback).
struct fat_check {
    struct fat32_state *sbi;
    struct fs_check_live *live;
    uint8_t *seen;
    int problems, crosslinked, out_of_volume;
};

static int check_entry(void *ctx, uint32_t c, uint32_t v) {
    struct fat_check *k = ctx;
    if (!(c & 1023) && fsck_step(k->live, c - 2, 0)) return 1;   // stop asked
    if (v == FAT_FREE || v == FAT_BAD || fat_is_eoc(v)) return 0;
    if (!cluster_valid(k->sbi, v)) {
        klog_printf("fat32: cluster %u points outside the volume (%u)\n", c, v);
        k->problems++; k->out_of_volume++;
        return 0;
    }
    if (k->seen[v / 8] & (1u << (v % 8))) {
        klog_printf("fat32: cluster %u is claimed by two chains\n", v);
        k->problems++; k->crosslinked++;
        return 0;
    }
    k->seen[v / 8] |= (uint8_t)(1u << (v % 8));
    return 0;
}

static int fat32_check(void *st, int repair, struct fs_check_result *out, struct fs_check_live *live) {
    struct fat32_state *sbi = st;
    if (!sbi->v.mounted) return 0;
    frees_out(sbi);   // or they count as lost
    if (out) k_memset(out, 0, sizeof *out);
    if (repair) {
        klog_write("fat32: repair is not implemented -- reporting only\n");
    }

    // Every cluster referenced by exactly the chains that reach it. A
    // cross-linked FAT is the corruption that loses data silently, and
    // it is detectable with one bitmap and one pass.
    uint32_t nbytes = (sbi->v.cluster_count + 2 + 7) / 8;
    struct fat_check k = { sbi, live, kmalloc(nbytes), 0, 0, 0 };
    if (!k.seen) return 0;
    k_memset(k.seen, 0, nbytes);

    fsck_begin(live, repair, FAT_STAGES, 1);
    fsck_stage(live, 0, sbi->v.cluster_count);
    int rc = fat32_scan(sbi, check_entry, &k);
    kfree(k.seen);
    fsck_end(live);
    if (rc > 0) return -ECANCELED;
    if (rc < 0) return 0;   // a read failed: not checked
    int crosslinked = k.crosslinked, out_of_volume = k.out_of_volume;

    // The fields this format can honestly fill. A cross-linked cluster
    // IS a double allocation, and one pointing off the volume IS an
    // out-of-range pointer, so those two carry the count; the rest --
    // leaked, referenced-but-free, and every repair counter -- stay 0
    // because a FAT scan of this depth cannot know them and a number
    // guessed here would be read as measured.
    if (out) {
        out->blocks_referenced = sbi->v.cluster_count - (sbi->v.free_count == 0xFFFFFFFFu ? 0 : sbi->v.free_count);
        out->double_allocated = (uint32_t)crosslinked;
        out->out_of_range = (uint32_t)out_of_volume;
    }
    // CHECKED, problems or not: what it found is in `out`, as tfs3's is.
    // 0 here reads as "could not check" (vfs.c's -EIO), which a
    // cross-linked FAT reported as until 2026-10-23.
    return 1;
}

// ---- per-mount state ------------------------------------------------

static void *fat32_state_alloc(void) {
    struct fat32_state *st = kmalloc(sizeof *st);
    if (!st) return NULL;
    k_memset(st, 0, sizeof *st);
    return st;
}


static void fat32_state_free(void *st) {
    if (st) {
        fat_mem_free(st);
        kfree(((struct fat32_state *)st)->later);
    }
    kfree(st);
}

// FAT12/16 cannot be written fresh here (the top comment): a refusal.
static int fat_format_refused(void *st, const struct block_device *dev) {
    (void)st; (void)dev;
    klog_write("fat32: FAT12/16 is not formatted by this kernel -- fat32 is\n");
    return 0;
}

const struct fs_ops fat32_ops = {
    .name = "fat32",
    .attrs_local = 0,   // names fold case: one folder, several cached paths (kernel/dirattr.h)
    // A GROW, AND NOTHING ELSE. FAT has no inodes (fat32_stat()
    // synthesises an ino from the first cluster, which is 0 for every
    // empty file), no link counts, no symlinks, and its timestamps are
    // local wall-clock in a packed 16-bit format converted at stat time
    // -- which is exactly what NOT declaring FS_CAP_EPOCH_TIME means.
    .caps = FS_CAP_RESIZE | FS_CAP_REPLACE,
    .volume_relative = 1, // every access goes through blkdev_* on the device it was handed
    // MORE THAN ONCE: the volume, the FAT sector cache and the read
    // buffer are per mount (struct fat32_state). An installer needs two
    // -- the running system's ESP at /boot, and the target's.
    .max_mounts = FS_MOUNTS_ANY,
    .state_alloc = fat32_state_alloc,
    .state_free = fat32_state_free,
    .probe = fat32_probe,
    .wipe = fat32_wipe,
    .format = fat32_format,
    .init = fat32_init,
    .umount = fat32_umount,
    .sync = fat32_sync,
    .touch = fat32_touch,
    .create_excl = fat32_create_excl,
    .write = fat32_write,
    .mkdir = fat32_mkdir,
    .del = fat32_del,
    .size = fat32_size,
    .read_range = fat32_read_range,
    .write_range = fat32_write_range,
    .write_range_begin = fat32_write_range_begin,
    .write_range_step = fat32_write_range_step,
    .read_range_begin = fat32_read_range_begin,
    .read_range_step = fat32_read_range_step,
    .rename = fat32_rename,
    .rename_replace = fat32_rename_replace,   // FS_CAP_REPLACE
    .same_entry = fat32_same_entry,
    .set_mtime = fat32_set_mtime,
    .truncate = fat32_truncate,
    .is_dir = fat32_is_dir,
    .exists = fat32_exists,
    .list = fat32_list,
    .stat = fat32_stat,
    .disk_usage = fat32_disk_usage,
    .check = fat32_check,
    .link = 0, // no FS_CAP_HARDLINKS -- FAT has no link counts
    .resize = fat32_resize,   // FS_CAP_RESIZE: grow and shrink (fat32_resize.c)
};

// FAT12/16: the same functions, but its own probe and init, no format and no resize.
const struct fs_ops fat_ops = {
    .name = "fat",
    .attrs_local = 0,   // names fold case: one folder, several cached paths (kernel/dirattr.h)
    .caps = FS_CAP_REPLACE,
    .volume_relative = 1, // every access goes through blkdev_* on the device it was handed
    .max_mounts = FS_MOUNTS_ANY,
    .state_alloc = fat32_state_alloc,
    .state_free = fat32_state_free,
    .probe = fat_probe,
    .wipe = fat32_wipe,
    .format = fat_format_refused,
    .init = fat_init,
    .umount = fat32_umount,
    .sync = fat32_sync,
    .touch = fat32_touch,
    .create_excl = fat32_create_excl,
    .write = fat32_write,
    .mkdir = fat32_mkdir,
    .del = fat32_del,
    .size = fat32_size,
    .read_range = fat32_read_range,
    .write_range = fat32_write_range,
    .write_range_begin = fat32_write_range_begin,
    .write_range_step = fat32_write_range_step,
    .read_range_begin = fat32_read_range_begin,
    .read_range_step = fat32_read_range_step,
    .rename = fat32_rename,
    .rename_replace = fat32_rename_replace,   // FS_CAP_REPLACE
    .same_entry = fat32_same_entry,
    .set_mtime = fat32_set_mtime,
    .truncate = fat32_truncate,
    .is_dir = fat32_is_dir,
    .exists = fat32_exists,
    .list = fat32_list,
    .stat = fat32_stat,
    .disk_usage = fat32_disk_usage,
    .check = fat32_check,
    .link = 0, // no FS_CAP_HARDLINKS -- FAT has no link counts
};
