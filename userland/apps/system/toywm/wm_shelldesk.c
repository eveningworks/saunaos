// The desktop's surface, the desktop shell's to draw -- see wm_shelldesk.h.
#include "wm_shelldesk.h"

#include "wm_internal.h"
#include "wm_shell.h"
#include "wm_glass.h"
#include "wm_log.h"
#include "win_proto.h"
#include "ui/uui_primitives.h"
#include "kapi.h"
#include <stdio.h>
#include <stdlib.h>

static int g_on;
// What the shell was last told; `_ok` 0 until it has heard, OWED until its
// inbox takes it.
static struct urect g_told;
static int g_told_ok, g_keys, g_keys_ok;

int wm_shelldesk_on(void) { return g_on; }

static int surface_idx(void) {
    int host = wm_shell_host_pid();
    for (int i = 0; host && i < window_count; i++)
        if (windows[i]->shell == WM_SHELL_DESK && windows[i]->client_pid == host) return i;
    return -1;
}

int wm_shelldesk_is(int pid, uint32_t window) {
    int i = surface_idx();
    return i >= 0 && windows[i]->client_pid == pid && windows[i]->client_win == window;
}

// Placed each time it is asked for: its popups are placed from it.
int wm_shelldesk_target(void) {
    int i = g_on ? surface_idx() : -1;
    if (i < 0) return -1;
    struct window *w = windows[i];
    struct urect a;
    wm_workarea(&a);
    w->x = a.x;
    w->y = a.y;
    // A FRAME OF ANOTHER SIZE is laid out for a work area that is gone: not
    // shown, so it takes no input either.
    return w->client_gen[w->client_front] && w->client_w == a.w && w->client_h == a.h ? i : -1;
}

int wm_shelldesk_at(int mx, int my) {
    int i = wm_shelldesk_target();
    return i >= 0 && uui_hit(windows[i]->x, windows[i]->y, windows[i]->client_w, windows[i]->client_h, mx, my) &&
           wm_point_on_desktop(mx, my);
}

int wm_shelldesk_press(int mx, int my, unsigned bit) {
    if (!g_on) return 0;
    if (!wm_shelldesk_at(mx, my)) return 1;
    int i = wm_shelldesk_target();
    wm_press_arm(i, bit, mx, my);
    wm_client_send_mouse(windows[i], WIN_EV_MOUSE_DOWN, mx, my, bit);
    return 1;
}

int wm_shelldesk_key(int key, unsigned mods) {
    if (!g_on) return 0;
    int to = wm_shelldesk_target();
    // ITS MENU FIRST: wm_key_target() looks for the popups of a window that has
    // the focus, and here none has.
    for (int i = window_count - 1; to >= 0 && i >= 0; i--)
        if (windows[i]->popup && windows[i]->popup_grab && !windows[i]->shell && windows[i]->state != WIN_MINIMIZED &&
            windows[i]->client_pid == windows[to]->client_pid) {
            to = i;
            break;
        }
    if (to >= 0) wm_client_send_key(windows[to], key, mods);
    return 1;
}

// --- where it has ink ----------------------------------------------------------
//
// FOUND FROM THE PIXELS, in tiles: a list of rects sent beside the frame could
// be wrong, and blending a screen of nothing would cost every frame a dragged
// window uncovers.
#define TILE 32
static uint8_t *g_ink;
static int g_tw, g_th, g_inked;   // tiles across and down, and how many have any

static int tile_has_ink(const struct window *w, int tx, int ty) {
    int x0 = tx * TILE, x1 = x0 + TILE < w->client_w ? x0 + TILE : w->client_w;
    int y1 = (ty + 1) * TILE < w->client_h ? (ty + 1) * TILE : w->client_h;
    for (int y = ty * TILE; y < y1; y++) {
        const uint32_t *px = w->client_buf + (size_t)y * (size_t)w->client_w;
        uint32_t any = 0;
        for (int x = x0; x < x1; x++) any |= px[x];
        if (any >> 24) return 1;
    }
    return 0;
}

static void ink_rect(const struct window *w, int x0, int y0, int x1, int y1) {
    if (x1 > w->client_w) x1 = w->client_w;
    if (y1 > w->client_h) y1 = w->client_h;
    if (x1 <= x0 || y1 <= y0) return;
    for (int ty = y0 / TILE; ty <= (y1 - 1) / TILE; ty++)
        for (int tx = x0 / TILE; tx <= (x1 - 1) / TILE; tx++) {
            uint8_t *t = &g_ink[ty * g_tw + tx];
            int has = tile_has_ink(w, tx, ty);
            g_inked += has - *t;
            *t = (uint8_t)has;
        }
}

static void ink_forget(void) {
    free(g_ink);
    g_ink = 0;
    g_tw = g_th = g_inked = 0;
}

void wm_shelldesk_ink(const struct window *w, const struct win_damage *dmg) {
    int tw = (w->client_w + TILE - 1) / TILE, th = (w->client_h + TILE - 1) / TILE;
    if (!w->client_buf || tw <= 0 || th <= 0) { ink_forget(); return; }
    if (!g_ink || tw != g_tw || th != g_th) {
        ink_forget();
        g_ink = calloc((size_t)tw * (size_t)th, 1);
        if (!g_ink) { wm_logf("wm: out of memory for the desktop's ink\n"); return; }
        g_tw = tw;
        g_th = th;
        dmg = 0;
    }
    if (!dmg || !(dmg->flags & WIN_DAMAGE_LIST)) { ink_rect(w, 0, 0, w->client_w, w->client_h); return; }
    for (int k = 0; k < dmg->n && k < WIN_DAMAGE_MAX; k++)
        ink_rect(w, dmg->r[k].x, dmg->r[k].y, dmg->r[k].x + dmg->r[k].w, dmg->r[k].y + dmg->r[k].h);
}

