// Windows that outlive the desktop -- see wm_keep.h.
#include "wm_keep.h"
#include "wm_internal.h"
#include "wm_geometry.h"
#include "wm_log.h"
#include "base/uwmchan.h"
#include "string.h"
#include "rt/sys.h"

static struct wmchan_place *place_of(int pid, uint32_t id) {
    struct wmchan_keep *k = id < WMCHAN_PLACES ? wm_client_keep(pid) : 0;
    return k ? &k->place[id] : 0;
}

static int kept(const struct window *w) {
    return wm_client_is_client_window(w) && !w->popup && !w->desklet;
}

static uint64_t g_began_ns;   // this desktop's first frame, or the first window back if sooner

void wm_keep_sync(void) {
    if (!g_began_ns) g_began_ns = sys_monotonic_ns();
    for (int i = 0; i < window_count; i++) {
        const struct window *w = windows[i];
        struct wmchan_place *to = kept(w) ? place_of(w->client_pid, w->client_win) : 0;
        if (!to) continue;
        struct wmchan_place p;
        k_memset(&p, 0, sizeof p);
        p.used = 1;
        p.state = (uint8_t)w->state;
        p.fs_prev = (uint8_t)w->fs_prev;
        p.min_prev = (uint8_t)w->min_prev;
        p.above = w->above != 0;
        p.fullscreen = w->fullscreen != 0;
        p.no_decor = w->no_decor != 0;
        p.snap = w->snap;
        p.z = (uint32_t)i + 1;
        p.open_seq = w->open_seq;
        p.task_rank = w->task_rank;
        p.x = w->x; p.y = w->y;
        p.saved_x = w->saved_x; p.saved_y = w->saved_y;
        p.saved_w = w->saved_w; p.saved_h = w->saved_h;
        if (k_memcmp(to, &p, sizeof p) != 0) *to = p;
    }
}

void wm_keep_forget(int pid, uint32_t id) {
    struct wmchan_place *p = place_of(pid, id);
    if (p) p->used = 0;
}

// A state as the app's memory has it: anything else is an ordinary window.
static enum window_state state_of(uint8_t v) {
    return v == WIN_MINIMIZED || v == WIN_MAXIMIZED ? (enum window_state)v : WIN_NORMAL;
}

// Four nibbles, sixths of the work area, each pair in order (wm_snap.h).
static int zone_ok(uint16_t z) {
    int x0 = z & 15, x1 = z >> 4 & 15, y0 = z >> 8 & 15, y1 = z >> 12;
    return x0 < x1 && x1 <= 6 && y0 < y1 && y1 <= 6;
}

// Far enough out for any window and any screen, and no sum overflows.
static int near(int32_t v) { return v > -32768 && v < 32768; }

// AN ORDER NUMBER IS ONE WINDOW'S: struct wm_ref finds a window by its
// open_seq, so one already taken -- by an app that lied, or a window
// opened since -- is not given twice. 0 asks for the next.
static uint32_t own_seq(uint32_t seq) {
    if (!seq || seq > WM_SEQ_APPS_MAX) return 0;
    for (int i = 0; i < window_count; i++)
        if (windows[i]->open_seq == seq || windows[i]->task_rank == seq) return 0;
    wm_open_seq_past(seq);
    return seq;
}

