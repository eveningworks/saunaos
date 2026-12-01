// Process Monitor -- what every process asks the system, live: its file,
// process, settings, network and IPC calls with the path, the result and
// how long each took. Sysinternals' Process Monitor in shape (layout P2,
// docs/design/procmon-design.md): class chips with counts and the filter
// pills over the event table, the selected event's Properties on the right.
//
// THE SOURCE IS THE MONITOR RING (base/upmon.h): one claimer at a time, an
// administrator's, so the program elevates itself first, as Disks does. A
// timer drains the ring ten times a second (the maintainer's pick: with a
// monitor armed the machine is never quiet, so a wakeword would wake it as
// often), into the store (pm_store.c), whose size is the history option.
//
// LAID OUT HERE, not in procmon.ui: the chips and the filter pills wrap, so
// their heights are asked at the width each gets (uui_*_height_for()).
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "rt/sys.h"
#include "keyboard.h"
#include "ui/uapp.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_builder.h"
#include "ui/uui_menubar.h"
#include "ui/uui_toolbar.h"
#include "ui/uui_chips.h"
#include "ui/uui_filterbar.h"
#include "ui/uui_findbar.h"
#include "ui/uui_textbox.h"
#include "ui/uui_table.h"
#include "ui/uui_props.h"
#include "ui/uui_statusbar.h"
#include "ui/uui_focus.h"
#include "ui/uui_ctxmenu.h"
#include "ui/uui_prefs.h"
#include "ui/uui_route.h"
#include "ui/uui_primitives.h"   // uui_hit
#include "base/ulog.h"
#include "base/unum.h"
#include "base/upriv.h"
#include "base/uutf8.h"
#include "media/uclip.h"
#include "pm_internal.h"

#define RING_KIB  4096   // the kernel's ring: ~30 000 events between two drains
#define TICK_MS   100    // the drain, while capturing
#define IDLE_MS   500    // paused: tooltips only

enum { ID_MENU = 1, ID_TOOLBAR, ID_CHIPS, ID_FILTERS, ID_FIND, ID_TABLE, ID_PROPS, ID_STATUS };

enum {
    CMD_CAPTURE = 1, CMD_OPTIONS, CMD_EXIT, CMD_COPY, CMD_COPY_ALL, CMD_FIND, CMD_FIND_NEXT,
    CMD_FIND_PREV, CMD_CLEAR, CMD_ADD_FILTER, CMD_INCLUDE_PROC, CMD_EXCLUDE_PROC, CMD_CLEAR_FILTERS,
    CMD_AUTOSCROLL, CMD_PROPS,
    CMD_INCLUDE, CMD_EXCLUDE, CMD_COPY_CELL,   // the row menu's, about the cell under it
};

static const struct uui_builder_name NAMES[] = {
    { "capture", CMD_CAPTURE }, { "options", CMD_OPTIONS }, { "exit", CMD_EXIT },
    { "copy", CMD_COPY }, { "copy_all", CMD_COPY_ALL }, { "find", CMD_FIND },
    { "find_next", CMD_FIND_NEXT }, { "find_prev", CMD_FIND_PREV }, { "clear", CMD_CLEAR },
    { "add_filter", CMD_ADD_FILTER }, { "include_process", CMD_INCLUDE_PROC },
    { "exclude_process", CMD_EXCLUDE_PROC }, { "clear_filters", CMD_CLEAR_FILTERS },
    { "autoscroll", CMD_AUTOSCROLL }, { "properties", CMD_PROPS },
};

static const struct uui_toolbar_item TB_ITEMS[] = {
    { "tb-play",   "Capture events (Ctrl+E)",      CMD_CAPTURE,    "Capture",    0, "Ctrl+E", UTHEME_ACT_CREATE },
    { "tb-down",   "Keep the newest event in view", CMD_AUTOSCROLL, "Autoscroll", 0, 0,        UTHEME_ACT_VIEW },
    { "tb-delete", "Clear the events",             CMD_CLEAR,      "Clear",      0, 0,        UTHEME_ACT_DANGER },
    UUI_TOOLBAR_SEP,
    { "tb-plus",   "Add a filter",                 CMD_ADD_FILTER, "Filter",     0, 0,        UTHEME_ACT_NAV },
    { "tb-find",   "Find in the events (Ctrl+F)",  CMD_FIND,       0,            0, "Ctrl+F", UTHEME_ACT_VIEW },
    { "tb-pane",   "Show the selected event's properties", CMD_PROPS, "Properties", UUI_TB_END, 0, UTHEME_ACT_ARRANGE },
};

static const struct uui_table_column COLS[PM_COLS] = {
    [PM_COL_TIME]    = { "Time", 12, UUI_TALIGN_LEFT, "time", 0 },
    [PM_COL_PROCESS] = { "Process", 13, UUI_TALIGN_LEFT, "process", 0 },
    [PM_COL_PID]     = { "PID", 6, UUI_TALIGN_RIGHT, "pid", 0 },
    [PM_COL_OP]      = { "Operation", 13, UUI_TALIGN_LEFT, "operation", 0 },
    [PM_COL_PATH]    = { "Path", 0, UUI_TALIGN_LEFT, "path", 0 },
    [PM_COL_RESULT]  = { "Result", 19, UUI_TALIGN_LEFT, "result", 0 },
    [PM_COL_TOOK]    = { "Took", 9, UUI_TALIGN_RIGHT, "took", 0 },
    [PM_COL_TID]     = { "Thread", 7, UUI_TALIGN_RIGHT, "tid", UUI_TCOL_HIDDEN },
    [PM_COL_CLASS]   = { "Class", 9, UUI_TALIGN_LEFT, "class", UUI_TCOL_HIDDEN },
    [PM_COL_DETAIL]  = { "Detail", 22, UUI_TALIGN_LEFT, "detail", UUI_TCOL_HIDDEN },
};

