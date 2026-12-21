// See bar.h.
#include "bar.h"
#include "winlist.h"
#include "base/usetting.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_primitives.h"
#include "win_proto.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct uapp_window *g_win;

// What toywm said (WIN_EV_SHELL_BAR): the band's size and place, its edge,
// WIN_BAR_* and the panel's insets. Nothing is drawn before it is told.
static int g_told, g_w, g_h, g_x, g_y;
static uint32_t g_mods;

// The pointer as last heard, for the report: a test asks whether it got here.
static struct { const char *ev; int x, y; unsigned buttons; } g_last = { "none", -1, -1, 0 };
static unsigned g_motions, g_presses, g_clicks;
static int g_hover = -1, g_pressed = -1;
static uint32_t g_pressed_seq;   // its window: the list may change before the release

struct btn { int x, y, w, h; uint32_t seq; int focused; char title[WIN_TEXT_MAX]; };
static struct btn *g_btn;
static int g_nbtn, g_cap;
// What a slide costs (deskshell_test): WIN_EV_SHELL_BAR heard, frames asked for.
static unsigned g_heard_bar, g_redraws;

static int g_dark = 1;

static int drawn(void) { return g_told && (g_mods & WIN_BAR_DRAWN); }
static int vertical(void) { int e = WIN_BAR_EDGE(g_mods); return e == 2 || e == 3; }

// ONE BUTTON A WINDOW, in the list's order (the strip's), inside the panel:
// along a row at a title's width, shrinking to fit, or down a column a line
// pair apart. What does not fit is not drawn (the overflow is step 4's).
static void layout(void) {
    const struct win_view_list *l = winlist();
    g_nbtn = 0;
    if (l->count > g_cap) {
        struct btn *b = realloc(g_btn, (size_t)l->count * sizeof *b);
        if (!b) return;
        g_btn = b;
        g_cap = l->count;
    }
    int px = WIN_BAR_INSET(g_mods, 0), py = WIN_BAR_INSET(g_mods, 1);
    int pw = g_w - px - WIN_BAR_INSET(g_mods, 2), ph = g_h - py - WIN_BAR_INSET(g_mods, 3);
    int pad = ugfx_px(4), gap = ugfx_px(4);
    int vert = vertical();
    int len = vert ? ugfx_char_h() * 2 : ugfx_char_w() * 20;
    if (!vert && l->count > 0) {
        int fit = (pw - 2 * pad - (l->count - 1) * gap) / l->count;
        if (fit < len) len = fit < ugfx_char_w() * 3 ? ugfx_char_w() * 3 : fit;
    }
    int at = vert ? py + pad : px + pad, end = vert ? py + ph - pad : px + pw - pad;
    for (int i = 0; i < l->count && at + len <= end; i++, at += len + gap) {
        struct btn *b = &g_btn[g_nbtn++];
        if (vert) { b->x = px + pad; b->y = at; b->w = pw - 2 * pad; b->h = len; }
        else      { b->x = at; b->y = py + pad; b->w = len; b->h = ph - 2 * pad; }
        b->seq = l->r[i].open_seq;
        b->focused = (l->r[i].flags & WIN_VIEW_FOCUSED) != 0;
        snprintf(b->title, sizeof b->title, "%s", l->r[i].title);
    }
}

static int hit(int x, int y) {
    for (int i = 0; i < g_nbtn; i++) {
        const struct btn *b = &g_btn[i];
        if (x >= b->x && y >= b->y && x < b->x + b->w && y < b->y + b->h) return i;
    }
    return -1;
}

static void redraw(void) {
    if (g_win && drawn()) {
        g_redraws++;
        uapp_window_redraw(g_win);
    }
}

// FLAT, a shade off the strip's own ground: a placeholder, not the strip's look.
static uint32_t base_ink(void) { return g_dark ? ugfx_rgb(0x2C, 0x2C, 0x33) : ugfx_rgb(0xDC, 0xDC, 0xE2); }
static uint32_t text_ink(void) { return g_dark ? ugfx_rgb(0xE6, 0xE6, 0xE6) : ugfx_rgb(0x14, 0x14, 0x14); }
static uint32_t focus_ink(void) { return ugfx_blend(base_ink(), text_ink(), 40); }

