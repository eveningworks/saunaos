#ifndef TM_INTERNAL_H
#define TM_INTERNAL_H

// Task Manager's parts, shared between its files. The shell -- the
// navigation rail, the process model every page reads, the window --
// is userland/apps/system/taskmgr/taskmgr.c; each page is a file here, the
// File Manager's and System Settings' arrangement (userland/apps/apps/files/,
// userland/apps/system/settings/).

#include "base/uprocio.h"
#include <stdint.h>
#include "rt/sys.h"
#include "base/umemcomp.h"
#include "base/uappentry.h"   // struct uappentry: what an entry's fields hold
#include "query_abi.h"         // QUERY_PROCPATH_MAX
#include "proc_info.h"         // PROC_NAME_MAX

struct uapp;
struct uui_item;
struct uui_focusable;
struct uui_menubar;
struct uui_label;
struct uui_statusbar;
struct uui_toolbar_item;
struct ugfx_surface;

// How often everything is re-read, in milliseconds, at the default
// update speed (High). Long enough that a CPU percentage is measured over
// a real interval rather than a couple of ticks, short enough to feel live.
#define TM_REFRESH_MS 500

// VIEW > UPDATE SPEED, Windows' four: High 0.5 s, Normal 1 s, Low 4 s,
// and Paused, which samples nothing and freezes the graphs. Saved as
// `update_speed` in TM_CONF. tm_interval_ms() is the interval the
// history is in -- Paused keeps the one before it.
enum { TM_SPEED_HIGH, TM_SPEED_NORMAL, TM_SPEED_LOW, TM_SPEED_PAUSED, TM_SPEEDS };
unsigned tm_interval_ms(void);
int  tm_speed(void);                            // TM_SPEED_*
void tm_set_speed(struct uapp *a, int speed);   // chosen by a person: saved

// --- the process model (taskmgr.c) -------------------------------------
//
// One row per PROCESS: a thread (tgid != pid) is folded into its owner,
// its CPU time added and counted in `threads`, which is Windows' and
// KDE's unit. Re-read every tick whatever page is showing, because the
// Performance page's CPU figures and the Services page's pids are read
// from it too.

enum { TM_GROUP_APPS, TM_GROUP_BACKGROUND, TM_GROUP_SYSTEM, TM_GROUPS };

// Task Manager's own options: the Processes columns (docs/reference/filesystem-layout.md).
#define TM_CONF "taskmgr.conf"

// A process's path as the kernel reports it (QUERY_PROCPATH): its record
// is the bound, and a longer path comes back "" rather than cut.
#define TM_PATH_MAX QUERY_PROCPATH_MAX
// A shown name: a desktop entry's Name= (heap, any length) or the
// process's own. A Name= past 255 bytes is cut for DISPLAY only --
// nothing is looked up or run by this copy.
#define TM_ENTRY_NAME_MAX 256
#define TM_NAME_MAX (TM_ENTRY_NAME_MAX > PROC_NAME_MAX ? TM_ENTRY_NAME_MAX : PROC_NAME_MAX)

struct tm_proc {
    int pid, ppid, pgid;
    unsigned uid;             // the EFFECTIVE user (abi/proc_info.h), as procps' USER
    unsigned state, wait;     // PROC_STATE_*, PROC_WAIT_*
    int threads;              // 1 + the threads folded into it
    unsigned long long cpu_ns;
    unsigned long long private_bytes, shared_bytes;   // QUERY_PROCMEM's
    unsigned cpu_pm;          // per mille of the CPU over the last tick
    int group;                // TM_GROUP_*
    int app;                  // index into the desktop entries, or -1
    char name[PROC_NAME_MAX]; // the process's own
    char title[TM_NAME_MAX];  // what the table shows: the entry's Name, else `name`
    char path[TM_PATH_MAX];   // "" when the kernel does not know
    struct uprocio_rate io;   // disk and file I/O, rates and totals (base/uprocio.h)
};

// Grown at each refresh to the processes running.
extern struct tm_proc *g_proc;
extern int g_nproc;
extern int g_desktop_pid;          // the compositor's pid, or 0
extern unsigned g_cpu_pm;          // the whole machine, per mille

// Each online core over the last tick (QUERY_CORELOAD), the boot core
// first. `pm` is d(busy) / d(now): the share of the interval a PROCESS
// ran there -- on the boot core its kernel context's work is not busy,
// as with g_cpu_pm. Grown to the cores the kernel reports.
struct tm_core {
    unsigned index, apic_id;
    int scheduling;                     // it runs processes
    unsigned long long busy_ns, now_ns; // the last sample, for the next delta
    unsigned pm;
};
extern struct tm_core *g_core;
extern int g_ncore;
// The cores running processes, at least 1: what a process's CPU % is a
// share of -- the whole machine, as Windows' Processes tab reads, so the
// column sums to Utilization.
extern int g_ncore_sched;
extern unsigned long long g_mem_used, g_mem_total;
extern struct umem_comp g_mem_comp;  // where g_mem_used is, in four rows
extern int g_threads;              // every thread, the processes' included
extern struct uprocio g_io;        // the I/O sampler: every process, per refresh
extern struct uprocio_rate g_kernel_io;   // the kernel's own (pid 0)

int tm_proc_row(int pid);          // g_proc index of `pid`, or -1
const char *tm_status_text(const struct tm_proc *p);

