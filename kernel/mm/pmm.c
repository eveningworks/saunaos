// Bitmap-based physical frame allocator. One bit per 4KiB frame, 1 =
// used/reserved, 0 = free, plus a 16-bit owner count per frame so two
// address spaces can share one (docs/design/fork-design.md). Built once at
// boot from the Multiboot2 memory map (see multiboot.c) and never
// resized -- deliberately simple: correct and easy to reason about,
// not optimized.
//
// THE BITMAPS ARE SIZED FROM THE MEMORY MAP AND LIVE IN LOW RAM THEY
// RESERVE FOR THEMSELVES. They used to be two static 128 KiB arrays
// sized for 4 GiB, which capped what the allocator could even see. Now
// pmm_init() finds the highest usable address, carves both bitmaps out
// of the first low region that holds them clear of the image, the
// modules and the multiboot info, and marks that carve used -- so the
// allocator's own books are the first allocation it makes.
//
// ZONES: frames below 4 GiB are DMA32, the rest are the high zone.
// Both are managed; only the consumers decide what they can reach.
#include "pmm.h"
#include "bootstage.h"
#include "multiboot.h"
#include "klog.h"
#include "kfmt.h"
#include "reloc.h"
#include "panic_store.h"
#include "uaddr.h"
#include "paging.h"
#include "string.h"
#include "kasan.h"
#include "page_report.h"
#include "lockstat.h"     // g_pmm_lock
#include "fault_inject.h" // a run longer than a test allows fails, as on a fragmented machine
#include <stddef.h>

SPINLOCK_COUNTED(g_pmm_lock, "frames");   // alloc_frame_locked() says what it covers

// Linker symbols from kernel/arch/x86_64/linker.ld: the running image's extent. With
// kernel ASLR, `_kernel_end - kernel_reloc_delta()` is the abandoned
// original's end, and that copy is still LIVE until gdt_init().
extern char _kernel_end[];
extern char __kimage_start[];

#define FRAME_SIZE 4096
#define DMA32_FRAMES ((uint64_t)4 * 1024 * 1024 * 1024 / FRAME_SIZE)
#define ZONE_COUNT 2

static uint8_t *bitmap;   // 1 = used or reserved
// Which frames pmm accounts for at all -- set once from the firmware
// map, never cleared. `bitmap` alone cannot tell an unmanaged frame
// (MMIO, a framebuffer) from an allocated one: both are a set bit.
static uint8_t *managed;
// Owners per frame, for a frame two address spaces share (copy-on-write
// after a fork, docs/design/fork-design.md). 1 for an ordinary allocation, 0
// for a free frame and for one reserved at boot -- the image and the
// books are "used, refcount 0" and can never be shared or freed.
static uint16_t *refs;
// One bit per 2 MiB block: told to the host as free (page_report.h) and
// not allocated from since. Every allocation clears its block's bit, so
// a block is reported again once it is wholly free again -- Linux's
// PageReported(), per block.
static uint8_t *reported;
static uint64_t report_blocks = 0;
static uint64_t reported_held = 0;      // blocks whose bit is set: the host has them now
static uint64_t freed_since_report = 0; // frames; page_report.c's gate
static uint64_t max_frames = 0;    // frames the bitmaps cover
static uint64_t bitmap_bytes = 0;  // per bitmap
static uint64_t zone_total[ZONE_COUNT]; // managed frames per zone
static uint64_t zone_free[ZONE_COUNT];  // allocatable per zone
static uint64_t zone_hint[ZONE_COUNT];  // avoids rescanning from the zone's start
static uint64_t firmware_bytes = 0;     // usable per the firmware map, uncapped
// The floor an ANY allocation will not drive DMA32 below, so a device
// that can only reach a low frame still finds one after user pages have
// taken everything above 4 GiB. Zero when there is no high zone: with
// nothing to fall back FROM, a floor there would only lose memory.
// Linux keeps the same kind of floor with lowmem_reserve_ratio.
static uint64_t dma32_reserve = 0;
// The floor pmm_alloc_user_frame() stops at (api/pmm.h).
static uint64_t user_reserve = 0;
static uint64_t user_refusals = 0;

// Index into the per-zone counters for a frame: the HIGH zone is index
// 1, which is also PMM_ZONE_ANY -- the two coincide on purpose, since a
// count "for ANY" has no meaning and a reader asking about frames
// above 4 GiB is what pmm_zone_total_frames(PMM_ZONE_ANY) answers.
static inline int zone_of(uint64_t frame) { return frame >= DMA32_FRAMES; }

