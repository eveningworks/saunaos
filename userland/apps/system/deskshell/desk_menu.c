// The desktop's right-click menu: over an icon that icon's, over the ground the
// desktop's own. The toolkit's menu (ui/uui_ctxmenu.h) on a popup of the
// surface's, as an app's is. See desk_internal.h.
#include "desk_internal.h"
#include "base/ugrow.h"
#include "base/usetting.h"
#include "media/icon_cache.h"
#include "ui/utheme.h"
#include "ui/uui_ctxmenu.h"
#include "ui/uui_menubar.h"
#include "ui/uui_verbs.h"
#include "win_proto.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The verbs are their own codes (enum desk_verb).
enum {
    C_SIZE = 100, C_SORT = 110, C_AUTO = 120, C_SHOW, C_SETTINGS, C_BIN_SETTINGS, C_EDIT_WIDGETS, C_ADD_WIDGET,
    C_NONE,                       // a row that only opens another
    C_WIDGET = 1000, C_APP = 100000,
};

// WHAT A ROW SAYS IS COPIED: the applications and the desklets' list are both
// replaced while a menu may be up. Freed as the next one opens.
static char **g_str;
static int g_nstr, g_str_cap;
static uint32_t *g_hash;          // an application's row and a desklet's, by code
static int g_nhash, g_hash_cap;
static struct uui_menu_item *g_sub[32];   // the rows allocated for this menu
static int g_nsub;
static struct uui_menu_item g_rows[24];
static int g_n, g_x, g_y;
static int g_paste, g_several;

static const char *keep(const char *s) {
    if (!s || !s[0] || !UGROW(g_str, g_str_cap, g_nstr + 1) || !(g_str[g_nstr] = strdup(s))) return 0;
    return g_str[g_nstr++];
}
static int keep_hash(uint32_t h) {
    if (!UGROW(g_hash, g_hash_cap, g_nhash + 1)) return -1;
    g_hash[g_nhash] = h;
    return g_nhash++;
}
static struct uui_menu_item *rows(int n) {
    if (n <= 0 || g_nsub == (int)(sizeof g_sub / sizeof g_sub[0])) return 0;
    struct uui_menu_item *r = calloc((size_t)n, sizeof *r);
    if (r) g_sub[g_nsub++] = r;
    return r;
}
static void forget(void) {
    for (int i = 0; i < g_nstr; i++) free(g_str[i]);
    for (int i = 0; i < g_nsub; i++) free(g_sub[i]);
    g_nstr = g_nsub = g_nhash = g_n = 0;
}

static void add(const char *label, int code, const char *icon, uint32_t tint, const char *accel) {
    g_rows[g_n++] = (struct uui_menu_item){ .label = label, .accel = accel, .code = code, .icon = icon, .tint = tint };
}
static void line(void) { g_rows[g_n++] = (struct uui_menu_item){ .label = 0 }; }
static void strip(const char *label, int code, const char *icon, uint32_t tint, const char *accel) {
    add(label, code, icon, tint, accel);
    g_rows[g_n - 1].style = UUI_MIS_STRIP;
}
static void branch(const char *label, int code, const char *icon, uint32_t tint, const struct uui_menu_item *sub, int n) {
    add(label, code, icon, tint, 0);
    if (!sub || n <= 0) return;
    g_rows[g_n - 1].sub = sub;
    g_rows[g_n - 1].sub_count = n;
}

// --- its rows ----------------------------------------------------------------------

