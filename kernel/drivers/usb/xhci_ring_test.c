// KTESTs for the TRB ring arithmetic.
//
// These need no controller: xhci_ring.c is deliberately pure arithmetic
// over a caller-supplied buffer, so every one of these runs inside
// `make test` on a machine with no USB hardware at all. That is the
// whole reason the file was split out -- the rest of the driver can
// only be tested by booting with `-device qemu-xhci`, and this is where
// the bugs are.
//
// The two that earn their place are the WRAP tests. A driver that never
// flips a cycle bit works perfectly for exactly one segment and then
// goes permanently deaf, and with 256 TRBs per segment that is ~128
// keystrokes -- far more than any reasonable GUI test types, which is
// why the guest-side test has to type more than a full ring and why
// these exist to catch it long before that.
#include "xhci_ring.h"
#include "ktest.h"
#include "string.h"
#include "xhci_regs.h"   // xhci_portsc_needs_warm() -- pure, like the rings
#include "xhci_internal.h"   // struct xhci_ep -- a bulk endpoint's bookkeeping, also pure

// Small enough that a test can wrap it in a few pushes, which is the
// point: the real ring is 256 and wrapping it in a KTEST would be slow
// and would prove nothing extra.
#define TEST_TRBS 8
static struct xhci_trb g_seg[TEST_TRBS] __attribute__((aligned(64)));

// A fake physical address. Nothing here dereferences it -- the ring
// only ever stores it into a Link TRB and returns it from push() -- so
// it can be any recognisable value, and a recognisable one makes a
// wrong offset obvious in the assertion rather than plausible.
#define FAKE_PHYS 0x00ABC000ull

KTEST("xhci-ring", "a producer ring puts a Link TRB in the last slot") {
    struct xhci_ring r;
    xhci_ring_init(&r, g_seg, FAKE_PHYS, TEST_TRBS, 0);

    volatile struct xhci_trb *link = &g_seg[TEST_TRBS - 1];
    KTEST_ASSERT_EQ(XHCI_TRB_TYPE(link->control), XHCI_TRB_LINK);
    KTEST_ASSERT(link->control & XHCI_TRB_TC);   // or the cycle never flips
    KTEST_ASSERT_EQ(link->p0, (uint32_t)(FAKE_PHYS & 0xFFFFFFFFu));
    KTEST_ASSERT_EQ(link->p1, (uint32_t)(FAKE_PHYS >> 32));

    // Every other slot is zeroed, so its cycle bit reads 0 against a
    // starting producer cycle of 1 -- "not yet valid" to the controller.
    for (uint32_t i = 0; i < TEST_TRBS - 1; i++)
        KTEST_ASSERT_EQ(g_seg[i].control, 0u);
    KTEST_ASSERT_EQ(r.cycle, 1);
    KTEST_ASSERT_EQ(r.enqueue, 0u);
}

KTEST("xhci-ring", "an event ring has no Link TRB") {
    struct xhci_ring r;
    xhci_ring_init(&r, g_seg, FAKE_PHYS, TEST_TRBS, 1);

    // The last slot must stay a plain zeroed TRB. An event ring that
    // grew a Link TRB would lose one event slot per lap and misreport
    // the ERDP, and nothing about it would look wrong.
    for (uint32_t i = 0; i < TEST_TRBS; i++)
        KTEST_ASSERT_EQ(g_seg[i].control, 0u);
    KTEST_ASSERT_EQ(r.ccs, 1);
    KTEST_ASSERT_EQ(r.dequeue, 0u);
    KTEST_ASSERT_EQ(xhci_ring_erdp(&r), FAKE_PHYS);
}

