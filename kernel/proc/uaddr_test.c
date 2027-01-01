// Tests for the ring-3 address-space map (kernel/include/kernel/uaddr.h)
// -- the layout invariants that make the stack guard work, and the
// classifier idt.c uses to name a fault in it.
//
// Asserted at both ends of where a stack's top page may be drawn. The
// values are constants, so a wrong one is a silent behaviour change rather
// than a build error: widening the guard without moving the heap's
// ceiling, or reordering the two regions, both produce a kernel that
// boots and runs and has simply stopped protecting anything. That is
// exactly the failure a test is for.
//
// What is NOT here, because a KTEST cannot see it: the sbrk refusal and
// the crash report themselves, which need a ring-3 process. See
// userland/tests/guard_test.c (sbrk, in usertest_run.py) and
// userland/tests/stackovf_test.c (the overflow, which faults on purpose
// and so is excluded from that runner), and userland/tests/stackgrow_test.c
// (that the stack GROWS, which no macro here can show).
#include "ktest.h"
#include "uaddr.h"

// The highest and the lowest top page a process can be given.
static const uint64_t TOPS[] = { UADDR_STACK_HIGHEST, UADDR_STACK_LOWEST };
#define EACH_TOP(t) for (unsigned i_ = 0; i_ < 2; i_++) for (uint64_t t = TOPS[i_]; t; t = 0)

KTEST("uaddr", "the heap cannot reach the stack") { EACH_TOP(t) {
    // The whole point of the map: heap grows up, stack grows down, and
    // the guard sits between them with neither able to enter it. If
    // these ever touch, sbrk() maps over live stack pages silently --
    // which is what this layout was introduced to stop.
    //
    // Against the FLOOR, not the initial bottom: the stack's reservation
    // is what the heap must clear, and testing the bottom would have
    // passed happily with an 8 MiB stack overlapping the heap by
    // 8 MiB minus four pages.
    KTEST_ASSERT(UADDR_HEAP_MIN_BASE < uaddr_heap_limit(t));
    KTEST_ASSERT(uaddr_heap_limit(t) <= uaddr_guard_base(t));
    KTEST_ASSERT(uaddr_guard_base(t) < uaddr_stack_floor(t));
    KTEST_ASSERT(uaddr_stack_floor(t) <= uaddr_stack_init_bottom(t));
    KTEST_ASSERT(uaddr_stack_init_bottom(t) <= t);
} }

KTEST("uaddr", "the guard region is a whole number of real pages") { EACH_TOP(t) {
    KTEST_ASSERT(UADDR_GUARD_PAGES >= 1);
    KTEST_ASSERT_EQ(uaddr_stack_floor(t) - uaddr_guard_base(t),
                     (uint64_t)UADDR_GUARD_PAGES * 4096);
    KTEST_ASSERT_EQ(uaddr_guard_base(t) & 4095, 0);
    KTEST_ASSERT_EQ(uaddr_stack_floor(t) & 4095, 0);
    KTEST_ASSERT_EQ(uaddr_stack_init_bottom(t) & 4095, 0);
} }

KTEST("uaddr", "the stack is as many pages as it claims, both bounds") { EACH_TOP(t) {
    KTEST_ASSERT_EQ(t - uaddr_stack_init_bottom(t),
                     (uint64_t)(UADDR_STACK_INIT_PAGES - 1) * 4096);
    KTEST_ASSERT_EQ(t - uaddr_stack_floor(t),
                     (uint64_t)(UADDR_STACK_MAX_PAGES - 1) * 4096);
    // A process must start with room to run and room to grow -- an
    // initial working set equal to the maximum would be the old fixed
    // stack wearing the new names, and every growth test would pass
    // vacuously.
    KTEST_ASSERT(UADDR_STACK_INIT_PAGES < UADDR_STACK_MAX_PAGES);
} }

KTEST("uaddr", "the guard is at least Linux's stack_guard_gap") {
    // A frame up to the guard's size cannot leap it into the heap.
    KTEST_ASSERT(UADDR_GUARD_PAGES * 4096ULL >= 1024ULL * 1024ULL);
}