static inline void mark_used_bit(uint64_t frame) {
    if (frame >= max_frames) return;
    bitmap[frame / 8] |= (uint8_t)(1u << (frame % 8));
}

static inline void mark_free_bit(uint64_t frame) {
    if (frame >= max_frames) return;
    bitmap[frame / 8] &= (uint8_t)~(1u << (frame % 8));
}

static inline int bit_is_used(uint64_t frame) {
    if (frame >= max_frames) return 1;
    return (bitmap[frame / 8] & (1u << (frame % 8))) != 0;
}

static inline void unreport(uint64_t frame) {
    uint64_t b = frame / PAGE_REPORT_BLOCK_FRAMES;
    if (b < report_blocks && (reported[b / 8] & (1u << (b % 8)))) {
        reported[b / 8] &= (uint8_t)~(1u << (b % 8));
        reported_held--;
    }
}

static inline uint64_t align_up(uint64_t v)   { return (v + FRAME_SIZE - 1) & ~((uint64_t)FRAME_SIZE - 1); }
static inline uint64_t align_down(uint64_t v) { return v & ~((uint64_t)FRAME_SIZE - 1); }

// ---- pass 1: how much is there? ----------------------------------

static uint64_t highest_usable = 0; // frame-aligned end of the last usable region

static void size_cb(const struct multiboot_mmap_region *region) {
    if (region->type != 1) return;
    uint64_t start = align_up(region->base);
    uint64_t end = align_down(region->base + region->length);
    if (end <= start) return;
    firmware_bytes += end - start;              // uncapped: what the machine HAS
    if (end > UADDR_KDEV_BASE) end = UADDR_KDEV_BASE; // the identity map can never reach past here
    if (end > highest_usable) highest_usable = end;
}

// ---- where do the bitmaps go? ------------------------------------

// Ranges pmm must not hand out and must not place its own bitmaps on.
// The image (both copies under ASLR), every Multiboot2 module (GRUB
// places one wherever it likes), and the multiboot info block itself
// (the tag list multiboot_*() keeps reading for the whole boot).
static int overlaps(uint64_t a0, uint64_t a1, uint64_t b0, uint64_t b1) {
    return a0 < b1 && b0 < a1;
}

static int hits_handover(uint64_t start, uint64_t end, uint64_t *bump);

// If [start, end) touches a reserved range, return 1 and set *bump to
// the first frame-aligned address past that range.
static int hits_reserved(uint64_t start, uint64_t end, uint64_t *bump) {
    uint64_t kend = (uint64_t)(uintptr_t)_kernel_end;
    uint64_t delta = kernel_reloc_delta();
    if (overlaps(start, end, 0, delta ? kend - delta : kend)) {
        *bump = align_up(delta ? kend - delta : kend);
        return 1;
    }
    if (delta && overlaps(start, end, (uint64_t)(uintptr_t)__kimage_start, kend)) {
        *bump = align_up(kend);
        return 1;
    }
    return hits_handover(start, end, bump);
}

// The second half of hits_reserved(): what the boot handed over in RAM,
// wherever it sits -- the info block, the modules, the panic store.
static int hits_handover(uint64_t start, uint64_t end, uint64_t *bump) {
    uint64_t s, e;
    if (multiboot_get_info_range(&s, &e) && overlaps(start, end, s, e)) {
        *bump = align_up(e);
        return 1;
    }
    for (int i = 0; ; i++) {
        struct multiboot_module_info mod;
        if (!multiboot_get_module(i, &mod)) break;
        if (overlaps(start, end, mod.start, mod.end)) {
            *bump = align_up(mod.end);
            return 1;
        }
    }
    uint64_t ps;
    for (int i = 0; i < PANIC_STORE_CANDIDATES; i++) {
        if (panic_store_kept(i, &ps) && overlaps(start, end, ps, ps + PANIC_STORE_SIZE)) {
            *bump = align_up(ps + PANIC_STORE_SIZE);
            return 1;
        }
    }
    return 0;
}

// Not hits_reserved(): its first range starts at 0 and so covers the
// whole legacy area, which is exactly what this caller is searching.
// The image itself is above 1 MiB; the handover can be anywhere.
int pmm_boot_range_reserved(uint64_t start, uint64_t end) {
    uint64_t bump;
    if (end <= 0x100000) return hits_handover(start, end, &bump);
    return hits_reserved(start, end, &bump);
}

static uint64_t bitmap_home = 0;  // physical address of the books: both bitmaps, then the refcounts
static uint64_t bitmap_need = 0;  // bytes for all three

