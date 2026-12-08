// A disk image FILE as a block device -- Linux's loop driver in its
// default, buffered form -- so a FAT floppy image mounts through the
// ordinary FAT driver (fat32.c's fat_ops) at /media/<name>.
//
// THE IMAGE IS HELD IN MEMORY, AND WRITES REACH ITS FILE BEHIND. A FAT
// mount holds its lock across every device read (its scratch sectors live
// across a walk), so a read that waited on the image's file -- usually on
// `/`, its PARENT mount -- would wait child-before-parent, and
// fs_exclusive_begin(), which takes parent then child, would deadlock
// against it. iso9660 escapes by dropping its lock around each read;
// FAT cannot. So the whole image is read at mount (a 1.44 MB floppy is
// 1.5 MB), the device's reads and writes are memory, and `loopd`, a
// kernel thread holding no mount's lock, copies each changed 4 KiB to the
// file within LOOP_DELAY_NS -- Linux's loop writes into the file's page
// cache the same way, and writeback lands it later. loop_detach(), after
// the unmount, copies what is left before the device goes. A power cut
// can lose the last moment's writes, as with a floppy pulled mid-write.
//
// The lock order: a device's `lock` is taken inside a FAT mount's (its
// writes) and by loopd for a chunk's copy, never across a file write;
// g_loop_lock (the list) is never taken under any mount's lock.
#include "loop.h"
#include "block.h"
#include "fs.h"
#include "mount.h"
#include "heap.h"
#include "string.h"
#include "klog.h"
#include "kmutex.h"
#include "kthread.h"
#include "scheduler.h"
#include "clocksource.h"
#include "pmm.h"
#include "kfmt.h"

#define CHUNK 4096u
#define LOOP_DELAY_NS 250000000ull   // a burst of writes coalesces into one copy

struct loop {
    struct block_device bd;     // FIRST: a device pointer is the loop's
    struct loop *next;
    char *path;
    uint8_t *data;
    uint64_t bytes;             // whole sectors of the file
    uint8_t *dirty;             // a bit per CHUNK
    uint64_t chunks;
    struct kmutex lock;         // data's writes and dirty, against loopd's copy
    int failed;                 // a copy failed: logged once, retried each pass
    int detaching;              // loopd leaves it alone; loop_detach() copies the rest
};

static struct kmutex g_loop_lock;   // the list, and one pass of loopd at a time
static struct loop *g_loops;
static int g_kick, g_pending, g_thread;

static struct loop *of(const struct block_device *dev) { return (struct loop *)(uintptr_t)dev; }

static uint64_t lp_count(const struct block_device *self) { return of(self)->bytes / 512; }

static int lp_read(const struct block_device *self, uint64_t lba, int count, void *buf) {
    struct loop *l = of(self);
    if (count <= 0 || lba + (uint64_t)count > l->bytes / 512) return 0;
    k_memcpy(buf, l->data + lba * 512, (uint32_t)count * 512);
    return 1;
}

static int lp_write(const struct block_device *self, uint64_t lba, int count, const void *buf) {
    struct loop *l = of(self);
    if (count <= 0 || lba + (uint64_t)count > l->bytes / 512) return 0;
    uint64_t at = lba * 512, len = (uint64_t)count * 512;
    kmutex_lock(&l->lock);
    k_memcpy(l->data + at, buf, (uint32_t)len);
    for (uint64_t c = at / CHUNK; c <= (at + len - 1) / CHUNK; c++) l->dirty[c / 8] |= (uint8_t)(1u << (c % 8));
    kmutex_unlock(&l->lock);
    if (!__atomic_exchange_n(&g_pending, 1, __ATOMIC_ACQ_REL)) scheduler_wake(&g_kick, 0);   // a burst's first
    return 1;
}

static int lp_xfer(const struct block_device *self) { (void)self; return 256; }

// Each changed chunk to the file. Under g_loop_lock, holding no mount's. 1 when every one landed;
// `*wrote` counts them.
static int write_back(struct loop *l, int *wrote) {
    uint8_t *bounce = kmalloc(CHUNK);
    if (!bounce) return 0;
    int ok = 1;
    for (uint64_t c = 0; c < l->chunks; c++) {
        if (!(l->dirty[c / 8] & (1u << (c % 8)))) continue;
        uint64_t at = c * CHUNK;
        uint32_t len = l->bytes - at < CHUNK ? (uint32_t)(l->bytes - at) : CHUNK;
        kmutex_lock(&l->lock);
        k_memcpy(bounce, l->data + at, len);
        l->dirty[c / 8] &= (uint8_t)~(1u << (c % 8));
        kmutex_unlock(&l->lock);
        if (!fs_write_range(l->path, at, bounce, len)) {
            kmutex_lock(&l->lock);
            l->dirty[c / 8] |= (uint8_t)(1u << (c % 8));   // kept for the next pass
            kmutex_unlock(&l->lock);
            if (!l->failed) klog_printf(KLOG_ERR "loop: %s could not be written -- its changes stay in memory\n", l->path);
            l->failed = 1;
            ok = 0;
            break;
        }
        if (wrote) ++*wrote;
    }
    kfree(bounce);
    return ok;
}

