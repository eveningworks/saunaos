// uapp_std -- the two windows behind the standard commands uapp carries
// out itself (ui/uui_stdcmd.h): Help > About and Help > Keyboard
// shortcuts. Picked 2026-12-18 (docs/design/app-commands-design.md, stage
// 1b): each a window of its own, owned by the app's main window, as
// Windows', KDE's and GNOME's About boxes and KDE's shortcut page are.
//
// **THE SHORTCUT LIST IS MADE FROM THE ACCELERATORS** uapp_cmd.c bound
// (struct uapp_cmds' rows), so a key and its listing cannot disagree.
// **THE ABOUT WINDOW READS THE APP'S METADATA**: its Start-menu entry's
// Name=, Icon= and Comment= (or desc.about), and the build from
// /etc/os-release -- never a stamp compiled into libui, which would change
// every program's bytes with every commit.
//
// One of each per process, the main window's (the design's "main window
// only"); asked again, the open one comes forward.
#include "ui/uapp_internal.h"
#include "ui/uui_button.h"
#include "ui/uui_focus.h"
#include "ui/uui_label.h"
#include "ui/uui_layout.h"
#include "ui/uui_para.h"
#include "ui/uui_table.h"
#include "ui/uui_textbox.h"
#include "ui/uui_keysheet.h"
#include "ui/utheme.h"
#include "media/icon_cache.h"
#include "media/uclip.h"
#include "base/uappentry.h"
#include "base/uosrelease.h"
#include "base/ulog.h"
#include <stdlib.h>

// The app's name and its Start-menu entry, if it has one: Name= over the
// window's title, as the taskbar names it.
static const char *app_name(const struct uapp *a, const struct uappentry *e) {
    if (e->name && e->name[0]) return e->name;
    if (a->desc->title) return a->desc->title;
    return a->desc->app_id ? a->desc->app_id : "This program";
}

static int read_entry(const struct uapp *a, struct uappentry *e) {
    memset(e, 0, sizeof *e);
    if (!a->desc->app_id) return 0;
    char path[sizeof UAPPENTRY_DIR + WIN_APP_ID_LEN + 16];
    snprintf(path, sizeof path, UAPPENTRY_DIR "/%s.desktop", a->desc->app_id);
    return uappentry_read(path, e);
}

void uapp_std_name(const struct uapp *a, char *out, int cap) {
    struct uappentry e;
    read_entry(a, &e);
    snprintf(out, (size_t)cap, "%s", app_name(a, &e));
    uappentry_free(&e);
}

enum { ID_COPY = 1, ID_CLOSE, ID_FILTER, ID_LIST };

// --- About -----------------------------------------------------------------------

static struct {
    struct uapp_window *win;
    struct uappentry entry;
    char title[96], name[64], line[160], version[96], copy[200], icon[64];
    struct uui_custom picture;
    struct uui_label name_l, version_l, spacer;
    struct uui_para line_p;
    struct uui_button copy_b, close_b;
    struct uui_item items[4], buttons[2], top[2];
    struct uui_layout body, row, root;
    struct uui_focusable ring[2];
    struct uui_focus focus;
} g_about;

static int icon_px(void) { return ugfx_px(64); }

static void draw_picture(struct ugfx_surface *s, const struct uui_custom *c) {
    const struct uimg *im = icon_get(g_about.icon, icon_px());
    if (!im) return;
    int x = c->x + (c->w - im->w) / 2, y = c->y + (c->h - im->h) / 2;
    if (im->has_alpha) ugfx_blit_alpha(s, x, y, im->w, im->h, im->px, im->w);
    else ugfx_blit(s, x, y, im->w, im->h, im->px, im->w);
}

static void about_free(void) {
    uui_para_free(&g_about.line_p);
    uappentry_free(&g_about.entry);
    g_about.win = 0;
}

static void about_close(struct uapp_window *w) {
    uapp_window_close(w);
    about_free();
    ulog("uapp: about closed\n");
}

static void about_action(struct uapp_window *w, int code) {
    if (code == ID_CLOSE) { about_close(w); return; }
    if (code == ID_COPY) {
        int ok = uclip_set_text(g_about.copy, (int)strlen(g_about.copy));
        ulogf("uapp: about copied \"%s\" %s\n", g_about.copy, ok ? "ok" : "FAILED");
    }
}

static void about_key(struct uapp_window *w, int key, unsigned mods) {
    if (key == 0x1B) { about_close(w); return; }   // Esc cancels a dialog
    if (uui_para_key(&g_about.line_p, key, mods)) uapp_window_redraw(w);
}