static void place_cb(const struct multiboot_mmap_region *region) {
    if (bitmap_home || region->type != 1) return;
    uint64_t start = align_up(region->base);
    uint64_t end = align_down(region->base + region->length);
    if (end > DMA32_FRAMES * FRAME_SIZE) end = DMA32_FRAMES * FRAME_SIZE; // must be identity-mapped
    if (start < 0x100000) start = 0x100000; // the legacy area stays reserved
    while (start + bitmap_need <= end) {
        uint64_t bump;
        if (!hits_reserved(start, start + bitmap_need, &bump)) {
            bitmap_home = start;
            return;
        }
        if (bump <= start) return; // cannot happen; refuse to spin
        start = bump;
    }
}

// ---- pass 2: the books --------------------------------------------

static void manage_range(uint64_t start, uint64_t end) {
    for (uint64_t addr = start; addr < end; addr += FRAME_SIZE) {
        uint64_t f = addr / FRAME_SIZE;
        managed[f / 8] |= (uint8_t)(1u << (f % 8));
        mark_free_bit(f);
        zone_total[zone_of(f)]++;
    }
}

static void mark_available_cb(const struct multiboot_mmap_region *region) {
    if (region->type != 1) return; // only "available" RAM
    uint64_t start = align_up(region->base);
    uint64_t end = align_down(region->base + region->length);
    if (end > max_frames * FRAME_SIZE) end = max_frames * FRAME_SIZE;
    uint64_t four_gib = DMA32_FRAMES * FRAME_SIZE;
    // Below 4 GiB every whole frame is managed. Above it only whole
    // 2 MiB granules are, because that is what paging_extend_identity_map()
    // maps -- a managed high frame must always be a mapped one.
    if (start < four_gib) manage_range(start, end < four_gib ? end : four_gib);
    if (end > four_gib) {
        uint64_t hs = start > four_gib ? start : four_gib;
        hs = (hs + PAGING_HUGE_SIZE - 1) & ~(PAGING_HUGE_SIZE - 1);
        uint64_t he = end & ~(PAGING_HUGE_SIZE - 1);
        if (he > hs) manage_range(hs, he);
    }
}

// A sixteenth of DMA32, clamped to [16 MiB, 128 MiB] and never more
// than half the zone. A fraction rather than a constant because the
// devices that need low memory scale with the machine, not with a
// number chosen here.
static uint64_t reserve_policy(uint64_t dma32_total, uint64_t high_total) {
    if (!high_total) return 0;
    const uint64_t lo_frames = 16ull * 1024 * 1024 / FRAME_SIZE;
    const uint64_t hi_frames = 128ull * 1024 * 1024 / FRAME_SIZE;
    uint64_t r = dma32_total / 16;
    if (r < lo_frames) r = lo_frames;
    if (r > hi_frames) r = hi_frames;
    if (r > dma32_total / 2) r = dma32_total / 2;
    return r;
}

uint64_t pmm_dma32_reserve_frames(void) { return dma32_reserve; }
uint64_t pmm_dma32_reserve_policy_frames(void) {
    return reserve_policy(zone_total[0], zone_total[1]);
}

// min_free_kbytes = sqrt(16 x RAM in KiB), clamped to [128 KiB, 64 MiB]:
// ~1.4 MiB on 128 MiB, ~5.7 MiB on 2 GiB, ~11 MiB on 8 GiB.
static uint64_t user_reserve_policy(uint64_t total_frames) {
    uint64_t kib = total_frames * (FRAME_SIZE / 1024) * 16;
    uint64_t r = 0;
    while ((r + 1) * (r + 1) <= kib) r++;   // boot and `auto` only: r < 64 Ki
    uint64_t frames = r / (FRAME_SIZE / 1024);
    if (frames < 32) frames = 32;
    if (frames > 16384) frames = 16384;
    return frames;
}

uint64_t pmm_user_reserve_frames(void) { return user_reserve; }
uint64_t pmm_user_reserve_policy_frames(void) {
    return user_reserve_policy(zone_total[0] + zone_total[1]);
}
void pmm_set_user_reserve_frames(uint64_t frames) { user_reserve = frames; }
uint64_t pmm_user_refusals(void) { return user_refusals; }
void pmm_set_dma32_reserve_frames(uint64_t frames) { dma32_reserve = frames; }

