// virtio-balloon: free memory back to the host, by free page reporting;
// memory LENT to the host when it asks for a size; and the guest's own
// memory numbers for the host to read.
//
// Of the device's four jobs this does three. The reporting queue
// (VIRTIO_BALLOON_F_REPORTING, spec 5.5.6.7) takes device-WRITABLE
// buffers naming free guest memory; QEMU discards each with
// madvise(DONTNEED) and hands the buffer back, and the guest frees the
// frames again -- page_report.c decides which and when. The stats queue
// (spec 5.5.6.3) holds ONE buffer of tag/value pairs the device keeps
// until it wants fresh numbers; handing it back is the request, and the
// [vballoon] thread refills and re-adds it. Classic inflate/deflate
// (spec 5.5.6.1): the host writes a target in `num_pages`, and the same
// thread allocates frames and names them on the inflate queue, or names
// frames on the deflate queue and frees them, then writes `actual`. Free
// page hinting is not driven.
//
// A LENT FRAME IS NEVER TOUCHED AGAIN until deflate: QEMU discards it,
// and a write would only make the host allocate it back. So the list of
// lent frames lives in a heap array, not in the frames.
//
// DEFLATE-ON-OOM (when the host offers it) is oom.h's reclaimer: the
// faulting context takes frames back before any process is ended, and
// the thread does NOT chase the host's target again until the host
// changes it -- Linux's rule, or pressure and the host would trade the
// same frames back and forth.
//
// THE REPORTING QUEUE'S INDEX DEPENDS ON WHAT WAS NEGOTIATED. The spec
// numbers queues densely, skipping an absent one; QEMU creates the stats
// queue whether or not it is negotiated, and the hinting queue whenever
// it OFFERS hinting (`free-page-hint=on`). Taking both whenever offered
// makes the two numberings agree: index 3, or 4 with hinting. Neither
// queue is ever driven -- a hint request during migration goes unanswered,
// which costs QEMU only the pages it would have skipped.
//
// THE STATS QUEUE IS A REQUEST CHANNEL, not a report: the buffer sits with
// the device until the host polls (`guest-stats-polling-interval`), and
// the numbers it reads are the ones written BEFORE it was handed over --
// as old as the previous poll. Linux has the same lag.
//
// It needs `-device virtio-balloon-pci,free-page-reporting=on`; without
// the property the device is declined, since there is nothing else here
// for it to do.
#include "virtio.h"
#include "virtio_balloon.h"
#include "page_report.h"
#include "driver.h" // DRIVER_DECLARE -- `lsdrv`
#include "pci_driver.h"
#include "initcall.h"
#include "kthread.h"
#include "scheduler.h"
#include "clocksource.h"
#include "pmm.h"
#include "oom.h"
#include "block_cache.h"
#include "klog.h"
#include "kfmt.h"
#include "kmutex.h"
#include "heap.h"   // krealloc() -- the lent list

DRIVER_DECLARE("virtio-balloon", "memory", "virtio free page reporting, size requests and memory stats");

#define VIRTIO_BALLOON_F_MUST_TELL_HOST  (1ull << 0)
#define VIRTIO_BALLOON_F_STATS_VQ        (1ull << 1)
#define VIRTIO_BALLOON_F_DEFLATE_ON_OOM  (1ull << 2)
#define VIRTIO_BALLOON_F_FREE_PAGE_HINT  (1ull << 3)
#define VIRTIO_BALLOON_F_REPORTING       (1ull << 5)

static struct virtio_device g_dev;
static struct virtqueue g_vq;       // reporting
static struct virtqueue g_stats_vq;
static struct virtqueue g_inflate_vq, g_deflate_vq;
static int g_present;
static int g_has_stats;             // the stats queue is set up and holds the buffer
static int g_has_resize;            // inflate and deflate queues set up

int virtio_balloon_present(void) { return g_present; }

// --- the stats queue ---------------------------------------------------------

