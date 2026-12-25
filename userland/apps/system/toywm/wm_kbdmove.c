// wm_kbdmove.c -- a window moved or sized from the keyboard (wm_kbdmove.h).
//
// Nothing here moves a window: the arrows move the POINTER and
// wm_update_drag_resize() runs its ordinary drag with the button held for
// it, so a keyboard move looks, clamps and snaps as a mouse one does.

#include "wm_kbdmove.h"
#include "wm_internal.h"
#include "wm_overlay.h"
#include "wm_rawin.h"
#include "wm_snap.h"
#include "ui/ugfx.h"   // ugfx_px()
#include "keyboard.h"

enum { KM_NONE, KM_MOVE, KM_SIZE };

static int g_mode;
static struct wm_ref g_win;
static int g_ox, g_oy, g_ow, g_oh;   // where it was, for Esc
static uint16_t g_snap;              // ...and the zone it was snapped into, which a move leaves
static int g_cx, g_cy;               // a size's start, in the middle, until an edge is picked

static void put_pointer(int *x, int *y) { wm_rawin_warp(x, y); }

int wm_kbdmove_start(int idx, int size) {
    if (g_mode || idx < 0 || idx >= window_count) return 0;
    if (wm_ref_get(dragging) || wm_ref_get(resizing)) return 0;
    struct window *w = windows[idx];
    if (w->state != WIN_NORMAL || w->fullscreen || w->popup || (size && !w->resizable)) return 0;
    wm_overlay_close_others("kbdmove");
    g_ox = w->x;
    g_oy = w->y;
    g_ow = w->w;
    g_oh = w->h;
    g_snap = w->snap;
    if (!size) {
        // On the caption, as Windows puts it: toywm's title bar, or the top
        // of a window that draws its own.
        int cap = WM_TITLEBAR_H < w->h ? WM_TITLEBAR_H : w->h, frame = wm_frame_w(w);
        int px = w->x + w->w / 2, py = w->y + (frame > 1 ? frame : 0) + cap / 2;
        put_pointer(&px, &py);
        wm_begin_move(idx, px, py);
        g_win = dragging;
    } else {
        bring_to_front(idx);
        w = windows[window_count - 1];
        g_cx = w->x + w->w / 2;
        g_cy = w->y + w->h / 2;
        put_pointer(&g_cx, &g_cy);
        g_win = wm_ref_of(w);
    }
    g_mode = size ? KM_SIZE : KM_MOVE;
    WM_REDRAW();
    return 1;
}

int wm_kbdmove_holds(void) { return g_mode != KM_NONE; }
int wm_kbdmove_open(void) { return g_mode != KM_NONE; }
int wm_kbdmove_picking(void) { return g_mode == KM_SIZE && !wm_ref_get(resizing); }

// A size's edges begin to follow the pointer from (mx, my).
static void pick(int edges, int mx, int my) {
    int idx = wm_ref_idx(g_win);
    if (idx >= 0) wm_begin_resize(idx, edges, mx, my);
}

void wm_kbdmove_end(void) {
    // The drag's release, on the next tick, puts the window where it is.
    g_mode = KM_NONE;
    g_win = WM_REF_NONE;
}

static void cancel(void) {
    int idx = wm_ref_idx(g_win);
    if (wm_ref_get(dragging) || wm_ref_get(resizing)) wm_drag_cancel(g_ox, g_oy, g_ow, g_oh);
    if (idx >= 0 && g_snap && windows[idx]->snap != g_snap) wm_snap_window(idx, g_snap);   // back into its tile
    wm_kbdmove_end();
}

void wm_kbdmove_tick(int mx, int my) {
    if (!g_mode) return;
    int idx = wm_ref_idx(g_win);
    // ITS WINDOW WENT, OR SOMETHING ELSE TOOK THE FOCUS: it ends where it is.
    if (idx < 0 || idx != wm_focus_index() || windows[idx]->state != WIN_NORMAL) {
        wm_kbdmove_end();
        return;
    }
    if (wm_kbdmove_picking()) {
        // A motion picks a size's edge too: the side it went toward.
        int t = ugfx_px(8), dx = mx - g_cx, dy = my - g_cy, e = 0;
        if (dx <= -t) e |= WM_EDGE_LEFT;
        if (dx >= t) e |= WM_EDGE_RIGHT;
        if (dy <= -t) e |= WM_EDGE_TOP;
        if (dy >= t) e |= WM_EDGE_BOTTOM;
        if (e) pick(e, mx, my);
    }
}

