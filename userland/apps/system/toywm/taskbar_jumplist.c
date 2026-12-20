// A taskbar button's jump list -- see taskbar_jumplist.h.
#include "taskbar_jumplist.h"
#include "wm_internal.h"
#include "context_menu.h"
#include "base/uappreg.h"
#include "wm_recent.h"
#include "wm_spawn.h"
#include "wm_taskbar.h"
#include "base/ufiletype.h"
#include "base/ugrow.h"
#include "ui/utheme.h"
#include "kpath.h"
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

#define JL_RECENT 5   // Windows' and Plasma's default; the pinned are all shown
#define JL_TASKS  8   // past it an entry's actions go unlisted

// What the open list was built from, and where -- a pin's button or a
// Delete reopens it in place. The app is held by its AppId and looked up
// again on a click: a registry reload frees the entry.
static struct {
    char *app_id;
    char **path;   // the pinned files, then the recent ones
    int npath, npinned, path_cap;
    int window;    // the menu is a window's (taskbar_jumplist_showing)
    int what, idx, mx, my;
} g_jl;

// Tasks, two headers, the files, a rule, the app and Pin or Pin and More,
// a rule and two Close rows.
static struct context_menu_item *g_rows;
static int g_rows_cap;
static struct context_menu_item g_more[8];
static struct context_menu_item g_file_rows[5];

#define SLOT(k) ((void *)(intptr_t)(k))
static int slot(void *ctx) { return (int)(intptr_t)ctx; }
static const char *jl_path(void *ctx) {
    int k = slot(ctx);
    return k >= 0 && k < g_jl.npath ? g_jl.path[k] : 0;
}

static const struct gui_app *jl_app(void) {
    return g_jl.app_id ? gui_app_by_id(GUI_SHOW_ALL, g_jl.app_id) : 0;
}

static void run_task(void *ctx) {
    const struct gui_app *app = jl_app();
    int k = slot(ctx);
    if (app && k < app->task_count) open_app_line(app, app->tasks[k].exec, 0);
}

static void open_recent(void *ctx) {
    const struct gui_app *app = jl_app();
    const char *path = jl_path(ctx);
    if (!app || !path) return;
    open_app_line(app, app->exec_path, path);
    wm_recent_add(path, app->name);   // to the top, as opening it anywhere does
}

// The File Manager in the file's folder (files.c takes a file and opens
// where it is).
static void open_location(void *ctx) {
    const char *path = jl_path(ctx);
    char *argv[] = { "/bin/wm/apps/files", (char *)path, 0 };   // ONE argument, spaces and all
    if (path) wm_spawn_argv(argv, 0, 0, 0);
}

static void forget_recent(void *ctx) {
    const char *path = jl_path(ctx);
    if (path) wm_recent_forget(path);
}

static void set_pin(void *ctx, int on) {
    const struct gui_app *app = jl_app();
    const char *path = jl_path(ctx);
    if (app && path) wm_recent_pin(path, app->name, on);
}
static void pin_file(void *ctx) { set_pin(ctx, 1); }
static void unpin_file(void *ctx) { set_pin(ctx, 0); }

static void reopen(void);   // below

// A row's button and Delete leave the list up, reopened with the file
// moved: Windows' jump list does the same.
static void pin_file_here(void *ctx) { pin_file(ctx); reopen(); }
static void unpin_file_here(void *ctx) { unpin_file(ctx); reopen(); }
static void forget_recent_here(void *ctx) { forget_recent(ctx); reopen(); }

static void open_app_row(void *ctx) {
    (void)ctx;
    const struct gui_app *app = jl_app();
    if (app) open_app(app);
}

static void pin_toggle(void *ctx) {
    (void)ctx;
    const struct gui_app *app = jl_app();
    if (app) taskbar_pin_toggle((void *)app);
}

// A file row's own right-click, in place of the list: Windows' Open /
// Pin / Remove for a recent file, Open / Unpin for a pinned one.
static void file_menu(void *ctx, int x, int y) {
    int n = 0, pinned = slot(ctx) < g_jl.npinned;
    g_file_rows[n++] = (struct context_menu_item){ .label = "Open", .on_select = open_recent,
                                                   .ctx = ctx, .icon = "tb-open",
                                                   .tint = UTHEME_ACT_NAV };
    g_file_rows[n++] = (struct context_menu_item){ .label = "Open file location",
                                                   .on_select = open_location, .ctx = ctx,
                                                   .icon = "tb-goto" };
    g_file_rows[n++] = (struct context_menu_item){ .separator = 1 };
    if (pinned) {
        g_file_rows[n++] = (struct context_menu_item){ .label = "Unpin from this list",
                                                       .on_select = unpin_file, .ctx = ctx,
                                                       .icon = "tb-unpin" };
    } else {
        g_file_rows[n++] = (struct context_menu_item){ .label = "Pin to this list",
                                                       .on_select = pin_file, .ctx = ctx,
                                                       .icon = "tb-pin" };
        g_file_rows[n++] = (struct context_menu_item){ .label = "Remove from this list",
                                                       .on_select = forget_recent, .ctx = ctx,
                                                       .icon = "tb-delete" };
    }
    g_jl.window = 0;   // no longer the window's menu
    context_menu_open_at(x, y, g_file_rows, n);
}

static void reset(const struct gui_app *app) {
    free(g_jl.app_id);
    for (int i = 0; i < g_jl.npath; i++) free(g_jl.path[i]);
    g_jl.app_id = strdup(app->app_id);
    g_jl.npath = g_jl.npinned = 0;
    g_jl.window = 0;
}

