// KTESTs for free page reporting's core (page_report.h), through a fake
// reporter rather than the device: what a walk hands out, that it gives
// every frame back, and that the reported mark is set and cleared at the
// right times. Each test ends with pmm_report_forget_all(): the marks a
// fake report set are cleared, so the real reporter's next walk (after
// its usual gate) re-reports those blocks rather than skipping them.
// Each holds the live reporter off first: on a guest with a balloon its
// walk would otherwise mark and count blocks under the test.
#include "page_report.h"
#include "pmm.h"
#include "ktest.h"
#include "klog.h"
#include "kfmt.h"

#define BLOCK_BYTES ((uint64_t)PAGE_REPORT_BLOCK_FRAMES * 4096)
#define MAX_SEEN 512

static struct page_report_run g_seen[MAX_SEEN];
static int g_nseen, g_record, g_bad, g_ret;
static uint64_t g_bytes;

static int fake(const struct page_report_run *runs, int n) {
    if (n < 1 || n > PAGE_REPORT_BATCH_BLOCKS) g_bad |= 4;
    for (int i = 0; i < n; i++) {
        if (runs[i].phys % BLOCK_BYTES || !runs[i].len || runs[i].len % BLOCK_BYTES) g_bad |= 1;
        // Isolated while the host has them: used, so nothing can take one.
        for (uint64_t p = runs[i].phys; p < runs[i].phys + runs[i].len; p += 4096)
            if (!pmm_frame_is_managed(p) || !pmm_frame_is_used(p)) { g_bad |= 2; break; }
        if (g_record && g_nseen < MAX_SEEN) g_seen[g_nseen] = runs[i];
        g_nseen++;
        g_bytes += runs[i].len;
    }
    return g_ret;
}

static void reset(int ret, int record) {
    g_nseen = 0; g_bad = 0; g_ret = ret; g_record = record; g_bytes = 0;
}

#define HOLD() do { \
        if (!page_report_hold_for_test(1000000000ull)) KTEST_SKIP("the live walk did not finish"); \
    } while (0)

static int seen_contains(uint64_t phys) {
    for (int i = 0; i < g_nseen && i < MAX_SEEN; i++)
        if (phys >= g_seen[i].phys && phys < g_seen[i].phys + g_seen[i].len) return 1;
    return 0;
}

// THE WHOLE MACHINE'S FREE FRAMES, and the hold stops only the live walk:
// another core may take or free some between two reads -- the kernel heap
// grows HEAP_MIN_GROW_PAGES at a time. What a walk isolates is whole blocks,
// so one it kept is PAGE_REPORT_BLOCK_FRAMES at least: under half is not it.
#define SLACK 16   // marks, below: one allocation clears one

static int all_back(uint64_t before, uint64_t after) {
    int64_t d = (int64_t)after - (int64_t)before;
    if (d) klog_printf("page-report-ktest: %ld frames free more than before the walk\n", (long)d);
    return d > -PAGE_REPORT_BLOCK_FRAMES / 2 && d < PAGE_REPORT_BLOCK_FRAMES / 2;
}

KTEST("page-report", "a walk hands out isolated whole blocks and gives every frame back") {
    if (!pmm_report_blocks()) KTEST_SKIP("no whole 2 MiB block under management");
    HOLD();
    uint64_t held = pmm_alloc_frame(PMM_ZONE_ANY);   // in use: no run may cover it
    if (!held) page_report_release_for_test();
    KTEST_ASSERT(held != 0);
    pmm_report_forget_all();
    reset(PAGE_REPORT_TAKEN, 1);
    uint64_t before = pmm_free_frames();
    int batches = page_report_walk_for_test(fake);
    uint64_t after = pmm_free_frames();
    int held_seen = seen_contains(held);
    int held_marked = pmm_report_block_reported(held);
    pmm_free_frame(held);
    pmm_report_forget_all();
    page_report_release_for_test();

    KTEST_ASSERT(batches > 0);
    KTEST_ASSERT(g_nseen > 0);
    KTEST_ASSERT(g_bad == 0);
    KTEST_ASSERT(all_back(before, after));
    KTEST_ASSERT(!held_seen);
    KTEST_ASSERT(!held_marked);
}

