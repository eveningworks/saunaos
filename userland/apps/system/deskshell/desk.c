// The desktop's icons on their surface, and what is heard on it -- see desk.h.
#include "desk.h"
#include "desk_internal.h"

#include "base/uappreg.h"
#include "base/ufiletype.h"
#include "caltime.h"
#include "keyboard.h"
#include "media/icon_cache.h"
#include "ui/ugfx.h"
#include "ui/uui_focus.h"
#include "ui/uui_route.h"
#include "win_proto.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VIEW 1

static struct uapp_window *g_win;
static struct uui_fileview g_view;
static struct uui_fileview_desk g_desk;
static struct uui_item g_items[1];
static struct uui_focusable g_focusable[1];
static struct uui_focus g_focus;
static int g_x, g_y;               // the surface's place on the screen
static int g_w, g_h;               // the size toywm wants, 0 for no surface
static unsigned g_told;            // WIN_DESK_* it last said
static int g_menu_press;           // the secondary button went down here
static int g_held;                 // the primary is down: the view keeps the row it pressed

// For the report.
static struct { const char *ev; int x, y; unsigned buttons; } g_last = { "", 0, 0, 0 };
static unsigned g_presses, g_others, g_drops, g_keys, g_frames, g_partial;
// `g_others`: every other button pressed so far, as WIN_MOUSE_BTN_* bits.
static int g_painted, g_focused;   // the last frame's area, px
static char g_drop[128];

static void heard(const char *ev, int x, int y, unsigned buttons) {
    g_last.ev = ev;
    g_last.x = x;
    g_last.y = y;
    g_last.buttons = buttons;
}

// Nothing is drawn: the ground is toywm's. The frame is only counted, once for
// its two passes (UAPP_WIN_ALPHA).
static void on_draw(struct uapp_window *w, struct uapp_draw *d) {
    static int second;
    struct ugfx_clip c;
    second = !second;
    if (!second) return;
    int whole = uapp_window_width(w) * uapp_window_height(w);
    ugfx_clip_save(d->surface, &c);
    g_painted = c.active ? (c.x1 - c.x0) * (c.y1 - c.y0) : whole;
    g_frames++;
    g_partial += g_painted < whole;
}

struct uui_fileview *desk_view(void) { return g_win ? &g_view : 0; }
struct uapp_window *desk_window(void) { return g_win; }
int desk_held(void) { return g_held; }
void desk_redraw(void) { if (g_win) uapp_window_redraw(g_win); }
unsigned desk_told(void) { return g_told; }
void desk_origin(int *x, int *y) { *x = g_x; *y = g_y; }

void desk_redraw_item(int i) {
    int x, y, w, h;
    if (!g_win || i >= g_view.count || !uui_fileview_desk_box(&g_view, i, &x, &y, &w, &h)) return;
    uapp_window_redraw_rect(g_win, x - 4, y - 4, w + 8, h + 8);
}

// AFTER ANYTHING HEARD: a name the view was given, cells it moved, and a
// listing that waited for a drag to end.
static void after(void) {
    char *from, *to;
    if (!g_win) return;
    if (uui_fileview_take_rename(&g_view, &from, &to)) {
        desk_renamed(from, to);
        free(from);
        free(to);
    }
    desk_items_write_cells();
    desk_items_settle();
    shell_rearm();
}

static void on_press(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    g_presses++;
    g_held = 1;
    heard("press", x, y, buttons);
    after();
}
static void on_release(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    g_held = 0;
    heard("release", x, y, buttons);
    after();
}
static void on_motion(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    heard("motion", x, y, buttons);
}
static void on_leave(struct uapp_window *w) {
    (void)w;
    heard("leave", -1, -1, 0);
}

// THE PRESS SELECTS, unless what is under it is selected already (a menu over
// one of five is about the five); THE RELEASE OPENS THE MENU, where it is
// (uui_menubar_open_at()'s rule).
static void on_button(struct uapp_window *w, int x, int y, unsigned buttons, int up) {
    (void)w;
    heard(up ? "button-up" : "button", x, y, buttons);
    if (!up) {
        g_others |= buttons;
        if (!(buttons & 0x2)) return;
        g_menu_press = 1;
        uui_fileview_finish_rename(&g_view);
        uui_fileview_select_at(&g_view, x, y);
        desk_redraw();
    } else if (g_menu_press && !(buttons & 0x2)) {
        g_menu_press = 0;
        desk_menu_open(uui_fileview_row_at(&g_view, x, y), x, y);
    }
    after();
}

