// The WM's slow-frame watchdog: times one wm_run() iteration, splits it
// by phase, logs any frame that took longer than a threshold, and keeps
// a distribution of frame work and of how late the wait returned.
//
// WHY THIS EXISTS
// ---------------
// "The desktop freezes for a few seconds" is a report nothing here could
// answer. The GUI test tools measure the WM from OUTSIDE, over the
// serial console -- and a WM that is busy cannot answer a `gui` command,
// so from the host side a guest that is genuinely working and a guest
// the HOST has descheduled look identical: both are silence on a wire.
//
// The one measurement that separates them has to be taken inside the
// loop. Frame WORK times only what happens after the wait, so:
//
//   a slow frame IS logged  -> the WM really did that much work, and the
//                              worst phase names which part
//   nothing is logged, yet
//   the user saw a freeze   -> the loop was not running at all, i.e. the
//                              stall is below us (host scheduling, the
//                              display backend, an emulator's fsync)
//
// A negative result is therefore just as informative as a positive one,
// which is the property worth preserving if this is ever changed.
//
// WAKE OVERSHOOT IS THE OTHER HALF, AND FRAME WORK CANNOT SEE IT. When
// another process holds the CPU -- every syscall here runs with
// interrupts off, so a disk write stops the machine until it completes
// -- the WM does no work at all and every frame it eventually runs looks
// fast. What moves is the gap between the wait it ASKED for and the one
// it got. That is cyclictest's measurement, and it is why the park is
// bracketed rather than merely excluded.
//
// RESOLUTION: sys_monotonic_ns(), because the TSC clocksource resolves
// to nanoseconds (clocksource.h: rating 300 against the PIT's 110) and a
// desktop frame is invisible to sys_ticks()'s 10 ms. It costs no extra
// syscalls -- sys_ticks() was one too.
//
// THE TRAP: wmwd_phase() names the phase that is ABOUT TO START, so the
// interval it measures belongs to the PREVIOUS one. Attributing it
// forward instead silently blames each slow phase on its neighbour.
//
// A SLOW FRAME SAYS WHETHER IT WAITED. The kernel's delay totals for
// this thread are read at the top and the end of the work, so a slow
// frame that was parked on the disk or a mount lock, or runnable while
// something else had the CPU, says so -- the measurement deciding which
// reads leave this loop. Two SYS_PROC_INFO calls a frame.
#include "wm_internal.h"
#include "kapi.h" // wm_logf
#include "rt/sys.h"
#include "base/usetting.h"   // usetting_kernel_prefetch()
#include "base/uconf.h"   // uconf_trust_cache()
#include "base/usetting_decl.h"   // usetting_decl_warm()
#include "base/uworker.h" // mlockall on the worker
#include "media/icon_cache.h" // icon_cache_defer()
#include <sys/mman.h>     // mlockall
#include <stdlib.h>
#include "wm_log.h"
#include "wm_login.h"     // wm_login_prepare()

// 150 ms: comfortably above any ordinary frame (a full 1280x720 repaint
// measures well under a millisecond) and far below the multi-second
// stall this was written to catch, so an ordinary desktop logs nothing.
#define WMWD_DEFAULT_MS 150

static uint32_t g_threshold_ms = WMWD_DEFAULT_MS;

static uint64_t g_frame_start;   // ns at the top of this frame
static int g_iowatch;            // the io watch is on (wm_iowatch_start())
static uint64_t g_phase_start;   // ns the current phase began at
static const char *g_phase;      // what is running now
static const char *g_worst;      // the slowest phase seen this frame
static uint64_t g_worst_ns;

static uint64_t g_park_start;    // ns the wait began, 0 when not parked
static uint32_t g_park_asked_ms;

// Counters, so `gui watchdog` can say whether it has ever fired rather
// than leaving "no output" ambiguous between "nothing slow happened" and
// "this is switched off".
static uint32_t g_slow_frames;
static uint32_t g_peak_ms;

static struct wmwd_dist g_work, g_wake;

static struct wmwd_waits g_frame0;   // this thread's totals at the top of the frame
static struct wmwd_waits g_waits, g_peak_waits;

// This thread's delay totals, in microseconds; zeros where the call fails.
static struct wmwd_waits waits_now(void) {
    struct proc_info pi;
    struct wmwd_waits w = {0, 0, 0, 0};
    if (sys_proc_info(PROC_INFO_SELF, &pi) == 0) {
        w.disk_us = pi.delay_disk_ns / 1000;
        w.lock_us = pi.delay_lock_ns / 1000;
        w.runq_us = pi.delay_runq_ns / 1000;
        w.fs_calls = pi.iowatch_hits;
    }
    return w;
}

