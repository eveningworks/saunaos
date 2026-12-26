// Task Manager, as a RING-3 PROCESS: a navigation rail of three pages --
// Processes, Performance, Services -- which is Windows 11's Task Manager
// shape (22H2 moved it from tabs to a rail) with KDE System Monitor's
// tree and details pane on the Processes page.
//
// ONE BAR (2026-12-26): the menus fold behind its ≡, it starts with the
// page's name -- the rail is icons only, uui_sidebar's -- and each page
// brings its own items (struct tm_page).
//
// THIS FILE IS THE SHELL: the rail, the window, and the PROCESS MODEL
// every page reads (tm_internal.h). The pages are userland/apps/system/taskmgr/,
// one file each, and share nothing with each other but what is declared
// there -- the File Manager's and System Settings' arrangement.
//
// A process is listed ONCE, its threads folded in (tgid != pid), which
// is the unit both Windows and KDE list. It is grouped the way Windows
// groups it: an APP is a program with a desktop entry, or anything
// started from one (a Terminal's shell) or from the desktop; SYSTEM is
// init and what the kernel spawned (ppid 0); everything else is a
// BACKGROUND process. Windows decides "app" by a visible window, which
// no ABI here reports (QUERY_WINDOWS was retired); a desktop entry is
// what the Start menu and taskbar already use to name a program.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "rt/sys.h"
#include "base/ulog.h"
#include "ui/ugfx.h"
#include "ui/uapp.h"
#include "ui/utheme.h"
#include "ui/uui_widget.h"
#include "ui/uui_layout.h"
#include "ui/uui_sidebar.h"
#include "ui/uui_menubar.h"
#include "ui/uui_toolbar.h"
#include "ui/uui_statusbar.h"
#include "ui/uui_label.h"
#include "ui/uui_focus.h"
#include "ui/uui_anim.h"      // uui_anim_ms(): desktop.animations
#include "ui/uui_builder.h"   // the menu bar, from taskmgr.ui
#include "keyboard.h"
#include "base/uconf.h"
#include "base/uopen.h"
#include "base/uappentry.h"
#include "base/usaver.h"      // SCREENSAVER_DIR
#include "ui/ulivewall.h"     // LIVEWALL_DIR
#include "base/human.h"
#include "base/ugrow.h"
#include "etc_config.h"
#include "kpath.h"
#include "query_abi.h"
#include "apps/system/taskmgr/tm_internal.h"

// --- the process model -------------------------------------------------

struct tm_proc *g_proc;
static int g_proc_cap;
int g_nproc;
int g_desktop_pid;
unsigned g_cpu_pm;
unsigned long long g_mem_used, g_mem_total;
struct umem_comp g_mem_comp;
int g_threads;
struct uprocio g_io;
struct uprocio_rate g_kernel_io;
struct tm_core *g_core;
int g_ncore;
int g_ncore_sched = 1;
static int g_core_cap;

// Last tick's CPU totals, BY PID: rows move as processes come and go, so
// indexing by row would charge one process's time to whichever landed
// in its slot -- nonsense exactly when the table is busiest.
static struct prev { int pid; unsigned long long cpu; } *g_prev;
static int g_prev_cap;
static int g_nprev;
static unsigned long long g_prev_ns;
static unsigned long long g_load_proc, g_load_kernel;

static struct proc_info *g_info;
static int g_info_cap;
static int g_grow_failed;   // logged once per failure, not every tick

int tm_proc_row(int pid) {
    for (int i = 0; i < g_nproc; i++)
        if (g_proc[i].pid == pid) return i;
    return -1;
}

const char *tm_status_text(const struct tm_proc *p) {
    switch (p->state) {
    case PROC_STATE_RUNNING:
    case PROC_STATE_READY:   return "Running";
    case PROC_STATE_STOPPED: return "Stopped";
    case PROC_STATE_ZOMBIE:  return "Exited";
    case PROC_STATE_BLOCKED: break;
    default:                 return "-";
    }
    // Plain words for WHY it waits -- Linux's WCHAN, which Task Manager
    // on Windows cannot show at all.
    switch (p->wait) {
    case PROC_WAIT_EVENT:  return "Waiting for input";
    case PROC_WAIT_PIPE:   return "Reading a pipe";
    case PROC_WAIT_CHILD:  return "Waiting for a child";
    case PROC_WAIT_TIMER:  return "Sleeping";
    case PROC_WAIT_KEY:    return "Waiting for a key";
    case PROC_WAIT_TTY:    return "Writing a terminal";
    case PROC_WAIT_THREAD: return "Joining a thread";
    case PROC_WAIT_NET:    return "Waiting for network";
    case PROC_WAIT_FUTEX:  return "Waiting";
    case PROC_WAIT_SIGNAL: return "Waiting for a signal";
    case PROC_WAIT_LOCK:   return "Waiting for a lock";
    case PROC_WAIT_DISK:   return "Waiting for the disk";
    default:               return "Waiting";
    }
}

// --- desktop entries -----------------------------------------------------

// Every desktop entry, GROWN ON DEMAND (base/ugrow.h): it held 48.
struct tm_app *g_apps;
int g_napps;
static int g_apps_cap;

