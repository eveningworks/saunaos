// The race detector's positive control: a race committed on purpose, which
// it must report. Needs `make KCSAN=1` and skips without it; race_hunt.py
// (tools/tests/manual/) exits 2 when this pair is not among its findings.
#include "ktest.h"
#include "kcsan.h"

#ifdef SAUNAOS_KCSAN
#include "clocksource.h"
#include "kthread.h"
#include "scheduler.h"
#include "timer.h"

static unsigned g_raced;
static volatile int g_stop, g_stopped;

// It SLEEPS between its writes: a kernel thread runs with interrupts off, and
// one that never sleeps is the machine's last (kthread.h).
static void other_writer(void *arg) {
    while (!g_stop) {
        g_raced += 2;
        scheduler_block_kernel_until(arg, SCHED_WAIT_EVENT, clocksource_now_ns() + 200000);
    }
    g_stopped = 1;
}
#endif

KTEST("kcsan", "two contexts adding to one word with nothing held are reported") {
#ifndef SAUNAOS_KCSAN
    KTEST_SKIP("needs make KCSAN=1");
#else
    g_stop = g_stopped = 0;
    kcsan_count_reports_on(&g_raced);
    KTEST_ASSERT(kthread_start("kcsan-control", other_writer, (void *)&g_stop) > 0);
    uint64_t start = coarse_ticks();
    while (!kcsan_counted() && coarse_ticks() - start < KTEST_HANG_TICKS) g_raced++;
    unsigned seen = kcsan_counted();
    g_stop = 1;
    while (!g_stopped && coarse_ticks() - start < 2 * KTEST_HANG_TICKS) { }
    kcsan_count_reports_on(0);
    KTEST_ASSERT(seen > 0);
    KTEST_ASSERT(g_stopped);
#endif
}
