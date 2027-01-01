// Log levels: the in-band marker, what reaches the ring, and what the
// console threshold lets past.
//
// These write into the LIVE ring, so nothing here asserts an absolute
// offset -- only the relationship between what was written and what
// comes back from the offset recorded just before it. Anything else is
// true until the next driver logs a line.
#include "ktest.h"
#include "klog.h"
#include "klog_turn.h"
#include "clocksource.h"
#include "kfmt.h"
#include "string.h"
#include "scheduler.h"
#include "smp.h"
#include "spinlock.h"
#include "barrier.h"

// The ring from `from` to the end, as a NUL-terminated string.
static uint32_t slice(uint64_t from, char *out, uint32_t cap) {
    uint64_t first = 0;
    uint32_t n = 0;
    while (n + 1 < cap) {
        uint32_t got = klog_read(from + n, out + n, cap - 1 - n, &first);
        if (!got) break;
        n += got;
    }
    out[n] = 0;
    return n;
}

void klog_test_on_read(void (*fn)(void));

static void log_during_a_read(void) {
    klog_test_on_read(0);
    for (int i = 0; i < 12; i++) klog_printf("klog-ktest: written during a read, line %d\n", i);
}

KTEST("klog", "a read the ring moved under is read again, not handed over torn") {
    uint64_t total = klog_total_bytes(), from = total - klog_retained_bytes();
    if (!from) KTEST_SKIP("the ring has not wrapped yet, so nothing is overwritten");
    static char got[256], again[256];
    uint64_t first = 0, first2 = 0;
    scheduler_preempt_disable();
    klog_test_on_read(log_during_a_read);          // overwrites the oldest bytes, half-way
    uint32_t n = klog_read(klog_total_bytes() - klog_retained_bytes(), got, sizeof got, &first);
    klog_test_on_read(0);
    uint32_t n2 = klog_read(first, again, sizeof again, &first2);
    scheduler_preempt_enable();
    // Nothing was written since, so the same offsets hold the same bytes --
    // and a torn read's first ones are gone.
    KTEST_ASSERT_EQ((int)n, (int)sizeof got);
    KTEST_ASSERT_EQ((int)n2, (int)n);
    KTEST_ASSERT(first2 == first);
    KTEST_ASSERT(k_memcmp(got, again, n) == 0);
}

KTEST("klog", "a level marker sets the line's level and never reaches the ring") {
    char buf[256];
    scheduler_preempt_disable();
    uint64_t before = klog_total_bytes();
    klog_write(KLOG_ERR "klog-ktest: a failure\n");
    uint32_t n = slice(before, buf, sizeof buf);
    scheduler_preempt_enable();

    KTEST_ASSERT(n > 0);
    // THE MARKER IS THE ONE BYTE THAT MUST NOT SURVIVE: a raw \001 in
    // the ring corrupts the only copy of the evidence.
    KTEST_ASSERT(k_strchr(buf, '\001') == 0);
    KTEST_ASSERT(k_strstr(buf, "klog-ktest: a failure") != 0);
    // It comes back as text in the stamp instead.
    KTEST_ASSERT(k_strstr(buf, "<3> klog-ktest") != 0);
}

KTEST("klog", "an unmarked line is info, and says so") {
    char buf[256];
    scheduler_preempt_disable();
    uint64_t before = klog_total_bytes();
    klog_write("klog-ktest: ordinary\n");
    slice(before, buf, sizeof buf);
    scheduler_preempt_enable();

    KTEST_ASSERT(k_strstr(buf, "<6> klog-ktest: ordinary") != 0);
}

KTEST("klog", "a program's <3> is its line's level, and only a level it may set") {
    static const char ERR[] = "<3>klog-ktest: from ring 3\nklog-ktest: the next\n", CRIT[] = "<0>klog-ktest: no\n";
    char buf[512];
    scheduler_preempt_disable();
    uint64_t before = klog_total_bytes();
    klog_write_n(ERR, sizeof ERR - 1);
    klog_write_n(CRIT, sizeof CRIT - 1);
    slice(before, buf, sizeof buf);
    scheduler_preempt_enable();

    KTEST_ASSERT(k_strstr(buf, "<3> klog-ktest: from ring 3") != 0);
    KTEST_ASSERT(k_strstr(buf, "<6> klog-ktest: the next") != 0);      // one line's
    KTEST_ASSERT(k_strstr(buf, "<6> <0>klog-ktest: no") != 0);         // the kernel's own, kept as text
}

KTEST("klog", "a marker on a later fragment is stripped, not stored") {
    char buf[256];
    scheduler_preempt_disable();
    uint64_t before = klog_total_bytes();
    klog_write("klog-ktest: opened");
    klog_write(KLOG_ERR " and continued\n");   // wrong place for a level
    slice(before, buf, sizeof buf);
    scheduler_preempt_enable();

    KTEST_ASSERT(k_strchr(buf, '\001') == 0);
    KTEST_ASSERT(k_strstr(buf, "klog-ktest: opened and continued") != 0);
    // The level belongs to the line, which was already info by the time
    // the second fragment arrived.
    KTEST_ASSERT(k_strstr(buf, "<6> klog-ktest: opened") != 0);
}

KTEST("klog", "the level lasts one line") {
    char buf[256];
    scheduler_preempt_disable();
    uint64_t before = klog_total_bytes();
    klog_write(KLOG_WARN "klog-ktest: warned\n");
    klog_write("klog-ktest: after\n");
    slice(before, buf, sizeof buf);
    scheduler_preempt_enable();

    KTEST_ASSERT(k_strstr(buf, "<4> klog-ktest: warned") != 0);
    KTEST_ASSERT(k_strstr(buf, "<6> klog-ktest: after") != 0);
}