static void reserve_range(uint64_t start, uint64_t end) {
    start = align_down(start);
    end = align_up(end);
    if (end > max_frames * FRAME_SIZE) end = max_frames * FRAME_SIZE;
    for (uint64_t addr = start; addr < end; addr += FRAME_SIZE) mark_used_bit(addr / FRAME_SIZE);
}

void pmm_init(void) {
    // FIRST: the previous boot's panic record is only safe until
    // something is allowed to allocate, and the books below must be
    // placed around it.
    panic_store_probe();
    firmware_bytes = 0;
    highest_usable = 0;
    multiboot_mmap_foreach(size_cb);

    max_frames = highest_usable / FRAME_SIZE;
    bitmap_bytes = (max_frames + 7) / 8;
    report_blocks = max_frames / PAGE_REPORT_BLOCK_FRAMES; // a partial last block is never reported
    bitmap_need = align_up(bitmap_bytes * 2 + max_frames * sizeof(uint16_t) +
                           (report_blocks + 7) / 8);
    bitmap_home = 0;
    multiboot_mmap_foreach(place_cb);
    if (!bitmap_home) {
        // No low region holds the books: nothing can be allocated, and
        // every caller reports that as out of memory. Say why once.
        klog_printf("pmm: no room for %lu-byte frame bitmaps below 4 GiB -- no memory managed\n",
                    bitmap_need);
        max_frames = 0;
        report_blocks = 0;
        boot_subsystem_up(BOOT_SUB_PMM);
        return;
    }
    bitmap = (uint8_t *)(uintptr_t)bitmap_home;
    managed = bitmap + bitmap_bytes;
    refs = (uint16_t *)(bitmap + bitmap_bytes * 2);
    reported = (uint8_t *)(refs + max_frames);
    k_memset(bitmap, 0xFF, bitmap_bytes); // start fully reserved
    k_memset(managed, 0, bitmap_bytes);
    k_memset(refs, 0, max_frames * sizeof(uint16_t));
    k_memset(reported, 0, (report_blocks + 7) / 8);
    for (int z = 0; z < ZONE_COUNT; z++) zone_total[z] = zone_free[z] = zone_hint[z] = 0;

    multiboot_mmap_foreach(mark_available_cb);

    // Reserve the image regardless of what the map says about that
    // range -- the firmware has no idea a kernel is sitting in it. Under
    // ASLR that is two ranges, reserved separately: [0, original end)
    // and the relocated copy, never the span between them.
    uint64_t reloc_delta = kernel_reloc_delta();
    if (reloc_delta) {
        reserve_range(0, (uint64_t)(uintptr_t)_kernel_end - reloc_delta);
        reserve_range((uint64_t)(uintptr_t)__kimage_start, (uint64_t)(uintptr_t)_kernel_end);
    } else {
        reserve_range(0, (uint64_t)(uintptr_t)_kernel_end);
    }
    // Every Multiboot2 module (none today -- see docs/decisions.md on
    // the move to /bin -- but a `module2` line lands wherever GRUB
    // chose), and the info block itself, which is read all boot long.
    for (int i = 0; ; i++) {
        struct multiboot_module_info mod;
        if (!multiboot_get_module(i, &mod)) break;
        reserve_range(mod.start, mod.end);
    }
    uint64_t info_start, info_end;
    if (multiboot_get_info_range(&info_start, &info_end)) reserve_range(info_start, info_end);
    // And the books themselves.
    reserve_range(bitmap_home, bitmap_home + bitmap_need);
    uint64_t ps;
    for (int i = 0; i < PANIC_STORE_CANDIDATES; i++)
        if (panic_store_kept(i, &ps)) reserve_range(ps, ps + PANIC_STORE_SIZE);

    for (uint64_t f = 0; f < max_frames; f++) {
        if (!bit_is_used(f)) zone_free[zone_of(f)]++;
    }
    zone_hint[1] = DMA32_FRAMES;
    dma32_reserve = reserve_policy(zone_total[0], zone_total[1]);
    user_reserve = user_reserve_policy(zone_total[0] + zone_total[1]);

    klog_printf("pmm: %lu frames managed (%lu above 4 GiB, %lu reserved for DMA32, "
                "%lu kept from user pages), books %lu KiB at 0x%lx\n",
                zone_total[0] + zone_total[1], zone_total[1], dma32_reserve, user_reserve,
                bitmap_need / 1024, bitmap_home);

    // See bootstage.h: allocating before this point returns 0, which
    // every caller reports as "out of memory". Marked at the end of
    // pmm_init() itself so it cannot drift.
    boot_subsystem_up(BOOT_SUB_PMM);
}

