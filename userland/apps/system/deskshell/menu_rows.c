// See menu_rows.h.
#include "menu_rows.h"
#include "desk_internal.h"   // desk_esc()
#include "base/uappreg.h"
#include "base/ugrow.h"
#include "media/icon_cache.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *menu_keep(struct menu_rows *m, const char *s) {
    if (!s || !s[0] || !UGROW(m->str, m->str_cap, m->nstr + 1) || !(m->str[m->nstr] = strdup(s))) return 0;
    return m->str[m->nstr++];
}

int menu_keep_hash(struct menu_rows *m, uint32_t h) {
    if (!UGROW(m->hash, m->hash_cap, m->nhash + 1)) return -1;
    m->hash[m->nhash] = h;
    return m->nhash++;
}

struct uui_menu_item *menu_rows_new(struct menu_rows *m, int n) {
    if (n <= 0 || !UGROW(m->sub, m->sub_cap, m->nsub + 1)) return 0;
    struct uui_menu_item *r = calloc((size_t)n, sizeof *r);
    if (r) m->sub[m->nsub++] = r;
    return r;
}

void menu_rows_forget(struct menu_rows *m) {
    for (int i = 0; i < m->nstr; i++) free(m->str[i]);
    for (int i = 0; i < m->nsub; i++) free(m->sub[i]);
    m->nstr = m->nsub = m->nhash = 0;
}

int menu_app_row(struct menu_rows *m, struct uui_menu_item *to, const struct gui_app *a, int base) {
    const char *name = a ? menu_keep(m, a->name) : 0;
    int h = name ? menu_keep_hash(m, gui_app_hash(a->app_id)) : -1;
    if (h < 0) return 0;
    *to = (struct uui_menu_item){ .label = name, .code = base + h, .icon = menu_keep(m, a->icon_name) };
    return 1;
}

const struct uui_menu_item *menu_app_folders(struct menu_rows *m, unsigned show, int base, int none, int *n) {
    int cats = gui_app_cat_count(show);
    struct uui_menu_item *c = menu_rows_new(m, cats);
    *n = 0;
    for (int i = 0; c && i < cats; i++) {
        const char *key = gui_app_cat_key(show, i);
        int apps = gui_app_cat_size(show, key), k = 0;
        char icon[48];
        snprintf(icon, sizeof icon, "cat-%s", key);
        struct uui_menu_item *r = menu_rows_new(m, apps);
        for (int j = 0; r && j < apps; j++) k += menu_app_row(m, &r[k], gui_app_cat_at(show, key, j), base);
        const char *label = k ? menu_keep(m, gui_app_cat_label(show, i)) : 0;
        if (label) c[(*n)++] = (struct uui_menu_item){ .label = label, .code = none, .sub = r, .sub_count = k, .icon = menu_keep(m, icon) };
    }
    return c;
}

void menu_rows_warm(const struct uui_menu_item *r, int n) {
    for (int i = 0; i < n; i++) {
        if (r[i].icon) icon_get(r[i].icon, uui_menubar_icon_px());
        if (r[i].sub) menu_rows_warm(r[i].sub, r[i].sub_count);
    }
}

// --- the report -------------------------------------------------------------------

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

int menu_rows_report(char *out, int cap, const struct uui_menubar *m, unsigned (*flags)(void *w, int code),
                     int ox, int oy) {
    int depth = m ? uui_menubar_depth(m) : 0;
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
        put("%s{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"item_h\":%d,\"hot\":%d,\"rows\":[", l ? "," : "", ox + x, oy + y, w, h,
            item_h, lv->hot);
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