// Open >: the applications by their Start folder, so no list is too long.
static const struct uui_menu_item *open_rows(int *n) {
    int cats = gui_app_cat_count(GUI_SHOW_DESKTOP);
    struct uui_menu_item *c = rows(cats);
    *n = 0;
    for (int i = 0; c && i < cats; i++) {
        const char *key = gui_app_cat_key(GUI_SHOW_DESKTOP, i);
        int apps = gui_app_cat_size(GUI_SHOW_DESKTOP, key), k = 0;
        char icon[48];
        snprintf(icon, sizeof icon, "cat-%s", key);
        struct uui_menu_item *r = rows(apps);
        for (int j = 0; r && j < apps; j++) {
            const struct gui_app *a = gui_app_cat_at(GUI_SHOW_DESKTOP, key, j);
            const char *name = a ? keep(a->name) : 0;
            int h = name ? keep_hash(gui_app_hash(a->app_id)) : -1;
            if (h < 0) continue;
            r[k++] = (struct uui_menu_item){ .label = name, .code = C_APP + h, .icon = keep(a->icon_name) };
        }
        const char *label = k ? keep(gui_app_cat_label(GUI_SHOW_DESKTOP, i)) : 0;
        if (label) c[(*n)++] = (struct uui_menu_item){ .label = label, .code = C_NONE, .sub = r, .sub_count = k, .icon = keep(icon) };
    }
    return c;
}

static const struct uui_menu_item *widget_rows(int *n) {
    int types;
    const struct udesklet_type *t = desk_items_desklets(&types);
    struct uui_menu_item *r = rows(types);
    *n = 0;
    for (int i = 0; r && i < types; i++) {
        const char *name = keep(t[i].name);
        int h = name ? keep_hash(udesklet_type_hash(t[i].id)) : -1;
        if (h >= 0) r[(*n)++] = (struct uui_menu_item){ .label = name, .code = C_WIDGET + h, .icon = keep(t[i].icon), .tint = UTHEME_ACT_CREATE };
    }
    return r;
}

static const char *const SIZE[] = { "small", "medium", "large" };
static const char *const SORT[] = { "name", "type", "size", "date" };

static void ground_rows(void) {
    static const struct uui_menu_item news[] = {
        { .label = "Folder", .code = DESK_NEW_FOLDER, .icon = UUI_VI_NEW_FOLDER, .tint = UUI_VT_NEW_FOLDER },
        { .label = "Text document", .code = DESK_NEW_TEXT, .icon = UUI_VI_NEW_FILE, .tint = UUI_VT_NEW_FILE },
    }, sizes[] = {
        { .label = "Small", .code = C_SIZE }, { .label = "Medium", .code = C_SIZE + 1 }, { .label = "Large", .code = C_SIZE + 2 },
    }, sorts[] = {
        { .label = "Name", .code = C_SORT }, { .label = "Type", .code = C_SORT + 1 },
        { .label = "Size", .code = C_SORT + 2 }, { .label = "Date modified", .code = C_SORT + 3 },
    };
    int n;
    const struct uui_menu_item *r = open_rows(&n);
    char undo[128];
    const char *last = desk_undo_label();
    snprintf(undo, sizeof undo, "Undo: %s", last ? last : "");
    branch("Open", C_NONE, UUI_VI_OPEN, UUI_VT_OPEN, r, n);
    line();
    branch("New", C_NONE, UUI_VI_NEW_FILE, UUI_VT_NEW_FILE, news, 2);
    r = widget_rows(&n);
    branch("Add widget", C_ADD_WIDGET, "tb-plus", UTHEME_ACT_CREATE, r, n);
    add("Edit widgets", C_EDIT_WIDGETS, 0, 0, 0);
    add("Paste", DESK_PASTE, UUI_VI_PASTE, UUI_VT_PASTE, "Ctrl+V");
    const char *said = last ? keep(undo) : 0;
    add(said ? said : "Undo", DESK_UNDO, UUI_VI_UNDO, UUI_VT_UNDO, "Ctrl+Z");
    line();
    add("Refresh", DESK_REFRESH, UUI_VI_REFRESH, UUI_VT_REFRESH, "F5");
    branch("Sort by", C_NONE, "tb-sort", UTHEME_ACT_ARRANGE, sorts, 4);
    branch("Icon size", C_NONE, "tb-icons", UTHEME_ACT_VIEW, sizes, 3);
    add("Auto arrange icons", C_AUTO, 0, 0, 0);
    add("Show desktop icons", C_SHOW, 0, 0, 0);
    line();
    add("System Settings", C_SETTINGS, UUI_VI_SETTINGS, UUI_VT_SETTINGS, 0);
}

