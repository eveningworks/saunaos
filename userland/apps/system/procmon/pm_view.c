// Which captured events the window shows, and what each one says: the
// chosen class chip and the filter bar decide the rows (uui_filterbar_match()
// holds Procmon's rule), and every name is base/upmon.h's.
//
// THE VIEW IS A SORTED LIST OF EVENT NUMBERS, so a new event is a test and
// an append, the oldest chunk's going is a trim from the front, and an
// event's row is a binary search -- the selection follows the event, not a
// row index that every trim would move.
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "rt/sys.h"
#include "ui/utheme.h"
#include "ui/uui_filterbar.h"
#include "ui/uui_props.h"
#include "base/utrace.h"
#include "base/unum.h"
#include "pm_internal.h"

struct upmon_procs g_pm_procs;
struct uui_filterbar g_pm_filters;
int g_pm_class;
int64_t g_pm_wall_off;

const char *const PM_CLASS_CHOICES[] = { "File", "Process", "Settings", "Network", "IPC" };

static uint64_t *g_view;
static size_t g_vstart, g_vn, g_vcap;

void pm_view_init(void) { pm_view_clear(); }

void pm_view_clear(void) { g_vstart = g_vn = 0; }

int pm_view_rows(void) { return (int)g_vn; }

uint64_t pm_view_event(int row) {
    return row >= 0 && (size_t)row < g_vn ? g_view[g_vstart + (size_t)row] : UINT64_MAX;
}

int pm_view_row_of(uint64_t ev) {
    size_t lo = 0, hi = g_vn;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint64_t v = g_view[g_vstart + mid];
        if (v == ev) return (int)mid;
        if (v < ev) lo = mid + 1;
        else hi = mid;
    }
    return -1;
}

// --- what an event says ----------------------------------------------------------

static void wall_time(uint64_t ns, char *buf, size_t cap, int micro) {
    int64_t wall = (int64_t)ns + g_pm_wall_off;
    if (wall < 0) wall = 0;
    time_t secs = (time_t)(wall / 1000000000);
    long sub = (long)(wall % 1000000000);
    struct tm tm;
    if (!localtime_r(&secs, &tm)) { snprintf(buf, cap, "?"); return; }
    if (micro) snprintf(buf, cap, "%02d:%02d:%02d.%03ld %03ld", tm.tm_hour, tm.tm_min, tm.tm_sec,
                        sub / 1000000, sub / 1000 % 1000);
    else snprintf(buf, cap, "%02d:%02d:%02d.%03ld", tm.tm_hour, tm.tm_min, tm.tm_sec, sub / 1000000);
}

// How long a call took, in the unit that reads best: most take a few
// microseconds, a disk wait milliseconds.
static void took_text(uint64_t ns, char *buf, size_t cap) {
    if (ns < 1000) snprintf(buf, cap, "%u ns", (unsigned)ns);
    else if (ns < 1000000) snprintf(buf, cap, "%u.%u \xC2\xB5s", (unsigned)(ns / 1000), (unsigned)(ns / 100 % 10));
    else if (ns < 1000000000) snprintf(buf, cap, "%u.%02u ms", (unsigned)(ns / 1000000), (unsigned)(ns / 10000 % 100));
    else snprintf(buf, cap, "%u.%02u s", (unsigned)(ns / 1000000000), (unsigned)(ns / 10000000 % 100));
    unum_localize(buf, cap, 0);
}

const char *pm_field(const struct pmon_rec *r, int field, char *buf, size_t cap) {
    buf[0] = '\0';
    switch (field) {   // dispatch-ok: each field is a different upmon name
    case PM_F_PROCESS: {
        const struct upmon_proc *pr = upmon_procs_at(&g_pm_procs, pm_rec_slot(r));
        snprintf(buf, cap, "%s", pr ? pr->name : "?");
        break;
    }
    case PM_F_PID:       snprintf(buf, cap, "%d", r->tgid); break;
    case PM_F_OPERATION: upmon_op_name(r, buf, cap); break;
    case PM_F_PATH:      upmon_path(r, buf, cap); break;
    case PM_F_RESULT:    upmon_result(r, buf, cap); break;
    case PM_F_DETAIL:    upmon_detail(r, buf, cap); break;
    case PM_F_CLASS:     snprintf(buf, cap, "%s", upmon_class_name(r->cls)); break;
    default: break;
    }
    return buf;
}