static void on_draw(struct uapp_window *w, struct uapp_draw *d) {
    (void)w;
    struct ugfx_surface *s = d->surface;
    ugfx_fill_rect(s, 0, 0, s->w, s->h, WIN_GLASS_PX);   // the ground is toywm's
    layout();
    uint32_t base = base_ink(), text = text_ink();
    int pad = ugfx_px(6), mark = ugfx_px(2);
    for (int i = 0; i < g_nbtn; i++) {
        const struct btn *b = &g_btn[i];
        enum uui_state st = i == g_pressed && i == g_hover ? UUI_STATE_PRESSED
                          : i == g_hover && g_pressed < 0 ? UUI_STATE_HOVER : UUI_STATE_REST;
        uint32_t bg = uui_state_bg(b->focused ? focus_ink() : base, st);
        ugfx_fill_rect(s, b->x, b->y, b->w, b->h, bg);
        if (b->focused) ugfx_fill_rect(s, b->x, b->y + b->h - mark, b->w, mark, UTHEME_ACCENT);
        ugfx_draw_string_clipped(s, b->x + pad, b->y + (b->h - ugfx_char_h()) / 2, b->w - 2 * pad, b->title,
                                 text, bg);
    }
}

static void heard(const char *ev, int x, int y, unsigned buttons) {
    g_last.ev = ev;
    g_last.x = x;
    g_last.y = y;
    g_last.buttons = buttons;
}

static void on_motion(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    heard("motion", x, y, buttons);
    g_motions++;
    int now = hit(x, y);
    if (now != g_hover) { g_hover = now; redraw(); }
}

static void on_leave(struct uapp_window *w) {
    (void)w;
    heard("leave", -1, -1, 0);
    if (g_hover >= 0) { g_hover = -1; redraw(); }
}

// ARMED ON THE PRESS, ACTED ON THE RELEASE over the same button.
static void on_press(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    heard("press", x, y, buttons);
    g_presses++;
    g_hover = g_pressed = hit(x, y);
    g_pressed_seq = g_pressed >= 0 ? g_btn[g_pressed].seq : 0;
    redraw();
}

static void on_release(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    heard("release", x, y, buttons);
    int on = hit(x, y);
    if (g_pressed >= 0 && on >= 0 && g_btn[on].seq == g_pressed_seq) {
        uapp_shell_win(WIN_SHELL_WIN_CLICK, g_pressed_seq);
        g_clicks++;
    }
    g_pressed = -1;
    g_hover = on;
    redraw();
}

static void on_button(struct uapp_window *w, int x, int y, unsigned buttons, int up) {
    (void)w;
    heard(up ? "button-up" : "button", x, y, buttons);
}

static void on_wheel(struct uapp_window *w, int notches) {
    (void)w;
    heard("wheel", g_last.x, g_last.y, (unsigned)notches);
}

int bar_event(const struct win_event *ev) {
    if (ev->type != WIN_EV_SHELL_BAR) return 0;
    g_heard_bar++;
    g_w = (int)((uint32_t)ev->a & 0xFFFF);
    g_h = (int)((uint32_t)ev->a >> 16);
    g_x = (int16_t)((uint32_t)ev->b & 0xFFFF);
    g_y = (int16_t)((uint32_t)ev->b >> 16);
    // ONLY MOVED (a slide's end) is nothing to draw: the place is for the reports.
    int same = g_told && ev->mods == g_mods && g_win && g_w == uapp_window_width(g_win) &&
               g_h == uapp_window_height(g_win);
    g_mods = ev->mods;
    g_told = 1;
    if (same || !g_win || g_w <= 0 || g_h <= 0) return 1;
    if (g_w != uapp_window_width(g_win) || g_h != uapp_window_height(g_win)) uapp_window_resize(g_win, g_w, g_h);
    redraw();   // its size, edge or insets: laid out again
    return 1;
}