static void on_key(struct uapp_window *w, int key, unsigned mods) {
    (void)w;
    g_keys++;
    heard("key", key, 0, mods);
    if (!uui_fileview_renaming(&g_view)) {
        int ctrl = (mods & KEY_MOD_CTRL) != 0;
        if (key == KEY_DELETE) desk_do(mods & KEY_MOD_SHIFT ? DESK_DELETE_FOREVER : DESK_DELETE);
        else if (key == KEY_F2) desk_do(DESK_RENAME);
        else if (key == KEY_F5) desk_do(DESK_REFRESH);
        else if ((key == '\n' || key == '\r') && (mods & KEY_MOD_ALT)) desk_do(DESK_PROPERTIES);
        else if (ctrl && (key == 'c' || key == 'C' || key == 0x03)) desk_do(DESK_COPY);
        else if (ctrl && (key == 'x' || key == 'X' || key == 0x18)) desk_do(DESK_CUT);
        else if (ctrl && (key == 'v' || key == 'V' || key == 0x16)) desk_do(DESK_PASTE);
        else if (ctrl && (key == 'z' || key == 'Z' || key == 0x1A)) desk_do(DESK_UNDO);
    }
    after();
}
static void on_focus(struct uapp_window *w, int focused) {
    (void)w;
    g_focused = focused;
}

static void on_widget(struct uapp_window *w, int id, int reason) {
    if (id != VIEW) return;
    if (reason == UUI_REASON_DROP) {
        const struct uui_drag *d = uapp_window_drag(w);
        const char *to = uui_fileview_drop_target(&g_view);
        g_drops++;
        snprintf(g_drop, sizeof g_drop, "%d to %s", d ? d->count : 0, to);
        desk_dropped(to, d && d->copy);
    }
    if (reason != UUI_REASON_MOTION) after();
}

// --- what the view asks -------------------------------------------------------------

// The item a row is: the lists are installed together, but a lookup by name
// costs nothing when they are not.
static int item_at(int row, const char *name) {
    return row >= 0 && row < desk_item_n && !strcmp(desk_items[row].e.name, name) ? row : desk_item_of(name);
}

static const char *art_of(int i) {
    if (desk_is_bin(i)) return desk_items_bin_full() ? "trash-full" : "trash-empty";
    if (desk_is_app(i)) return desk_items[i].app.icon;
    return ufiletype_icon(desk_items[i].e.name, desk_items[i].e.is_dir);
}

static void item(void *ctx, int row, const struct ulist_entry *e, struct uui_desk_item *out) {
    (void)ctx;
    int i = item_at(row, e->name);
    if (i < 0) return;
    const struct desk_item *it = &desk_items[i];
    out->hidden = !desk_conf.show_icons || (desk_is_bin(i) && !desk_conf.show_trash);
    out->icon = art_of(i);
    if (desk_is_app(i)) {
        out->label = it->app.name;
        out->glyph = it->app.glyph;
        return;
    }
    out->thumb = it->thumb.px ? &it->thumb : 0;
    out->video = !strcmp(out->icon, "file-video");
    for (int k = 0; k < DESK_PEEKS; k++) out->peek[k] = it->peek[k].px ? &it->peek[k] : 0;
}

static int load_cell(void *ctx, const char *name, struct icon_cell *out) {
    (void)ctx;
    int i = desk_item_of(name);
    if (i < 0 || desk_items[i].cell.col < 0) return 0;
    *out = desk_items[i].cell;
    return 1;
}
static void save_cell(void *ctx, const char *name, struct icon_cell c) { (void)ctx; desk_items_cell(name, c); }

// Folders first, then by the setting, ties by name.
static int before(void *ctx, int a, int b) {
    (void)ctx;
    if (a >= desk_item_n || b >= desk_item_n) return a < b;
    const struct desk_item *p = &desk_items[a], *q = &desk_items[b];
    int pa = desk_is_app(a), qa = desk_is_app(b), pd = p->e.is_dir != 0, qd = q->e.is_dir != 0;
    if (pd != qd) return pd;
    long long d = 0;
    if (desk_conf.sort_by == DESK_SORT_TYPE)
        d = strcmp(pa ? "App" : ufiletype_name(p->e.name, pd), qa ? "App" : ufiletype_name(q->e.name, qd));
    else if (desk_conf.sort_by == DESK_SORT_SIZE)
        d = p->e.size == q->e.size ? 0 : p->e.size > q->e.size ? -1 : 1;                             // the biggest first
    else if (desk_conf.sort_by == DESK_SORT_DATE)
        d = (long long)cal_rtc_to_epoch(&q->e.modified) - (long long)cal_rtc_to_epoch(&p->e.modified);   // the newest
    if (d) return d < 0;
    return strcmp(pa ? p->app.name : p->e.name, qa ? q->app.name : q->e.name) < 0;
}

static void on_open(void *ctx, const char *path) { (void)ctx; desk_open_path(path); }

