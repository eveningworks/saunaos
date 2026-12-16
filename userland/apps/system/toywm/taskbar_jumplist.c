// A taskbar button's jump list -- see taskbar_jumplist.h.
#include "taskbar_jumplist.h"
#include "wm_internal.h"
#include "context_menu.h"
#include "gui_apps.h"
#include "wm_recent.h"
#include "wm_spawn.h"
#include "wm_taskbar.h"
#include "base/ufiletype.h"
#include "ui/utheme.h"
#include "kpath.h"
#include <stdlib.h>
#include <string.h>

#define JL_RECENT 5   // Windows' and Plasma's default
#define JL_TASKS  8   // past it an entry's actions go unlisted

// What the open list was built from. The app is held by its AppId and
// looked up again on a click: a registry reload frees the entry.
static struct {
    char *app_id;
    char *path[JL_RECENT];
    int nrecent;
    int window;   // the menu is a window's (taskbar_jumplist_showing)
} g_jl;
static const int SLOT[JL_TASKS > JL_RECENT ? JL_TASKS : JL_RECENT] = { 0, 1, 2, 3, 4, 5, 6, 7 };

// Tasks, the header, five files, a rule, the app and Pin or Pin and More,
// a rule and two Close rows.
static struct context_menu_item g_rows[JL_TASKS + 1 + JL_RECENT + 6];
static struct context_menu_item g_more[8];
static struct context_menu_item g_file_rows[4];

static const struct gui_app *jl_app(void) {
    return g_jl.app_id ? gui_app_by_id(GUI_SHOW_ALL, g_jl.app_id) : 0;
}

static void run_task(void *ctx) {
    const struct gui_app *app = jl_app();
    int k = *(const int *)ctx;
    if (app && k < app->task_count) open_app_line(app, app->tasks[k].exec, 0);
}

static void open_recent(void *ctx) {
    const struct gui_app *app = jl_app();
    const char *path = g_jl.path[*(const int *)ctx];
    if (!app || !path) return;
    open_app_line(app, app->exec_path, path);
    wm_recent_add(path, app->name);   // to the top, as opening it anywhere does
}

// The File Manager in the file's folder (files.c takes a file and opens
// where it is).
static void open_location(void *ctx) {
    const char *path = g_jl.path[*(const int *)ctx];
    char *argv[] = { "/bin/wm/apps/files", (char *)path, 0 };   // ONE argument, spaces and all
    if (path) wm_spawn_argv(argv, 0, 0, 0);
}

static void forget_recent(void *ctx) {
    const char *path = g_jl.path[*(const int *)ctx];
    if (path) wm_recent_forget(path);
}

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

static void file_menu(void *ctx, int x, int y) {
    int n = 0;
    g_file_rows[n++] = (struct context_menu_item){ .label = "Open", .on_select = open_recent,
                                                   .ctx = ctx, .icon = "tb-open",
                                                   .tint = UTHEME_ACT_NAV };
    g_file_rows[n++] = (struct context_menu_item){ .label = "Open file location",
                                                   .on_select = open_location, .ctx = ctx,
                                                   .icon = "tb-goto" };
    g_file_rows[n++] = (struct context_menu_item){ .separator = 1 };
    g_file_rows[n++] = (struct context_menu_item){ .label = "Remove from this list",
                                                   .on_select = forget_recent, .ctx = ctx,
                                                   .icon = "tb-delete" };
    g_jl.window = 0;   // no longer the window's menu
    context_menu_open_at(x, y, g_file_rows, n);
}

static void reset(const struct gui_app *app) {
    free(g_jl.app_id);
    for (int i = 0; i < g_jl.nrecent; i++) free(g_jl.path[i]);
    memset(&g_jl, 0, sizeof g_jl);
    g_jl.app_id = strdup(app->app_id);
}

// What the list is for: a pin with no window, one window's button, or a
// collapsed button standing for every window of the app.
enum jl_for { JL_PIN, JL_WINDOW, JL_GROUP };

static void jl_open(const struct gui_app *app, int idx, enum jl_for what, int mx, int my) {
    if (!app || !app->app_id) return;
    reset(app);
    if (!g_jl.app_id) return;
    int n = 0;
    for (int k = 0; k < app->task_count && k < JL_TASKS; k++)
        g_rows[n++] = (struct context_menu_item){ .label = app->tasks[k].name, .on_select = run_task,
                                                  .ctx = (void *)&SLOT[k],
                                                  .icon = app->tasks[k].icon[0] ? app->tasks[k].icon : 0 };
    // COPIED: the cache's strings go with its next read, the menu may not.
    const char *recent[JL_RECENT];
    int nr = wm_recent_of(app->name, recent, JL_RECENT);
    for (int k = 0; k < nr; k++)
        if ((g_jl.path[g_jl.nrecent] = strdup(recent[k]))) g_jl.nrecent++;
    if (g_jl.nrecent) g_rows[n++] = (struct context_menu_item){ .label = "Recent Files", .header = 1 };
    for (int k = 0; k < g_jl.nrecent; k++)
        g_rows[n++] = (struct context_menu_item){ .label = k_path_basename(g_jl.path[k]),
                                                  .on_select = open_recent, .ctx = (void *)&SLOT[k],
                                                  .icon = ufiletype_icon(g_jl.path[k], 0),
                                                  .on_secondary = file_menu };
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