static const int COL_FIELD[PM_COLS] = {
    [PM_COL_TIME] = -1, [PM_COL_PROCESS] = PM_F_PROCESS, [PM_COL_PID] = PM_F_PID,
    [PM_COL_OP] = PM_F_OPERATION, [PM_COL_PATH] = PM_F_PATH, [PM_COL_RESULT] = PM_F_RESULT,
    [PM_COL_TOOK] = -1, [PM_COL_TID] = -1, [PM_COL_CLASS] = PM_F_CLASS, [PM_COL_DETAIL] = PM_F_DETAIL,
};

int pm_column_field(int col) { return col >= 0 && col < PM_COLS ? COL_FIELD[col] : -1; }

const char *pm_column(const struct pmon_rec *r, int col, char *buf, size_t cap) {
    buf[0] = '\0';
    if (col == PM_COL_TIME) wall_time(r->time_ns, buf, cap, 0);
    else if (col == PM_COL_TOOK) { if (r->dur_ns) took_text(r->dur_ns, buf, cap); }
    else if (col == PM_COL_TID) snprintf(buf, cap, "%d", r->tid);
    else if (pm_column_field(col) >= 0) pm_field(r, pm_column_field(col), buf, cap);
    return buf;
}

// The class's colour is a theme ACTION ROLE, so it follows the theme:
// File the navigation blue, Settings the edit violet, and so on.
uint32_t pm_class_colour(int cls) {
    static const int ROLE[PMON_CLASS_COUNT] = {
        [PMON_CLASS_FILE] = UTHEME_ACT_NAV, [PMON_CLASS_PROCESS] = UTHEME_ACT_CREATE,
        [PMON_CLASS_SETTINGS] = UTHEME_ACT_EDIT, [PMON_CLASS_NETWORK] = UTHEME_ACT_ARRANGE,
        [PMON_CLASS_IPC] = UTHEME_ACT_VIEW,
    };
    return utheme_action(cls > 0 && cls < PMON_CLASS_COUNT ? ROLE[cls] : UTHEME_ACT_NONE);
}

// The longest any column is: a rename's two paths beside each other.
#define TEXT_MAX (2 * PMON_STR_MAX + 16)

size_t pm_row_text(const struct pmon_rec *r, char *buf, size_t cap) {
    static const int ORDER[] = { PM_COL_TIME, PM_COL_PROCESS, PM_COL_PID, PM_COL_TID, PM_COL_CLASS,
                                 PM_COL_OP, PM_COL_PATH, PM_COL_RESULT, PM_COL_DETAIL, PM_COL_TOOK };
    static char col[TEXT_MAX];
    size_t len = 0;
    if (cap) buf[0] = '\0';
    for (size_t i = 0; i < sizeof ORDER / sizeof ORDER[0]; i++) {
        pm_column(r, ORDER[i], col, sizeof col);
        int n = snprintf(buf + len, len < cap ? cap - len : 0, "%s%s", i ? "\t" : "", col);
        if (n > 0) len += (size_t)n;
    }
    return len;
}

int pm_row_has(const struct pmon_rec *r, const char *q) {
    static const int F[] = { PM_F_PROCESS, PM_F_PID, PM_F_OPERATION, PM_F_PATH, PM_F_RESULT, PM_F_DETAIL };
    static char buf[TEXT_MAX];
    if (!q[0]) return 0;
    for (size_t i = 0; i < sizeof F / sizeof F[0]; i++)
        if (strcasestr(pm_field(r, F[i], buf, sizeof buf), q)) return 1;
    return 0;
}

// --- which events show -----------------------------------------------------------

// One buffer per field: the match may hold one field's text while it asks another's.
static char g_val[PM_F_COUNT][TEXT_MAX];

static const char *value_of(int field, void *ctx) {
    if (field < 0 || field >= PM_F_COUNT) return "";
    return pm_field(ctx, field, g_val[field], sizeof g_val[field]);
}

static int shown(const struct pmon_rec *r) {
    if (g_pm_class && r->cls != g_pm_class) return 0;
    return uui_filterbar_match(&g_pm_filters, value_of, (void *)r);
}