KTEST("klog", "the ring keeps what the console threshold drops") {
    char buf[256];
    int saved = klog_console_level();
    scheduler_preempt_disable();
    klog_set_console_level(KLOG_LEVEL_ERR);   // debug is well below this
    uint64_t before = klog_total_bytes();
    klog_write(KLOG_DEBUG "klog-ktest: chatter\n");
    slice(before, buf, sizeof buf);
    klog_set_console_level(saved);
    scheduler_preempt_enable();

    // THE THRESHOLD IS THE CONSOLE'S, NOT THE LOG'S. A level that
    // dropped bytes from the ring would be discarding the evidence a
    // fault needs, which is the opposite of why the ring exists.
    KTEST_ASSERT(k_strstr(buf, "<7> klog-ktest: chatter") != 0);
}

KTEST("klog", "a level outside the scale is clamped, not stored") {
    int saved = klog_console_level();
    klog_set_console_level(99);
    KTEST_ASSERT_EQ(klog_console_level(), KLOG_LEVEL_DEBUG);
    klog_set_console_level(-4);
    KTEST_ASSERT_EQ(klog_console_level(), KLOG_LEVEL_CRIT);
    klog_set_console_level(saved);
}

KTEST("klog", "loglevel= is read off a command line, and nothing else is") {
    int saved = klog_console_level();
    klog_apply_cmdline("nokaslr loglevel=4 novirtio");
    KTEST_ASSERT_EQ(klog_console_level(), KLOG_LEVEL_WARN);
    klog_apply_cmdline("nokaslr novirtio");         // no flag: unchanged
    KTEST_ASSERT_EQ(klog_console_level(), KLOG_LEVEL_WARN);
    klog_apply_cmdline("loglevel=x");               // not a digit: unchanged
    KTEST_ASSERT_EQ(klog_console_level(), KLOG_LEVEL_WARN);
    klog_set_console_level(saved);
}

// Two cores writing at once: every line comes out whole. At debug level, so none of it goes to the serial port.
#define RACE_LINES 400
static int g_race_go;

static void race_write(const char *line) {
    for (int i = 0; i < RACE_LINES; i++) klog_write(line);
}

static void race_other(void *arg) {
    (void)arg;
    __atomic_store_n(&g_race_go, 1, __ATOMIC_RELEASE);
    race_write("\0017klog-race: bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb.\n");
}

KTEST("klog", "a line is whole though another core writes at the same time") {
    if (smp_cpu_count() < 2) KTEST_SKIP("one core");
    static char text[RACE_LINES * 2 * 80];       // [secs.hh] <7> and 53 bytes a line
    int level = klog_console_level();
    klog_set_console_level(KLOG_LEVEL_INFO);
    uint64_t before = klog_total_bytes();
    g_race_go = 0;
    int other = spin_cpu_index_raw() == 1 ? 0 : 1;
    int sent = smp_call(other, race_other, 0, 0);
    for (int i = 0; sent && i < 100000000 && !__atomic_load_n(&g_race_go, __ATOMIC_ACQUIRE); i++) cpu_relax();
    race_write("\0017klog-race: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.\n");
    int done = smp_call_wait(other, 5000);
    klog_set_console_level(level);
    KTEST_ASSERT(sent && done);
    slice(before, text, sizeof text);
    int whole = 0, torn = 0;
    for (char *p = text; *p;) {
        char *nl = k_strchr(p, '\n');
        if (!nl) break;
        *nl = 0;
        const char *r = k_strstr(p, "klog-race: ");
        if (r) {
            char c = r[11];
            int n = 0;
            while (r[11 + n] == c) n++;
            if ((c == 'a' || c == 'b') && n == 40 && r[51] == '.' && !r[52]) whole++;
            else torn++;
        }
        p = nl + 1;
    }
    KTEST_ASSERT_EQ(torn, 0);
    KTEST_ASSERT_EQ(whole, 2 * RACE_LINES);
}

static int64_t g_stuck;
static void turn_keep(void *arg) { (void)arg; g_stuck = klog_turn_take(); }
static void turn_back(void *arg) { (void)arg; klog_turn_give(g_stuck); }

KTEST("klog", "a core stopped as it writes keeps nobody else out") {
    if (smp_cpu_count() < 2) KTEST_SKIP("one core");
    char buf[512];
    scheduler_preempt_disable();                 // the same core throughout
    int other = spin_cpu_index_raw() == 1 ? 0 : 1;
    uint64_t before = klog_total_bytes();
    int sent = smp_call(other, turn_keep, 0, 1);
    uint64_t t0 = clocksource_now_ns();
    klog_write("klog-ktest: past a stuck writer\n");
    uint64_t waited = clocksource_now_ns() - t0;
    t0 = clocksource_now_ns();
    klog_write("klog-ktest: and at once\n");
    uint64_t next = clocksource_now_ns() - t0;
    int back = smp_call(other, turn_back, 0, 1);  // late: the turn is no longer its to give
    klog_write("klog-ktest: still in turn\n");
    int64_t mine = klog_turn_take();
    klog_turn_give(mine);
    scheduler_preempt_enable();
    slice(before, buf, sizeof buf);
    KTEST_ASSERT(sent && back && g_stuck >= 0);
    KTEST_ASSERT(k_strstr(buf, "klog-ktest: past a stuck writer\n") != 0);
    KTEST_ASSERT(k_strstr(buf, "klog-ktest: and at once\n") != 0);
    KTEST_ASSERT(k_strstr(buf, "klog-ktest: still in turn\n") != 0);
    KTEST_ASSERT(waited > next);                 // the wait was the stuck turn's, and once
    KTEST_ASSERT(mine >= 0);
}