static const struct uui_filter_field FIELDS[PM_F_COUNT] = {
    [PM_F_PROCESS]   = { "Process", UUI_FILTER_TEXT, 0, 0 },
    [PM_F_PID]       = { "PID", UUI_FILTER_TEXT, 0, 0 },
    [PM_F_OPERATION] = { "Operation", UUI_FILTER_TEXT, 0, 0 },
    [PM_F_PATH]      = { "Path", UUI_FILTER_TEXT, 0, 0 },
    [PM_F_RESULT]    = { "Result", UUI_FILTER_TEXT, 0, 0 },
    [PM_F_DETAIL]    = { "Detail", UUI_FILTER_TEXT, 0, 0 },
    [PM_F_CLASS]     = { "Class", UUI_FILTER_ENUM, PM_CLASS_CHOICES, PM_CLASS_CHOICE_COUNT },
};

// The chips, in the mockup's order, and the class each picks.
#define CHIPS 6
static const char *const CHIP_LABELS[CHIPS] = { "All", "File", "Settings", "Process", "Network", "IPC" };
static const int CHIP_CLASS[CHIPS] = { 0, PMON_CLASS_FILE, PMON_CLASS_SETTINGS, PMON_CLASS_PROCESS,
                                       PMON_CLASS_NETWORK, PMON_CLASS_IPC };
static int g_chip_counts[CHIPS];

static struct uui_menubar g_menu;
static struct uui_toolbar g_tb;
static struct uui_chips g_chips;
static struct uui_findbar g_find;
static struct uui_table g_table;
static struct uui_props g_props;
static struct uui_statusbar g_status;

// The filter bar after the table: its editor is an overlay over the rows.
static struct uui_item g_widgets[] = {
    { .ops = &uui_menubar_ops,   .widget = &g_menu,       .id = ID_MENU,    .name = "menu" },
    { .ops = &uui_toolbar_ops,   .widget = &g_tb,         .id = ID_TOOLBAR, .name = "toolbar" },
    { .ops = &uui_chips_ops,     .widget = &g_chips,      .id = ID_CHIPS,   .name = "chips" },
    { .ops = &uui_findbar_ops,   .widget = &g_find,       .id = ID_FIND,    .name = "find", .hidden = 1 },
    { .ops = &uui_table_ops,     .widget = &g_table,      .id = ID_TABLE,   .name = "events" },
    { .ops = &uui_props_ops,     .widget = &g_props,      .id = ID_PROPS,   .name = "properties" },
    { .ops = &uui_statusbar_ops, .widget = &g_status,     .id = ID_STATUS,  .name = "status" },
    { .ops = &uui_filterbar_ops, .widget = &g_pm_filters, .id = ID_FILTERS, .name = "filters" },
};
#define W_FIND  3
#define W_PROPS 5

static struct uui_focusable g_focusables[] = {
    { &g_table, &uui_table_ops }, { &g_chips, &uui_chips_ops }, { &g_pm_filters, &uui_filterbar_ops },
};
static struct uui_focus g_focus;

static struct uapp *g_app;
static struct pm_conf g_conf;
static struct upmon g_mon;
static int g_mon_ok, g_mon_err;     // the ring started; else why not (errno)
static int g_capturing, g_autoscroll = 1, g_show_props = 1, g_find_open;
static uint64_t g_sel = UINT64_MAX; // the selected event's number
static uint64_t g_lost;             // drained but not kept: memory ran out
static int g_band_y, g_band_h;      // the chips' and filters' band, painted beneath them
static int g_ptr_x;                 // the pointer, for which cell a right-click is on
static char g_st_count[64], g_st_state[96], g_st_store[48], g_st_note[160];

// --- the selection -------------------------------------------------------------------

static const struct pmon_rec *sel_rec(void) { return g_sel == UINT64_MAX ? 0 : pm_store_get(g_sel); }

static void show_props(void) {
    if (sel_rec()) { pm_props_fill(&g_props, g_sel); return; }
    uui_props_begin(&g_props, 0);
    if (!g_mon_ok) {
        uui_props_section(&g_props, "", UUI_PROPS_NOTICE);
        uui_props_row(&g_props, 0, "%s", g_mon_err == EBUSY ? "Another monitor is running -- pmon, or a second "
                                         "Process Monitor. Close it, then start this one again."
                                         : g_mon_err == EPERM ? "Watching every process is an administrator's."
                                         : "The monitor could not start.");
        return;
    }
    uui_props_section(&g_props, "Properties", UUI_PROPS_PLAIN);
    uui_props_row(&g_props, 0, "Select an event to see what it was and which process asked.");
}