static void let_go(void) {
    if (!g_win) return;
    uapp_window_close(g_win);
    g_win = 0;
    g_held = 0;
    uui_fileview_free(&g_view);
    uui_fileview_desk_free(&g_desk);
}

static void make(struct uapp *a, int w, int h) {
    g_desk = (struct uui_fileview_desk){
        .item = item, .load_cell = load_cell, .save_cell = save_cell, .before = before, .takes = desk_takes,
    };
    uui_fileview_init(&g_view, 0, 0, w, h);
    uui_fileview_set_navigable(&g_view, 0);
    g_view.desk = &g_desk;
    g_view.on_open = on_open;
    uui_fileview_set_mode(&g_view, UUI_FILEVIEW_DESK);
    g_items[0] = (struct uui_item){ .ops = &uui_fileview_ops, .widget = &g_view, .name = "desktop", .id = VIEW };
    g_focusable[0] = (struct uui_focusable){ &g_view, &uui_fileview_ops };
    uui_focus_init(&g_focus, g_focusable, 1);
    uui_focus_set(&g_focus, 0);
    g_win = uapp_window_open(a, &(struct uapp_window_desc){
        .title = "Desktop", .w = w, .h = h, .shell = 5,
        .flags = UAPP_WIN_ALPHA | UAPP_WIN_PARTIAL | UAPP_WIN_FILE_DRAGS,
        .widgets = g_items, .widget_count = 1, .focus = &g_focus,
        .on_draw = on_draw, .on_widget = on_widget, .on_press = on_press, .on_release = on_release,
        .on_motion = on_motion, .on_leave = on_leave, .on_button = on_button, .on_key = on_key,
        .on_focus = on_focus,
    });
    if (g_win) {
        desk_items_conf();     // the view's half of the settings
        uui_fileview_name_dir(&g_view, DESK_DIR);
        desk_items_attach();
        return;
    }
    fprintf(stderr, "deskshell: no window for the desktop\n");
    uui_fileview_free(&g_view);
    uui_fileview_desk_free(&g_desk);
}

static int fits(void) { return g_win && g_w == uapp_window_width(g_win) && g_h == uapp_window_height(g_win); }

// The surface as toywm last asked for it. TRIED AGAIN each second until it is:
// toywm says a size once, and shows a frame of no other.
static void fit(struct uapp *a) {
    if (g_w <= 0 || g_h <= 0) { let_go(); return; }
    if (!g_win) { make(a, g_w, g_h); return; }
    if (!fits() && uapp_window_resize(g_win, g_w, g_h)) uui_fileview_set_geometry(&g_view, 0, 0, g_w, g_h);
}

static int fit_ms(void) { return g_w > 0 && g_h > 0 && !fits() ? 1000 : -1; }

int desk_next_ms(void) {
    int ms = fit_ms(), t = desk_thumbs_next_ms(), b = desk_bin_next_ms();
    if (t >= 0 && (ms < 0 || t < ms)) ms = t;
    if (b >= 0 && (ms < 0 || b < ms)) ms = b;
    return ms;
}

void desk_tick(void) {
    if (fit_ms() >= 0) fit(shell_app());
    desk_thumbs_tick();
    desk_bin_tick();
}

// The cells are the font's, which no setting of the icons' tells of.
void desk_setting_changed(void) {
    desk_items_conf();
    if (!g_win) return;
    uui_fileview_desk_relay(&g_view);
    desk_redraw();
}

void desk_start(void) { desk_items_start(); desk_menu_warm(); }

void desk_apps_changed(void) { desk_menu_warm(); }

// What moved, as the compositor's watches say: only it may have one.
static void news(unsigned what) {
    g_told = what;
    if (what & WIN_DESK_CONF) desk_items_conf();
    if (what & WIN_DESK_BIN) desk_bin_changed();
    if (what & (WIN_DESK_FOLDER | WIN_DESK_BIN)) desk_items_ask(0);
    if (what & WIN_DESK_THUMBS) desk_thumbs_refresh();
}

int desk_event(struct uapp *a, const struct win_event *ev) {
    if (ev->type == WIN_EV_SHELL_NEWS && ev->a == WIN_SHELL_NEWS_DESK) { news((unsigned)ev->b); return 1; }
    if (ev->type == WIN_EV_SHELL_NEWS && ev->a == WIN_SHELL_NEWS_LAUNCHER) { desk_add_launcher(ev->mods); return 1; }
    if (ev->type != WIN_EV_SHELL_DESK) return 0;
    g_w = (int)((uint32_t)ev->a & 0xFFFF);
    g_h = (int)((uint32_t)ev->a >> 16);
    g_x = (int)((uint32_t)ev->b & 0xFFFF);
    g_y = (int)((uint32_t)ev->b >> 16);
    fit(a);
    return 1;
}