KTEST("xhci-ring", "push returns where it wrote, and sets the cycle bit") {
    struct xhci_ring r;
    xhci_ring_init(&r, g_seg, FAKE_PHYS, TEST_TRBS, 0);

    uint64_t at = xhci_ring_push(&r, 0x1122334455667788ull, 0,
                                 XHCI_TRB_SET_TYPE(XHCI_TRB_NOOP_CMD));
    KTEST_ASSERT_EQ(at, FAKE_PHYS);            // the first TRB is at the base
    KTEST_ASSERT_EQ(g_seg[0].p0, 0x55667788u);
    KTEST_ASSERT_EQ(g_seg[0].p1, 0x11223344u);
    KTEST_ASSERT(g_seg[0].control & XHCI_TRB_CYCLE);
    KTEST_ASSERT_EQ(XHCI_TRB_TYPE(g_seg[0].control), XHCI_TRB_NOOP_CMD);

    uint64_t at2 = xhci_ring_push(&r, 0, 0, XHCI_TRB_SET_TYPE(XHCI_TRB_NOOP_CMD));
    KTEST_ASSERT_EQ(at2, FAKE_PHYS + sizeof(struct xhci_trb));
}

// The load-bearing one. A ring that does not flip its cycle bit on wrap
// keeps writing TRBs the controller has already consumed and will never
// look at again -- it works for one lap and then silently stops.
KTEST("xhci-ring", "the producer cycle bit flips exactly once per lap") {
    struct xhci_ring r;
    xhci_ring_init(&r, g_seg, FAKE_PHYS, TEST_TRBS, 0);

    // TEST_TRBS - 1 usable slots per lap (the Link TRB is not usable).
    const uint32_t usable = TEST_TRBS - 1;

    for (uint32_t i = 0; i < usable; i++) {
        KTEST_ASSERT_EQ(r.cycle, 1);           // still the first lap
        xhci_ring_push(&r, i, 0, XHCI_TRB_SET_TYPE(XHCI_TRB_NORMAL));
    }
    // That last push landed on the slot before the Link TRB, so the
    // wrap has happened: cycle flipped, enqueue back at the top.
    KTEST_ASSERT_EQ(r.cycle, 0);
    KTEST_ASSERT_EQ(r.enqueue, 0u);
    // ...and the Link TRB carries the cycle the lap was written with.
    KTEST_ASSERT(g_seg[TEST_TRBS - 1].control & XHCI_TRB_CYCLE);

    // Second lap: every TRB written with cycle 0.
    for (uint32_t i = 0; i < usable; i++) {
        KTEST_ASSERT_EQ(r.cycle, 0);
        xhci_ring_push(&r, i, 0, XHCI_TRB_SET_TYPE(XHCI_TRB_NORMAL));
        KTEST_ASSERT_EQ(g_seg[i].control & XHCI_TRB_CYCLE, 0u);
    }
    KTEST_ASSERT_EQ(r.cycle, 1);               // and back again
    KTEST_ASSERT_EQ(g_seg[TEST_TRBS - 1].control & XHCI_TRB_CYCLE, 0u);
}

// The enqueue index must never come to rest on the Link TRB: a TRB
// written there would overwrite the link itself, and the controller
// would follow a pointer into whatever the payload happened to be.
KTEST("xhci-ring", "the enqueue index never rests on the Link TRB") {
    struct xhci_ring r;
    xhci_ring_init(&r, g_seg, FAKE_PHYS, TEST_TRBS, 0);

    for (uint32_t i = 0; i < TEST_TRBS * 3; i++) {
        KTEST_ASSERT(r.enqueue < TEST_TRBS - 1);
        xhci_ring_push(&r, i, 0, XHCI_TRB_SET_TYPE(XHCI_TRB_NORMAL));
    }
    // The Link TRB survived every lap.
    KTEST_ASSERT_EQ(XHCI_TRB_TYPE(g_seg[TEST_TRBS - 1].control), XHCI_TRB_LINK);
    KTEST_ASSERT(g_seg[TEST_TRBS - 1].control & XHCI_TRB_TC);
}

