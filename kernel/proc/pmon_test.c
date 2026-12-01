// KTESTs for the monitor ring (pmon.h): records never straddle a page, a
// full ring drops and counts rather than overwrites, and a consumer that
// keeps up sees every record in order across the wrap. The ring is a
// kernel-made shm object and its "monitor" a pid no process has. NO CLASS
// IS ARMED, so the machine's own calls -- still running while the suite
// does -- record nothing, and only the test's direct writes land.
#include "pmon.h"
#include "pmon_abi.h"
#include "shm.h"
#include "string.h"
#include "errno.h"
#include "ktest.h"

#define TEST_OP 0x7EE7
#define OWNER   0x7FFF0000   // no process has it

static struct pmon_ring_hdr *H(int idx) { return (struct pmon_ring_hdr *)(uintptr_t)shm_frame(idx, 0); }

static const uint8_t *byte_at(int idx, uint64_t pos, uint64_t size) {
    uint64_t off = pos % size;
    return (const uint8_t *)(uintptr_t)(shm_frame(idx, 1 + off / 4096) + off % 4096);
}

// Walks tail..head as a monitor would. Counts the test's events and pads,
// fails on a record crossing a page or out of sequence; returns -1 on a
// malformed ring, else the events seen. Moves the tail when `consume`.
static int walk(int idx, int consume, int *pads, uint64_t *last_seq) {
    struct pmon_ring_hdr *h = H(idx);
    uint64_t pos = h->tail, end = h->head;
    int n = 0;
    while (pos < end) {
        const struct pmon_rec *r = (const struct pmon_rec *)byte_at(idx, pos, h->size);
        if (r->len < 8 || (r->len & 7) || pos % 4096 + r->len > 4096) return -1;
        if (r->type == PMON_REC_PAD) {
            if (pads) (*pads)++;
        } else if (r->type == PMON_REC_EVENT) {
            if (r->len < sizeof *r || sizeof *r + r->s0_len + r->s1_len > r->len) return -1;
            if (last_seq && n && r->seq != *last_seq + 1 && r->op == TEST_OP) return -1;
            if (r->op == TEST_OP) { if (last_seq) *last_seq = r->seq; n++; }
        } else {
            return -1;
        }
        pos += r->len;
    }
    if (consume) h->tail = pos;
    return n;
}

static int make_ring(uint64_t npages) {
    int idx = shm_create_anon(npages);
    if (idx < 0) return idx;
    k_memset((void *)(uintptr_t)shm_frame(idx, 0), 0, 4096);
    H(idx)->magic = PMON_RING_MAGIC;
    return idx;
}

// EVERY TEST STOPS THE RING BEFORE IT ASSERTS: a failed assertion returns
// at once, and a ring left armed would take every later call on the
// machine off the lock-free path and refuse the next monitor.

KTEST("pmon", "a record never straddles a page: a pad fills the end") {
    int idx = make_ring(3);
    KTEST_ASSERT(idx >= 0);
    int rc = pmon_test_start(idx, OWNER, 0);
    static char path[1500];   // static: a KTEST frame is small
    k_memset(path, 'a', sizeof path - 1);
    path[sizeof path - 1] = '\0';
    // 80 + 1499 -> 1584 bytes: two fit a page, the third pads.
    for (int i = 0; i < 3 && !rc; i++) pmon_test_event(PMON_CLASS_IPC, TEST_OP, -2, path, 0);
    int pads = 0;
    uint64_t seq = 0, size = H(idx)->size, dropped = H(idx)->dropped;
    int seen = rc ? -2 : walk(idx, 0, &pads, &seq);
    if (!rc) pmon_test_stop();
    shm_put(idx);
    KTEST_ASSERT_EQ(rc, 0);
    KTEST_ASSERT_EQ(size, 2 * 4096);
    KTEST_ASSERT_EQ(seen, 3);
    KTEST_ASSERT_EQ(pads, 1);
    KTEST_ASSERT_EQ(dropped, 0);
}