KTEST("uaddr", "the stack range covers the reservation and nothing else") { EACH_TOP(t) {
    KTEST_ASSERT(uaddr_is_stack_range(t, uaddr_stack_floor(t)));
    KTEST_ASSERT(uaddr_is_stack_range(t, uaddr_stack_init_bottom(t)));
    KTEST_ASSERT(uaddr_is_stack_range(t, t));
    KTEST_ASSERT(uaddr_is_stack_range(t, t + 4095));
    // The two addresses either side. A heap page must never be mistaken
    // for a stack page: the fault handler would then grow the stack over
    // it rather than answering from the break.
    KTEST_ASSERT(!uaddr_is_stack_range(t, uaddr_stack_floor(t) - 1));
    KTEST_ASSERT(!uaddr_is_stack_range(t, t + 4096));
    KTEST_ASSERT(!uaddr_is_stack_range(t, UADDR_HEAP_MIN_BASE));
    KTEST_ASSERT(!uaddr_is_stack_range(t, 0));
} }

KTEST("uaddr", "guard classification is exact at both edges") { EACH_TOP(t) {
    // Off-by-one here is the difference between naming an overflow and
    // mislabelling the lowest page the stack may legally reach as one.
    KTEST_ASSERT(uaddr_is_stack_guard(t, uaddr_guard_base(t)));
    KTEST_ASSERT(uaddr_is_stack_guard(t, uaddr_stack_floor(t) - 1));
    KTEST_ASSERT(!uaddr_is_stack_guard(t, uaddr_guard_base(t) - 1));
    KTEST_ASSERT(!uaddr_is_stack_guard(t, uaddr_stack_floor(t)));
} }

KTEST("uaddr", "guard classification rejects everything else") { EACH_TOP(t) {
    // A wild pointer must NOT be reported as a stack overflow -- the
    // label is only worth having if it is specific.
    KTEST_ASSERT(!uaddr_is_stack_guard(t, 0));
    KTEST_ASSERT(!uaddr_is_stack_guard(t, UADDR_HEAP_MIN_BASE));
    KTEST_ASSERT(!uaddr_is_stack_guard(t, t));
    // The growable region is NOT the guard: a fault in here is answered
    // with a page, and reporting it as an overflow would name every
    // ordinary deep call chain a crash.
    KTEST_ASSERT(!uaddr_is_stack_guard(t, uaddr_stack_init_bottom(t) - 4096));
    KTEST_ASSERT(!uaddr_is_stack_guard(t, 0xFFFFFFFFFFFFFFFFULL));
} }

KTEST("uaddr", "a drawn layout stays inside the map, whatever the numbers") {
    static const uint64_t rnd[] = { 0, 1, 8191, 8192, 65535, 65536, (1ULL << 28) - 1,
                                    1ULL << 28, 0x8000000000000000ULL, ~0ULL };
    for (unsigned i = 0; i < sizeof rnd / sizeof *rnd; i++) {
        struct uaddr_layout l;
        uaddr_layout_from(&l, rnd[i], rnd[i], rnd[i]);
        KTEST_ASSERT_EQ((l.stack_vaddr | l.mmap_base | l.heap_gap) & 4095, 0);
        KTEST_ASSERT(l.stack_vaddr <= UADDR_STACK_HIGHEST && l.stack_vaddr >= UADDR_STACK_LOWEST);
        KTEST_ASSERT(l.mmap_base >= UADDR_MMAP_BASE);
        // Far more of the arena above the base than any program reserves.
        KTEST_ASSERT(l.mmap_base < UADDR_MMAP_BASE + (1ULL << 40));
        KTEST_ASSERT(l.heap_gap < 32ULL * 1024 * 1024);
    }
}

KTEST("uaddr", "all zero is the fixed map, which is what norandmaps gives") {
    struct uaddr_layout l;
    uaddr_layout_from(&l, 0, 0, 0);
    KTEST_ASSERT_EQ(l.stack_vaddr, UADDR_STACK_HIGHEST);
    KTEST_ASSERT_EQ(l.mmap_base, UADDR_MMAP_BASE);
    KTEST_ASSERT_EQ(l.heap_gap, 0);
}

KTEST("uaddr", "the heap starts past the image, and never in the stack's guard") {
    struct uaddr_layout l;
    uaddr_layout_from(&l, ~0ULL, 0, UADDR_HEAP_SPREAD_PAGES - 1);
    uint64_t end = UADDR_IMAGE_BASE + 0x10000000;
    KTEST_ASSERT_EQ(uaddr_heap_base(&l, end), end + l.heap_gap);
    KTEST_ASSERT_EQ(uaddr_heap_base(&l, UADDR_IMAGE_BASE + 4096), UADDR_HEAP_MIN_BASE + l.heap_gap);
    // An image that leaves no room for the gap goes without: sbrk's
    // `limit - brk` would wrap if the heap began above the limit.
    end = uaddr_heap_limit(l.stack_vaddr) - 4096;
    KTEST_ASSERT_EQ(uaddr_heap_base(&l, end), end);
}