// The table's selected row follows the event, wherever trims and filters
// moved it; an event no longer shown is no longer selected.
static void place_selection(void) {
    int row = g_sel == UINT64_MAX ? -1 : pm_view_row_of(g_sel);
    g_table.selected = row;
    if (row < 0 && g_sel != UINT64_MAX) {   // filtered out, or dropped from the history
        g_sel = UINT64_MAX;
        show_props();
    }
}

static void take_selection(void) {
    uint64_t ev = pm_view_event(g_table.selected);
    if (ev == g_sel) return;
    g_sel = ev;
    show_props();
}

static void scroll_to_end(void) {
    int vis = uui_table_visible_rows(&g_table);
    int top = pm_view_rows() - (vis > 0 ? vis : 1);
    g_table.top = top > 0 ? top : 0;
}

// --- status ---------------------------------------------------------------------------

static void count_text(char *out, size_t cap, uint64_t n) {
    snprintf(out, cap, "%llu", (unsigned long long)n);
    unum_localize(out, cap, UNUM_GROUP);
}

static void update_status(void) {
    char a[32], b[32];
    count_text(a, sizeof a, (uint64_t)pm_view_rows());
    count_text(b, sizeof b, pm_store_end() - pm_store_first());
    snprintf(g_st_count, sizeof g_st_count, "%s of %s events", a, b);
    uint64_t dropped = upmon_dropped(&g_mon) + g_lost;
    if (!g_mon_ok) snprintf(g_st_state, sizeof g_st_state, "Not capturing");
    else if (dropped) {
        count_text(a, sizeof a, dropped);
        snprintf(g_st_state, sizeof g_st_state, "%s -- %s events lost", g_capturing ? "Capturing" : "Paused", a);
    } else snprintf(g_st_state, sizeof g_st_state, "%s", g_capturing ? "Capturing" : "Paused");
    size_t used = pm_store_bytes(), cap = pm_store_cap();
    snprintf(g_st_store, sizeof g_st_store, "History %zu.%zu of %zu MiB", used >> 20,
             (used & ((1u << 20) - 1)) * 10 >> 20, cap >> 20);
    unum_localize(g_st_store + 8, sizeof g_st_store - 8, 0);
    for (int i = 0; i < CHIPS; i++) {
        int n = 0;
        if (CHIP_CLASS[i]) n = pm_store_class_count(CHIP_CLASS[i]);
        else for (int c = 1; c < PMON_CLASS_COUNT; c++) n += pm_store_class_count(c);
        g_chip_counts[i] = n;
    }
}

// --- the table --------------------------------------------------------------------------

static void cell(void *ctx, int row, int col, char *out, int cap) {
    (void)ctx;
    const struct pmon_rec *r = pm_store_get(pm_view_event(row));
    if (r) pm_column(r, col, out, (size_t)cap);
    else out[0] = '\0';
}

// The class's colour before the process's name; a failure's before its result.
static uint32_t dot(void *ctx, int row, int col) {
    (void)ctx;
    const struct pmon_rec *r = pm_store_get(pm_view_event(row));
    if (!r) return 0;
    if (col == PM_COL_PROCESS) return pm_class_colour(r->cls);
    if (col == PM_COL_RESULT && upmon_failed(r)) return utheme_current()->severity[UTHEME_SEV_WARNING];
    return 0;
}

// The rows changed under the table: its count, the selection, the scroll.
static void rows_changed(int trimmed) {
    if (!g_autoscroll && trimmed) g_table.top = g_table.top > trimmed ? g_table.top - trimmed : 0;
    uui_table_set_rows(&g_table, pm_view_rows());
    place_selection();
    if (g_autoscroll) scroll_to_end();
    uui_table_set_rows(&g_table, pm_view_rows());   // clamps the scroll just set
    update_status();
}

static void find_count(void);

static void refilter(void) {
    pm_view_rebuild();
    rows_changed(0);
    if (g_find_open) find_count();
}

// --- the cell a right-click is on ---------------------------------------------------------

static int g_menu_col = -1;
static char *g_menu_value;          // its text, whole; the labels show it cut
static char g_lbl_inc[80], g_lbl_exc[80], g_lbl_copy[80];
static struct uui_menu_item g_row_menu[] = {
    UUI_MENU(g_lbl_inc, CMD_INCLUDE, 0),
    UUI_MENU(g_lbl_exc, CMD_EXCLUDE, 0),
    UUI_MENU_SEP,
    UUI_MENU(g_lbl_copy, CMD_COPY_CELL, 0),
    UUI_MENU("Copy event", CMD_COPY, "Ctrl+C"),
    UUI_MENU_SEP,
    UUI_MENU("Properties", CMD_PROPS, 0),
};

static int column_at(int x) {
    for (int c = 0; c < PM_COLS; c++) {
        if (!uui_table_column_shown(&g_table, c)) continue;
        int cx, cw;
        uui_table_column_rect(&g_table, c, &cx, &cw);
        if (x >= cx && x < cx + cw) return c;
    }
    return -1;
}