void bar_list_changed(void) {
    redraw();
}

static void read_theme(void) {
    char v[16];
    g_dark = !(usetting_get("desktop.taskbar.theme", v, sizeof v) && !strcmp(v, "light"));
}

// EVERY SETTING'S NEWS LANDS HERE, several times for one change: only the
// strip's theme is drawn from, so only a change of it redraws.
void bar_setting_changed(void) {
    int was = g_dark;
    read_theme();
    if (g_dark != was) redraw();
}

void bar_start(struct uapp *a) {
    read_theme();
    g_win = uapp_window_open(a, &(struct uapp_window_desc){
        .title = "Taskbar", .w = 1, .h = 1, .shell = 4, .on_draw = on_draw,
        .on_press = on_press, .on_release = on_release, .on_motion = on_motion, .on_leave = on_leave,
        .on_button = on_button, .on_wheel = on_wheel,
    });
    if (!g_win) fprintf(stderr, "deskshell: no window for the taskbar\n");
}

// --- `diag start bar` ------------------------------------------------------------

static char *g_out;
static int g_len, g_cap_out;

static void put(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void put(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(g_out + g_len, (size_t)(g_cap_out - g_len), fmt, ap);
    va_end(ap);
    g_len = n < 0 ? g_len : n >= g_cap_out - g_len ? g_cap_out - 1 : g_len + n;
}

static void put_str(const char *s) {
    for (; *s && g_len < g_cap_out - 8; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') put("\\%c", c);
        else if (c < 0x20) put("\\u%04x", c);
        else g_out[g_len++] = (char)c;
    }
    g_out[g_len] = 0;
}

int bar_report(char *out, int cap) {
    static const char *const EDGE[] = { "bottom", "top", "left", "right" };
    g_out = out;
    g_cap_out = cap;
    g_len = 0;
    if (g_told) layout();   // as the next frame would draw it
    put("{\"told\":%s,\"w\":%d,\"h\":%d,\"x\":%d,\"y\":%d,\"edge\":\"%s\",\"out\":%s,\"drawn\":%s,"
        "\"insets\":[%d,%d,%d,%d],\"size\":[%d,%d],\"hover\":%d,\"pressed\":%d,"
        "\"last\":{\"ev\":\"%s\",\"x\":%d,\"y\":%d,\"buttons\":%u},\"motions\":%u,\"presses\":%u,\"clicks\":%u,"
        "\"heard\":%u,\"redraws\":%u,"
        "\"ink\":{\"button\":%u,\"focus\":%u,\"text\":%u},\"buttons\":[",
        g_told ? "true" : "false", g_w, g_h, g_x, g_y, EDGE[WIN_BAR_EDGE(g_mods)],
        g_mods & WIN_BAR_OUT ? "true" : "false", drawn() ? "true" : "false", WIN_BAR_INSET(g_mods, 0),
        WIN_BAR_INSET(g_mods, 1), WIN_BAR_INSET(g_mods, 2), WIN_BAR_INSET(g_mods, 3),
        g_win ? uapp_window_width(g_win) : 0, g_win ? uapp_window_height(g_win) : 0, g_hover, g_pressed,
        g_last.ev, g_last.x, g_last.y, g_last.buttons, g_motions, g_presses, g_clicks, g_heard_bar, g_redraws,
        base_ink() & 0xFFFFFFu,
        focus_ink() & 0xFFFFFFu, text_ink() & 0xFFFFFFu);
    for (int i = 0; i < g_nbtn; i++) {
        const struct btn *b = &g_btn[i];
        int x = g_x + b->x, y = g_y + b->y;
        put("%s{\"seq\":%u,\"title\":\"", i ? "," : "", b->seq);
        put_str(b->title);
        put("\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d,\"focused\":%s}", x, y, b->w, b->h,
            x + b->w / 2, y + b->h / 2, b->focused ? "true" : "false");
    }
    put("]}\r\n");
    return g_len;
}