// Read ONCE at start: a program installed while Task Manager is open is
// shown under its process name until the next start, which is the
// cheaper wrong answer than a directory walk every tick.
static int add_app(const struct uappentry *e, void *ctx) {
    (void)ctx;
    if (!UGROW(g_apps, g_apps_cap, g_napps + 1)) {
        ulogf("taskmgr: out of memory at %d desktop entries\n", g_napps);
        return 1;   // stop the walk: the rest show under their process names
    }
    if (!uappentry_copy(&g_apps[g_napps].e, e)) {
        ulogf("taskmgr: out of memory at %d desktop entries\n", g_napps);
        return 1;
    }
    g_napps++;
    return 0;
}

// EVERY entry, whatever the GPL switch hides: it names what RUNS.
static void load_apps(void) {
    uappentry_each_all(add_app, 0);
    ulogf("taskmgr: names from %d desktop entries\n", g_napps);
}

static int app_for_path(const char *path) {
    if (!path[0]) return -1;
    for (int i = 0; i < g_napps; i++)
        if (strcmp(g_apps[i].e.exec, path) == 0) return i;
    return -1;
}

static unsigned long long prev_cpu(int pid) {
    for (int i = 0; i < g_nprev; i++)
        if (g_prev[i].pid == pid) return g_prev[i].cpu;
    return 0;   // new since the last tick: all its time is this tick's
}

// A PART OF THE DESKTOP THAT RUNS AS A PROGRAM OF ITS OWN, not an app the
// person opened: an entry says so (Background=1, the desklet host's), and a
// live wallpaper or a screensaver is one by where it lives.
static int is_desktops_own(const struct tm_proc *p) {
    if (p->app >= 0) return g_apps[p->app].e.background;
    return !strncmp(p->path, LIVEWALL_DIR "/", sizeof LIVEWALL_DIR) ||
           !strncmp(p->path, SCREENSAVER_DIR "/", sizeof SCREENSAVER_DIR);
}

static void classify(void) {
    g_desktop_pid = 0;
    for (int i = 0; i < g_nproc; i++)
        if (strcmp(g_proc[i].name, "toywm") == 0) g_desktop_pid = g_proc[i].pid;
    for (int i = 0; i < g_nproc; i++) {
        struct tm_proc *p = &g_proc[i];
        p->app = app_for_path(p->path);
        strlcpy(p->title, p->app >= 0 ? g_apps[p->app].e.name : p->name, sizeof p->title);
    }
    for (int i = 0; i < g_nproc; i++) {
        struct tm_proc *p = &g_proc[i];
        if (p->pid == 1 || p->ppid == 0) { p->group = TM_GROUP_SYSTEM; continue; }
        p->group = TM_GROUP_BACKGROUND;
        if (is_desktops_own(p)) continue;
        if (p->app >= 0) { p->group = TM_GROUP_APPS; continue; }
        // Started by an app, or by the desktop: an app's too. Bounded,
        // since a parent chain is data from the kernel, not a promise.
        int x = p->ppid;
        for (int steps = 0; x > 1 && steps < 8; steps++) {
            if (x == g_desktop_pid) { p->group = TM_GROUP_APPS; break; }
            int r = tm_proc_row(x);
            if (r < 0) break;
            if (is_desktops_own(&g_proc[r])) break;
            if (g_proc[r].app >= 0) { p->group = TM_GROUP_APPS; break; }
            x = g_proc[r].ppid;
        }
    }
}

// Each core's load since the last read, matched by the kernel's core
// number: the record index would move if a core in the middle went away.
// MATCHED AGAINST A COPY of the last read: g_core is rewritten in place,
// so a core appearing mid-list would push the rest onto slots already
// overwritten -- their last samples lost, or another core's taken.
static struct tm_core *g_core_was;
static int g_core_was_cap;

static void read_cores(void) {
    struct query_coreload r;
    int n = 0, sched = 0, nwas = 0;
    if (g_ncore > 0 && UGROW(g_core_was, g_core_was_cap, g_ncore)) {
        memcpy(g_core_was, g_core, (size_t)g_ncore * sizeof *g_core);
        nwas = g_ncore;
    }   // else no copy: every core starts again from this read, at 0%
    for (int i = 0; sys_query_record(QUERY_CORELOAD, i, &r, sizeof r) >= (int)sizeof r; i++) {
        if (!UGROW(g_core, g_core_cap, n + 1)) break;   // keeps the cores it has
        struct tm_core was = { 0 };
        int seen = 0;
        for (int j = 0; j < nwas; j++)
            if (g_core_was[j].index == r.index) { was = g_core_was[j]; seen = 1; break; }
        struct tm_core *c = &g_core[n++];
        c->index = (unsigned)r.index;
        c->apic_id = (unsigned)r.apic_id;
        c->scheduling = (r.flags & QUERY_CPU_SCHEDULING) != 0;
        c->pm = 0;
        if (seen && r.now_ns > was.now_ns && r.busy_ns >= was.busy_ns) {
            unsigned long long pm = (r.busy_ns - was.busy_ns) * 1000ULL / (r.now_ns - was.now_ns);
            c->pm = pm > 1000 ? 1000 : (unsigned)pm;
        }
        c->busy_ns = r.busy_ns;
        c->now_ns = r.now_ns;
        sched += c->scheduling;
    }
    g_ncore = n;
    g_ncore_sched = sched > 0 ? sched : 1;   // a kernel without QUERY_CORELOAD: one
}