// Spec 5.5.6.3's tags. Swap and page-fault counts have no source here and
// are left out rather than sent as 0, so QEMU reports them as absent (-1).
#define STAT_MEMFREE   4
#define STAT_MEMTOT    5
#define STAT_AVAIL     6
#define STAT_CACHES    7
#define STAT_OOM_KILL  10   // newer than QEMU's own table, which skips it
#define NSTATS         5

struct balloon_stat {
    uint16_t tag;
    uint64_t val;
} __attribute__((packed));

static struct balloon_stat g_stats[NSTATS];
static char g_kick;          // the worker parks on this address
static int g_pending;        // an interrupt came since the worker last looked
static int g_irq;            // MSI-X; 0 means the worker polls instead
static uint64_t g_stats_requests;
#define POLL_NS 1000000000ull

uint64_t virtio_balloon_stats_requests(void) {
    return __atomic_load_n(&g_stats_requests, __ATOMIC_RELAXED);
}

static void stats_fill(void) {
    uint64_t fb = pmm_frame_size();
    struct bcache_stats bc;
    bcache_stats(&bc);
    uint64_t freeb = pmm_free_frames() * fb, caches = (uint64_t)bc.pages * 4096;
    const struct balloon_stat v[NSTATS] = {
        { STAT_MEMFREE, freeb },
        { STAT_MEMTOT, host_managed_frames() * fb },   // less what was lent out of it
        { STAT_AVAIL, freeb + caches },   // the disk cache gives its pages back
        { STAT_CACHES, caches },
        { STAT_OOM_KILL, oom_kills() },
    };
    for (int i = 0; i < NSTATS; i++) g_stats[i] = v[i];
}

// Hands the buffer to the device; it stays there until the host asks.
static int stats_post(void) {
    stats_fill();
    struct virtio_sg out = { .phys = (uint64_t)(uintptr_t)g_stats, .len = sizeof g_stats };
    if (virtqueue_submit(&g_stats_vq, &out, 1, 0, 0) < 0) return 0;
    virtqueue_kick(&g_stats_vq);
    return 1;
}

// --- inflate and deflate ---------------------------------------------------------

#define CFG_NUM_PAGES 0     // le32, the device's: the size it wants lent, in 4 KiB pages
#define CFG_ACTUAL    4     // le32, ours: what is lent now
#define HIGH_PFN      (1u << 20)   // 4 GiB in 4 KiB pages: meminfo's `above 4 GiB` row
#define PFNS_MAX      256   // per message, Linux's VIRTIO_BALLOON_ARRAY_PFNS_MAX
#define BATCHES_PER_WAKE 64 // then the thread yields: 64 MiB a turn
// Room a fill leaves above the user reserve (32 MiB, page reporting's
// margin): filling to the reserve itself would re-lend, within a second,
// what an OOM kill freed, and the next fault would kill again.
#define FILL_HEADROOM 8192

static struct kmutex g_lock;        // the list and both queues; the thread and the OOM path
static uint32_t g_pfns[PFNS_MAX];   // one message, 4 KiB page numbers
static uint32_t *g_lent;            // every lent frame's page number, grown to fit
static uint64_t g_nlent, g_cap;
static uint32_t g_target_seen;      // num_pages as last acted on
static int g_chase;                 // still moving towards it; pressure clears it
static int g_oom_ok;                // deflate-on-OOM negotiated
static int g_resize_dead;           // a queue stopped answering: lent frames stay lent
static int g_short_logged;

static int tell(struct virtqueue *vq, int n) {
    struct virtio_sg out = { .phys = (uint64_t)(uintptr_t)g_pfns, .len = (uint32_t)(n * 4) };
    int head = virtqueue_submit(vq, &out, 1, 0, 0);
    if (head < 0) return 0;
    virtqueue_kick(vq);
    if (virtqueue_poll(vq, head, 0)) return 1;
    g_resize_dead = 1;
    klog_write(KLOG_ERR "virtio-balloon: the host stopped answering -- the balloon keeps its size\n");
    return 0;
}