// The zone's frame range: DMA32 is [0, 4 GiB) clipped to what exists;
// the high zone is everything from 4 GiB up, and may be empty.
static void zone_range(int z, uint64_t *lo, uint64_t *hi) {
    if (z == 0) {
        *lo = 0;
        *hi = max_frames < DMA32_FRAMES ? max_frames : DMA32_FRAMES;
    } else {
        *lo = DMA32_FRAMES;
        *hi = max_frames > DMA32_FRAMES ? max_frames : DMA32_FRAMES;
    }
}

// The first free frame in [f, hi), or `hi`. WHOLE WORDS OF USED FRAMES ARE
// STEPPED OVER: memory fills from the bottom, so a search from a zone's
// start crosses everything in use, and it does so under the lock with
// interrupts off.
static uint64_t first_free(uint64_t f, uint64_t hi) {
    while (f < hi) {
        if (f % 64 == 0 && hi - f >= 64) {
            uint64_t w;
            __builtin_memcpy(&w, bitmap + f / 8, sizeof w);
            if (w == ~0ull) { f += 64; continue; }
        }
        if (!bit_is_used(f)) return f;
        f++;
    }
    return hi;
}

// `floor` is the free count the zone must still hold AFTER the
// allocation -- 0 for a caller that named this zone, the reserve for an
// ANY request falling back into it.
static uint64_t alloc_one_in(int z, uint64_t floor) {
    uint64_t lo, hi;
    zone_range(z, &lo, &hi);
    if (hi <= lo) return 0;
    if (zone_free[z] < floor + 1) return 0;
    uint64_t start = zone_hint[z] >= lo && zone_hint[z] < hi ? zone_hint[z] : lo;
    uint64_t f = first_free(start, hi);
    if (f == hi) {
        f = first_free(lo, start);
        if (f == start) return 0;
    }
    mark_used_bit(f);
    unreport(f);
    refs[f] = 1;
    zone_free[z]--;
    zone_hint[z] = f + 1;
    kasan_unpoison((const void *)(uintptr_t)(f * FRAME_SIZE), FRAME_SIZE);
    return f * FRAME_SIZE;
}

// **EVERY CHANGE TO THE BITMAP, THE COUNTS AND `refs` RUNS UNDER
// g_pmm_lock WITH INTERRUPTS OFF** -- each is a read-modify-write, and a
// syscall that faults a page in can be preempted inside one when
// interrupts are on in a call: two allocations then took the same frame
// (tests/pagerace_test). The lock (SMP stage 7) is what excludes another
// core once a path runs without the kernel lock; Linux's zone lock is
// the same irqsave section. Taken after the heap's, never before.
static uint64_t alloc_frame_locked(enum pmm_zone zone) {
    // ANY tries the high zone first so DMA32 is kept for the callers
    // that have no choice; a machine with nothing up there falls
    // straight through.
    if (zone == PMM_ZONE_ANY) {
        uint64_t p = alloc_one_in(1, 0);
        if (p) return p;
        return alloc_one_in(0, dma32_reserve);
    }
    return alloc_one_in(0, 0);
}

uint64_t pmm_alloc_frame(enum pmm_zone zone) {
    BOOT_REQUIRE(BOOT_SUB_PMM);
    uint64_t flags = spin_lock_irqsave(&g_pmm_lock);
    uint64_t p = alloc_frame_locked(zone);
    spin_unlock_irqrestore(&g_pmm_lock, flags);
    return p;
}

// Counted as an ANY allocation sees it: the DMA32 floor is not ours.
uint64_t pmm_user_room(void) {
    uint64_t low = zone_free[0] > dma32_reserve ? zone_free[0] - dma32_reserve : 0;
    uint64_t avail = zone_free[1] + low;
    return avail > user_reserve ? avail - user_reserve : 0;
}

uint64_t pmm_alloc_user_frame(void) {
    if (!pmm_user_room()) {
        user_refusals++;
        return 0;
    }
    return pmm_alloc_frame(PMM_ZONE_ANY);
}