// --- the report ----------------------------------------------------------------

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

// Inside quotes: a file's name may hold one, or a backslash.
const char *desk_esc(const char *s) {
    static char b[2 * ULIST_NAME_MAX];
    size_t n = 0;
    for (; *s && n < sizeof b - 3; s++) {
        if (*s == '"' || *s == '\\') b[n++] = '\\';
        b[n++] = (unsigned char)*s < 0x20 ? '?' : *s;
    }
    b[n] = 0;
    return b;
}

int desk_report(char *out, int cap) {
    g_out = out;
    g_cap = cap;
    g_len = 0;
    const struct uui_drag *d = g_win ? uapp_window_drag(g_win) : 0;
    int up = g_win != 0;
    const char *asking = desk_asking();
    put("{\"up\":%s,\"size\":[%d,%d],\"at\":[%d,%d],\"focused\":%s,\"last\":{\"ev\":\"%s\",\"x\":%d,\"y\":%d,"
        "\"buttons\":%u},\"presses\":%u,\"others\":%u,\"keys\":%u,\"drops\":%u,\"drop\":\"%s\",\"dragging\":%s,\"accepted\":%s,"
        "\"frames\":%u,\"partial\":%u,\"painted\":%d,\"selected\":%d,\"hovered\":%d,\"count\":%d,\"decodes\":%lu,",
        up ? "true" : "false", up ? uapp_window_width(g_win) : 0, up ? uapp_window_height(g_win) : 0, g_x, g_y,
        g_focused ? "true" : "false", g_last.ev, g_last.x, g_last.y, g_last.buttons, g_presses, g_others, g_keys, g_drops,
        desk_esc(g_drop), up && uapp_window_drag_active(g_win) ? "true" : "false", d && d->accepted ? "true" : "false",
        g_frames, g_partial, g_painted, up ? g_view.table.selected : -1, up ? g_view.table.hovered : -1, desk_item_n,
        icon_cache_inline_decodes());
    put("\"ask\":\"%s\",\"ask_title\":\"%s\",", asking ? desk_esc(asking) : "", asking ? desk_asking_title() : "");
    g_len += desk_menu_report(g_out + g_len, g_cap - g_len, g_x, g_y);
    put("}\r\n");
    return g_len;
}

int desk_icons_report(int from, char *out, int cap) {
    g_out = out;
    g_cap = cap;
    g_len = 0;
    // WHAT A RELEASE WOULD DO where a drag rests now, over an icon.
    const struct uui_drag *d = g_win ? uapp_window_drag(g_win) : 0;
    int onto = g_win ? g_view.drop_row : -2;
    char drop[ULIST_NAME_MAX + 16] = "";
    if (g_win && onto >= 0 && onto < desk_item_n) {
        if (g_desk.says[0]) snprintf(drop, sizeof drop, "%s", g_desk.says);
        else snprintf(drop, sizeof drop, "%s to %s", d && d->copy ? "Copy" : "Move", desk_label(onto));
    }
    put("{\"up\":%s,\"size\":%d,\"size_word\":\"%s\",\"drop\":\"%s\",\"icons\":[", g_win ? "true" : "false",
        desk_conf.icon_px, desk_conf.size_word, desk_esc(drop));
    int i = from < 0 ? 0 : from, n = 0;
    for (; g_win && i < g_view.count && i < desk_item_n && g_len < g_cap - 2 * ULIST_NAME_MAX - 320; i++) {
        const struct desk_item *it = &desk_items[i];
        int x, y, w, h, peeks = 0;
        if (!uui_fileview_desk_box(&g_view, i, &x, &y, &w, &h)) continue;
        for (int k = 0; k < DESK_PEEKS; k++) peeks += it->peek[k].px != 0;
        put("%s{\"row\":%d,\"name\":\"%s\",\"kind\":\"%s\",\"art\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"lines\":%d,"
            "\"selected\":%s,\"hovered\":%s,\"renaming\":%s,\"target\":%s,\"thumb\":%s,\"peeks\":%d}", n++ ? "," : "", i,
            desk_esc(desk_label(i)), desk_is_app(i) ? "app" : it->e.is_dir ? "dir" : "file", art_of(i), g_x + x, g_y + y, w, h,
            uui_fileview_desk_lines(&g_view, i),
            i == g_view.table.selected || uui_fileview_is_marked(&g_view, i) ? "true" : "false",
            i == g_view.table.hovered ? "true" : "false",
            uui_fileview_renaming(&g_view) && !strcmp(g_view.rename_from, it->e.name) ? "true" : "false",
            i == onto ? "true" : "false", it->thumb.px ? "true" : "false", peeks);
    }
    put("],\"next\":%d}\r\n", g_win && i < desk_item_n && i < g_view.count ? i : -1);
    return g_len;
}