void wm_shelldesk_draw(void) {
    int i = wm_shelldesk_target();
    if (i < 0 || !g_ink || !g_inked) return;
    const struct window *w = windows[i];
    // The clip, in the surface's coordinates.
    struct ugfx_clip c;
    ugfx_clip_save(wm_surface(), &c);
    int x0 = 0, y0 = 0, x1 = w->client_w, y1 = w->client_h;
    if (c.active) {
        if (c.x0 - w->x > x0) x0 = c.x0 - w->x;
        if (c.y0 - w->y > y0) y0 = c.y0 - w->y;
        if (c.x1 - w->x < x1) x1 = c.x1 - w->x;
        if (c.y1 - w->y < y1) y1 = c.y1 - w->y;
    }
    if (x1 <= x0 || y1 <= y0) return;
    for (int ty = y0 / TILE; ty <= (y1 - 1) / TILE; ty++)
        for (int tx = x0 / TILE; tx <= (x1 - 1) / TILE; tx++) {
            int from = tx;   // a run of inked tiles is one blend
            while (tx <= (x1 - 1) / TILE && g_ink[ty * g_tw + tx]) tx++;
            if (tx > from) wm_glass_draw_over_part(w, from * TILE, ty * TILE, (tx - from) * TILE, TILE);
        }
}

// --- the surface's life ----------------------------------------------------------

static void damage_area(void) {
    struct urect a;
    wm_workarea(&a);
    wm_damage_rect(a.x, a.y, a.w, a.h);
    WM_REDRAW();
}

void wm_shelldesk_set(int on) {
    if (g_on == !!on) return;
    g_on = !!on;
    g_told_ok = g_keys_ok = 0;
    damage_area();
}

void wm_shelldesk_adopt(int idx) {
    struct window *w = windows[idx];
    w->shell = WM_SHELL_DESK;
    w->popup = 1;
    w->popup_grab = 0;
    w->popup_parent = WIN_DIALOG_NO_OWNER;
    w->dialog = 0;
    w->modal = 0;
    w->w = w->client_w;   // no chrome
    w->h = w->client_h;
    // A NUMBER OF ITS OWN: a press on it is armed by it (struct wm_ref).
    if (!w->open_seq) w->open_seq = wm_open_seq_for(w->client_pid);
    wm_logf("wm: pid %d's window %u is the desktop's\n", w->client_pid, w->client_win);
    wm_shell_hide(idx);
    ink_forget();
    g_keys_ok = 0;
}

int wm_shelldesk_presented(int idx, int cw, int ch) {
    struct window *w = windows[idx];
    struct urect a;
    wm_workarea(&a);
    w->x = a.x;
    w->y = a.y;
    // From not shown to shown, or back.
    if (cw != w->w || ch != w->h) damage_area();
    w->w = cw;
    w->h = ch;
    return idx;
}

static int push(uint32_t window, uint32_t type, int32_t a, int32_t b) {
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = type;
    ev.window = window;
    ev.a = a;
    ev.b = b;
    return wm_client_push_event(wm_shell_host_pid(), &ev);
}

void wm_shelldesk_poll(void) {
    if (!wm_shell_host_pid()) return;
    struct urect a = { 0, 0, 0, 0 };   // not wanted: no size, and the shell lets its buffers go
    if (g_on) wm_workarea(&a);
    int same = g_told.x == a.x && g_told.y == a.y && g_told.w == a.w && g_told.h == a.h;
    if (!g_told_ok || !same) {
        if (!push(0, WIN_EV_SHELL_DESK, (int32_t)((uint32_t)(a.w & 0xFFFF) | ((uint32_t)(a.h & 0xFFFF) << 16)),
                  (int32_t)((uint32_t)(a.x & 0xFFFF) | ((uint32_t)(a.y & 0xFFFF) << 16))))
            return;
        // MOVED AND NOT RESIZED, its frame is right where it is: no present
        // will come to say that it is somewhere else now.
        if (g_told_ok) {
            wm_damage_rect(g_told.x, g_told.y, g_told.w, g_told.h);
            damage_area();
        }
        g_told = a;
        g_told_ok = 1;
    }
    int i = surface_idx();
    if (i < 0) return;
    int keys = g_on && wm_focus_index() < 0;
    if ((!g_keys_ok || keys != g_keys) && push(windows[i]->client_win, WIN_EV_FOCUS, keys, 0)) {
        g_keys = keys;
        g_keys_ok = 1;
    }
}

void wm_shelldesk_client_gone(int pid) {
    if (!pid || pid != wm_shell_host_pid()) return;
    g_told_ok = g_keys_ok = 0;
    ink_forget();
    if (g_on) damage_area();
}

int wm_shelldesk_describe(char *out, int cap) {
    int i = surface_idx(), t = wm_shelldesk_target();
    const struct window *w = i >= 0 ? windows[i] : 0;
    struct urect a;
    wm_workarea(&a);
    int n = snprintf(out, (size_t)cap,
                     "\"desk\":{\"on\":%s,\"surface\":%d,\"shown\":%s,\"rect\":[%d,%d,%d,%d],\"area\":[%d,%d,%d,%d],"
                     "\"told\":%s,\"keys\":%s,\"tiles\":[%d,%d],\"tile\":%d}",
                     g_on ? "true" : "false", w ? (int)w->client_win : -1, t >= 0 ? "true" : "false",
                     w ? w->x : 0, w ? w->y : 0, w ? w->client_w : 0, w ? w->client_h : 0, a.x, a.y, a.w, a.h,
                     g_told_ok ? "true" : "false", g_keys_ok && g_keys ? "true" : "false", w ? g_inked : 0, g_tw * g_th, TILE);
    return n < cap ? n : cap - 1;
}