// One owner lets go of frame `f`. The frame is freed only when the
// count reaches zero; a reserved frame (count 0, bit set) is freed as
// it always was, since nothing can have shared it.
//
// A FREE OF A FREE FRAME IS LOGGED, not just ignored: it is the shape a
// double free takes, and before the count existed it was silent -- the
// first of two owners returned a frame the second was still mapping.
// Capped, so a buggy loop cannot flood the ring.
static void free_one(uint64_t f) {
    if (f >= max_frames) return;
    if (!bit_is_used(f)) {
        static int reported;
        if (reported < 4) {
            reported++;
            klog_printf("pmm: free of frame %#lx, which is already free\n",
                        f * FRAME_SIZE);
        }
        return;
    }
    if (refs[f] > 1) { refs[f]--; return; }
    refs[f] = 0;
    mark_free_bit(f);
    zone_free[zone_of(f)]++;
    freed_since_report++;
    kasan_poison((const void *)(uintptr_t)(f * FRAME_SIZE), FRAME_SIZE, KASAN_PAGE_FREE);
}

// KASAN's starting state: every frame the allocator holds free is
// poisoned, so a touch of one before it is handed out is reported.
void pmm_kasan_poison_free(void) {
    for (uint64_t f = 0; f < max_frames; f++) {
        if (!bit_is_used(f))
            kasan_poison((const void *)(uintptr_t)(f * FRAME_SIZE), FRAME_SIZE, KASAN_PAGE_FREE);
    }
}

void pmm_free_frame(uint64_t phys_addr) {
    BOOT_REQUIRE(BOOT_SUB_PMM);
    uint64_t flags = spin_lock_irqsave(&g_pmm_lock);   // pmm_alloc_frame() says why
    free_one(phys_addr / FRAME_SIZE);
    spin_unlock_irqrestore(&g_pmm_lock, flags);
}

void pmm_frame_ref(uint64_t phys_addr) {
    uint64_t f = phys_addr / FRAME_SIZE;
    uint64_t flags = spin_lock_irqsave(&g_pmm_lock);
    if (f < max_frames && bit_is_used(f) && refs[f] != 0 &&
        refs[f] != 0xFFFF)   // saturated: the frame is simply never freed
        refs[f]++;
    spin_unlock_irqrestore(&g_pmm_lock, flags);
}

int pmm_frame_pin(uint64_t phys_addr) {
    uint64_t f = phys_addr / FRAME_SIZE;
    uint64_t flags = spin_lock_irqsave(&g_pmm_lock);
    int took = f < max_frames && bit_is_used(f) && refs[f] != 0 && refs[f] != 0xFFFF;
    if (took) refs[f]++;
    spin_unlock_irqrestore(&g_pmm_lock, flags);
    return took;
}

unsigned pmm_frame_refs(uint64_t phys_addr) {
    uint64_t f = phys_addr / FRAME_SIZE;
    if (f >= max_frames || !bit_is_used(f)) return 0;
    return refs[f];
}

static uint64_t alloc_run_in(int z, uint64_t count, uint64_t floor) {
    uint64_t lo, hi;
    zone_range(z, &lo, &hi);
    if (zone_free[z] < floor + count) return 0;
    for (uint64_t f = first_free(lo, hi); f < hi; f = first_free(f, hi)) {
        uint64_t run_start = f;
        while (f < hi && f - run_start < count && !bit_is_used(f)) f++;
        if (f - run_start < count) continue;
        for (uint64_t i = 0; i < count; i++) {
            mark_used_bit(run_start + i);
            unreport(run_start + i);
            refs[run_start + i] = 1;
        }
        zone_free[z] -= count;
        zone_hint[z] = run_start + count; // keep the single-frame hint sensible too
        kasan_unpoison((const void *)(uintptr_t)(run_start * FRAME_SIZE), count * FRAME_SIZE);
        return run_start * FRAME_SIZE;
    }
    return 0; // no run of `count` contiguous free frames in this zone
}

// A linear scan for a run, deliberately with no buddy structure (see
// pmm.h). count == 1 is the single-frame path with its hint.
uint64_t pmm_alloc_contiguous(uint64_t count, enum pmm_zone zone) {
    BOOT_REQUIRE(BOOT_SUB_PMM);
    if (count == 0) return 0;
    if (count == 1) return pmm_alloc_frame(zone);
    if (fault_should_fail_contiguous(count)) return 0;
    uint64_t flags = spin_lock_irqsave(&g_pmm_lock);
    uint64_t p = 0;
    if (zone == PMM_ZONE_ANY) p = alloc_run_in(1, count, 0);
    if (!p) p = alloc_run_in(0, count, zone == PMM_ZONE_ANY ? dma32_reserve : 0);
    spin_unlock_irqrestore(&g_pmm_lock, flags);
    return p;
}