static void refresh_model(void) {
    unsigned long long now = sys_monotonic_ns();
    unsigned long long elapsed = now - g_prev_ns;
    read_cores();

    // THE TABLES GROW TO WHAT IS RUNNING, never to the process limit:
    // sized to sys_proc_max() they were calloc'd -- every page written --
    // for thousands of slots on a machine running a few dozen.
    int ninfo = 0, short_of_memory = 0;
    struct proc_info slot;
    for (int i = 0; sys_proc_info(i, &slot) == 0; i++) {   // -1 past the table's end
        if (slot.pid == 0) continue;   // an empty slot: skip, do not stop
        if (!UGROW(g_info, g_info_cap, ninfo + 1)) { short_of_memory = 1; break; }
        g_info[ninfo++] = slot;
    }
    // A process per entry at most; a table that cannot grow shows fewer.
    if (!UGROW(g_proc, g_proc_cap, ninfo)) { short_of_memory = 1; ninfo = g_proc_cap; }
    if (!UGROW(g_prev, g_prev_cap, ninfo)) { short_of_memory = 1; ninfo = g_prev_cap; }
    if (short_of_memory && !g_grow_failed)
        ulogf("taskmgr: out of memory -- showing %d processes and threads\n", ninfo);
    g_grow_failed = short_of_memory;
    g_threads = ninfo;

    int n = 0;
    for (int i = 0; i < ninfo; i++) {
        const struct proc_info *in = &g_info[i];
        if (in->tgid && in->tgid != in->pid) continue;   // a thread: below
        struct tm_proc *p = &g_proc[n++];
        memset(p, 0, sizeof *p);
        p->pid = in->pid;
        p->ppid = in->ppid;
        p->pgid = in->pgid;
        p->uid = in->euid;
        p->state = in->state;
        p->wait = in->wait_reason;
        p->threads = 1;
        p->cpu_ns = in->cpu_ns;
        strlcpy(p->name, in->name, sizeof p->name);
    }
    g_nproc = n;
    for (int i = 0; i < ninfo; i++) {
        const struct proc_info *in = &g_info[i];
        if (!in->tgid || in->tgid == in->pid) continue;
        int r = tm_proc_row(in->tgid);
        if (r < 0) continue;
        g_proc[r].cpu_ns += in->cpu_ns;
        g_proc[r].threads++;
        // A process is running while ANY of its threads is.
        if (in->state == PROC_STATE_RUNNING || in->state == PROC_STATE_READY)
            g_proc[r].state = in->state;
    }

    for (int i = 0; i < n; i++) {
        struct tm_proc *p = &g_proc[i];
        unsigned long long was = prev_cpu(p->pid);
        unsigned long long used = p->cpu_ns > was ? p->cpu_ns - was : 0;
        // A SHARE OF THE WHOLE MACHINE: one busy thread on four cores is
        // 25%, as Utilization says, not 100% beside a 25% header.
        unsigned long long span = elapsed * (unsigned long long)g_ncore_sched;
        p->cpu_pm = span ? (unsigned)(used * 1000ULL / span) : 0;
        if (p->cpu_pm > 1000) p->cpu_pm = 1000;   // a slot reused mid-interval
    }
    g_nprev = n;
    for (int i = 0; i < n; i++) { g_prev[i].pid = g_proc[i].pid; g_prev[i].cpu = g_proc[i].cpu_ns; }
    g_prev_ns = now;

    struct query_procpath pp;
    QUERY_FOREACH(QUERY_PROCPATH, pp, qi) {
        int r = tm_proc_row(pp.pid);
        if (r >= 0) strlcpy(g_proc[r].path, pp.path, sizeof g_proc[r].path);
    }
    // Memory per process: a page-table walk each, so its own fact.
    unsigned long long apps = 0;
    struct query_procmem pm;
    QUERY_FOREACH(QUERY_PROCMEM, pm, mi_) {
        apps += pm.private_bytes;
        int r = tm_proc_row(pm.pid);
        if (r >= 0) { g_proc[r].private_bytes = pm.private_bytes; g_proc[r].shared_bytes = pm.shared_bytes; }
    }
    // I/O per process: two reads of QUERY_PROCIO a refresh apart.
    if (uprocio_update(&g_io) >= 0) {
        for (int i = 0; i < n; i++)
            if (!uprocio_rate(&g_io, g_proc[i].pid, &g_proc[i].io)) memset(&g_proc[i].io, 0, sizeof g_proc[i].io);
        if (!uprocio_rate(&g_io, 0, &g_kernel_io)) memset(&g_kernel_io, 0, sizeof g_kernel_io);
    }
    classify();

    // The machine: the CPU against the kernel's own idle, as the Overview
    // rings measured it; memory in frames.
    struct query_cpuload cl;
    if (sys_query_record(QUERY_CPULOAD, 0, &cl, sizeof cl) >= (int)sizeof cl) {
        unsigned long long dp = cl.proc_ns - g_load_proc, dk = cl.kernel_ns - g_load_kernel;
        if (g_load_proc && dp + dk) g_cpu_pm = (unsigned)(dp * 1000ULL / (dp + dk));
        if (g_cpu_pm > 1000) g_cpu_pm = 1000;
        g_load_proc = cl.proc_ns;
        g_load_kernel = cl.kernel_ns;
    }
    struct query_meminfo mi;
    if (sys_query_record(QUERY_MEMINFO, 0, &mi, sizeof mi) >= (int)sizeof mi) {
        g_mem_total = mi.frame_total * mi.frame_bytes;
        unsigned long long freeb = mi.frame_free * mi.frame_bytes;
        g_mem_used = g_mem_total > freeb ? g_mem_total - freeb : 0;
        umem_comp_from(&mi, apps, &g_mem_comp);
    }
}