void uapp_std_about(struct uapp *a) {
    if (g_about.win) { uapp_window_activate(g_about.win); return; }
    read_entry(a, &g_about.entry);
    const char *name = app_name(a, &g_about.entry);
    struct uos_release r;
    uos_release_read(&r);
    snprintf(g_about.name, sizeof g_about.name, "%s", name);
    snprintf(g_about.title, sizeof g_about.title, "About %s", name);
    snprintf(g_about.icon, sizeof g_about.icon, "%s",
             g_about.entry.icon && g_about.entry.icon[0] ? g_about.entry.icon
             : a->desc->app_id ? a->desc->app_id : "");
    const char *line = a->desc->about ? a->desc->about : g_about.entry.comment ? g_about.entry.comment : "";
    snprintf(g_about.line, sizeof g_about.line, "%s", line);
    if (r.build_id[0]) {
        snprintf(g_about.version, sizeof g_about.version, "SaunaOS %s  \xC2\xB7  build %s", r.version_id, r.build_id);
        snprintf(g_about.copy, sizeof g_about.copy, "%s -- SaunaOS %s, build %s", name, r.version_id, r.build_id);
    } else {
        snprintf(g_about.version, sizeof g_about.version, "SaunaOS %s", r.version_id);
        snprintf(g_about.copy, sizeof g_about.copy, "%s -- SaunaOS %s", name, r.version_id);
    }

    g_about.picture = (struct uui_custom){ .w = icon_px(), .h = icon_px(), .draw = draw_picture };
    uui_label_init(&g_about.name_l, g_about.name);
    g_about.name_l.font = ugfx_font_session(UGFX_FONT_BOLD);
    uui_para_init(&g_about.line_p, g_about.line);
    g_about.line_p.wrap_chars = 48;
    uui_label_init(&g_about.version_l, g_about.version);
    g_about.version_l.dim = 1;
    uui_button_init(&g_about.copy_b, 0, 0, 0, 0, "Copy version", UUI_COLOR_UNSET, UUI_COLOR_UNSET, ID_COPY);
    g_about.copy_b.outlined = 1;
    uui_button_init(&g_about.close_b, 0, 0, 0, 0, "Close", UUI_COLOR_UNSET, UUI_COLOR_UNSET, ID_CLOSE);
    g_about.close_b.outlined = 1;
    uui_button_set_default(&g_about.close_b, 1);
    g_about.buttons[0] = (struct uui_item){ .ops = &uui_button_ops, .widget = &g_about.copy_b, .id = ID_COPY,
                                            .name = "copy" };
    g_about.buttons[1] = (struct uui_item){ .ops = &uui_button_ops, .widget = &g_about.close_b, .id = ID_CLOSE,
                                            .name = "close" };
    g_about.row = (struct uui_layout){ .dir = UUI_ROW, .items = g_about.buttons, .count = 2, .gap = ugfx_px(16) };
    int n = 0;
    g_about.items[n++] = (struct uui_item){ .ops = &uui_custom_ops, .widget = &g_about.picture, .flags = UUI_CENTER,
                                            .name = "icon" };
    g_about.items[n++] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_about.name_l, .flags = UUI_CENTER,
                                            .name = "name" };
    if (g_about.line[0])
        g_about.items[n++] = (struct uui_item){ .ops = &uui_para_ops, .widget = &g_about.line_p,
                                                .flags = UUI_CENTER, .name = "line" };
    g_about.items[n++] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_about.version_l,
                                            .flags = UUI_CENTER, .name = "version" };
    g_about.body = (struct uui_layout){ .dir = UUI_COLUMN, .items = g_about.items, .count = n, .gap = ugfx_px(8) };
    // The buttons a step further down than the lines are apart.
    g_about.top[0] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &g_about.body, .flags = UUI_FILL_W };
    g_about.top[1] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &g_about.row, .flags = UUI_CENTER };
    g_about.root = (struct uui_layout){ .dir = UUI_COLUMN, .items = g_about.top, .count = 2,
                                        .margin = ugfx_px(20), .gap = ugfx_px(28) };
    g_about.ring[0] = (struct uui_focusable){ &g_about.copy_b, &uui_button_ops };
    g_about.ring[1] = (struct uui_focusable){ &g_about.close_b, &uui_button_ops };
    uui_focus_init(&g_about.focus, g_about.ring, 2);
    uui_focus_set(&g_about.focus, 1);

    int w, h, minw = ugfx_char_advance('n') * 40;
    uui_layout_natural_size(&g_about.root, &w, &h);
    if (w < minw) w = minw;
    struct uapp_window_desc d = {
        .title = g_about.title, .w = w, .h = h,
        .widgets = g_about.top, .widget_count = 2, .layout = &g_about.root, .focus = &g_about.focus,
        .on_action = about_action, .on_key = about_key, .on_close = about_close,
        .default_button = &g_about.close_b,
        .log_prefix = "about",
    };
    // Logged before it opens: what a test of the toolkit reads, a window or not.
    ulogf("uapp: about \"%s\" line \"%s\" version \"%s\"\n", g_about.name, g_about.line, g_about.version);
    g_about.win = uapp_window_open(a, &d);
    if (!g_about.win) {
        about_free();
        ulogf("uapp: %s: the About window could not open\n", a->desc->app_id ? a->desc->app_id : "app");
    }
}