KTEST("pmon", "a full ring drops and counts, never overwrites") {
    int idx = make_ring(2);   // one page of records
    KTEST_ASSERT(idx >= 0);
    int rc = pmon_test_start(idx, OWNER, 0);
    for (int i = 0; i < 100 && !rc; i++) pmon_test_event(PMON_CLASS_IPC, TEST_OP, i, "/tmp/x", 0);
    // 80 + 6 -> 88 bytes: 46 fit 4096.
    int seen = rc ? -2 : walk(idx, 0, 0, 0);
    uint64_t dropped = H(idx)->dropped, events = H(idx)->events;
    // The oldest record is still the first one written.
    int64_t first = ((const struct pmon_rec *)byte_at(idx, 0, 4096))->result;
    if (!rc) pmon_test_stop();
    shm_put(idx);
    KTEST_ASSERT_EQ(rc, 0);
    KTEST_ASSERT_EQ(seen, 46);
    KTEST_ASSERT_EQ(dropped, 100 - 46);
    KTEST_ASSERT_EQ(events, 46);
    KTEST_ASSERT_EQ(first, 0);
}

KTEST("pmon", "a monitor that keeps up sees every record, in order, across the wrap") {
    int idx = make_ring(3);
    KTEST_ASSERT(idx >= 0);
    int rc = pmon_test_start(idx, OWNER, 0);
    int total = 0, pads = 0, bad = 0;
    uint64_t seq = 0;
    for (int round = 0; round < 40 && !rc; round++) {
        for (int i = 0; i < 7; i++)
            pmon_test_event(PMON_CLASS_IPC, TEST_OP, i, "/home/user/.config/notepad.conf", "/tmp/b");
        int n = walk(idx, 1, &pads, &seq);
        if (n < 0) bad++;
        else total += n;
    }
    uint64_t dropped = H(idx)->dropped, head = H(idx)->head, size = H(idx)->size;
    if (!rc) pmon_test_stop();
    shm_put(idx);
    KTEST_ASSERT_EQ(rc, 0);
    KTEST_ASSERT_EQ(bad, 0);
    KTEST_ASSERT_EQ(total, 280);
    KTEST_ASSERT_EQ(dropped, 0);
    KTEST_ASSERT(head > 2 * size);   // it did wrap
    KTEST_ASSERT(pads > 0);
}

KTEST("pmon", "a head the monitor wrote is not where the kernel writes") {
    int idx = make_ring(2);
    KTEST_ASSERT(idx >= 0);
    int rc = pmon_test_start(idx, OWNER, 0);
    if (!rc) {
        pmon_test_event(PMON_CLASS_IPC, TEST_OP, 1, "/a", 0);
        H(idx)->head = 4093;   // ring 3 owns this page
        pmon_test_event(PMON_CLASS_IPC, TEST_OP, 2, "/b", 0);
    }
    uint64_t head = H(idx)->head;
    const struct pmon_rec *second = (const struct pmon_rec *)byte_at(idx, 88, 4096);
    int64_t second_result = second->result;
    if (!rc) pmon_test_stop();
    shm_put(idx);
    KTEST_ASSERT_EQ(rc, 0);
    KTEST_ASSERT_EQ(head, 2 * 88);         // the kernel's own count, published again
    KTEST_ASSERT_EQ(second_result, 2);     // written where the kernel's head said
}

KTEST("pmon", "a second monitor is refused while one holds it") {
    int a = make_ring(2), b = make_ring(2);
    KTEST_ASSERT(a >= 0 && b >= 0);
    int ra = pmon_test_start(a, OWNER, 0);
    int rb = pmon_test_start(b, OWNER + 1, 0);
    int armed = pmon_any();
    if (!ra) pmon_test_stop();
    int after = pmon_any();
    shm_put(a);
    shm_put(b);
    KTEST_ASSERT_EQ(ra, 0);
    KTEST_ASSERT_EQ(rb, -EBUSY);
    KTEST_ASSERT(armed);
    KTEST_ASSERT(!after);
}