// COPIED: the cache's strings go with its next read, the menu may not.
static void keep_path(const char *path) {
    if (!UGROW(g_jl.path, g_jl.path_cap, g_jl.npath + 1)) return;
    if ((g_jl.path[g_jl.npath] = strdup(path))) g_jl.npath++;
}

static int is_pinned(const char *path) {
    for (int i = 0; i < g_jl.npinned; i++)
        if (!k_strcmp(g_jl.path[i], path)) return 1;
    return 0;
}

// Gathers the pinned files, then the newest JL_RECENT others. 0 when out
// of memory.
static int gather(const struct gui_app *app) {
    int cap = 8, n;
    const char **got = 0;
    for (;;) {   // as many pins as there are
        const char **grown = realloc(got, sizeof *got * (size_t)cap);
        if (!grown) { free(got); return 0; }
        got = grown;
        if ((n = wm_recent_pinned_of(app->name, got, cap)) < cap) break;
        cap *= 2;
    }
    for (int k = 0; k < n; k++) keep_path(got[k]);
    g_jl.npinned = g_jl.npath;
    // A pinned file is not listed again under Recent: ask for that many more.
    int want = JL_RECENT + g_jl.npinned;
    const char **grown = realloc(got, sizeof *got * (size_t)want);
    if (!grown) { free(got); return 0; }
    got = grown;
    n = wm_recent_of(app->name, got, want);
    for (int k = 0, shown = 0; k < n && shown < JL_RECENT; k++)
        if (!is_pinned(got[k])) { keep_path(got[k]); shown++; }
    free(got);
    return 1;
}

static void file_row(struct context_menu_item *row, int k) {
    int pinned = k < g_jl.npinned;
    *row = (struct context_menu_item){ .label = k_path_basename(g_jl.path[k]),
                                       .on_select = open_recent, .ctx = SLOT(k),
                                       .icon = ufiletype_icon(g_jl.path[k], 0),
                                       .on_secondary = file_menu,
                                       .button_icon = pinned ? "tb-unpin" : "tb-pin",
                                       .button_tip = pinned ? "Unpin from this list" : "Pin to this list",
                                       .on_button = pinned ? unpin_file_here : pin_file_here,
                                       .on_delete = pinned ? unpin_file_here : forget_recent_here };
}

// What the list is for: a pin with no window, one window's button, or a
// collapsed button standing for every window of the app.
enum jl_for { JL_PIN, JL_WINDOW, JL_GROUP };

static void jl_open(const struct gui_app *app, int idx, enum jl_for what, int mx, int my) {
    if (!app || !app->app_id) return;
    // A REOPEN FREES WHAT THE OPEN LIST'S LABELS POINT AT: from here on, a
    // failure takes the list down rather than leave it drawing freed names.
    reset(app);
    if (!g_jl.app_id || !gather(app)) goto fail;
    g_jl.what = what;
    g_jl.idx = idx;
    g_jl.mx = mx;
    g_jl.my = my;
    int rows = JL_TASKS + 2 + g_jl.npath + 8;
    if (!UGROW(g_rows, g_rows_cap, rows)) goto fail;
    int n = 0;
    for (int k = 0; k < app->task_count && k < JL_TASKS; k++)
        g_rows[n++] = (struct context_menu_item){ .label = app->tasks[k].name, .on_select = run_task,
                                                  .ctx = SLOT(k),
                                                  .icon = app->tasks[k].icon[0] ? app->tasks[k].icon : 0 };
    for (int k = 0; k < g_jl.npath; k++) {
        if (k == 0 && g_jl.npinned)
            g_rows[n++] = (struct context_menu_item){ .label = "Pinned", .header = 1 };
        if (k == g_jl.npinned)
            g_rows[n++] = (struct context_menu_item){ .label = "Recent Files", .header = 1 };
        file_row(&g_rows[n++], k);
    }
    if (n) g_rows[n++] = (struct context_menu_item){ .separator = 1 };
    if (what == JL_PIN)   // the app itself, where a window's rows go
        g_rows[n++] = (struct context_menu_item){ .label = app->name, .on_select = open_app_row,
                                                  .icon = app->icon_name[0] ? app->icon_name : 0 };
    g_rows[n++] = (struct context_menu_item){ .label = taskbar_pin_label(app), .on_select = pin_toggle,
                                              .icon = "tb-pin" };
    if (what == JL_WINDOW) {
        int m = wm_window_ops_rows(idx, g_more);
        g_rows[n++] = (struct context_menu_item){ .label = "More", .sub = g_more, .sub_count = m,
                                                  .icon = "tb-window" };
        g_rows[n++] = (struct context_menu_item){ .separator = 1 };
        n += wm_window_close_rows(idx, g_rows + n);
    } else if (what == JL_GROUP) {
        // No window's controls: which window would they act on?
        struct context_menu_item all;
        if (wm_app_close_all_row(idx, &all)) {
            g_rows[n++] = (struct context_menu_item){ .separator = 1 };
            g_rows[n++] = all;
        }
    }
    g_jl.window = what != JL_PIN;   // its window closing takes the list down
    context_menu_open_at(mx, my, g_rows, n);
    return;
fail:
    if (g_rows && context_menu_showing(g_rows)) context_menu_close();
}

static void reopen(void) {
    jl_open(jl_app(), g_jl.idx, (enum jl_for)g_jl.what, g_jl.mx, g_jl.my);
}

void taskbar_jumplist_open(const struct gui_app *app, int idx, int mx, int my) {
    jl_open(app, idx, idx < 0 ? JL_PIN : JL_WINDOW, mx, my);
}

void taskbar_jumplist_open_group(const struct gui_app *app, int first, int mx, int my) {
    jl_open(app, first, JL_GROUP, mx, my);
}

int taskbar_jumplist_showing(void) {
    return g_jl.window && context_menu_showing(g_rows);
}