static void menu_labels(void) {
    const char *v = g_menu_value ? g_menu_value : "";
    char cut[40];
    int n = (int)strlen(v);
    // Cut BETWEEN characters: a path is UTF-8 (docs/design/utf8-design.md).
    if (n > 28) snprintf(cut, sizeof cut, "%.*s...", uutf8_cut(v, n, 26), v);
    else snprintf(cut, sizeof cut, "%s", v);
    snprintf(g_lbl_inc, sizeof g_lbl_inc, "Include '%s'", cut);
    snprintf(g_lbl_exc, sizeof g_lbl_exc, "Exclude '%s'", cut);
    snprintf(g_lbl_copy, sizeof g_lbl_copy, "Copy '%s'", cut);
}

static unsigned item_flags(int code);
static void do_command(struct uapp *a, int code);

static unsigned row_menu_flags(void *w, int code) { (void)w; return item_flags(code); }
static int row_menu_run(void *w, int code) {
    (void)w;
    if (g_app) do_command(g_app, code);
    return 0;
}

static int row_menu(void *ctx, int row, struct uui_ctxmenu_src *out) {
    (void)ctx;
    const struct pmon_rec *r = pm_store_get(pm_view_event(row));
    if (!r) return 0;
    if (g_table.selected != row) { g_table.selected = row; take_selection(); }
    g_menu_col = column_at(g_ptr_x);
    static char buf[2 * PMON_STR_MAX + 16];
    free(g_menu_value);
    g_menu_value = strdup(g_menu_col >= 0 ? pm_column(r, g_menu_col, buf, sizeof buf) : "");
    menu_labels();
    *out = (struct uui_ctxmenu_src){ 0, g_row_menu, (int)(sizeof g_row_menu / sizeof g_row_menu[0]),
                                     row_menu_flags, row_menu_run };
    if (g_app) uapp_redraw(g_app);
    return 1;
}

// --- commands ----------------------------------------------------------------------------

static void note(const char *fmt, const char *what) { snprintf(g_st_note, sizeof g_st_note, fmt, what); }

static void copy_text(const char *s, size_t n, const char *what) {
    note(uclip_set_text(s, (int)n) ? "Copied %s" : "The clipboard refused %s", what);
}

static void copy_selected(void) {
    const struct pmon_rec *r = sel_rec();
    if (!r) return;
    static char line[4 * PMON_STR_MAX + 256];
    size_t n = pm_row_text(r, line, sizeof line);
    copy_text(line, n < sizeof line ? n : sizeof line - 1, "the event");
}

// Every shown event, a line each: measured, then written into one buffer.
static void copy_all(void) {
    static char line[4 * PMON_STR_MAX + 256];
    size_t total = 0;
    int rows = pm_view_rows();
    for (int i = 0; i < rows; i++) {
        const struct pmon_rec *r = pm_store_get(pm_view_event(i));
        if (r) total += pm_row_text(r, line, sizeof line) + 1;
    }
    char *buf = malloc(total + 1);
    if (!buf) { note("%s", "Not enough memory to copy every event"); return; }
    size_t at = 0;
    for (int i = 0; i < rows; i++) {
        const struct pmon_rec *r = pm_store_get(pm_view_event(i));
        if (!r) continue;
        at += pm_row_text(r, buf + at, total + 1 - at);
        buf[at++] = '\n';
    }
    buf[at] = '\0';
    char what[48];
    count_text(what, sizeof what, (uint64_t)rows);
    strncat(what, rows == 1 ? " event" : " events", sizeof what - strlen(what) - 1);
    copy_text(buf, at, what);
    free(buf);
}

static void add_filter(int field, int rel, const char *value) {
    if (field < 0 || !value || !value[0]) return;
    if (uui_filterbar_add(&g_pm_filters, field, rel, value, 1) < 0) return;
    refilter();
}

static int drain(void);

static void set_capture(int on) {
    if (!g_mon_ok) return;
    if (upmon_classes(&g_mon, on ? PMON_CLASS_ALL : 0) < 0) return;
    // What the ring took before the pause is shown now: left in it, it
    // would land after a Clear made while paused.
    if (!on) drain();
    g_capturing = on;
    if (g_app) uapp_set_tick(g_app, on ? TICK_MS : IDLE_MS);
    update_status();
}

static void clear_events(void) {
    // What the ring holds is cleared too; its processes are still learned.
    for (const struct pmon_rec *r; g_mon_ok && (r = upmon_next(&g_mon)) != 0;)
        upmon_procs_learn(&g_pm_procs, r);
    pm_store_clear();
    pm_view_clear();
    g_sel = UINT64_MAX;
    g_lost = 0;
    rows_changed(0);
    show_props();
    if (g_find_open) find_count();
}

// --- find ----------------------------------------------------------------------------------

static void find_count(void) {
    const char *q = uui_findbar_query(&g_find);
    int m = 0, cur = 0;
    int rows = q[0] ? pm_view_rows() : 0;
    for (int i = 0; i < rows; i++) {
        const struct pmon_rec *r = pm_store_get(pm_view_event(i));
        if (r && pm_row_has(r, q)) {
            m++;
            if (i == g_table.selected) cur = m;
        }
    }
    g_find.matches = m;
    g_find.current = cur;
}