KTEST("page-report", "an allocation in a reported block makes it reportable again") {
    if (!pmm_report_blocks()) KTEST_SKIP("no whole 2 MiB block under management");
    HOLD();
    pmm_report_forget_all();
    reset(PAGE_REPORT_TAKEN, 1);
    page_report_walk_for_test(fake);

    // Two blocks' worth of contiguous frames hold one whole aligned
    // block, and that block was wholly free -- so reported -- before.
    uint64_t run = pmm_alloc_contiguous(2 * PAGE_REPORT_BLOCK_FRAMES, PMM_ZONE_ANY);
    uint64_t blk = (run + BLOCK_BYTES - 1) & ~(BLOCK_BYTES - 1);
    int was_reported = run && seen_contains(blk);
    int marked_after_alloc = run ? pmm_report_block_reported(blk) : 1;
    if (run) pmm_free_contiguous(run, 2 * PAGE_REPORT_BLOCK_FRAMES);

    reset(PAGE_REPORT_TAKEN, 1);
    page_report_walk_for_test(fake);
    int reported_again = run && seen_contains(blk);
    pmm_report_forget_all();

    page_report_release_for_test();
    KTEST_ASSERT(run != 0);
    KTEST_ASSERT(was_reported);
    KTEST_ASSERT(!marked_after_alloc);
    KTEST_ASSERT(reported_again);
}

KTEST("page-report", "a refused report gives the frames back unreported") {
    if (!pmm_report_blocks()) KTEST_SKIP("no whole 2 MiB block under management");
    HOLD();
    pmm_report_forget_all();
    reset(PAGE_REPORT_REFUSED, 1);
    uint64_t before = pmm_free_frames();
    int batches = page_report_walk_for_test(fake);
    uint64_t after = pmm_free_frames();
    int marked = g_nseen ? pmm_report_block_reported(g_seen[0].phys) : 1;
    pmm_report_forget_all();

    page_report_release_for_test();
    KTEST_ASSERT(batches == 1);   // a refusal ends the walk
    KTEST_ASSERT(g_bad == 0);
    KTEST_ASSERT(all_back(before, after));
    KTEST_ASSERT(!marked);
}

KTEST("page-report", "the held count follows the marks: set by a taken report, dropped by an allocation") {
    if (!pmm_report_blocks()) KTEST_SKIP("no whole 2 MiB block under management");
    HOLD();
    pmm_report_forget_all();
    uint64_t zero = pmm_report_held_blocks();
    reset(PAGE_REPORT_TAKEN, 1);
    int batches = page_report_walk_for_test(fake);
    uint64_t held = pmm_report_held_blocks();

    // A frame inside a reported block clears that block's mark, once.
    uint64_t run = pmm_alloc_contiguous(2 * PAGE_REPORT_BLOCK_FRAMES, PMM_ZONE_ANY);
    uint64_t after_alloc = pmm_report_held_blocks();
    if (run) pmm_free_contiguous(run, 2 * PAGE_REPORT_BLOCK_FRAMES);
    pmm_report_forget_all();
    uint64_t after_forget = pmm_report_held_blocks();
    page_report_release_for_test();

    // Other cores keep allocating (the hold stops only the live walk), and
    // each allocation into a marked block clears it: up to SLACK of them
    // in the few instructions between a step and its read.
    uint64_t marked = g_bytes / BLOCK_BYTES;
    KTEST_ASSERT(batches > 0);
    KTEST_ASSERT(zero == 0);
    KTEST_ASSERT(g_bytes > 0);
    KTEST_ASSERT(held <= marked && held + SLACK >= marked);
    KTEST_ASSERT(run != 0);
    // Two blocks' worth of frames cover one whole aligned block and touch
    // at most two more; each block touched loses its mark, once.
    int64_t cleared = (int64_t)held - (int64_t)after_alloc;
    KTEST_ASSERT(cleared >= 1 && cleared <= 3 + SLACK);
    KTEST_ASSERT(after_forget == 0);
}