int wm_keep_restore(struct window *win, int w, int h) {
    const struct wmchan_place *from = place_of(win->client_pid, win->client_win);
    if (!from) return 0;
    struct wmchan_place p = *from;   // ONCE: the app can write it meanwhile
    if (!p.used || !near(p.x) || !near(p.y)) return 0;

    win->kept = 1;
    win->keep_z = p.z && p.z < 0x3fffffffu ? p.z : 1;
    win->state = state_of(p.state);
    win->fs_prev = state_of(p.fs_prev) == WIN_MAXIMIZED ? WIN_MAXIMIZED : WIN_NORMAL;
    win->min_prev = state_of(p.min_prev) == WIN_MAXIMIZED ? WIN_MAXIMIZED : WIN_NORMAL;
    win->above = p.above != 0;
    // BEFORE THE SIZE: both decide whether there is a frame around it.
    win->fullscreen = p.fullscreen != 0;
    win->no_decor = p.no_decor != 0;
    wm_client_content_size(win, w, h);
    win->x = p.x;
    win->y = p.y;
    win->snap = zone_ok(p.snap) ? p.snap : 0;
    // Nothing to restore to is nothing, but not for a window that will.
    if (win->fullscreen || win->snap || win->state == WIN_MAXIMIZED || win->min_prev == WIN_MAXIMIZED) {
        win->saved_x = win->x; win->saved_y = win->y;
        win->saved_w = win->w; win->saved_h = win->h;
    }
    if (near(p.saved_x) && near(p.saved_y) && p.saved_w > 0 && p.saved_h > 0 &&
        near(p.saved_w) && near(p.saved_h)) {
        win->saved_x = p.saved_x; win->saved_y = p.saved_y;
        win->saved_w = p.saved_w; win->saved_h = p.saved_h;
    }
    win->open_seq = own_seq(p.open_seq);
    win->task_rank = p.task_rank == win->open_seq ? win->open_seq : own_seq(p.task_rank);
    if ((p.open_seq && !win->open_seq) || (p.task_rank && !win->task_rank))
        wm_logf("wm: pid %d window %u came back to find its number taken (%u, %u)\n", win->client_pid,
                win->client_win, p.open_seq, p.task_rank);
    return 1;
}

// Apps come back as this desktop starts: they wait 15 s at most, and a busy
// one a little more. A window that claims a place later is let in like any
// new one, or the claim would be a way past focus stealing prevention.
#define BACK_MS 30000
// THE FIRST BACK MAY BE BEFORE THE FIRST FRAME, on a fast machine: that starts
// the clock too, or they were all let in as new, the first of them on top.
static int starting(void) {
    uint64_t now = sys_monotonic_ns();
    if (!g_began_ns) g_began_ns = now;
    return now - g_began_ns < BACK_MS * 1000000ull;
}

int wm_keep_restack(int idx) {
    // UNDER the first window that was over it, and under every one opened
    // since: apps come back in no order, the busy ones last.
    struct window *w = windows[idx];
    int early = starting();
    int to = early ? idx : wm_focus_admit(idx);
    for (int i = 0; early && i < idx; i++)
        if (!windows[i]->desklet && !windows[i]->shell &&   // neither has a place among the windows
            (!windows[i]->keep_z || windows[i]->keep_z > w->keep_z)) { to = i; break; }
    for (int i = idx; early && i > to; i--) windows[i] = windows[i - 1];
    windows[to] = w;

    // THE SCREEN MAY BE ANOTHER SIZE than the one it filled or stood on.
    if (w->fullscreen) {
        w->x = w->y = 0;
        if (w->client_w != screen_w || w->client_h != screen_h) wm_client_send_resize(w, screen_w, screen_h);
    } else if (w->state == WIN_MAXIMIZED) {
        wm_geometry_maximize(w);
    } else {
        wm_ensure_reachable(to);
    }
    wm_logf("wm: pid %d window %u is back at %d,%d (%dx%d)\n", w->client_pid, w->client_win,
            w->x, w->y, w->w, w->h);
    return to;
}

void wm_keep_never(int pid) {
    struct wmchan_keep *k = wm_client_keep(pid);
    if (k) k->fate = WMCHAN_FATE_GONE;
}

void wm_keep_leaving(int restart) {
    struct wmchan_keep *k;
    for (int i = 0; wm_client_keep_at(i, &k); i++)
        if (k->fate != WMCHAN_FATE_GONE) k->fate = restart ? WMCHAN_FATE_RESTART : WMCHAN_FATE_GONE;
}

int wm_keep_returns(int pid) {
    const struct wmchan_keep *k = wm_client_keep(pid);
    return k && k->returns == 1 && k->fate != WMCHAN_FATE_GONE;
}