// --- Keyboard shortcuts --------------------------------------------------------------

static struct {
    struct uapp_window *win;
    struct uapp *app;
    char title[128];
    int *shown;                 // indices into the app's rows that pass the filter
    int nshown;
    struct uui_textbox filter;
    struct uui_table list;
    struct uui_button close_b;
    struct uui_item items[3], foot[1];
    struct uui_layout root, row;
    struct uui_focusable ring[2];
    struct uui_focus focus;
} g_keys;

// The Keys column is sized to the widest keys when the list opens.
static struct uui_table_column KEY_COLS[] = {
    { "Command", 0, UUI_TALIGN_LEFT, 0, 0 },
    { "Menu", 12, UUI_TALIGN_LEFT, 0, 0 },
    { "Keys", 14, UUI_TALIGN_RIGHT, 0, UUI_TCOL_KEYS },
};

static void keys_cell(void *ctx, int row, int col, char *out, int cap) {
    (void)ctx;
    out[0] = '\0';
    if (row < 0 || row >= g_keys.nshown) return;
    const struct uapp_keyrow *r = &g_keys.app->cmds.rows[g_keys.shown[row]];
    snprintf(out, (size_t)cap, "%s", col == 0 ? r->label : col == 1 ? r->menu : r->keys);
}

// Case-blind, ASCII: a filter word against a label, a menu or a key name.
static int contains(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    for (; *hay; hay++) {
        size_t i = 0;
        while (i < n && hay[i] && (hay[i] | 0x20) == (needle[i] | 0x20)) i++;
        if (i == n) return 1;
    }
    return n == 0;
}

static void keys_refilter(void) {
    const char *f = uui_textbox_text(&g_keys.filter);
    const struct uapp_cmds *c = &g_keys.app->cmds;
    g_keys.nshown = 0;
    for (int i = 0; i < c->nrow; i++)
        if (contains(c->rows[i].label, f) || contains(c->rows[i].menu, f) || contains(c->rows[i].keys, f))
            g_keys.shown[g_keys.nshown++] = i;
    uui_table_set_rows(&g_keys.list, g_keys.nshown);
}

static void keys_free(void) {
    free(g_keys.shown);
    g_keys.shown = 0;
    g_keys.win = 0;
}

static void keys_close(struct uapp_window *w) {
    uapp_window_close(w);
    keys_free();
    ulog("uapp: keys closed\n");
}

static void keys_action(struct uapp_window *w, int code) {
    if (code == ID_CLOSE) keys_close(w);
}

static void keys_widget(struct uapp_window *w, int id, int reason) {
    (void)reason;
    if (id != ID_FILTER) return;
    keys_refilter();
    ulogf("uapp: keys filter \"%s\": %d of %d\n", uui_textbox_text(&g_keys.filter), g_keys.nshown,
          g_keys.app->cmds.nrow);
    uapp_window_redraw(w);
}

// Where the caps are: a test reads their ink in this column alone.
static void keys_log(struct uapp_window *w) {
    (void)w;
    const struct uui_table *t = &g_keys.list;
    uapp_logf_layout("keys: layout keys_col %d %d %d %d\n", t->bx[2], t->y, t->bw[2], t->h);
}

static void keys_key(struct uapp_window *w, int key, unsigned mods) {
    (void)mods;
    if (key == 0x1B) keys_close(w);   // Esc cancels a dialog
}

