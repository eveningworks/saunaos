// The desktop's icons on their surface -- see desk.h.
#include "desk.h"
#include "deskshell_internal.h"

#include "base/udirs.h"
#include "ui/ugfx.h"
#include "ui/uui_fileview.h"
#include "ui/uui_fileview_desk.h"
#include "ui/uui_focus.h"
#include "ui/uui_route.h"
#include "win_proto.h"
#include <stdarg.h>
#include <stdio.h>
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

static void on_press(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    g_presses++;
    heard("press", x, y, buttons);
}
static void on_release(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    heard("release", x, y, buttons);
}
static void on_motion(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    heard("motion", x, y, buttons);
}
static void on_leave(struct uapp_window *w) {
    (void)w;
    heard("leave", -1, -1, 0);
}
static void on_button(struct uapp_window *w, int x, int y, unsigned buttons, int up) {
    (void)w;
    if (!up) g_others |= buttons;
    heard(up ? "button-up" : "button", x, y, buttons);
}
static void on_key(struct uapp_window *w, int key, unsigned mods) {
    (void)w;
    g_keys++;
    heard("key", key, 0, mods);
}
static void on_focus(struct uapp_window *w, int focused) {
    (void)w;
    g_focused = focused;
}

static void on_widget(struct uapp_window *w, int id, int reason) {
    if (id != VIEW || reason != UUI_REASON_DROP) return;
    const struct uui_drag *d = uapp_window_drag(w);
    g_drops++;
    snprintf(g_drop, sizeof g_drop, "%d to %s", d ? d->count : 0, uui_fileview_drop_target(&g_view));
}

static void let_go(void) {
    if (!g_win) return;
    uapp_window_close(g_win);
    g_win = 0;
    uui_fileview_free(&g_view);
    uui_fileview_desk_free(&g_desk);
}

static void make(struct uapp *a, int w, int h) {
    memset(&g_desk, 0, sizeof g_desk);
    uui_fileview_init(&g_view, 0, 0, w, h);
    uui_fileview_set_navigable(&g_view, 0);
    g_view.desk = &g_desk;
    uui_fileview_set_mode(&g_view, UUI_FILEVIEW_DESK);
    uui_fileview_set_dir(&g_view, udir_path(UDIR_DESKTOP));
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
    if (g_win) return;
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

int desk_next_ms(void) { return g_w > 0 && g_h > 0 && !fits() ? 1000 : -1; }
void desk_tick(void) { if (desk_next_ms() >= 0) fit(shell_app()); }

int desk_event(struct uapp *a, const struct win_event *ev) {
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
static const char *esc(const char *s) {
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
    put("{\"up\":%s,\"size\":[%d,%d],\"at\":[%d,%d],\"focused\":%s,\"last\":{\"ev\":\"%s\",\"x\":%d,\"y\":%d,"
        "\"buttons\":%u},\"presses\":%u,\"others\":%u,\"keys\":%u,\"drops\":%u,\"drop\":\"%s\",\"dragging\":%s,\"accepted\":%s,"
        "\"frames\":%u,\"partial\":%u,\"painted\":%d,\"selected\":%d,\"hovered\":%d,\"icons\":[",
        up ? "true" : "false", up ? uapp_window_width(g_win) : 0, up ? uapp_window_height(g_win) : 0, g_x, g_y,
        g_focused ? "true" : "false", g_last.ev, g_last.x, g_last.y, g_last.buttons, g_presses, g_others, g_keys, g_drops,
        esc(g_drop), up && uapp_window_drag_active(g_win) ? "true" : "false", d && d->accepted ? "true" : "false",
        g_frames, g_partial, g_painted, up ? g_view.table.selected : -1, up ? g_view.table.hovered : -1);
    for (int i = 0, n = 0; up && i < g_view.count && g_len < g_cap - 2 * ULIST_NAME_MAX - 128; i++) {
        int x, y, w, h;
        if (!uui_fileview_desk_box(&g_view, i, &x, &y, &w, &h)) continue;
        put("%s{\"row\":%d,\"name\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}", n++ ? "," : "", i,
            esc(g_view.entries[i].name), g_x + x, g_y + y, w, h);
    }
    put("]}\r\n");
    return g_len;
}