static void icon_rows(int row) {
    if (desk_is_bin(row) && !g_several) {   // a place, not a file
        add("Open", DESK_OPEN, UUI_VI_OPEN, UUI_VT_OPEN, 0);
        add("Empty Recycle Bin", DESK_EMPTY_BIN, UUI_VI_EMPTY_BIN, UUI_VT_EMPTY_BIN, 0);
        line();
        add("Recycle Bin settings...", C_BIN_SETTINGS, UUI_VI_SETTINGS, UUI_VT_SETTINGS, 0);
        return;
    }
    strip("Cut", DESK_CUT, UUI_VI_CUT, UUI_VT_CUT, "Ctrl+X");
    strip("Copy", DESK_COPY, UUI_VI_COPY, UUI_VT_COPY, "Ctrl+C");
    strip("Rename", DESK_RENAME, UUI_VI_RENAME, UUI_VT_RENAME, "F2");
    strip("Delete", DESK_DELETE, UUI_VI_DELETE, UUI_VT_DELETE, "Del");
    line();
    add("Open", DESK_OPEN, UUI_VI_OPEN, UUI_VT_OPEN, 0);
    add("Properties", DESK_PROPERTIES, UUI_VI_PROPERTIES, UUI_VT_PROPERTIES, "Alt+Enter");
}

// --- what they do ---------------------------------------------------------------------

static unsigned flags(void *w, int code) {
    (void)w;
    int tick = 0, grey = 0;
    if (code >= C_SIZE && code < C_SIZE + 3) tick = !strcmp(desk_conf.size_word, SIZE[code - C_SIZE]);
    else if (code >= C_SORT && code < C_SORT + 4) tick = desk_conf.sort_by == code - C_SORT;
    else if (code == C_AUTO) tick = desk_conf.auto_arrange;
    else if (code == C_SHOW) tick = desk_conf.show_icons;
    else if (code == C_EDIT_WIDGETS) { tick = (desk_told() & WIN_DESK_EDITING) != 0; grey = !(desk_told() & WIN_DESK_WIDGETS); }
    else if (code == C_ADD_WIDGET) { int n; desk_items_desklets(&n); grey = n == 0; }
    else if (code == DESK_PASTE) grey = !g_paste;
    else if (code == DESK_UNDO) grey = !desk_undo_label();
    else if (code == DESK_RENAME) grey = g_several;
    else if (code == DESK_EMPTY_BIN) grey = !desk_items_bin_full();
    return (tick ? UUI_MI_CHECKED : 0) | (grey ? UUI_MI_DISABLED : 0);
}

struct set { const char *name, *value; };
static void set_run(void *ctx) { struct set *s = ctx; usetting_set(s->name, s->value); }
static void set_done(void *ctx) { free(ctx); desk_items_conf(); }
static void set(const char *name, const char *value) {
    struct set *s = malloc(sizeof *s);
    if (!s) return;
    *s = (struct set){ name, value };
    desk_work(set_run, set_done, s);
}

static int run(void *w, int code) {
    (void)w;
    if (code >= C_APP) uapp_shell_win_ask(WIN_SHELL_WIN_LAUNCH, g_hash[code - C_APP], 0, 0, 0, 0, 0);
    // WHERE THE DESKTOP WAS RIGHT-CLICKED: its card's corner.
    else if (code >= C_WIDGET) uapp_shell_win_ask(WIN_SHELL_WIN_WIDGET, g_hash[code - C_WIDGET], 0, g_x, g_y, 0, 0);
    else if (code == C_EDIT_WIDGETS) uapp_shell_win_ask(WIN_SHELL_WIN_WIDGET_EDIT, !(desk_told() & WIN_DESK_EDITING), 0, 0, 0, 0, 0);
    else if (code >= C_SIZE && code < C_SIZE + 3) set("desktop.icon_size", SIZE[code - C_SIZE]);
    else if (code >= C_SORT && code < C_SORT + 4) desk_items_sort(SORT[code - C_SORT]);
    else if (code == C_AUTO) set("desktop.auto_arrange", desk_conf.auto_arrange ? "off" : "on");
    else if (code == C_SHOW) set("desktop.show_icons", desk_conf.show_icons ? "off" : "on");
    else if (code == C_SETTINGS) desk_launch("settings");
    else if (code == C_BIN_SETTINGS) {
        char *const argv[] = { "/bin/wm/system/settings", "system.trash.max_age", 0 };
        desk_spawn(argv);
    } else if (code < C_SIZE) desk_do((enum desk_verb)code);
    return 0;
}