void uapp_std_keys(struct uapp *a) {
    if (g_keys.win) { uapp_window_activate(g_keys.win); return; }
    const struct uapp_cmds *c = &a->cmds;
    g_keys.app = a;
    g_keys.shown = malloc(sizeof *g_keys.shown * (size_t)(c->nrow ? c->nrow : 1));
    if (!g_keys.shown) return;
    struct uappentry e;
    read_entry(a, &e);
    snprintf(g_keys.title, sizeof g_keys.title, "%s -- Keyboard shortcuts", app_name(a, &e));
    uappentry_free(&e);

    uui_textbox_init(&g_keys.filter, "");
    g_keys.filter.placeholder = "Filter shortcuts";
    // Wide enough for every row, as tall as a dozen; it resizes.
    int ch = ugfx_char_h(), keys_w = 0, label_w = 0, n_w = ugfx_char_advance('n');
    for (int i = 0; i < c->nrow; i++) {
        int kw = uui_keysheet_keys_width(c->rows[i].keys), lw = ugfx_text_width(c->rows[i].label);
        if (kw > keys_w) keys_w = kw;
        if (lw > label_w) label_w = lw;
    }
    KEY_COLS[2].width_chars = (keys_w + n_w - 1) / n_w + 2;
    if (KEY_COLS[2].width_chars < 6) KEY_COLS[2].width_chars = 6;
    uui_table_init(&g_keys.list, 0, 0, 0, 0, KEY_COLS, 3, keys_cell, 0);
    g_keys.list.row_h = uui_keysheet_cap_h() + ugfx_px(6);
    keys_refilter();
    uui_button_init(&g_keys.close_b, 0, 0, 0, 0, "Close", UUI_COLOR_UNSET, UUI_COLOR_UNSET, ID_CLOSE);
    g_keys.close_b.outlined = 1;
    uui_button_set_default(&g_keys.close_b, 1);
    // Close CENTRED, as every dialog's button row (docs/gui-guidelines.md).
    g_keys.foot[0] = (struct uui_item){ .ops = &uui_button_ops, .widget = &g_keys.close_b, .id = ID_CLOSE,
                                        .name = "close" };
    g_keys.row = (struct uui_layout){ .dir = UUI_ROW, .items = g_keys.foot, .count = 1 };
    g_keys.items[0] = (struct uui_item){ .ops = &uui_textbox_ops, .widget = &g_keys.filter, .id = ID_FILTER,
                                         .flags = UUI_FILL_W | UUI_CONTROL_H, .name = "filter" };
    g_keys.items[1] = (struct uui_item){ .ops = &uui_table_ops, .widget = &g_keys.list, .id = ID_LIST,
                                         .flags = UUI_FILL_W | UUI_FILL_H, .name = "list" };
    g_keys.items[2] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &g_keys.row, .flags = UUI_CENTER };
    g_keys.root = (struct uui_layout){ .dir = UUI_COLUMN, .items = g_keys.items, .count = 3,
                                       .margin = ugfx_px(14), .gap = ugfx_px(12) };
    g_keys.ring[0] = (struct uui_focusable){ &g_keys.filter, &uui_textbox_focus_ops };
    g_keys.ring[1] = (struct uui_focusable){ &g_keys.close_b, &uui_button_ops };
    uui_focus_init(&g_keys.focus, g_keys.ring, 2);
    uui_focus_set(&g_keys.focus, 0);

    int menu_w = n_w * KEY_COLS[1].width_chars;
    int w = label_w + menu_w + n_w * KEY_COLS[2].width_chars + ch * 3 + 2 * ugfx_px(14);
    if (w < ch * 28) w = ch * 28;
    int rows = c->nrow < 12 ? (c->nrow < 4 ? 4 : c->nrow) : 12;
    int h = 2 * ugfx_px(14) + 2 * ugfx_px(12) + utheme_control_h() * 2 + (rows + 2) * g_keys.list.row_h;
    struct uapp_window_desc d = {
        .title = g_keys.title, .w = w, .h = h, .flags = UAPP_WIN_RESIZABLE, .min_w = ch * 20, .min_h = ch * 12,
        .widgets = g_keys.items, .widget_count = 3, .layout = &g_keys.root, .focus = &g_keys.focus,
        .on_action = keys_action, .on_widget = keys_widget, .on_key = keys_key, .on_close = keys_close,
        .default_button = &g_keys.close_b,
        .log_prefix = "keys", .on_log_layout = keys_log,
    };
    ulogf("uapp: keys \"%s\": %d shortcuts\n", g_keys.title, c->nrow);
    for (int i = 0; i < c->nrow; i++)
        ulogf("uapp: keys row %d \"%s\" \"%s\" %s\n", i, c->rows[i].label, c->rows[i].menu, c->rows[i].keys);
    g_keys.win = uapp_window_open(a, &d);
    if (!g_keys.win) {
        keys_free();
        ulogf("uapp: %s: the shortcut list could not open\n", a->desc->app_id ? a->desc->app_id : "app");
    }
}
