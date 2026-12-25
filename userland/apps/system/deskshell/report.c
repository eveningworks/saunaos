// `diag start menu`: the Start menu as it is laid out, for a test. What it
// DRAWS -- the sidebar's folders and actions, the open folder's apps (or the
// search results), the search field -- and an `apps` list of every entry with
// the folder it is in, so a test finds which folder to click without knowing
// the layout. In the WINDOW's coordinates: tools/lib/gui_debug.py adds where
// the compositor has it (`gui shell`).
#include "deskshell_internal.h"
#include "start_menu.h"
#include "start_cascade.h"
#include "cards.h"
#include "winlist.h"
#include "bar.h"
#include "desk.h"
#include "base/uappreg.h"
#include "base/ustartstore.h"
#include "diag_abi.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *g_out;
static int g_len, g_cap;

static void put(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void put(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(g_out + g_len, (size_t)(g_cap - g_len), fmt, ap);
    va_end(ap);
    g_len = n < 0 ? g_len : n >= g_cap - g_len ? g_cap - 1 : g_len + n;
}

// A string's contents: what is typed may hold a quote.
static const char *esc(const char *s) {
    static char buf[4][256];
    static int k;
    char *o = buf[k = (k + 1) & 3];
    int n = 0;
    for (; *s && n < (int)sizeof buf[0] - 3; s++) {
        if (*s == '"' || *s == '\\') o[n++] = '\\';
        o[n++] = *s;
    }
    o[n] = '\0';
    return o;
}

static const char *kind_name(int kind) {
    static const char *const NAME[] = {
        [START_ROW_CATEGORY] = "category", [START_ROW_ACTION] = "action",   [START_ROW_APP] = "app",
        [START_ROW_DESC] = "desc",         [START_ROW_SEARCH] = "search",   [START_ROW_SETTINGS] = "settings",
        [START_ROW_HEADER] = "header",     [START_ROW_SETTING] = "setting", [START_ROW_SUM] = "sum",
        [START_ROW_MORE] = "more",         [START_ROW_ENTRY] = "entry",
    };
    return NAME[kind];
}

static void menu(void) {
    // Closed, it is what the next opening will show.
    if (!start_menu_open && start_store_stale()) { start_store_load(); start_menu_changed(); }
    int x, y, w, h, item_h, first = 0, listed = 0, total;
    start_menu_geometry(&x, &y, &w, &h, &item_h);
    total = start_menu_row_count();
    start_menu_scroll_state(&first, &listed);
    put("{\"open\":%s,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"item_h\":%d,\"category\":\"%s\",\"query\":\"%s\","
        "\"scroll\":%d,\"listed\":%d,\"description\":\"%s\",\"rows\":[",
        start_menu_open ? "true" : "false", x, y, w, h, item_h, esc(start_menu_category()),
        esc(start_menu_query()), first, listed, esc(start_menu_description()));
    int ty, th, wide;
    if (start_menu_scrollbar(&x, &y, &w, &h, &ty, &th, &wide))
        // cx/cy like every row: a tool walking the rows moves to each.
        put("{\"label\":\"\",\"kind\":\"scrollbar\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d,"
            "\"thumb_y\":%d,\"thumb_h\":%d,\"wide\":%s,\"grow\":%d}%s",
            x, y, w, h, x + w / 2, y + h / 2, ty, th, wide ? "true" : "false", start_menu_scrollbar_grow(),
            total ? "," : "");
    for (int i = 0; i < total; i++) {
        const char *label;
        int kind, sel, ix, iy, isz;
        if (!start_menu_row_info(i, &label, &kind, &x, &y, &w, &h, &sel)) break;
        put("%s{\"label\":\"%s\",\"kind\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d,"
            "\"selected\":%s", i ? "," : "", esc(label), kind_name(kind), x, y, w, h, x + w / 2, y + h / 2,
            sel ? "true" : "false");
        // The icon's box from the menu itself: a test that worked it out from
        // the row went on sampling the old place when it moved.
        if (start_menu_row_icon(i, &ix, &iy, &isz)) put(",\"icon\":{\"x\":%d,\"y\":%d,\"sz\":%d}", ix, iy, isz);
        put("}");
    }
    put("],\"layout\":\"%s\",", start_menu_is_column() ? "menu" : "panel");
    if (g_len < g_cap) g_len += start_cascade_report(g_out + g_len, g_cap - g_len);
    put(",\"apps\":[");
    int apps = gui_app_visible_count(GUI_SHOW_STARTMENU);
    for (int i = 0; i < apps; i++) {
        const struct gui_app *a = gui_app_visible_at(GUI_SHOW_STARTMENU, i);
        put("%s{\"label\":\"%s\",\"cat\":\"%s\",\"id\":\"%s\",\"pinned\":%s,\"runs\":%u}", i ? "," : "", esc(a->name),
            esc(gui_app_cat_label_for(a->category)), a->app_id, start_store_is_pinned(a->app_id) ? "true" : "false",
            (unsigned)start_store_launch_count(a->app_id));
    }
    put("],\"recent_shown\":[");
    const char *r;
    for (int i = 0; (r = start_menu_recent_shown(i)); i++) put("%s\"%s\"", i ? "," : "", esc(r));
    put("]}\r\n");
}

// `diag start menu`, `diag start cards NAME` (cards.c), `diag start
// windows` and `diag start win ...` (winlist.c), `diag start bar` and
// `diag start taskbar` (bar.c), `diag start desk` and `diag start icons N` (desk.c).
int report_answer(const struct diag_msg *ask, char *out, int cap) {
    if (!strncmp(ask->text, "cards ", 6)) return cards_report(ask->text + 6, out, cap);
    if (!strcmp(ask->text, "windows")) return winlist_report(out, cap);
    if (!strcmp(ask->text, "bar")) return bar_report(out, cap);
    if (!strcmp(ask->text, "desk")) return desk_report(out, cap);
    if (!strncmp(ask->text, "icons ", 6)) return desk_icons_report(atoi(ask->text + 6), out, cap);
    if (!strcmp(ask->text, "taskbar")) return bar_taskbar_report(out, cap);
    if (!strncmp(ask->text, "win ", 4)) return winlist_lever(ask->text + 4, out, cap);
    if (strcmp(ask->text, "menu")) return -1;
    g_out = out;
    g_cap = cap;
    g_len = 0;
    menu();
    return g_len;
}