// --- the shell ----------------------------------------------------------

enum { PAGE_PROCS, PAGE_PERF, PAGE_SERVICES, PAGE_COUNT };
static struct tm_page g_pages[PAGE_COUNT];
static int g_page;

static struct uui_sidebar_row g_rail_rows[PAGE_COUNT];
static struct uui_sidebar g_rail;

// The one context menu, a second uui_menubar with no bar of its own
// (docs/conventions/INDEX.md). The Processes and Services pages fill it.

// The menu bar, taskmgr.ui's: File, and View with Refresh now and
// Update speed -- Windows 10's Task Manager's View menu.
static struct uui_menubar g_menu;
enum { CMD_REFRESH = TM_CMD_REFRESH, CMD_SPEED,                // CMD_SPEED + TM_SPEED_*
       CMD_SHOW = CMD_SPEED + TM_SPEEDS };            // CMD_SHOW + TM_SHOW_*
static const struct uui_builder_name MENU_NAMES[] = {
    { "refresh", CMD_REFRESH },
    { "speed_high", CMD_SPEED + TM_SPEED_HIGH }, { "speed_normal", CMD_SPEED + TM_SPEED_NORMAL },
    { "speed_low", CMD_SPEED + TM_SPEED_LOW }, { "speed_paused", CMD_SPEED + TM_SPEED_PAUSED },
    { "show_all", CMD_SHOW + TM_SHOW_ALL }, { "show_mine", CMD_SHOW + TM_SHOW_MINE },
    { "show_system", CMD_SHOW + TM_SHOW_SYSTEM }, { "details", TM_ID_DETAILS },
};

// The bar, holding the showing page's items; its ≡ opens the menus.
static struct uui_toolbar g_tb;
static struct uui_statusbar g_status;

// The window is a column: the menu bar (folded), the bar, BODY -- the rail
// and the page side by side -- and the status bar.
static struct uui_item ITEMS[2];        // BODY's: the rail, the page
static struct uui_layout BODY;
static struct uui_item RAIL_ITEMS[1];   // the rail, off the bar above it
static struct uui_layout RAIL;
static struct uui_item TOP_ITEMS[4];
static struct uui_layout LAYOUT;

#define FOCUS_MAX 12
static struct uui_focusable g_focusables[FOCUS_MAX];
static struct uui_focus g_focus;

static struct uapp *g_app;

int tm_row_h(void) { return ugfx_char_h() * 7 / 4; }

void tm_bar_title(struct uui_item *it, struct uui_label *l, const char *name) {
    uui_label_init(l, name);
    l->bold = 1;
    *it = (struct uui_item){ .ops = &uui_label_ops, .widget = l, .name = "pagename" };
}

// The machine's readings: every page's status bar that has no better one.
static char g_st_count[48], g_st_cpu[24], g_st_mem[40], g_st_up[24];
static void machine_status(struct uui_statusbar *s) {
    snprintf(g_st_count, sizeof g_st_count, "%d processes, %d threads", g_nproc, g_threads);
    snprintf(g_st_cpu, sizeof g_st_cpu, "CPU %u%%", g_cpu_pm / 10);
    char u[16], t[16];
    human_size_iec(u, sizeof u, g_mem_used);
    human_size_iec(t, sizeof t, g_mem_total);
    snprintf(g_st_mem, sizeof g_st_mem, "Memory %s of %s", u, t);
    unsigned long long sec = sys_monotonic_ns() / 1000000000ULL;
    snprintf(g_st_up, sizeof g_st_up, "Up %llu:%02llu:%02llu", sec / 3600, (sec / 60) % 60, sec % 60);
    s->count = 4;
    s->panes[0] = (struct uui_status_pane){ g_st_count, 0 };
    s->panes[1] = (struct uui_status_pane){ g_st_cpu, 9 };
    s->panes[2] = (struct uui_status_pane){ g_st_mem, 24 };
    s->panes[3] = (struct uui_status_pane){ g_st_up, 12 };
}

static void fill_status(void) {
    if (g_pages[g_page].status) g_pages[g_page].status(&g_status);
    else machine_status(&g_status);
}

// Moves keyboard focus to `widget` if it is a stop on the ring.
void tm_focus(void *widget) {
    for (int i = 0; i < g_focus.count; i++)
        if (g_focus.items[i].widget == widget) { uui_focus_set(&g_focus, i); return; }
}