KTEST("xhci-ring", "an empty event ring yields nothing") {
    struct xhci_ring r;
    struct xhci_trb ev;
    xhci_ring_init(&r, g_seg, FAKE_PHYS, TEST_TRBS, 1);

    // Nothing has written a cycle-1 TRB, so there is nothing to take --
    // and asking must not advance the dequeue index, or a later real
    // event would be read from the wrong slot.
    KTEST_ASSERT_EQ(xhci_ring_event_ready(&r), 0);
    KTEST_ASSERT_EQ(xhci_ring_event_pop(&r, &ev), 0);
    KTEST_ASSERT_EQ(r.dequeue, 0u);
    KTEST_ASSERT_EQ(r.ccs, 1);
}

// The consumer half of the same hazard, and the one a real controller
// exposes: the driver must flip its OWN cycle state on wrap, because
// the controller reuses the segment with the opposite bit.
KTEST("xhci-ring", "the consumer cycle state flips on wrap, with no Link TRB") {
    struct xhci_ring r;
    struct xhci_trb ev;
    xhci_ring_init(&r, g_seg, FAKE_PHYS, TEST_TRBS, 1);

    // Play the controller: fill the whole segment with cycle-1 events.
    for (uint32_t i = 0; i < TEST_TRBS; i++) {
        g_seg[i].p0      = 0xE0000000u + i;
        g_seg[i].status  = 0;
        g_seg[i].control = XHCI_TRB_SET_TYPE(XHCI_TRB_CMD_COMPLETION) | XHCI_TRB_CYCLE;
    }
    for (uint32_t i = 0; i < TEST_TRBS; i++) {
        KTEST_ASSERT_EQ(xhci_ring_event_pop(&r, &ev), 1);
        KTEST_ASSERT_EQ(ev.p0, 0xE0000000u + i);   // in order, every slot
        KTEST_ASSERT_EQ(xhci_ring_erdp(&r),
                        FAKE_PHYS + (uint64_t)((i + 1) % TEST_TRBS) * sizeof(struct xhci_trb));
    }
    // Wrapped: CCS is now 0, and the cycle-1 entries still sitting in
    // the segment must read as STALE rather than be handed out twice.
    KTEST_ASSERT_EQ(r.ccs, 0);
    KTEST_ASSERT_EQ(r.dequeue, 0u);
    KTEST_ASSERT_EQ(xhci_ring_event_ready(&r), 0);
    KTEST_ASSERT_EQ(xhci_ring_event_pop(&r, &ev), 0);

    // The controller writes the second lap with cycle 0.
    g_seg[0].p0      = 0xF00Du;
    g_seg[0].control = XHCI_TRB_SET_TYPE(XHCI_TRB_CMD_COMPLETION);  // cycle 0
    KTEST_ASSERT_EQ(xhci_ring_event_ready(&r), 1);   // looked at, not taken
    KTEST_ASSERT_EQ(xhci_ring_event_pop(&r, &ev), 1);
    KTEST_ASSERT_EQ(ev.p0, 0xF00Du);
}

// THE RING-FULL GUARD. An isochronous stream's producer is a process
// that can over-post, and a lapped ring goes silent for good.
KTEST("xhci-ring", "room counts down to zero and never lets a push lap the consumer") {
    struct xhci_ring r;
    xhci_ring_init(&r, g_seg, FAKE_PHYS, TEST_TRBS, 0);
    const uint32_t usable = TEST_TRBS - 1;

    KTEST_ASSERT_EQ(xhci_ring_room(&r), usable - 1);   // one slot kept empty
    for (uint32_t i = 0; i < usable - 1; i++) {
        KTEST_ASSERT_EQ(xhci_ring_room(&r), usable - 1 - i);
        xhci_ring_push(&r, i, 0, XHCI_TRB_SET_TYPE(XHCI_TRB_ISOCH));
    }
    KTEST_ASSERT_EQ(xhci_ring_room(&r), 0u);
    // Full is NOT empty: the next push would land on `dequeue`.
    KTEST_ASSERT_EQ((r.enqueue + 1) % usable, r.dequeue);
}