// The next shown event holding the query after the selection (before it,
// for `dir` -1), wrapping round the end.
static void find_step(int dir) {
    const char *q = uui_findbar_query(&g_find);
    int rows = pm_view_rows();
    if (!q[0] || !rows) return;
    int from = g_table.selected >= 0 ? g_table.selected : (dir > 0 ? rows - 1 : 0);
    for (int k = 1; k <= rows; k++) {
        int i = (int)(((long long)from + (long long)dir * k % rows + rows) % rows);
        const struct pmon_rec *r = pm_store_get(pm_view_event(i));
        if (r && pm_row_has(r, q)) {
            g_table.selected = i;
            take_selection();
            int vis = uui_table_visible_rows(&g_table);
            if (i < g_table.top || (vis > 0 && i >= g_table.top + vis)) g_table.top = i - (vis > 0 ? vis / 2 : 0);
            uui_table_set_rows(&g_table, rows);
            g_autoscroll = 0;   // a found event stays where the person can read it
            break;
        }
    }
    find_count();
}

// THE FIND FIELD IS NOT IN THE FOCUS RING (uui_findbar takes its keys from
// the app), so while it has the keys nothing in the ring may: Enter would
// also open the filter editor, a letter feed the table's type-ahead.
static int find_has_keys(void) { return g_find_open && g_find.field.active && g_focus.current < 0; }

static void open_find(void) {
    g_find_open = 1;
    g_widgets[W_FIND].hidden = 0;
    uui_findbar_activate(&g_find);
    uui_focus_set(&g_focus, -1);
    find_count();
}

static void close_find(void) {
    g_find_open = 0;
    g_widgets[W_FIND].hidden = 1;
}

// --- the menus' state ------------------------------------------------------------------------

static unsigned on_if(int ok) { return ok ? 0 : UUI_MI_DISABLED; }

static unsigned item_flags(int code) {
    switch (code) {   // dispatch-ok: each command's own condition
    case CMD_CAPTURE:       return !g_mon_ok ? UUI_MI_DISABLED : g_capturing ? UUI_MI_CHECKED : 0;
    case CMD_AUTOSCROLL:    return g_autoscroll ? UUI_MI_CHECKED : 0;
    case CMD_PROPS:         return g_show_props ? UUI_MI_CHECKED : 0;
    case CMD_COPY:
    case CMD_INCLUDE_PROC:
    case CMD_EXCLUDE_PROC:  return on_if(sel_rec() != 0);
    case CMD_COPY_ALL:      return on_if(pm_view_rows() > 0);
    case CMD_CLEAR:         return on_if(pm_store_end() > pm_store_first());
    case CMD_FIND_NEXT:
    case CMD_FIND_PREV:     return on_if(g_find_open && uui_findbar_query(&g_find)[0]);
    case CMD_CLEAR_FILTERS: return on_if(uui_filterbar_count(&g_pm_filters) > 0);
    case CMD_INCLUDE:
    case CMD_EXCLUDE:       return on_if(pm_column_field(g_menu_col) >= 0 && g_menu_value && g_menu_value[0]);
    case CMD_COPY_CELL:     return on_if(g_menu_value && g_menu_value[0]);
    default:                return 0;
    }
}

static const char *why(int code) {
    switch (code) {
    case CMD_CAPTURE: return g_mon_err == EBUSY ? "Another monitor is running" : "The monitor did not start";
    case CMD_COPY: case CMD_INCLUDE_PROC: case CMD_EXCLUDE_PROC: return "Select an event first";
    case CMD_CLEAR: return "Nothing captured yet";
    default: return 0;
    }
}

static void options_done(const struct pm_conf *next) {
    g_conf.history_mib = next->history_mib;
    pm_conf_save(&g_conf);
    pm_store_set_cap((size_t)g_conf.history_mib << 20);
    rows_changed(pm_view_trim());
    if (g_find_open) find_count();
    if (g_app) uapp_redraw(g_app);
}

static void do_command(struct uapp *a, int code) {
    char name[96];
    const struct pmon_rec *r = sel_rec();
    switch (code) {
    case CMD_CAPTURE:       set_capture(!g_capturing); break;
    case CMD_OPTIONS:       pm_conf_open(a, &g_conf, options_done); break;
    case CMD_EXIT:          uapp_quit(a, 0); return;
    case CMD_COPY:          copy_selected(); break;
    case CMD_COPY_ALL:      copy_all(); break;
    case CMD_FIND:          open_find(); break;
    case CMD_FIND_NEXT:     find_step(+1); break;
    case CMD_FIND_PREV:     find_step(-1); break;
    case CMD_CLEAR:         clear_events(); break;
    case CMD_ADD_FILTER:    uui_filterbar_edit(&g_pm_filters, -1); break;
    case CMD_CLEAR_FILTERS: uui_filterbar_clear(&g_pm_filters); refilter(); break;
    case CMD_INCLUDE_PROC:
    case CMD_EXCLUDE_PROC:
        if (r) add_filter(PM_F_PROCESS, code == CMD_INCLUDE_PROC ? UUI_FILTER_IS : UUI_FILTER_IS_NOT,
                          pm_field(r, PM_F_PROCESS, name, sizeof name));
        break;
    case CMD_INCLUDE:
    case CMD_EXCLUDE:
        add_filter(pm_column_field(g_menu_col), code == CMD_INCLUDE ? UUI_FILTER_IS : UUI_FILTER_IS_NOT,
                   g_menu_value);
        break;
    case CMD_COPY_CELL:
        if (g_menu_value) copy_text(g_menu_value, strlen(g_menu_value), "the value");
        break;
    case CMD_AUTOSCROLL:
        g_autoscroll = !g_autoscroll;
        if (g_autoscroll) rows_changed(0);
        break;
    case CMD_PROPS:         g_show_props = !g_show_props; break;
    default: return;
    }
    uapp_redraw(a);
}