void tm_relayout(void) {
    if (g_app) uui_layout_run(&LAYOUT, 0, 0, uapp_width(g_app), uapp_height(g_app));
}

// --- the update speed, and the clock that samples and glides -----------
//
// ONE TIMER, re-armed at every wake for the NEXT thing due: a sample, on
// a fixed schedule of the update speed's interval; or, while a graph
// glides, the moment its trace has moved a whole pixel (uui_chart.h).
// So the process wakes exactly as often as something changes, and not at
// a frame rate: about six times a second for the CPU chart at High in a
// default window, twice a second when nothing on screen glides.

static const struct { const char *word; unsigned ms; } SPEEDS[TM_SPEEDS] = {
    [TM_SPEED_HIGH] = { "high", TM_REFRESH_MS }, [TM_SPEED_NORMAL] = { "normal", 1000 },
    [TM_SPEED_LOW] = { "low", 4000 }, [TM_SPEED_PAUSED] = { "paused", 0 },
};
#define TM_PAUSED_MS 60000   // nothing to do: a long wait, since 0 is no timer at all
#define TM_TIP_MS    100     // the pointer rests on something whose tooltip is due

static int g_speed = TM_SPEED_HIGH;
static unsigned g_run_ms = TM_REFRESH_MS;   // the last speed that samples
static unsigned long long g_next_sample_ns;
static int g_animate = 1;   // desktop.animations
static int g_glide_live = -1;

unsigned tm_interval_ms(void) { return g_run_ms; }

static int glide_on(void) { return g_animate && g_speed != TM_SPEED_PAUSED; }

// Only what can be SEEN glides: the Performance page, in a window that
// is not minimized, on a desktop that has the screen (WIN_EV_SUSPENDED).
static int glide_live(struct uapp *a) {
    return glide_on() && g_page == PAGE_PERF && a && !uapp_suspended(a);
}

// A tooltip comes up on a tick, and a tick here can be a minute away.
static int tip_due(void) { return uui_sidebar_tip_waiting(&g_rail) || uui_tip_waiting(&g_tb.tip); }
static unsigned g_tick_ms;   // what the timer was last set to

static void arm(struct uapp *a) {
    if (!a) return;
    unsigned long long now = sys_monotonic_ns();
    long long wait = -1;
    if (g_speed != TM_SPEED_PAUSED)
        wait = g_next_sample_ns > now ? (long long)((g_next_sample_ns - now + 999999ull) / 1000000ull) : 1;
    int live = glide_live(a);
    if (live != g_glide_live) {
        g_glide_live = live;
        ulogf("taskmgr: glide %s\n", live ? "on" : "off");
    }
    if (live) {
        int g = tm_perf_glide_next_ms(now);
        if (g >= 0 && (wait < 0 || g < wait)) wait = g;
    }
    if (tip_due() && (wait < 0 || wait > TM_TIP_MS)) wait = TM_TIP_MS;
    g_tick_ms = wait < 0 ? TM_PAUSED_MS : wait < 1 ? 1u : (unsigned)wait;
    uapp_set_tick(a, g_tick_ms);
}

// Everything re-read, every page told. History is collected whether or
// not anybody is looking at it, so a page opened after a spike still
// shows the spike.
static void sample(struct uapp *a) {
    static unsigned long long services_ns;
    unsigned long long now = sys_monotonic_ns();
    refresh_model();
    if (now - services_ns >= 2000000000ull) {   // two seconds; it is a file
        services_ns = now;
        tm_services_read();
    }
    tm_perf_sample();
    for (int i = 0; i < PAGE_COUNT; i++)
        if (g_pages[i].tick) g_pages[i].tick(a, i == g_page);
    fill_status();
    uui_layout_run(&LAYOUT, 0, 0, uapp_width(a), uapp_height(a));
    // The glide starts again from the new samples (and files its count);
    // the whole frame is repainted anyway.
    tm_perf_glide(0, now);
}

static void set_speed(struct uapp *a, int sp, int save) {
    if (sp < 0 || sp >= TM_SPEEDS) return;
    g_speed = sp;
    if (SPEEDS[sp].ms) g_run_ms = SPEEDS[sp].ms;
    tm_perf_set_interval(g_run_ms);
    tm_perf_show_speed(sp);
    tm_procs_set_interval(g_run_ms);
    // Paused shows the newest sample at the edge: a frozen glide would
    // keep it out of sight.
    tm_perf_set_smooth(glide_on());
    g_next_sample_ns = sys_monotonic_ns() + (unsigned long long)g_run_ms * 1000000ull;
    if (save && !uconf_set(TM_CONF, "update_speed", SPEEDS[sp].word))
        ulogf("taskmgr: could not save the update speed to %s\n", TM_CONF);
    ulogf("taskmgr: update speed %s, interval %u ms\n", SPEEDS[sp].word, SPEEDS[sp].ms);
    arm(a);
    if (a) uapp_redraw(a);
}

int tm_speed(void) { return g_speed; }
void tm_set_speed(struct uapp *a, int speed) { set_speed(a, speed, 1); }