// g_pending is set by the first write after a pass, and only that write wakes this thread: the rest of a
// burst -- a FAT write is a FAT sector, a directory sector and the data -- lands within LOOP_DELAY_NS and is
// copied by the same pass. Cleared just before the pass, so a write during it asks for another.
static void loopd(void *arg) {
    (void)arg;
    for (;;) {
        scheduler_wait_arm(&g_kick);
        if (!__atomic_load_n(&g_pending, __ATOMIC_ACQUIRE)) {
            scheduler_block_kernel_until(&g_kick, SCHED_WAIT_EVENT, 0);
            continue;
        }
        scheduler_wait_disarm();
        uint64_t until = clocksource_now_ns() + LOOP_DELAY_NS;
        while (clocksource_now_ns() < until) {
            scheduler_wait_arm(&g_kick);
            scheduler_block_kernel_until(&g_kick, SCHED_WAIT_EVENT, until);
        }
        __atomic_store_n(&g_pending, 0, __ATOMIC_RELEASE);
        kmutex_lock(&g_loop_lock);
        for (struct loop *l = g_loops; l; l = l->next)
            if (!l->detaching) write_back(l, 0);
        kmutex_unlock(&g_loop_lock);
    }
}

int loop_sync(const struct block_device *dev, int *wrote) {
    int ok = 1;
    kmutex_lock(&g_loop_lock);
    for (struct loop *l = g_loops; l; l = l->next)
        if (!l->detaching && (!dev || &l->bd == dev) && !write_back(l, wrote)) ok = 0;
    kmutex_unlock(&g_loop_lock);
    return ok;
}

int loop_file(const struct block_device *dev, char *out, size_t cap) {
    int found = 0;
    kmutex_lock(&g_loop_lock);
    for (struct loop *l = g_loops; l && !found; l = l->next)
        if (&l->bd == dev) found = k_strlcpy(out, l->path, cap) < cap;
    kmutex_unlock(&g_loop_lock);
    return found;
}

int loop_is(const struct block_device *dev) {
    if (!dev) return 0;
    kmutex_lock(&g_loop_lock);
    int found = 0;
    for (struct loop *l = g_loops; l && !found; l = l->next) found = &l->bd == dev;
    kmutex_unlock(&g_loop_lock);
    return found;
}

static void loop_free(struct loop *l) {
    kfree(l->path);
    kfree(l->data);
    kfree(l->dirty);
    kfree(l);
}

void loop_detach(const struct block_device *dev) {
    kmutex_lock(&g_loop_lock);
    struct loop **pp = &g_loops;
    while (*pp && &(*pp)->bd != dev) pp = &(*pp)->next;
    struct loop *l = *pp;
    if (l) {
        l->detaching = 1;
        l->failed = 0;
        write_back(l, 0);
        *pp = l->next;
    }
    kmutex_unlock(&g_loop_lock);
    if (l) loop_free(l);
}

// The image read whole: NULL with *why when it cannot be.
static struct loop *attach(const char *path, const char **why) {
    struct fs_stat_info st;
    if (!fs_stat(path, &st) || st.is_dir) { *why = "no such image"; return 0; }
    uint64_t bytes = st.size & ~511ull;
    if (bytes < 512 * 8) { *why = "not a disc image: too small to hold a volume"; return 0; }
    // HELD IN MEMORY, so never more than half of what is free.
    uint64_t free_bytes = pmm_free_frames() * 4096ull;
    if (bytes > free_bytes / 2) {
        klog_printf("loop: %s is %llu KiB, more than half the free memory -- not mounted\n", path,
                    (unsigned long long)(bytes / 1024));
        *why = "the image is too large to hold in memory";
        return 0;
    }
    struct loop *l = kzalloc(sizeof *l);
    if (!l) { *why = "out of memory"; return 0; }
    l->bytes = bytes;
    l->chunks = (bytes + CHUNK - 1) / CHUNK;
    l->path = kmalloc(k_strlen(path) + 1);
    l->data = kmalloc(bytes);
    l->dirty = kzalloc((l->chunks + 7) / 8);
    if (!l->path || !l->data || !l->dirty) { loop_free(l); *why = "out of memory"; return 0; }
    k_strlcpy(l->path, path, k_strlen(path) + 1);
    for (uint64_t at = 0; at < bytes;) {
        uint32_t want = bytes - at > (1u << 20) ? (1u << 20) : (uint32_t)(bytes - at);
        if (fs_read_range(path, at, l->data + at, want) != want) {
            loop_free(l);
            *why = "the image could not be read";
            return 0;
        }
        at += want;
    }
    l->bd.name = "loop";
    l->bd.driver = "loop";
    l->bd.sector_count = lp_count;
    l->bd.read_sectors = lp_read;
    l->bd.write_sectors = lp_write;
    l->bd.max_sectors_per_xfer = lp_xfer;
    l->bd.persistent = 1;   // its file is
    return l;
}

int loop_mount_image(const char *path, const char *point, int rdonly, const char **why) {
    static const char *dummy;
    if (!why) why = &dummy;
    *why = "";
    struct loop *l = attach(path, why);
    if (!l) return 0;
    kmutex_lock(&g_loop_lock);
    if (!g_thread) {
        int pid = kthread_start("loopd", loopd, 0);
        if (pid > 0) g_thread = pid;
    }
    int running = g_thread > 0;
    if (running) {
        l->next = g_loops;
        g_loops = l;
    }
    kmutex_unlock(&g_loop_lock);
    if (!running) { loop_free(l); *why = "no slot for the loop device's writer"; return 0; }
    if (!mount_add_image(&l->bd, point, rdonly ? MNT_RDONLY : 0, path, why)) {
        loop_detach(&l->bd);
        return 0;
    }
    klog_printf("loop: %s (%llu KiB) mounted at %s%s\n", path, (unsigned long long)(l->bytes / 1024), point,
                rdonly ? ", read-only" : "");
    return 1;
}