// --- layout and drawing ----------------------------------------------------------------------

static void layout_all(int cw, int ch) {
    int mb = uui_menubar_height(&g_menu), tb = uui_toolbar_height(&g_tb), sb = uui_statusbar_height(&g_status);
    int pad = utheme_pad();
    int per = ugfx_char_advance('n') > 0 ? ugfx_char_advance('n') : 8;
    uui_menubar_set_geometry(&g_menu, 0, 0, cw, mb);
    uui_menubar_set_bounds(&g_menu, 0, 0, cw, ch);
    uui_toolbar_ops.set_geometry(&g_tb, 0, mb, cw, tb);
    uui_toolbar_set_bounds(&g_tb, 0, 0, cw, ch);

    // THE BAND: the chips, then the filter pills beside them while they
    // have a third of the width, else under them -- each as tall as it
    // wraps at the width it gets.
    int y = mb + tb, inner = cw - 2 * pad;
    int chips_w, chips_h;
    uui_chips_natural_size(&g_chips, &chips_w, &chips_h);
    int beside = chips_w + 2 * pad <= inner - inner / 3;
    if (!beside) { chips_w = inner; chips_h = uui_chips_height_for(&g_chips, inner); }
    int fx = beside ? pad + chips_w + 2 * pad : pad;
    int fw = beside ? cw - pad - fx : inner;
    int fh = uui_filterbar_height_for(&g_pm_filters, fw);
    g_band_y = y;
    y += pad / 2;
    uui_chips_set_geometry(&g_chips, pad, y, chips_w, chips_h);
    int fy = beside ? y : y + chips_h + pad / 2;
    uui_filterbar_set_geometry(&g_pm_filters, fx, fy, fw, fh);
    uui_filterbar_set_bounds(&g_pm_filters, cw, ch);
    y = (beside ? y + (chips_h > fh ? chips_h : fh) : fy + fh) + pad / 2;
    g_band_h = y - g_band_y;
    y += 1;   // the band's hairline

    if (g_find_open) {
        int w, h;
        uui_findbar_natural_size(&g_find, &w, &h);
        uui_findbar_set_geometry(&g_find, 0, y, cw, h);
        y += h;
    }
    int bottom = ch - sb;
    uui_statusbar_set_geometry(&g_status, 0, bottom, cw, sb);
    int pw = 0;
    g_widgets[W_PROPS].hidden = !g_show_props;
    if (g_show_props) {
        pw = per * 42;
        if (pw > cw / 2) pw = cw / 2;
        if (pw < cw / 4) pw = cw / 4;
        uui_props_set_geometry(&g_props, cw - pw, y, pw, bottom - y);
    }
    uui_table_ops.set_geometry(&g_table, 0, y, cw - pw - (pw ? 1 : 0), bottom - y);
}

static void on_draw(struct uapp *a, struct uapp_draw *d) {
    struct ugfx_surface *s = d->surface;
    layout_all(s->w, s->h);
    ugfx_fill_rect(s, 0, g_band_y, s->w, g_band_h, UTHEME_CHROME);
    ugfx_fill_rect(s, 0, g_band_y + g_band_h, s->w, 1, UTHEME_SEPARATOR);
    if (g_show_props) ugfx_fill_rect(s, g_props.x - 1, g_props.y, 1, g_props.h, UTHEME_SEPARATOR);
    uapp_log_layout(a, "procmon");
    const struct pmon_rec *r = sel_rec();
    char op[64] = "-", path[160] = "-", res[48] = "-", proc[64];
    if (r) { upmon_op_name(r, op, sizeof op); upmon_path(r, path, sizeof path); upmon_result(r, res, sizeof res); }
    for (char *c = res; *c; c++) if (*c == ' ') *c = '_';
    uapp_logf_layout("procmon: state capture %d autoscroll %d props %d find %d rows %d events %llu "
                     "filters %d class %d selected %lld top %d visible %d\n",
                     g_capturing, g_autoscroll, g_show_props, g_find_open, pm_view_rows(),
                     (unsigned long long)(pm_store_end() - pm_store_first()),
                     uui_filterbar_count(&g_pm_filters), g_pm_class, g_table.selected < 0 ? -1LL : (long long)g_sel,
                     g_table.top, uui_table_visible_rows(&g_table));
    int pcx = 0, pcw = 0;
    uui_table_column_rect(&g_table, PM_COL_PROCESS, &pcx, &pcw);
    uapp_logf_layout("procmon: rows rowh %d headh %d proc_x %d proc_w %d\n", uui_table_row_h(&g_table),
                     uui_table_header_h(&g_table), pcx, pcw);
    uapp_logf_layout("procmon: selected op %s proc %s result %s path %s\n", op,
                     r ? pm_field(r, PM_F_PROCESS, proc, sizeof proc) : "-", res, path);
    uapp_logf_layout("procmon: editor %d value %s\n", uui_filterbar_editing(&g_pm_filters),
                     uui_textbox_text(&g_pm_filters.value));
    uapp_logf_layout("procmon: chips %d %d %d %d %d %d store first %llu evicted %llu bytes %zu cap %zu\n",
                     g_chip_counts[0], g_chip_counts[1], g_chip_counts[2], g_chip_counts[3], g_chip_counts[4],
                     g_chip_counts[5], (unsigned long long)pm_store_first(),
                     (unsigned long long)pm_store_evicted(), pm_store_bytes(), pm_store_cap());
    uapp_logf_layout("procmon: status %s | %s | %s | %s\n", g_st_count, g_st_state, g_st_store, g_st_note);
}