KTEST("xhci-ring", "an event naming a TRB frees everything up to and including it") {
    struct xhci_ring r;
    xhci_ring_init(&r, g_seg, FAKE_PHYS, TEST_TRBS, 0);
    const uint32_t usable = TEST_TRBS - 1;
    uint64_t third = 0;
    for (uint32_t i = 0; i < usable - 1; i++) {
        uint64_t at = xhci_ring_push(&r, i, 0, XHCI_TRB_SET_TYPE(XHCI_TRB_ISOCH));
        if (i == 2) third = at;
    }
    xhci_ring_consumed(&r, third);
    KTEST_ASSERT_EQ(xhci_ring_room(&r), 3u);

    // Across the wrap: consuming the slot before the Link TRB puts the
    // consumer back at the top, not ON the Link.
    xhci_ring_consumed(&r, FAKE_PHYS + (usable - 1) * sizeof(struct xhci_trb));
    KTEST_ASSERT_EQ(r.dequeue, 0u);
    // The Link TRB itself, and anything outside the segment, are ignored.
    xhci_ring_consumed(&r, FAKE_PHYS + usable * sizeof(struct xhci_trb));
    xhci_ring_consumed(&r, FAKE_PHYS - sizeof(struct xhci_trb));
    xhci_ring_consumed(&r, FAKE_PHYS + 64 * sizeof(struct xhci_trb));
    KTEST_ASSERT_EQ(r.dequeue, 0u);
}

// The link-failure rule, on the Lenovo's own readings (2026-09-28): port
// 12 went dark with an RTL8156B still plugged in, reading 0x2c0 (SS.Inactive),
// while every empty port read 0x2a0 (RxDetect). Only the first wants a warm
// reset -- an unplugged port must not be reset on every event.
KTEST("xhci", "every Supported Protocol range counts, as a mask of 1-based ports") {
    KTEST_ASSERT_EQ(xhci_port_range_mask(1, 4), 0x0000000Fu);
    KTEST_ASSERT_EQ(xhci_port_range_mask(13, 4), 0x0000F000u);   // the Lenovo's USB3 half
    // Two ranges -- USB 3.0 and 3.1 listed apart -- are both USB3 ports.
    KTEST_ASSERT_EQ(xhci_port_range_mask(5, 2) | xhci_port_range_mask(7, 2), 0x000000F0u);
    KTEST_ASSERT_EQ(xhci_port_range_mask(0, 2), 0x00000001u);    // no port 0
    KTEST_ASSERT_EQ(xhci_port_range_mask(31, 4), 0xC0000000u);   // clamped at 32
    KTEST_ASSERT_EQ(xhci_port_range_mask(3, 0), 0u);
}

KTEST("xhci", "a failed SuperSpeed link, and only that, wants a warm reset") {
    KTEST_ASSERT(xhci_portsc_needs_warm(0x000002c0));    // SS.Inactive, the Lenovo
    KTEST_ASSERT(xhci_portsc_needs_warm(0x00000340));    // Compliance Mode
    KTEST_ASSERT(!xhci_portsc_needs_warm(0x000002a0));   // RxDetect: nothing there
    KTEST_ASSERT(!xhci_portsc_needs_warm(0x00001203));   // U0, a working SS device
    KTEST_ASSERT(!xhci_portsc_needs_warm(0x00000a03));   // a USB2 low-speed device
}

KTEST("xhci-ring", "a TRB's span stops at the next 64 KiB boundary") {
    KTEST_ASSERT_EQ(xhci_trb_span(0x20000, 0xC000), 0xC000u);       // fits
    KTEST_ASSERT_EQ(xhci_trb_span(0x2B000, 0xC000), 0x5000u);       // crosses 0x30000
    KTEST_ASSERT_EQ(xhci_trb_span(0x30000, 0x7000), 0x7000u);       // ...the rest fits
    KTEST_ASSERT_EQ(xhci_trb_span(0x1FFFF, 0x10), 1u);              // one byte short
    KTEST_ASSERT_EQ(xhci_trb_span(0x40000, 0x10000), 0x10000u);     // exactly one span
    KTEST_ASSERT_EQ(xhci_trb_span(0x40000, 0x10001), 0x10000u);
}