static void load_speed(void) {
    char w[16];
    if (!uconf_get(TM_CONF, "update_speed", w, sizeof w)) return;
    for (int i = 0; i < TM_SPEEDS; i++)
        if (!strcmp(w, SPEEDS[i].word)) {
            g_speed = i;
            if (SPEEDS[i].ms) g_run_ms = SPEEDS[i].ms;
        }
}

static void refresh_now(struct uapp *a) {
    sample(a);
    g_next_sample_ns = sys_monotonic_ns() + (unsigned long long)g_run_ms * 1000000ull;
    ulogf("taskmgr: refreshed\n");
    arm(a);
    uapp_redraw(a);
}

static unsigned menu_flags(int code) {
    if (code >= CMD_SPEED && code < CMD_SPEED + TM_SPEEDS)
        return code - CMD_SPEED == g_speed ? UUI_MI_CHECKED : 0;
    if (code >= CMD_SHOW && code < CMD_SHOW + TM_SHOWS)
        return code - CMD_SHOW == tm_procs_show() ? UUI_MI_CHECKED : 0;
    // A page's own: greyed while another page shows.
    if (code >= TM_ID_PROCS && code < TM_ID_PROCS + PAGE_COUNT * TM_ID_RANGE) {
        const struct tm_page *p = &g_pages[g_page];
        return (code - TM_ID_PROCS) / TM_ID_RANGE == g_page && p->flags ? p->flags(code) : UUI_MI_DISABLED;
    }
    return 0;   // Refresh now always acts, even Paused
}

// Every command, by any route: a menu row, an accel= key, or a page's
// button -- whose codes are its TM_ID_* range, past the menu's.
static void on_command(struct uapp *a, int code) {
    const struct tm_page *p = &g_pages[g_page];
    if (code >= TM_ID_PROCS) {
        if (p->action && p->action(a, code)) { fill_status(); tm_relayout(); uapp_redraw(a); }
        return;
    }
    if (code == CMD_REFRESH) { refresh_now(a); return; }
    if (code >= CMD_SPEED && code < CMD_SPEED + TM_SPEEDS) set_speed(a, code - CMD_SPEED, 1);
    if (code >= CMD_SHOW && code < CMD_SHOW + TM_SHOWS) {
        tm_procs_set_show(code - CMD_SHOW, 1);
        uapp_redraw(a);
    }
}

static void select_page(struct uapp *a, int index) {
    if (index < 0 || index >= PAGE_COUNT) return;
    g_page = index;
    const struct tm_page *p = &g_pages[index];
    ITEMS[1].ops = p->root->ops;
    ITEMS[1].widget = p->root->widget;
    ITEMS[1].name = p->root->name;

    // The bar's items: set as a whole, so nothing of the last page's -- a
    // hovered item, a tip, a control folded away -- names one of these.
    for (int i = 0; i < g_tb.control_count; i++)   // what the strip hid is not the page's to show
        if (g_tb.folded >> i & 1u) g_tb.controls[i].hidden = 0;
    uui_tip_hover(&g_tb.tip, -1);
    g_tb.hot = g_tb.tip_item = g_tb.armed = -1;
    g_tb.folded = 0;
    g_tb.items = p->bar;
    g_tb.count = p->bar_count;
    g_tb.controls = p->bar_controls;
    g_tb.control_count = p->bar_control_count;

    // The ring: the rail, then the page's own stops.
    g_focusables[0] = (struct uui_focusable){ &g_rail, &uui_sidebar_ops };
    int n = 1 + (p->focusables ? p->focusables(g_focusables + 1, FOCUS_MAX - 1) : 0);
    uui_focus_init(&g_focus, g_focusables, n);
    uui_focus_set(&g_focus, n > 1 ? 1 : 0);

    if (p->open) p->open(a);
    fill_status();
    if (a) uui_layout_run(&LAYOUT, 0, 0, uapp_width(a), uapp_height(a));
    arm(a);   // the Performance page glides; the others need only samples
    ulogf("taskmgr: page %d\n", index);
}

void tm_show_page(struct uapp *a, int index) {
    uui_sidebar_select_id(&g_rail, index);
    select_page(a, index);
}

static void on_widget(struct uapp *a, int id, int reason) {
    if (id == TM_ID_RAIL) {
        int want = uui_sidebar_selected_id(&g_rail);
        if (want != g_page) select_page(a, want);
        uapp_redraw(a);
        return;
    }
    const struct tm_page *p = &g_pages[g_page];
    if (p->widget && p->widget(a, id, reason)) { fill_status(); uapp_redraw(a); }
}

// taskmgr.ui's accels are uapp's; the rest is the page's.
static void on_key(struct uapp *a, int key, unsigned mods) {
    const struct tm_page *p = &g_pages[g_page];
    if (p->key && p->key(a, key, mods)) uapp_redraw(a);
}

static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    const struct tm_page *p = &g_pages[g_page];
    if (p->press) p->press(a, x, y, buttons);
}

// The tooltips' clock: set going when the pointer comes to rest on
// something, once -- a motion is not a timer request each.
static void on_motion(struct uapp *a, int x, int y, unsigned buttons) {
    (void)x; (void)y; (void)buttons;
    if (g_tick_ms > TM_TIP_MS && tip_due()) arm(a);
}