static int grow_list(uint64_t need) {
    if (need <= g_cap) return 1;
    uint64_t cap = g_cap ? g_cap * 2 : 4096;
    while (cap < need) cap *= 2;
    uint32_t *n = krealloc(g_lent, cap * sizeof *n);
    if (!n) return 0;
    g_lent = n;
    g_cap = cap;
    return 1;
}

// Up to one message of frames into the balloon; the count moved. Takes
// only what a user allocation could, less FILL_HEADROOM, so the host
// cannot ask SaunaOS down to the floor the OOM killer relies on.
static int fill(uint64_t want) {
    uint64_t n = want < PFNS_MAX ? want : PFNS_MAX, room = pmm_user_room();
    room = room > FILL_HEADROOM ? room - FILL_HEADROOM : 0;
    if (n > room) n = room;
    if (!n || g_resize_dead) return 0;
    if (!grow_list(g_nlent + n)) {   // 7: say so, or the reserve gets the blame
        static int logged;
        if (!logged++) klog_write(KLOG_WARN "virtio-balloon: no memory to grow its list of "
                                  "lent frames -- the balloon stops growing\n");
        return 0;
    }
    int got = 0;
    for (; got < (int)n; got++) {
        uint64_t f = pmm_alloc_user_frame();
        if (!f) break;
        g_pfns[got] = (uint32_t)(f >> 12);
    }
    if (!got) return 0;
    if (!tell(&g_inflate_vq, got)) return 0;   // leaked on purpose, as page_report's lost batch
    int high = 0;
    for (int i = 0; i < got; i++) {
        g_lent[g_nlent++] = g_pfns[i];
        high += g_pfns[i] >= HIGH_PFN;
    }
    host_lent_adjust(got, high);
    return got;
}

// Up to one message of frames out, newest first: the host is told
// BEFORE they are reused (MUST_TELL_HOST's order, kept even without it).
static int leak(uint64_t want) {
    uint64_t n = want < PFNS_MAX ? want : PFNS_MAX;
    if (n > g_nlent) n = g_nlent;
    if (!n || g_resize_dead) return 0;
    for (uint64_t i = 0; i < n; i++) g_pfns[i] = g_lent[g_nlent - n + i];
    if (!tell(&g_deflate_vq, (int)n)) return 0;
    g_nlent -= n;
    int high = 0;
    for (uint64_t i = 0; i < n; i++) {
        pmm_free_frame((uint64_t)g_pfns[i] << 12);
        high += g_pfns[i] >= HIGH_PFN;
    }
    host_lent_adjust(-(int64_t)n, -high);
    return (int)n;
}

static void write_actual(void) { virtio_cfg_write32(&g_dev, CFG_ACTUAL, (uint32_t)g_nlent); }

// One turn towards the host's target. 1 when more is left to do.
static int resize_step(void) {
    uint32_t target = virtio_cfg_read32(&g_dev, CFG_NUM_PAGES);
    if (target != g_target_seen) {
        g_target_seen = target;
        g_chase = 1;
        g_short_logged = 0;
    }
    if (!__atomic_load_n(&g_chase, __ATOMIC_ACQUIRE) || g_resize_dead) return 0;
    kmutex_lock(&g_lock);
    int moved = 0;
    for (int b = 0; b < BATCHES_PER_WAKE && g_nlent != target &&
                    __atomic_load_n(&g_chase, __ATOMIC_ACQUIRE); b++) {
        int m = g_nlent < target ? fill(target - g_nlent) : leak(g_nlent - target);
        if (!m) break;
        moved += m;
    }
    if (moved) write_actual();
    uint64_t lent = g_nlent;
    kmutex_unlock(&g_lock);
    if (!__atomic_load_n(&g_chase, __ATOMIC_ACQUIRE)) return 0;   // pressure stopped it
    if (lent == target) {
        g_chase = 0;
        klog_printf("virtio-balloon: %lu MiB lent to the host, as it asked\n", lent >> 8);
        return 0;
    }
    if (!moved && !g_short_logged) {   // short of frames: try again in a while
        g_short_logged = 1;
        klog_printf(KLOG_WARN "virtio-balloon: the host asked for %u MiB, %lu MiB could be "
                    "lent without crossing the user reserve\n", target >> 8, lent >> 8);
    }
    return 1;
}