void wmwd_dist_add(struct wmwd_dist *d, uint64_t us) {
    d->n++;
    d->sum_us += us;
    if (us > d->max_us) d->max_us = us;
    int b = us ? 63 - __builtin_clzll(us) : 0;
    if (b >= WMWD_BUCKETS) b = WMWD_BUCKETS - 1;
    d->bucket[b]++;
}

void wmwd_set_threshold_ms(uint32_t ms) { g_threshold_ms = ms; }
uint32_t wmwd_threshold_ms(void) { return g_threshold_ms; }
uint32_t wmwd_slow_frames(void) { return g_slow_frames; }
uint32_t wmwd_peak_ms(void) { return g_peak_ms; }
const struct wmwd_dist *wmwd_work(void) { return &g_work; }
const struct wmwd_dist *wmwd_wake(void) { return &g_wake; }
const struct wmwd_waits *wmwd_waits_total(void) { return &g_waits; }
const struct wmwd_waits *wmwd_waits_peak(void) { return &g_peak_waits; }

void wmwd_reset(void) {
    struct wmwd_dist zero = {0};
    struct wmwd_waits none = {0, 0, 0, 0};
    g_work = g_wake = zero;
    g_waits = g_peak_waits = none;
    g_slow_frames = 0;
    g_peak_ms = 0;
}

// WHAT THE FRAME WOULD OTHERWISE READ THE FIRST TIME, read on the worker:
// every page of every library (a code path first run would wait on the
// disk for its text), and every setting's declaration and config file (a
// setting first asked for would be a read: the cache is trusted, not
// filled, on this thread). Taken at a frame's end, so `gui sync` never
// waits on a job left DONE.
static void lock_run(struct uworker_job *j) {
    (void)j;
    uint64_t t0 = sys_monotonic_ns();
    // MCL_CURRENT ONLY: a font face mapped later (ugfx_glyph.c's map_face(),
    // on the frame, tens of MB for CJK) would be read whole inside that
    // frame under MCL_FUTURE.
    if (mlockall(MCL_CURRENT) != 0) wm_logf("wm: mlockall failed -- the frame may page from disk\n");
    uint64_t t1 = sys_monotonic_ns();
    int k = usetting_kernel_prefetch();   // the kernel's settings, asked once here
    int c = usetting_decl_warm();
    c += uconf_warm("/etc", ".conf");
    c += uconf_warm_home(".conf");
    // ...and the files the desktop reads that may not exist: a missing one
    // is cached as missing, which a listing cannot do.
    static const char *const OWN[] = { "windows.conf", "start-menu.conf", "notify.conf",
                                       "desktop.conf", "shortcuts.conf" };
    for (unsigned i = 0; i < sizeof OWN / sizeof OWN[0]; i++) {
        struct etc_config_buf buf = { 0 };
        uconf_load(OWN[i], &buf);
        etc_config_buf_free(&buf);
    }
    uint64_t t2 = sys_monotonic_ns();
    wm_logf("wm: frame prep: libraries read in %u ms; %d kernel settings and %d config files in %u ms\n",
            (unsigned)((t1 - t0) / 1000000), k, c, (unsigned)((t2 - t1) / 1000000));
}
static struct uworker_job g_lock_job = { lock_run, 0, 0 };

// THE SIZED BOLD FACES (ugfx_font_hero() and its siblings), rasterized on
// the worker -- frame prep too: each is a whole face read from its .ttf,
// which the lock screen's clock did inside its first frame. From start-up
// and again after a font change; one build in flight at a time.
struct fonts_job { int line; struct ugfx_sized_fonts *set; };
static int g_fonts_busy, g_fonts_again;

static void fonts_run(void *ctx) {
    struct fonts_job *j = ctx;
    j->set = ugfx_font_sized_build(j->line);
}

static void fonts_done(void *ctx) {
    struct fonts_job *j = ctx;
    ugfx_font_sized_install(j->set);
    free(j);
    g_fonts_busy = 0;
    if (g_fonts_again) {
        g_fonts_again = 0;
        wm_fonts_prepare();
    }
}

void wm_fonts_prepare(void) {
    if (g_fonts_busy) { g_fonts_again = 1; return; }
    struct fonts_job *j = calloc(1, sizeof *j);
    if (!j) return;
    j->line = ugfx_font_sized_line();
    if (!uworker_call(fonts_run, fonts_done, j)) { free(j); return; }
    g_fonts_busy = 1;
}

