// The strip's surface, the desktop shell's to draw -- see wm_shellbar.h.
#include "wm_shellbar.h"

#include "wm_internal.h"
#include "wm_shell.h"
#include "wm_glass.h"
#include "wm_log.h"
#include "wm_taskbar.h"
#include "win_proto.h"
#include "ui/uui_primitives.h"
#include "kapi.h"
#include <stdio.h>

_Static_assert(TASKBAR_EDGE_BOTTOM == 0 && TASKBAR_EDGE_TOP == 1 && TASKBAR_EDGE_LEFT == 2 &&
               TASKBAR_EDGE_RIGHT == 3, "WIN_BAR_EDGE() is the strip's own edge");

static int g_on;
// What the shell was last told (WIN_EV_SHELL_BAR); `g_told_ok` 0 until a
// shell has heard it, so a new one always does.
static struct { int32_t a, b; uint32_t mods; } g_told;
static int g_told_ok;

static int surface_idx(void) {
    int host = wm_shell_host_pid();
    for (int i = 0; host && i < window_count; i++)
        if (windows[i]->shell == WM_SHELL_BAR && windows[i]->client_pid == host) return i;
    return -1;
}

int wm_shellbar_on(void) { return g_on; }

int wm_shellbar_at(int mx, int my) {
    return g_on && taskbar_band_hit(mx, my) && !wm_top_covers_screen();
}

// ON THE BAND, wherever it is this instant: a slide moves it every frame.
static void place(struct window *w) {
    struct urect r;
    taskbar_band(&r);
    w->x = r.x;
    w->y = r.y;
}

int wm_shellbar_target(void) {
    int i = g_on ? surface_idx() : -1;
    if (i < 0) return -1;
    struct window *w = windows[i];
    if (!w->client_gen[w->client_front]) return -1;   // nothing presented yet
    // A FRAME OF ANOTHER SIZE IS NOT SHOWN (wm_shellbar_draw()), so it takes
    // no input either: a press on the bare ground must not reach a button of
    // the old layout.
    struct urect r;
    taskbar_band(&r);
    if (w->client_w != r.w || w->client_h != r.h) return -1;
    place(w);
    return i;
}

void wm_shellbar_set(int on) {
    on = !!on;
    if (on == g_on) return;
    g_on = on;
    wm_logf("wm: the strip is %s\n", on ? "the desktop shell's" : "the compositor's");
    taskbar_damage();
    WM_REDRAW();
    wm_shellbar_poll();
}

void wm_shellbar_press(int mx, int my, unsigned bit) {
    int i = wm_shellbar_target();
    if (i < 0) return;   // the ground alone: it takes the press
    wm_press_arm(i, bit, mx, my);
    wm_client_send_mouse(windows[i], WIN_EV_MOUSE_DOWN, mx, my, bit);
}

void wm_shellbar_adopt(int idx) {
    struct window *w = windows[idx];
    w->shell = WM_SHELL_BAR;
    w->popup = 1;
    w->popup_grab = 0;
    w->popup_parent = WIN_DIALOG_NO_OWNER;
    w->dialog = 0;
    w->modal = 0;
    w->w = w->client_w;   // no chrome
    w->h = w->client_h;
    // A NUMBER OF ITS OWN: a press on it is armed by it (struct wm_ref).
    if (!w->open_seq) w->open_seq = wm_open_seq_for(w->client_pid);
    wm_logf("wm: pid %d's window %u is the strip's\n", w->client_pid, w->client_win);
    wm_shell_hide(idx);
    g_told_ok = 0;
    wm_shellbar_poll();
}

int wm_shellbar_presented(int idx, int cw, int ch) {
    struct window *w = windows[idx];
    place(w);
    if (cw != w->w || ch != w->h) taskbar_damage();
    w->w = cw;
    w->h = ch;
    return idx;
}

static int clamp_inset(int v) { return v < 0 ? 0 : v > 0x7F ? 0x7F : v; }

void wm_shellbar_poll(void) {
    if (surface_idx() < 0) return;
    struct urect r;
    taskbar_band(&r);
    struct taskbar_geom g;
    taskbar_geom(&g);
    int32_t a = (int32_t)((uint32_t)(r.w & 0xFFFF) | ((uint32_t)(r.h & 0xFFFF) << 16));
    int32_t b = (int32_t)((uint32_t)(uint16_t)(int16_t)r.x | ((uint32_t)(uint16_t)(int16_t)r.y << 16));
    uint32_t mods = (uint32_t)taskbar_edge() | (taskbar_slide() == 0 ? WIN_BAR_OUT : 0) |
                    (g_on ? WIN_BAR_DRAWN : 0) |
                    WIN_BAR_INSETS(clamp_inset(g.px - r.x), clamp_inset(g.py - r.y),
                                   clamp_inset(r.x + r.w - g.px - g.pw), clamp_inset(r.y + r.h - g.py - g.ph));
    // A SLIDE MOVES THE BAND EVERY FRAME, and the shell draws the same pixels
    // wherever it is: its place is said when the slide is over, not per frame.
    if (g_told_ok && a == g_told.a && mods == g_told.mods && (b == g_told.b || taskbar_sliding())) return;
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_SHELL_BAR;
    ev.a = a;
    ev.b = b;
    ev.mods = mods;
    // OWED, NOT DROPPED: a full inbox is asked again next frame.
    if (!wm_client_push_event(wm_shell_host_pid(), &ev)) return;
    g_told.a = a;
    g_told.b = b;
    g_told.mods = mods;
    g_told_ok = 1;
}

// A FRAME OF ANOTHER SIZE IS NOT SHOWN: the band just changed, and one laid
// out for the old one would hang over the windows. The ground is, until the
// shell's answer comes.
void wm_shellbar_draw(void) {
    int i = wm_shellbar_target();   // -1 for a frame of another size
    if (i >= 0) wm_glass_draw_marked(windows[i]);
}

void wm_shellbar_client_gone(int pid) {
    if (!pid || pid != wm_shell_host_pid()) return;
    g_told_ok = 0;
    if (g_on) taskbar_damage();   // the ground alone, now
}

int wm_shellbar_describe(char *out, int cap) {
    int i = surface_idx();
    int t = wm_shellbar_target();
    struct window *w = i >= 0 ? windows[i] : 0;
    if (w) place(w);   // where a press would find it now
    struct urect r;
    taskbar_band(&r);
    int n = snprintf(out, (size_t)cap,
                     "\"bar\":{\"switch\":%s,\"surface\":%d,\"shown\":%s,\"rect\":[%d,%d,%d,%d],"
                     "\"band\":[%d,%d,%d,%d],\"told\":%s}",
                     g_on ? "true" : "false", w ? (int)w->client_win : -1,
                     t >= 0 && wm_taskbar_drawn() ? "true" : "false", w ? w->x : 0, w ? w->y : 0,
                     w ? w->client_w : 0, w ? w->client_h : 0, r.x, r.y, r.w, r.h,
                     g_told_ok ? "true" : "false");
    return n < cap ? n : cap - 1;
}