// oom.h's reclaimer: one message's worth back, from the faulting context.
static uint64_t balloon_oom_reclaim(void) {
    if (!g_oom_ok) return 0;
    kmutex_lock(&g_lock);
    int n = leak(PFNS_MAX);
    if (n) {
        write_actual();
        // Under the lock, so a fill stops at its next message rather
        // than taking back what this freed.
        __atomic_store_n(&g_chase, 0, __ATOMIC_RELEASE);
    }
    kmutex_unlock(&g_lock);
    static int logged;
    if (n && !logged) {
        logged = 1;
        klog_write("virtio-balloon: memory pressure -- taking lent memory back (deflate-on-oom)\n");
    }
    return (uint64_t)n;
}

static void balloon_irq(uint64_t *regs) {
    (void)regs;
    if (!virtio_irq_is_ours(&g_dev)) return;
    __atomic_store_n(&g_pending, 1, __ATOMIC_RELEASE);
    scheduler_wake(&g_kick, 0);   // interrupt-safe, by contract
}

static void stats_answer(void) {
    int head;
    uint32_t len;
    int back = 0;
    while (virtqueue_take(&g_stats_vq, &head, &len)) back++;
    if (!back) return;
    if (__atomic_add_fetch(&g_stats_requests, 1, __ATOMIC_RELAXED) == 1)
        klog_write("virtio-balloon: the host asked for the guest's memory stats\n");
    if (!stats_post()) {
        g_has_stats = 0;
        klog_write(KLOG_ERR "virtio-balloon: could not re-post the stats buffer -- "
                   "the host's numbers stop here\n");
    }
}

// Linux's stats_request() and update_balloon_size_func(), as one thread:
// the device's interrupt (one vector: any queue, or a config change)
// wakes it, and it answers whichever needs it. A resize in progress
// yields every BATCHES_PER_WAKE messages -- a kernel thread is never
// preempted -- and a short one retries each second.
static void balloon_worker(void *arg) {
    (void)arg;
    uint64_t wake_at = 0;
    for (;;) {
        scheduler_wait_arm(&g_kick);
        if (!__atomic_exchange_n(&g_pending, 0, __ATOMIC_ACQ_REL)) {
            uint64_t now = clocksource_now_ns();
            uint64_t until = wake_at ? wake_at : (g_irq ? 0 : now + POLL_NS);
            scheduler_block_kernel_until(&g_kick, SCHED_WAIT_EVENT, until);
        } else {
            scheduler_wait_disarm();
        }
        if (g_has_stats) stats_answer();
        wake_at = 0;
        if (g_has_resize && resize_step())
            wake_at = clocksource_now_ns() + (g_short_logged ? POLL_NS : 1000000ull);
    }
}

static void balloon_threads_start(void) {
    if (!g_has_stats && !g_has_resize) return;
    g_pending = 1;   // one look at start: a size set before boot sent no interrupt here
    int pid = kthread_start("vballoon", balloon_worker, 0);
    if (pid < 0) {
        klog_printf(KLOG_WARN "virtio-balloon: no slot for its worker (%d) -- the host's "
                    "stats keep their first values and its size requests go unmet\n", pid);
        return;
    }
    klog_printf("virtio-balloon: stats and size requests, %s%s\n",
                g_irq ? "interrupt-driven" : "polled every second (no MSI-X)",
                g_oom_ok ? "; lent memory comes back under pressure (deflate-on-oom)" : "");
}
INITCALL(balloon_threads_start, INIT_THREADS);