// The arrow's direction, or 0 for any other key; *fine for Ctrl's 1 px.
static int arrow(int key, uint8_t mods, int *dx, int *dy, int *fine) {
    *dx = *dy = 0;
    *fine = (mods & KEY_MOD_CTRL) != 0;
    switch (key) {
    case KEY_CTRL_ARROW_LEFT: *fine = 1; /* fall through */
    case KEY_ARROW_LEFT: case KEY_SHIFT_ARROW_LEFT: *dx = -1; return 1;
    case KEY_CTRL_ARROW_RIGHT: *fine = 1; /* fall through */
    case KEY_ARROW_RIGHT: case KEY_SHIFT_ARROW_RIGHT: *dx = 1; return 1;
    case KEY_ARROW_UP: case KEY_SHIFT_ARROW_UP: *dy = -1; return 1;
    case KEY_ARROW_DOWN: case KEY_SHIFT_ARROW_DOWN: *dy = 1; return 1;
    default: return 0;
    }
}

static int edge_of(int dx, int dy) {
    return dx < 0 ? WM_EDGE_LEFT : dx > 0 ? WM_EDGE_RIGHT : dy < 0 ? WM_EDGE_TOP : WM_EDGE_BOTTOM;
}

int wm_kbdmove_key(int key, uint8_t mods) {
    if (!g_mode) return 0;
    if (key == 0x1B) {
        cancel();
        WM_REDRAW();
        return 1;
    }
    if (key == '\n' || key == '\r') {
        wm_kbdmove_end();
        WM_REDRAW();
        return 1;
    }
    int dx, dy, fine;
    // THE LOOP OWNS THE PLAIN KEYS, as Win32's does -- typing reaches no
    // window meanwhile -- and leaves the chords to the shortcuts after it.
    if (!arrow(key, mods, &dx, &dy, &fine)) return !(mods & (KEY_MOD_ALT | KEY_MOD_SUPER));
    struct window *w = wm_ref_get(g_win);
    if (!w) return 1;
    int px = wm_ptr_x, py = wm_ptr_y;
    if (g_mode == KM_SIZE) {
        int e = edge_of(dx, dy);
        int across = (e & (WM_EDGE_LEFT | WM_EDGE_RIGHT)) ? (WM_EDGE_LEFT | WM_EDGE_RIGHT)
                                                           : (WM_EDGE_TOP | WM_EDGE_BOTTOM);
        int have = wm_ref_get(resizing) ? resize_edges : 0;
        if (!have) {
            // THE FIRST ARROW PICKS AN EDGE, and the pointer goes onto it:
            // Windows' keyboard size.
            px = e & WM_EDGE_LEFT ? w->x : e & WM_EDGE_RIGHT ? w->x + w->w - 1 : w->x + w->w / 2;
            py = e & WM_EDGE_TOP ? w->y : e & WM_EDGE_BOTTOM ? w->y + w->h - 1 : w->y + w->h / 2;
            put_pointer(&px, &py);
            pick(e, px, py);
            WM_REDRAW();
            return 1;
        }
        if (!(have & across)) {
            // AN ARROW ACROSS IT MAKES A CORNER, in the drag under way: the
            // dragged edge is the size asked so far (an outline, or a client
            // yet to answer), so only the new axis starts again, from its
            // edge, which has not moved.
            if (across & WM_EDGE_LEFT) {
                px = e & WM_EDGE_LEFT ? resize_start_x : resize_start_x + resize_start_w - 1;
                put_pointer(&px, &py);
                resize_start_mx = px;
            } else {
                py = e & WM_EDGE_TOP ? resize_start_y : resize_start_y + resize_start_h - 1;
                put_pointer(&px, &py);
                resize_start_my = py;
            }
            resize_edges |= e;
            WM_REDRAW();
            return 1;
        }
    }
    int step = fine ? 1 : ugfx_px(8);
    px += dx * step;
    py += dy * step;
    put_pointer(&px, &py);
    WM_REDRAW();
    return 1;
}

int wm_kbdmove_click(int mx, int my) {
    (void)mx;
    (void)my;
    if (!g_mode) return 0;
    // The press ends it, and goes no further; the drag goes on under the
    // real button until it comes up, as a press on a title bar does.
    wm_kbdmove_end();
    return 1;
}