KTEST("xhci-ring", "TD Size counts what follows, in the controller's unit") {
    KTEST_ASSERT_EQ(xhci_td_size(0, 1024, 0x100), 0u);
    KTEST_ASSERT_EQ(xhci_td_size(0x7000, 1024, 0x100), 28u);
    KTEST_ASSERT_EQ(xhci_td_size(0x7001, 1024, 0x100), 29u);        // a partial packet counts
    KTEST_ASSERT_EQ(xhci_td_size(0x7000, 512, 0x100), 31u);         // capped
    KTEST_ASSERT_EQ(xhci_td_size(0x7000, 512, 0x96), 28u);          // 0.96: KiB
}

// A TD's tail must never be visible without its head and vice versa:
// the head is written NOT owned and handed over last.
KTEST("xhci-ring", "a TD is chained, and live only once committed") {
    struct xhci_ring r;
    xhci_ring_init(&r, g_seg, FAKE_PHYS, TEST_TRBS, 0);
    struct xhci_trb td[2] = {
        { 0x1000, 0, 0x100, XHCI_TRB_SET_TYPE(XHCI_TRB_NORMAL) | XHCI_TRB_CH },
        { 0x2000, 0, 0x200, XHCI_TRB_SET_TYPE(XHCI_TRB_NORMAL) | XHCI_TRB_IOC },
    };
    uint32_t idx[2];
    uint64_t first = xhci_ring_push_td(&r, td, 2, idx);
    KTEST_ASSERT_EQ(first, FAKE_PHYS);
    KTEST_ASSERT_EQ(idx[0], 0u);
    KTEST_ASSERT_EQ(idx[1], 1u);
    KTEST_ASSERT_EQ(g_seg[0].control & XHCI_TRB_CYCLE, 0u);         // head not yet live
    KTEST_ASSERT(g_seg[1].control & XHCI_TRB_CYCLE);                // tail ready behind it
    KTEST_ASSERT(g_seg[0].control & XHCI_TRB_CH);
    KTEST_ASSERT_EQ(g_seg[1].status, 0x200u);
    xhci_ring_commit_td(&r, first);
    KTEST_ASSERT(g_seg[0].control & XHCI_TRB_CYCLE);
    KTEST_ASSERT(g_seg[0].control & XHCI_TRB_CH);                   // nothing else touched
}

// The trap: a Link TRB in the middle of a TD without CH ends the TD at
// the wrap, and the tail becomes a TD of its own.
KTEST("xhci-ring", "a TD that wraps chains through the Link TRB") {
    struct xhci_ring r;
    xhci_ring_init(&r, g_seg, FAKE_PHYS, TEST_TRBS, 0);
    for (uint32_t i = 0; i < TEST_TRBS - 2; i++)
        xhci_ring_push(&r, i, 0, XHCI_TRB_SET_TYPE(XHCI_TRB_NORMAL));
    KTEST_ASSERT_EQ(r.enqueue, (uint32_t)(TEST_TRBS - 2));          // one slot before the link

    struct xhci_trb td[2] = {
        { 0x1000, 0, 0x100, XHCI_TRB_SET_TYPE(XHCI_TRB_NORMAL) | XHCI_TRB_CH },
        { 0x2000, 0, 0x200, XHCI_TRB_SET_TYPE(XHCI_TRB_NORMAL) | XHCI_TRB_IOC },
    };
    uint32_t idx[2];
    uint64_t first = xhci_ring_push_td(&r, td, 2, idx);
    KTEST_ASSERT_EQ(idx[0], (uint32_t)(TEST_TRBS - 2));
    KTEST_ASSERT_EQ(idx[1], 0u);                                    // past the link
    KTEST_ASSERT(g_seg[TEST_TRBS - 1].control & XHCI_TRB_CH);       // the link chains
    KTEST_ASSERT(g_seg[TEST_TRBS - 1].control & XHCI_TRB_CYCLE);    // old lap's cycle
    KTEST_ASSERT_EQ(g_seg[0].control & XHCI_TRB_CYCLE, 0u);         // new lap's cycle
    KTEST_ASSERT_EQ(r.cycle, 0);
    xhci_ring_commit_td(&r, first);
    KTEST_ASSERT(g_seg[TEST_TRBS - 2].control & XHCI_TRB_CYCLE);

    // A TD that ENDS exactly at the link leaves the link unchained.
    xhci_ring_init(&r, g_seg, FAKE_PHYS, TEST_TRBS, 0);
    for (uint32_t i = 0; i < TEST_TRBS - 3; i++)
        xhci_ring_push(&r, i, 0, XHCI_TRB_SET_TYPE(XHCI_TRB_NORMAL));
    xhci_ring_push_td(&r, td, 2, idx);
    KTEST_ASSERT_EQ(g_seg[TEST_TRBS - 1].control & XHCI_TRB_CH, 0u);
}