// --- the drain -----------------------------------------------------------------------------

// Everything the ring holds, into the store and the view. 1 when anything came.
static int drain(void) {
    if (!g_mon_ok) return 0;
    int got = 0;
    for (const struct pmon_rec *r; (r = upmon_next(&g_mon)) != 0;) {
        upmon_procs_learn(&g_pm_procs, r);
        got = 1;
        if (!pm_store_add(r, upmon_procs_slot(&g_pm_procs, r->tgid))) { g_lost++; continue; }
        if (pm_view_append(pm_store_end() - 1) && g_find_open && uui_findbar_query(&g_find)[0] &&
            pm_row_has(pm_store_get(pm_store_end() - 1), uui_findbar_query(&g_find)))
            g_find.matches++;
    }
    if (!got) return 0;
    int gone = pm_view_trim();
    rows_changed(gone);
    if (gone && g_find_open) find_count();   // the matches among the dropped rows went too
    return 1;
}

static int on_tick(struct uapp *a) {
    (void)a;
    int redraw = uui_toolbar_tick(&g_tb);
    if (g_capturing && drain()) redraw = 1;
    return redraw;
}

// --- input ----------------------------------------------------------------------------------

static void on_widget(struct uapp *a, int id, int reason) {
    switch (id) {
    case ID_MENU: {
        int code = uui_menubar_take_code(&g_menu);
        if (code > 0) do_command(a, code);
        break;
    }
    case ID_TOOLBAR: {
        int code = uui_toolbar_take_code(&g_tb);
        if (code > 0) do_command(a, code);
        break;
    }
    case ID_CHIPS:
        if (g_chips.selected >= 0 && g_chips.selected < CHIPS && CHIP_CLASS[g_chips.selected] != g_pm_class) {
            g_pm_class = CHIP_CLASS[g_chips.selected];
            refilter();
        }
        break;
    case ID_FILTERS:
        if (uui_filterbar_take(&g_pm_filters)) refilter();
        break;
    case ID_FIND:
        if (reason == UUI_REASON_PRESS && g_find.field.active) uui_focus_set(&g_focus, -1);
        switch (uui_findbar_take(&g_find)) {
        case UUI_FIND_CHANGED: find_count(); break;
        case UUI_FIND_NEXT:    find_step(+1); break;
        case UUI_FIND_PREV:    find_step(-1); break;
        case UUI_FIND_CLOSE:   close_find(); break;
        default: break;
        }
        break;
    case ID_TABLE:
        take_selection();
        if (uui_table_take_layout_changed(&g_table) &&
            uui_table_columns_save(&g_table, g_conf.columns, (int)sizeof g_conf.columns) >= 0)
            pm_conf_save(&g_conf);
        break;
    case ID_PROPS:
        if (uui_props_take_action(&g_props) >= 0) {
            char *text = uui_props_text_dup(&g_props);
            if (text) copy_text(text, strlen(text), "the properties");
            else note("%s", "Not enough memory to copy the properties");
            free(text);
        }
        break;
    default: break;
    }
    (void)reason;
    uapp_redraw(a);
}

// A double-click on an event shows its properties, as Procmon's opens them.
static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    g_ptr_x = x;
    // A press anywhere else gives the keys back to the focus ring.
    if (g_find_open && !uui_hit(g_find.x, g_find.y, g_find.w, g_find.h, x, y))
        uui_textbox_set_active(&g_find.field, 0);
    if (!(buttons & 0x1)) return;
    if (uui_table_double_click(&g_table, x, y) >= 0 && !g_show_props) do_command(a, CMD_PROPS);
}

static void on_motion(struct uapp *a, int x, int y, unsigned buttons) {
    (void)a; (void)y; (void)buttons;
    g_ptr_x = x;
}

// The keys are a table of the commands the menus run. A Ctrl+letter is its
// control code with KEY_MOD_CTRL (Ctrl+E is 0x05), so `mods` match exactly.
#define K KEY_MOD_CTRL
static const struct { int key; unsigned mods; int cmd; } KEYS[] = {
    { 0x05, K, CMD_CAPTURE }, { 0x03, K, CMD_COPY }, { 0x06, K, CMD_FIND },
    { KEY_F3, 0, CMD_FIND_NEXT }, { KEY_F3, KEY_MOD_SHIFT, CMD_FIND_PREV },
};
#undef K