void desk_menu_open(int row, int x, int y) {
    static struct uui_ctxmenu_src src = { .items = g_rows, .flags = flags, .run = run };
    if (uui_ctxmenu_is_open()) uui_ctxmenu_close();
    forget();
    g_several = desk_selected_count() > 1;
    g_paste = row < 0 && desk_can_paste();
    if (row >= 0) icon_rows(row);
    else ground_rows();
    // On the screen, for a widget's place.
    int ox, oy;
    desk_origin(&ox, &oy);
    g_x = ox + x;
    g_y = oy + y;
    src.w = desk_view();
    src.count = g_n;
    uapp_popup_menu(&src, 0, x, y);
}

// EVERY PICTURE A MENU COULD SHOW, decoded before one is asked for: a first
// opening that read a hundred files would be the slow one.
static void warm(const struct uui_menu_item *r, int n) {
    for (int i = 0; i < n; i++) {
        if (r[i].icon) icon_get(r[i].icon, uui_menubar_icon_px());
        if (r[i].sub) warm(r[i].sub, r[i].sub_count);
    }
}
void desk_menu_warm(void) {
    if (uui_ctxmenu_is_open()) return;   // these are its rows
    forget();
    ground_rows();
    warm(g_rows, g_n);
    g_n = 0;
    g_several = 1;                       // the verbs, whatever row 0 is
    if (desk_item_n) icon_rows(0);
    warm(g_rows, g_n);
    forget();
}

// --- the report ---------------------------------------------------------------------------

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

// The levels open, in the shape `gui ctxmenu --json` gives the compositor's.
int desk_menu_report(char *out, int cap, int ox, int oy) {
    const struct uui_menubar *m = uui_ctxmenu_menu();
    int depth = uui_ctxmenu_is_open() ? uui_menubar_depth(m) : 0;
    g_out = out;
    g_cap = cap;
    g_len = 0;
    put("\"menu\":[");
    for (int l = 0; l < depth; l++) {
        const struct uui_menu_level *lv = &m->level[l];
        int x, y, w, h;
        if (!uui_menubar_popup_rect(m, l, &x, &y, &w, &h)) break;
        // A separator is half a row: "the item height" is the first real one's.
        int item_h = 0, ix, iy, iw;
        for (int i = 0; i < lv->count && !item_h; i++)
            if (lv->items[i].label && !uui_menubar_item_rect(m, l, i, &ix, &iy, &iw, &item_h)) item_h = 0;
        put("%s{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"item_h\":%d,\"rows\":[", l ? "," : "", ox + x, oy + y, w, h, item_h);
        for (int i = 0; i < lv->count; i++) {
            const struct uui_menu_item *it = &lv->items[i];
            int rx = 0, ry = 0, rw = 0, rh = 0;
            int shown = uui_menubar_item_rect(m, l, i, &rx, &ry, &rw, &rh);
            unsigned f = it->label ? flags(0, it->code) : 0;
            put("%s{\"label\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"cx\":%d,\"cy\":%d,\"disabled\":%s,\"checked\":%s,"
                "\"header\":false,\"shown\":%s}", i ? "," : "", it->label ? desk_esc(it->label) : "-", ox + rx, oy + ry, rw,
                ox + rx + rw / 2, oy + ry + rh / 2, f & UUI_MI_DISABLED ? "true" : "false",
                f & UUI_MI_CHECKED ? "true" : "false", shown ? "true" : "false");
        }
        put("]}");
    }
    put("]");
    return g_len;
}