void pmm_free_contiguous(uint64_t phys_addr, uint64_t count) {
    BOOT_REQUIRE(BOOT_SUB_PMM);
    uint64_t f = phys_addr / FRAME_SIZE;
    uint64_t flags = spin_lock_irqsave(&g_pmm_lock);
    for (uint64_t i = 0; i < count; i++) {
        if (f + i >= max_frames) break;
        free_one(f + i);
    }
    spin_unlock_irqrestore(&g_pmm_lock, flags);
}

// Is this physical address one pmm accounts for at all? False for MMIO
// and anything the firmware never reported as available RAM. An
// auditor has to tell "not mine" from "mine and free": the second is a
// live mapping pointing at memory the allocator may hand out again.
int pmm_frame_is_managed(uint64_t phys_addr) {
    uint64_t f = phys_addr / FRAME_SIZE;
    if (f >= max_frames) return 0;
    return (managed[f / 8] & (1u << (f % 8))) != 0;
}

// Does pmm consider this frame handed out? Only meaningful for a frame
// pmm_frame_is_managed() claims.
int pmm_frame_is_used(uint64_t phys_addr) {
    return bit_is_used(phys_addr / FRAME_SIZE); // outside the bitmap: never "free"
}

uint64_t pmm_frame_size(void) { return FRAME_SIZE; }

uint64_t pmm_total_frames(void) { return zone_total[0] + zone_total[1]; }
uint64_t pmm_free_frames(void) { return zone_free[0] + zone_free[1]; }
uint64_t pmm_zone_total_frames(enum pmm_zone zone) { return zone_total[zone == PMM_ZONE_ANY]; }
uint64_t pmm_zone_free_frames(enum pmm_zone zone) { return zone_free[zone == PMM_ZONE_ANY]; }
uint64_t pmm_firmware_bytes(void) { return firmware_bytes; }

// ---- free page reporting (page_report.h) ---------------------------

// Every frame of block `b` managed and free. Byte-wise: a block is 64
// bytes of each bitmap, and `managed` need not be 8-byte aligned.
static int block_wholly_free(uint64_t b) {
    uint64_t at = b * (PAGE_REPORT_BLOCK_FRAMES / 8);
    for (uint64_t i = 0; i < PAGE_REPORT_BLOCK_FRAMES / 8; i++)
        if (bitmap[at + i] != 0 || managed[at + i] != 0xFF) return 0;
    return 1;
}

static int block_is_reported(uint64_t b) {
    return b < report_blocks && (reported[b / 8] & (1u << (b % 8)));
}

// Isolated frames are "used, refcount 0", like a reserved one, and stay
// KASAN-poisoned: nothing owns them, so nothing may touch them while the
// host is being told.
//
// INTERRUPTS GO OFF PER BLOCK, not for the walk: one block's check and
// mark must not interleave with an allocation, but a walk over a large
// machine is milliseconds of bitmap. A run never spans the 4 GiB line,
// so release() credits one zone, and DMA32 keeps its reserve on top of
// `keep_free`.
int pmm_report_isolate(uint64_t *cursor, struct page_report_run *runs, int max_runs,
                       uint64_t keep_free) {
    const uint64_t bytes = (uint64_t)PAGE_REPORT_BLOCK_FRAMES * FRAME_SIZE;
    const uint64_t dma32_end = DMA32_FRAMES / PAGE_REPORT_BLOCK_FRAMES; // first high block
    int n = 0;
    uint64_t taken = 0, b = *cursor;
    for (; b < report_blocks && taken < PAGE_REPORT_BATCH_BLOCKS; b++) {
        uint64_t f0 = b * PAGE_REPORT_BLOCK_FRAMES;
        int z = zone_of(f0);
        uint64_t floor = keep_free + (z == 0 ? dma32_reserve : 0);
        uint64_t flags = spin_lock_irqsave(&g_pmm_lock);
        if (zone_free[z] < floor + PAGE_REPORT_BLOCK_FRAMES) {
            spin_unlock_irqrestore(&g_pmm_lock, flags);
            if (z == 1) { b = report_blocks; break; }   // nothing more to take up here
            b = dma32_end - 1;                           // skip to the high zone
            continue;
        }
        if (block_is_reported(b) || !block_wholly_free(b)) {
            spin_unlock_irqrestore(&g_pmm_lock, flags);
            continue;
        }
        int extend = n && runs[n - 1].phys + runs[n - 1].len == f0 * FRAME_SIZE &&
                     zone_of(runs[n - 1].phys / FRAME_SIZE) == z;
        if (!extend && n == max_runs) {
            spin_unlock_irqrestore(&g_pmm_lock, flags);
            break;
        }
        for (uint64_t i = 0; i < PAGE_REPORT_BLOCK_FRAMES; i++) mark_used_bit(f0 + i);
        zone_free[z] -= PAGE_REPORT_BLOCK_FRAMES;
        spin_unlock_irqrestore(&g_pmm_lock, flags);
        if (extend) {
            runs[n - 1].len += bytes;
        } else {
            runs[n].phys = f0 * FRAME_SIZE;
            runs[n].len = bytes;
            n++;
        }
        taken++;
    }
    *cursor = b;
    return n;
}