// A HALT ABANDONS WHAT WAS IN FLIGHT, and a driver that frees a slot on
// completion (rtl_usb.c's tx_done) leaks it unless told: every TD still
// pending is reported failed, once; one already delivered -- whole, or
// SHORT on an earlier TRB -- is not reported again.
static int g_bulk_calls, g_bulk_bad;
static uint64_t g_bulk_last;
static void bulk_done_count(void *ctx, uint64_t phys, uint32_t bytes, int ok) {
    (void)ctx;
    g_bulk_calls++;
    g_bulk_last = phys;
    if (ok || bytes) g_bulk_bad++;
}

KTEST("xhci-ring", "a recovered bulk endpoint reports each abandoned TD failed, once") {
    static struct xhci_ep e;   // ~16 KiB of per-TRB tables: not on the stack
    k_memset(&e, 0, sizeof e);
    e.is_bulk = 1;
    e.bulk_done = bulk_done_count;
    // TD A on TRBs 0-1, TD B on TRB 2, TD C on TRB 3 -- as posted.
    e.bulk_flags_of_trb[1] = BULK_TRB_LAST | BULK_TRB_PENDING;
    e.bulk_flags_of_trb[2] = BULK_TRB_LAST | BULK_TRB_PENDING;
    e.bulk_flags_of_trb[3] = BULK_TRB_LAST | BULK_TRB_PENDING;
    for (int i = 0; i < 4; i++) { e.buf_of_trb_phys[i] = 0x1000u * (uint64_t)(i + 1); e.bulk_len_of_trb[i] = 64; }
    e.buf_of_trb_phys[1] = e.buf_of_trb_phys[0];   // TD A's buffer, on both its TRBs
    g_bulk_calls = g_bulk_bad = 0;
    xhci_bulk_event(&e, 0, XHCI_CC_SHORT_PACKET, 10);   // A ends short on its first TRB
    xhci_bulk_event(&e, 2, XHCI_CC_SUCCESS, 0);          // B completes
    KTEST_ASSERT_EQ(g_bulk_calls, 2);
    g_bulk_calls = g_bulk_bad = 0;
    uint64_t lost[8];
    int n = xhci_bulk_take_pending(0, &e, lost, 8);      // the halt: C was in flight
    KTEST_ASSERT_EQ(n, 1);
    xhci_bulk_report_failed(0, &e, lost, n);
    KTEST_ASSERT_EQ(g_bulk_calls, 1);
    KTEST_ASSERT_EQ(g_bulk_bad, 0);
    KTEST_ASSERT_EQ(g_bulk_last, 0x4000u);
    KTEST_ASSERT_EQ(xhci_bulk_take_pending(0, &e, lost, 8), 0);   // nothing left
}