static void on_release(struct uapp *a, int x, int y, unsigned buttons) {
    const struct tm_page *p = &g_pages[g_page];
    if (p->release) p->release(a, x, y, buttons);
}

// A sample when one is due (on a fixed schedule: a late wake does not
// push the next one back), a glide step when one is, then the timer for
// whichever comes next. Repaints only when either changed something.
static int on_tick(struct uapp *a) {
    unsigned long long now = sys_monotonic_ns();
    int repaint = 0;
    if (g_speed != TM_SPEED_PAUSED && now + 1000000ull >= g_next_sample_ns) {
        sample(a);
        unsigned long long step = (unsigned long long)g_run_ms * 1000000ull;
        g_next_sample_ns += step;
        if (g_next_sample_ns <= now) g_next_sample_ns = now + step;
        repaint = 1;
    }
    // A glide step alone repaints only the traces that moved.
    if (glide_live(a) && !repaint) tm_perf_glide(a, now);
    if (uui_sidebar_tick(&g_rail)) repaint = 1;
    arm(a);
    return repaint;
}

// desktop.animations, followed live (WIN_EV_SETTING): Off is stepped.
static void on_setting(struct uapp *a) {
    int on = uui_anim_ms(100) != 0;
    if (on == g_animate) return;
    g_animate = on;
    tm_perf_set_smooth(glide_on());
    ulogf("taskmgr: animations %s\n", on ? "on" : "off");
    arm(a);
}

// Minimized or behind a text VT: no glide; back: it starts again.
static void on_suspend(struct uapp *a, int suspended) {
    (void)suspended;
    arm(a);
}

// Before the widgets draw and after every layout, so a resize that
// leaves the table too narrow drops the details pane in the same frame.
static void on_draw(struct uapp *a, struct uapp_draw *d) {
    if (g_page == PAGE_PROCS && tm_procs_fit())
        uui_layout_run(&LAYOUT, 0, 0, uapp_width(a), uapp_height(a));
    // The rule between the rail and the page, in BODY's gap.
    ugfx_fill_rect(d->surface, g_rail.x + g_rail.w, BODY.y, 1, BODY.h, UTHEME_SEPARATOR);
    if (g_pages[g_page].draw) g_pages[g_page].draw(d->surface);
    uapp_log_layout(a, "taskmgr");
}

static void on_open(struct uapp *a) {
    g_app = a;
    g_prev_ns = sys_monotonic_ns();
    g_animate = uui_anim_ms(100) != 0;
    set_speed(a, g_speed, 0);   // the saved speed: intervals, smooth, the schedule
    refresh_model();
    tm_services_read();
    tm_perf_sample();
    for (int i = 0; i < PAGE_COUNT; i++)
        if (g_pages[i].tick) g_pages[i].tick(a, i == g_page);
    select_page(a, g_page);
    ulogf("taskmgr: rows %d\n", g_nproc);
}

// Static, not main()'s local: on_size() sets the minimum from the font,
// which is known only once uapp_run() has started.
static struct uapp_desc g_desc;

// What is sized from the font in pixels, when it is known and when it changes.
static void size_from_font(void) {
    g_tb.pad = ugfx_char_h() / 3;
    for (int i = 0; i < PAGE_COUNT; i++)
        if (g_pages[i].size) g_pages[i].size();
}

// A MINIMUM, so a resize -- or a remembered size -- cannot squeeze the table
// to nothing or fold a bar's verbs away: the rail and the page, or the
// widest page's bar at its widest.
static void set_minimum(void) {
    int w = 0, h = 0;
    uui_sidebar_ops.natural_size(&g_rail, &w, &h);
    w += tm_procs_min_width() + uui_layout_gap(&BODY);
    for (int i = 0; i < PAGE_COUNT; i++) {
        static struct uui_toolbar t;   // only measured
        t = g_tb;
        t.items = g_pages[i].bar;
        t.count = g_pages[i].bar_count;
        t.controls = g_pages[i].bar_controls;
        t.control_count = g_pages[i].bar_control_count;
        int bar = uui_toolbar_least_width(&t) + (i == PAGE_PROCS ? tm_procs_bar_slack() : 0);
        if (w < bar) w = bar;
    }
    g_desc.min_w = w;
    g_desc.min_h = ugfx_char_h() * 16 + uui_toolbar_height(&g_tb);
}

static void on_font(struct uapp *a) {
    size_from_font();
    set_minimum();
    uapp_set_min_size(a, g_desc.min_w, g_desc.min_h);
    tm_relayout();
}

static void on_size(int *w, int *h) {
    // FROM WHAT THE WIDGETS ASK FOR, plus room for names: the table's Name
    // column stretches, so its natural width is only its title, and a
    // width fixed in widest-glyph units starved it to nothing under the
    // laptop's larger face while fitting in QEMU.
    size_from_font();
    int nw = 0, nh = 0;
    uui_layout_natural_size(&LAYOUT, &nw, &nh);
    // Room for names beyond the Name title the table asks for. Not for
    // the filter box as well: the Read and Write columns took that width,
    // and a default wider than the screen leaves nothing to resize into.
    *w = nw + ugfx_char_advance('0') * 14;
    *h = ugfx_char_h() * 34;
    if (*h < nh) *h = nh;

    set_minimum();
}