void pmm_report_release(const struct page_report_run *runs, int n, int was_reported) {
    uint64_t flags = spin_lock_irqsave(&g_pmm_lock);
    for (int r = 0; r < n; r++) {
        uint64_t f0 = runs[r].phys / FRAME_SIZE, count = runs[r].len / FRAME_SIZE;
        for (uint64_t i = 0; i < count; i++) mark_free_bit(f0 + i);
        zone_free[zone_of(f0)] += count;
        for (uint64_t b = f0 / PAGE_REPORT_BLOCK_FRAMES;
             b < (f0 + count) / PAGE_REPORT_BLOCK_FRAMES; b++) {
            if (was_reported && b < report_blocks && !(reported[b / 8] & (1u << (b % 8)))) {
                reported[b / 8] |= (uint8_t)(1u << (b % 8));
                reported_held++;
            }
        }
    }
    spin_unlock_irqrestore(&g_pmm_lock, flags);
}

uint64_t pmm_report_blocks(void) { return report_blocks; }
uint64_t pmm_report_held_blocks(void) { return reported_held; }

uint64_t pmm_report_freed(void) { return freed_since_report; }
void pmm_report_reset_freed(void) { freed_since_report = 0; }

int pmm_report_block_reported(uint64_t phys) {
    return block_is_reported(phys / FRAME_SIZE / PAGE_REPORT_BLOCK_FRAMES);
}

void pmm_report_forget_all(void) {
    uint64_t flags = spin_lock_irqsave(&g_pmm_lock);
    if (report_blocks) k_memset(reported, 0, (report_blocks + 7) / 8);
    reported_held = 0;
    spin_unlock_irqrestore(&g_pmm_lock, flags);
}

// See pmm.h's doc comment. Checks the bitmap and the free count
// directly, not just "did it return nonzero" -- a bug marking the wrong
// frames used would still return a plausible address.
int pmm_selftest(void) {
    uint64_t before = pmm_free_frames();

    uint64_t base = pmm_alloc_contiguous(4, PMM_ZONE_DMA32);
    if (base == 0) {
        klog_write(KLOG_ERR "SaunaOS: PMM SELFTEST FAILED -- pmm_alloc_contiguous(4) returned 0\n");
        return 0;
    }
    if (base % FRAME_SIZE != 0) {
        klog_write(KLOG_ERR "SaunaOS: PMM SELFTEST FAILED -- unaligned address from pmm_alloc_contiguous\n");
        return 0;
    }

    uint64_t f = base / FRAME_SIZE;
    for (uint64_t i = 0; i < 4; i++) {
        if (!bit_is_used(f + i)) {
            klog_write(KLOG_ERR "SaunaOS: PMM SELFTEST FAILED -- frame not marked used after alloc\n");
            return 0;
        }
    }
    if (pmm_free_frames() != before - 4) {
        klog_write(KLOG_ERR "SaunaOS: PMM SELFTEST FAILED -- free_frames count wrong after alloc\n");
        return 0;
    }

    pmm_free_contiguous(base, 4);
    for (uint64_t i = 0; i < 4; i++) {
        if (bit_is_used(f + i)) {
            klog_write(KLOG_ERR "SaunaOS: PMM SELFTEST FAILED -- frame still marked used after free\n");
            return 0;
        }
    }
    if (pmm_free_frames() != before) {
        klog_write(KLOG_ERR "SaunaOS: PMM SELFTEST FAILED -- free_frames count wrong after free\n");
        return 0;
    }

    // A second alloc of the same size lands back at the same address --
    // proof the free cleared those bits rather than just the count.
    uint64_t base2 = pmm_alloc_contiguous(4, PMM_ZONE_DMA32);
    if (base2 != base) {
        klog_write(KLOG_ERR "SaunaOS: PMM SELFTEST FAILED -- reuse after free landed at a different address\n");
        pmm_free_contiguous(base2, 4);
        return 0;
    }
    pmm_free_contiguous(base2, 4);

    klog_write("SaunaOS: PMM contiguous-allocation self-test passed\n");
    return 1;
}