static int report(const struct page_report_run *runs, int n) {
    struct virtio_sg in[PAGE_REPORT_BATCH_BLOCKS];
    if (n > PAGE_REPORT_BATCH_BLOCKS) return PAGE_REPORT_REFUSED;
    for (int i = 0; i < n; i++) {
        in[i].phys = runs[i].phys;
        in[i].len = (uint32_t)runs[i].len;  // at most a batch, 64 MiB
    }
    int head = virtqueue_submit(&g_vq, 0, 0, in, n);
    if (head < 0) return PAGE_REPORT_REFUSED;
    virtqueue_kick(&g_vq);
    if (!virtqueue_poll(&g_vq, head, 0)) return PAGE_REPORT_LOST;  // poll logged it
    return PAGE_REPORT_TAKEN;
}

static const struct pci_match virtio_balloon_matches[] = {
    VIRTIO_PCI_MATCH_MODERN(VIRTIO_ID_BALLOON), PCI_MATCH_ID(VIRTIO_PCI_VENDOR, 0x1002),
};

static int virtio_balloon_probe(const struct pci_device *pci) {
    if (g_dev.pci) return pci_probe_decline(pci, "a second virtio-balloon; one is driven");
    g_dev.name = "virtio-balloon";
    if (!virtio_pci_attach(pci, VIRTIO_ID_BALLOON, &g_dev))
        return pci_probe_decline(pci, "the virtio transport did not attach");
    if (!virtio_begin(&g_dev, VIRTIO_BALLOON_F_MUST_TELL_HOST | VIRTIO_BALLOON_F_STATS_VQ |
                              VIRTIO_BALLOON_F_DEFLATE_ON_OOM | VIRTIO_BALLOON_F_FREE_PAGE_HINT |
                              VIRTIO_BALLOON_F_REPORTING))
        return pci_probe_decline(pci, "feature negotiation failed");
    if (!virtio_has_feature(&g_dev, VIRTIO_BALLOON_F_REPORTING)) {
        virtio_fail(&g_dev);
        return pci_probe_decline(pci, "the host offers no free page reporting "
                                      "(QEMU: free-page-reporting=on)");
    }
    int stats = virtio_has_feature(&g_dev, VIRTIO_BALLOON_F_STATS_VQ);
    uint16_t q = 2 + (stats ? 1 : 0) +
                 (virtio_has_feature(&g_dev, VIRTIO_BALLOON_F_FREE_PAGE_HINT) ? 1 : 0);
    g_irq = virtio_msix_enable(&g_dev, balloon_irq);   // before the first queue
    if (!virtqueue_setup(&g_dev, q, &g_vq)) {
        virtio_msix_disable(&g_dev);
        g_irq = 0;
        virtio_fail(&g_dev);
        return pci_probe_decline(pci, "could not set up its reporting queue");
    }
    // Losing the stats queue costs only the host's numbers, so reporting
    // goes ahead without it.
    if (stats && !virtqueue_setup(&g_dev, 2, &g_stats_vq)) {
        klog_write(KLOG_WARN "virtio-balloon: could not set up its stats queue\n");
        stats = 0;
    }
    // A lent frame is named in 4 KiB pages; another frame size would need
    // several names per frame.
    int resize = pmm_frame_size() == 4096 && virtqueue_setup(&g_dev, 0, &g_inflate_vq) &&
                 virtqueue_setup(&g_dev, 1, &g_deflate_vq);
    if (!resize) klog_write(KLOG_WARN "virtio-balloon: no inflate/deflate -- the host's size "
                            "requests go unmet\n");
    virtio_driver_ok(&g_dev);
    g_present = 1;
    page_report_register("virtio-balloon", report, g_vq.size);
    g_has_stats = stats && stats_post();
    g_has_resize = resize;
    g_oom_ok = resize && virtio_has_feature(&g_dev, VIRTIO_BALLOON_F_DEFLATE_ON_OOM);
    host_lent_set_in_total(g_oom_ok);
    if (g_oom_ok) oom_reclaimer_register("virtio-balloon", balloon_oom_reclaim);
    return 0;
}
PCI_DRIVER("virtio-balloon", virtio_balloon_matches, virtio_balloon_probe);