void wm_iowatch_start(void) {
    uworker_submit(&g_lock_job);
    wm_login_prepare();
    // From here the frame reads config from the cache alone; the worker's
    // refresh keeps it fresh (wm_watch.c, base/uconf.h).
    uconf_trust_cache(1);
    icon_cache_defer(1);   // ...and a new icon decodes on the worker (wm_icons_poll())
    g_iowatch = sys_prctl(PR_SET_IOWATCH, PR_IOWATCH_ON) == 0;
}
int wm_iowatch_on(void) { return g_iowatch; }

void wmwd_park_begin(uint32_t asked_ms) {
    g_park_asked_ms = asked_ms;
    g_park_start = sys_monotonic_ns();
}

void wmwd_frame_begin(void) {
    uint64_t now = sys_monotonic_ns();
    if (g_park_start) {
        // A wait cut short by an event overshoots by nothing, which is
        // the healthy case and must not read as negative.
        uint64_t slept_us = (now - g_park_start) / 1000;
        uint64_t asked_us = (uint64_t)g_park_asked_ms * 1000;
        wmwd_dist_add(&g_wake, slept_us > asked_us ? slept_us - asked_us : 0);
        g_park_start = 0;
    }
    g_frame0 = waits_now();
    g_frame_start = g_phase_start = sys_monotonic_ns();   // after the read: it is not frame work
    g_phase = "start";
    g_worst = "start";
    g_worst_ns = 0;
}

// `gui frameio trace on`: which PHASE made each filesystem call -- the io
// watch's dmesg line names the call, this names the part of the frame.
// A SYS_PROC_INFO per phase, so off unless asked.
static int g_trace;
static uint32_t g_trace_hits;
int wmwd_trace(int on) {
    g_trace = on && g_iowatch;
    struct proc_info pi;   // the baseline: what came before is no phase's
    if (sys_proc_info(PROC_INFO_SELF, &pi) == 0) g_trace_hits = pi.iowatch_hits;
    // ...and the kernel names every call, not only the first few.
    if (g_iowatch) sys_prctl(PR_SET_IOWATCH, g_trace ? PR_IOWATCH_EVERY : PR_IOWATCH_ON);
    return g_trace;
}
static void trace_phase(const char *phase) {
    struct proc_info pi;
    if (sys_proc_info(PROC_INFO_SELF, &pi) != 0) return;
    if (pi.iowatch_hits != g_trace_hits)
        wm_logf("wm: frameio: %u filesystem call(s) in phase '%s'\n",
                pi.iowatch_hits - g_trace_hits, phase);
    g_trace_hits = pi.iowatch_hits;
}

void wmwd_phase(const char *name) {
    if (g_trace) trace_phase(g_phase);   // the phase that just ended
    uint64_t now = sys_monotonic_ns();
    uint64_t d = now - g_phase_start;
    // >= rather than >, so a frame whose phases all measure 0 still
    // names one rather than reporting "start" for everything.
    if (d >= g_worst_ns) { g_worst_ns = d; g_worst = g_phase; }
    g_phase_start = now;
    g_phase = name;
}

void wmwd_frame_end(void) {
    uworker_take(&g_lock_job);
    wmwd_phase("end");             // closes the last phase, same rule as above
    uint64_t us = (sys_monotonic_ns() - g_frame_start) / 1000;
    wmwd_dist_add(&g_work, us);

    struct wmwd_waits end = waits_now(), w = {
        end.disk_us - g_frame0.disk_us, end.lock_us - g_frame0.lock_us,
        end.runq_us - g_frame0.runq_us, end.fs_calls - g_frame0.fs_calls };
    g_waits.disk_us += w.disk_us;
    g_waits.lock_us += w.lock_us;
    g_waits.runq_us += w.runq_us;
    g_waits.fs_calls += w.fs_calls;

    uint32_t ms = (uint32_t)(us / 1000);
    if (ms > g_peak_ms) { g_peak_ms = ms; g_peak_waits = w; }
    if (!g_threshold_ms || ms < g_threshold_ms) return;   // 0 silences the log
    g_slow_frames++;
    // Not rate-limited on purpose: during a real stall every frame is
    // evidence, and the threshold is what keeps a healthy desktop silent.
    wm_logf("wm: SLOW FRAME %u ms -- worst phase '%s' %u ms; waited: disk %u ms, "
            "lock %u ms, for the CPU %u ms; filesystem calls %u\n",
            ms, g_worst, (uint32_t)(g_worst_ns / 1000000), (uint32_t)(w.disk_us / 1000),
            (uint32_t)(w.lock_us / 1000), (uint32_t)(w.runq_us / 1000), (uint32_t)w.fs_calls);
}