static void on_key(struct uapp *a, int key, unsigned mods) {
    int code;
    if (uui_menubar_key(&g_menu, key, &code)) {
        if (code > 0) do_command(a, code);
        uapp_redraw(a);
        return;
    }
    // The find field has the keys while it is active -- its own Ctrl+C and
    // Ctrl+V among them -- all but Find next and previous.
    if (find_has_keys() && key != KEY_F3 && uui_findbar_key(&g_find, key, mods)) {
        on_widget(a, ID_FIND, UUI_REASON_KEY);
        return;
    }
    for (unsigned k = 0; k < sizeof KEYS / sizeof KEYS[0]; k++)
        if (KEYS[k].key == key && KEYS[k].mods == (mods & (KEY_MOD_SHIFT | KEY_MOD_CTRL))) {
            do_command(a, KEYS[k].cmd);
            return;
        }
    // Tab from the find field moved into the ring: the field lets go.
    if (g_focus.current >= 0) uui_textbox_set_active(&g_find.field, 0);
    // The focus ring moved the table's selection; the pane follows it.
    take_selection();
    uapp_redraw(a);
}

// --- start ----------------------------------------------------------------------------------

static void on_open(struct uapp *a) {
    g_app = a;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    g_pm_wall_off = (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec - (int64_t)sys_monotonic_ns();
    g_mon_ok = upmon_start(&g_mon, RING_KIB, PMON_CLASS_ALL) == 0;
    g_mon_err = g_mon_ok ? 0 : errno;
    if (!g_mon_ok) ulogf("procmon: the monitor did not start: %s\n", strerror(g_mon_err));
    g_capturing = g_mon_ok;
    uapp_set_tick(a, g_capturing ? TICK_MS : IDLE_MS);
    show_props();
    rows_changed(0);
    layout_all(uapp_width(a), uapp_height(a));
}

static int on_close(struct uapp *a) {
    (void)a;
    upmon_stop(&g_mon);
    return 1;
}

static void on_size(int *w, int *h) {
    int per = ugfx_char_advance('n');
    if (per <= 0) per = 8;
    *w = per * 150;
    *h = ugfx_char_h() * 40;
}

int main(int argc, char **argv) {
    (void)argc;
    // An administrator's, as Procmon is: everything every process does.
    if (upriv_elevate_self(argv) < 0) return 1;
    struct uui_builder *ui = uui_builder_load("procmon", NAMES, (int)(sizeof NAMES / sizeof NAMES[0]));
    int bar_count;
    const struct uui_menu_item *bar = uui_builder_menu(ui, "bar", &bar_count);
    pm_conf_bind(ui);
    if (uui_builder_error(ui)) return uui_builder_run_error(ui);
    pm_conf_load(&g_conf);
    pm_store_set_cap((size_t)g_conf.history_mib << 20);
    pm_view_init();

    uui_menubar_init(&g_menu, bar, bar_count);
    g_menu.item_flags = item_flags;
    uui_toolbar_init(&g_tb, TB_ITEMS, (int)(sizeof TB_ITEMS / sizeof TB_ITEMS[0]));
    g_tb.item_flags = item_flags;
    g_tb.why = why;
    g_tb.overflow = 1;
    uui_chips_init(&g_chips, CHIP_LABELS, g_chip_counts, CHIPS, 0);
    if (uui_filterbar_init(&g_pm_filters, FIELDS, PM_F_COUNT) < 0) return 1;
    uui_findbar_init(&g_find);
    uui_table_init(&g_table, 0, 0, 0, 0, COLS, PM_COLS, cell, 0);
    uui_table_set_dot(&g_table, dot);
    uui_table_set_row_menu(&g_table, row_menu, 0);
    uui_table_set_columns_mode(&g_table, UUI_TABLE_COLS_HEADER);
    if (g_conf.columns[0]) uui_table_columns_load(&g_table, g_conf.columns);
    uui_props_init(&g_props);
    uui_statusbar_init(&g_status);
    g_status.panes[0] = (struct uui_status_pane){ .text = g_st_count, .chars = 26 };
    g_status.panes[1] = (struct uui_status_pane){ .text = g_st_state, .chars = 30 };
    g_status.panes[2] = (struct uui_status_pane){ .text = g_st_store, .chars = 24 };
    g_status.panes[3] = (struct uui_status_pane){ .text = g_st_note, .chars = 0 };
    g_status.count = 4;
    uui_focus_init(&g_focus, g_focusables, (int)(sizeof g_focusables / sizeof g_focusables[0]));
    update_status();

    struct uapp_desc desc = {
        .title        = "Process Monitor",
        .app_id       = "procmon",
        .flags        = UAPP_RESIZABLE | UAPP_SINGLE_INSTANCE,
        .on_size      = on_size,
        .min_w        = 640,
        .min_h        = 400,
        .tick_ms      = TICK_MS,
        .widgets      = g_widgets,
        .widget_count = (int)(sizeof g_widgets / sizeof g_widgets[0]),
        .focus        = &g_focus,
        .on_open      = on_open,
        .on_draw      = on_draw,
        .on_widget    = on_widget,
        .on_press     = on_press,
        .on_motion    = on_motion,
        .on_key       = on_key,
        .on_tick      = on_tick,
        .on_close     = on_close,
    };
    return uapp_run(&desc);
}