// A desktop entry: what an Exec= path is called and drawn as.
struct tm_app {   // the entry, its own copy (uappentry_copy)
    struct uappentry e;
};
extern struct tm_app *g_apps;   // g_napps of them, grown
extern int g_napps;

// The same history for the pid selected on the Processes page. Reset
// when the selection moves, so a chart never splices two processes.
void tm_track_pid(int pid);

// --- the pages --------------------------------------------------------
//
// Each page is ONE item the shell swaps into its right-hand slot, and a
// handful of hooks. A hook returns 1 when it consumed the event.

struct tm_page {
    const char *label;
    const char *icon;
    struct uui_item *root;               // what the shell lays out
    void (*open)(struct uapp *a);        // the page became visible
    void (*tick)(struct uapp *a, int shown);
    int  (*widget)(struct uapp *a, int id, int reason);
    int  (*action)(struct uapp *a, int code);   // a button's click; 1 = repaint
    int  (*key)(struct uapp *a, int key, unsigned mods);
    void (*press)(struct uapp *a, int x, int y, unsigned buttons);
    void (*release)(struct uapp *a, int x, int y, unsigned buttons);
    // The page's stops in the focus ring, after the rail's: written to
    // `out`, at most `cap`, and counted. The first one is where focus
    // lands when the page opens.
    int (*focusables)(struct uui_focusable *out, int cap);
    // WHAT THE ONE BAR HOLDS while the page shows, swapped into the shell's
    // toolbar: its items, and the controls it hosts (UUI_TB_CONTROL), the
    // page's name first (tm_bar_title()).
    const struct uui_toolbar_item *bar;
    int bar_count;
    struct uui_item *bar_controls;
    int bar_control_count;
    // The state (UUI_MI_*) of a command in the page's id range.
    unsigned (*flags)(int code);
    // The status bar's panes; NULL shows the machine's (the shell's).
    void (*status)(struct uui_statusbar *s);
    void (*draw)(struct ugfx_surface *s);   // under the widgets: rules, a picture
    void (*size)(void);                     // the font is known, or changed
};

// Command codes a page's bar shares with the menus.
#define TM_CMD_REFRESH 1

// The first control in a page's bar: its name, bold.
void tm_bar_title(struct uui_item *it, struct uui_label *l, const char *name);
// A row a pointer aims at, in the Processes and Services tables.
int  tm_row_h(void);

// Widget ids, one range per page, so a shared on_widget can dispatch by
// range without a table of who owns what.
#define TM_ID_RAIL     1
#define TM_ID_MENU     2   // the menu bar
#define TM_ID_BAR      3   // the one bar
#define TM_ID_RANGE    100 // the ids a page has
#define TM_ID_PROCS    100
#define TM_ID_PERF     200
#define TM_ID_SVC      300

// The shell's, for a page: show another page, move the keyboard focus.
void tm_show_page(struct uapp *a, int index);
void tm_focus(void *widget);
void tm_relayout(void);            // lay the window out again, now

void tm_procs_init(struct tm_page *p);
int  tm_procs_fit(void);    // hides/shows the pane by width; 1 = lay out again
int  tm_procs_bar_slack(void);   // how much wider its bar gets: Stop reads Continue
int  tm_procs_min_width(void);   // the table with a usable Name column
#define TM_ID_DETAILS (TM_ID_PROCS + 6)   // the details pane, shown or not: F9
// View > Show: whose processes the table lists (tm_procs.c), saved in
// TM_CONF when `save`.
enum { TM_SHOW_ALL, TM_SHOW_MINE, TM_SHOW_SYSTEM, TM_SHOWS };
int  tm_procs_show(void);
void tm_procs_set_show(int show, int save);
void tm_perf_init(struct tm_page *p);
void tm_services_init(struct tm_page *p);

// Every page's per-tick sampling, including the ones not showing --
// history is collected whether or not anybody is looking at it.
void tm_perf_sample(void);

// THE GRAPHS GLIDE (ui/uui_chart.h's uui_chart_set_smooth()) while the
// shell says so: desktop.animations on, not Paused. The shell calls
// tm_perf_glide() when tm_perf_glide_next_ms() says a trace on the page
// moves -- only while the page shows and the window can be seen. What
// moved is asked of `a` as a PARTIAL repaint (uapp_redraw_rect()), the
// plot and no more; 1 when anything did. `a` NULL just brings them to now.
void tm_perf_set_smooth(int on);
int  tm_perf_glide(struct uapp *a, unsigned long long now_ns);
int  tm_perf_glide_next_ms(unsigned long long now_ns);   // -1: nothing moves
// The span captions follow the update speed: every chart's interval.
void tm_perf_set_interval(unsigned ms);
void tm_perf_show_speed(int speed);   // the bar's Update speed follows the menu's
void tm_procs_set_interval(unsigned ms);

// --- services (tm_services.c) ------------------------------------------
struct tm_service {
    char name[24];
    char state[12];   // init's word: running, stopped, exited, done, ...
    int  pid;
    int  fails;
    char ready[8];
    char exec[TM_PATH_MAX];
    char desc[96];
};
extern struct tm_service *g_svc;   // g_nsvc rows, grown on demand
extern int g_nsvc;
void tm_services_read(void);       // /run/init.status, cheap: a file read
int  tm_service_of_pid(int pid);   // index into g_svc, or -1
void tm_services_select(const char *name);   // "Go to service" lands on it

#endif