int main(void) {
    // Never freed: the menu rows live in the builder.
    struct uui_builder *menus = uui_builder_load("taskmgr", MENU_NAMES,
                                                (int)(sizeof MENU_NAMES / sizeof MENU_NAMES[0]));
    int bar_count;
    const struct uui_menu_item *bar_rows = uui_builder_menu(menus, "bar", &bar_count);
    if (uui_builder_error(menus)) return uui_builder_run_error(menus);
    uui_menubar_init(&g_menu, bar_rows, bar_count);
    load_speed();   // before the pages: their charts take its interval
    load_apps();
    tm_procs_init(&g_pages[PAGE_PROCS]);
    tm_perf_init(&g_pages[PAGE_PERF]);
    tm_services_init(&g_pages[PAGE_SERVICES]);

    for (int i = 0; i < PAGE_COUNT; i++)
        g_rail_rows[i] = (struct uui_sidebar_row){ .label = g_pages[i].label,
                                                   .kind = UUI_SIDEBAR_TOP,
                                                   .icon = g_pages[i].icon, .id = i };
    uui_sidebar_init(&g_rail, 0, 0, 0, 0, g_rail_rows, PAGE_COUNT);
    uui_sidebar_select_id(&g_rail, PAGE_PROCS);
    g_rail.icons_only = 1;
    g_rail.bg = UUI_ROLE(panel_bg);   // the window's own ground: the rail has a margin
    RAIL_ITEMS[0] = (struct uui_item){ .ops = &uui_sidebar_ops, .widget = &g_rail,
                                        .id = TM_ID_RAIL, .name = "rail", .flags = UUI_FILL_H | UUI_FILL_W };
    RAIL = (struct uui_layout){ .dir = UUI_COLUMN, .items = RAIL_ITEMS, .count = 1, .margin = 25, .margin_unit = UUI_LH,
                                .margin_x = 1, .margin_x_unit = UUI_LH };

    // The bar as page 0 has it: uapp reads its ≡ when the window opens.
    uui_toolbar_init(&g_tb, g_pages[0].bar, g_pages[0].bar_count);
    g_tb.controls = g_pages[0].bar_controls;
    g_tb.control_count = g_pages[0].bar_control_count;
    g_tb.item_flags = menu_flags;
    g_tb.overflow = 1;
    g_tb.accent_latch = 1;
    uui_statusbar_init(&g_status);

    ITEMS[0] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &RAIL, .flags = UUI_FILL_H };
    ITEMS[1] = (struct uui_item){ .ops = g_pages[0].root->ops, .widget = g_pages[0].root->widget,
                                   .name = g_pages[0].root->name,
                                   .flags = UUI_FILL_W | UUI_FILL_H };
    // EDGE TO EDGE, as Help and Crash Reports are: 1 hundredth of a line is
    // 0 px, where 0 itself would mean "the default". The gap is the rule's.
    BODY = (struct uui_layout){ .dir = UUI_ROW, .items = ITEMS, .count = 2, .margin = 1, .margin_unit = UUI_LH, .gap = 1 };
    TOP_ITEMS[0] = (struct uui_item){ .ops = &uui_menubar_ops, .widget = &g_menu,
                                       .id = TM_ID_MENU, .name = "menu", .flags = UUI_FILL_W };
    TOP_ITEMS[1] = (struct uui_item){ .ops = &uui_toolbar_ops, .widget = &g_tb,
                                       .id = TM_ID_BAR, .name = "toolbar", .flags = UUI_FILL_W };
    TOP_ITEMS[2] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &BODY,
                                       .flags = UUI_FILL_W | UUI_FILL_H };
    TOP_ITEMS[3] = (struct uui_item){ .ops = &uui_statusbar_ops, .widget = &g_status,
                                       .name = "status", .flags = UUI_FILL_W };
    LAYOUT = (struct uui_layout){ .dir = UUI_COLUMN, .items = TOP_ITEMS, .count = 4,
                                  .margin = 1, .margin_unit = UUI_LH, .gap = 1, .gap_unit = UUI_LH };

    g_desc = (struct uapp_desc){
        .title = "Task Manager",
        .app_id = "taskmgr",
        .layout = &LAYOUT,
        .tick_ms = TM_REFRESH_MS,
        .on_size = on_size,
        .flags = UAPP_RESIZABLE | UAPP_SINGLE_INSTANCE,
        .widgets = TOP_ITEMS,
        .widget_count = 4,
        .focus = &g_focus,
        .on_draw = on_draw,
        .on_key = on_key,
        .on_press = on_press,
        .on_motion = on_motion,
        .on_font = on_font,
        .on_release = on_release,
        .on_widget = on_widget,
        .on_command = on_command,
        .item_flags = menu_flags,
        .on_open = on_open,
        .on_tick = on_tick,
        .on_setting = on_setting,
        .on_suspend = on_suspend,
    };
    return uapp_run(&g_desc);
}
