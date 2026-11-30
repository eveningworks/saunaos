// virtio-balloon: free memory back to the host, by free page reporting,
// and the guest's own memory numbers for the host to read.
//
// Of the device's four jobs this does two. The reporting queue
// (VIRTIO_BALLOON_F_REPORTING, spec 5.5.6.7) takes device-WRITABLE
// buffers naming free guest memory; QEMU discards each with
// madvise(DONTNEED) and hands the buffer back, and the guest frees the
// frames again -- page_report.c decides which and when. The stats queue
// (spec 5.5.6.3) holds ONE buffer of tag/value pairs the device keeps
// until it wants fresh numbers; handing it back is the request, and the
// [vballoon] thread refills and re-adds it. Classic inflate/deflate (the
// host asking for a size through `num_pages`) and free page hinting are
// not driven: a host `balloon` command is simply never met.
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

DRIVER_DECLARE("virtio-balloon", "memory", "virtio free page reporting and memory stats");

#define VIRTIO_BALLOON_F_STATS_VQ        (1ull << 1)
#define VIRTIO_BALLOON_F_FREE_PAGE_HINT  (1ull << 3)
#define VIRTIO_BALLOON_F_REPORTING       (1ull << 5)

static struct virtio_device g_dev;
static struct virtqueue g_vq;       // reporting
static struct virtqueue g_stats_vq;
static int g_present;
static int g_has_stats;             // the stats queue is set up and holds the buffer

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
        { STAT_MEMTOT, pmm_total_frames() * fb },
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

static void balloon_irq(uint64_t *regs) {
    (void)regs;
    if (!virtio_irq_is_ours(&g_dev)) return;
    __atomic_store_n(&g_pending, 1, __ATOMIC_RELEASE);
    scheduler_wake(&g_kick, 0);   // interrupt-safe, by contract
}

// Linux's stats_request() -> update_balloon_stats_func(), as one thread:
// an interrupt for ANY of the device's queues wakes it (one vector), and
// it re-posts only when the stats buffer is what came back.
static void balloon_worker(void *arg) {
    (void)arg;
    for (;;) {
        scheduler_wait_arm(&g_kick);
        if (!__atomic_exchange_n(&g_pending, 0, __ATOMIC_ACQ_REL)) {
            scheduler_block_kernel_until(&g_kick, SCHED_WAIT_EVENT,
                                         g_irq ? 0 : clocksource_now_ns() + POLL_NS);
        } else {
            scheduler_wait_disarm();
        }
        int head;
        uint32_t len;
        int back = 0;
        while (virtqueue_take(&g_stats_vq, &head, &len)) back++;
        if (!back) continue;
        if (__atomic_add_fetch(&g_stats_requests, 1, __ATOMIC_RELAXED) == 1)
            klog_write("virtio-balloon: the host asked for the guest's memory stats\n");
        if (!stats_post()) {
            klog_write(KLOG_ERR "virtio-balloon: could not re-post the stats buffer -- "
                       "the host's numbers stop here\n");
            return;
        }
    }
}

static void balloon_threads_start(void) {
    if (!g_has_stats) return;
    int pid = kthread_start("vballoon", balloon_worker, 0);
    if (pid < 0) {
        klog_printf(KLOG_WARN "virtio-balloon: no slot for its worker (%d) -- "
                    "the host's stats keep their first values\n", pid);
        return;
    }
    klog_printf("virtio-balloon: memory stats for the host, %s\n",
                g_irq ? "interrupt-driven" : "polled every second (no MSI-X)");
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
    if (!virtio_begin(&g_dev, VIRTIO_BALLOON_F_STATS_VQ | VIRTIO_BALLOON_F_FREE_PAGE_HINT |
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
    virtio_driver_ok(&g_dev);
    g_present = 1;
    page_report_register("virtio-balloon", report, g_vq.size);
    g_has_stats = stats && stats_post();
    return 0;
}
PCI_DRIVER("virtio-balloon", virtio_balloon_matches, virtio_balloon_probe);