static int push(uint64_t ev) {
    if (g_vstart + g_vn == g_vcap) {
        if (g_vstart && g_vstart >= g_vn) {
            memmove(g_view, g_view + g_vstart, g_vn * sizeof *g_view);
            g_vstart = 0;
        } else {
            size_t cap = g_vcap ? g_vcap * 2 : 4096;
            uint64_t *n = realloc(g_view, cap * sizeof *n);
            if (!n) return 0;
            g_view = n;
            g_vcap = cap;
        }
    }
    g_view[g_vstart + g_vn++] = ev;
    return 1;
}

void pm_view_rebuild(void) {
    pm_view_clear();
    for (uint64_t ev = pm_store_first(); ev < pm_store_end(); ev++) {
        const struct pmon_rec *r = pm_store_get(ev);
        if (r && shown(r) && !push(ev)) break;
    }
}

int pm_view_append(uint64_t ev) {
    const struct pmon_rec *r = pm_store_get(ev);
    return r && shown(r) && push(ev);
}

int pm_view_trim(void) {
    uint64_t first = pm_store_first();
    int gone = 0;
    while (g_vn && g_view[g_vstart] < first) { g_vstart++; g_vn--; gone++; }
    if (!g_vn) g_vstart = 0;
    return gone;
}

// --- the Properties pane ----------------------------------------------------------

void pm_props_fill(struct uui_props *p, uint64_t ev) {
    static char a[TEXT_MAX], b[96];
    const struct pmon_rec *r = pm_store_get(ev);
    uui_props_begin(p, 0);
    if (!r) return;
    int s = uui_props_section(p, upmon_op_name(r, b, sizeof b), UUI_PROPS_PLAIN);
    uui_props_set_action(p, s, "Copy");
    upmon_path(r, a, sizeof a);
    if (a[0]) uui_props_row(p, "Path", "%s", a);
    upmon_result(r, b, sizeof b);
    const char *code = upmon_failed(r) ? sys_errname((int)-r->result) : 0;
    if (code && strcmp(code, b)) uui_props_row(p, "Result", "%s (%s)", b, code);
    else if (!upmon_failed(r) && r->op < PMON_OP_EXIT && r->result > 0)
        uui_props_row(p, "Result", "%s, returned %ld", b, (long)r->result);
    else uui_props_row(p, "Result", "%s", b);
    upmon_detail(r, a, sizeof a);
    if (a[0]) uui_props_row(p, "Detail", "%s", a);

    uui_props_section(p, "Event", UUI_PROPS_PLAIN);
    wall_time(r->time_ns, a, sizeof a, 1);
    uui_props_row(p, "Time", "%s", a);
    if (r->dur_ns) {
        took_text(r->dur_ns, a, sizeof a);
        uui_props_row(p, "Took", "%s%s", a, (r->flags & PMON_F_PARKED) ? ", waited" : "");
    }
    uui_props_row(p, "Class", "%s", upmon_class_name(r->cls));
    if (r->op == PMON_OP_EXIT) uui_props_row(p, "Event", "The process ended");
    else if (r->op == PMON_OP_IMAGE) uui_props_row(p, "Event", "An executable file was mapped");
    else uui_props_row(p, "Syscall", "%s (%u)", utrace_name(r->op), (unsigned)r->op);
    uui_props_row(p, "Thread", "%d", r->tid);
    uui_props_row(p, "Number", "%llu", (unsigned long long)ev);

    // A COPY: naming the parent may grow the table under the pointer.
    const struct upmon_proc *got = upmon_procs_at(&g_pm_procs, pm_rec_slot(r));
    if (!got) return;
    struct upmon_proc pr = *got;
    uui_props_section(p, "Process", UUI_PROPS_PLAIN);
    uui_props_row(p, "Name", "%s (%d)", pr.name, r->tgid);
    if (pr.program[0]) uui_props_row(p, "Program", "%s", pr.program);
    if (pr.ppid > 0) uui_props_row(p, "Parent", "%s (%d)", upmon_procs_name(&g_pm_procs, pr.ppid), pr.ppid);
    if (pr.uid >= 0) {
        struct passwd *pw = getpwuid((uid_t)pr.uid);
        if (pw) uui_props_row(p, "User", "%s (%d)", pw->pw_name, pr.uid);
        else uui_props_row(p, "User", "%d", pr.uid);
    }
    if (pr.started_ns) {
        wall_time(pr.started_ns, a, sizeof a, 0);
        uui_props_row(p, "Started", "%s", a);
    }
    if (pr.exited) uui_props_row(p, "Ended", "Status %ld", (long)pr.status);
}
