// A game's own screen mode (WIN_REQ_SCREEN_MODE, abi/win_proto.h): borrowed
// while the window that named it is fullscreen and in front, and the
// desktop's given back the moment that stops being so.
//
// THE DESKTOP IS NOT TOLD. A borrowed mode is one window's: every other keeps
// its place and size and hears no WIN_EV_SCREEN, so there is nothing to put
// back afterwards -- on Windows, a game's 640x480 heaped every window into
// the corner. So while a mode is borrowed screen_w and screen_h are the GAME's,
// and everything else is placed by wm_desk_size(); a layout asked for meanwhile
// is made when the desktop's mode is back.
//
// THE CHANGE BLOCKS THE LOOP, about half a second on the one display that has
// a use for it, while the screen is dark anyway.
#include "wm.h"
#include "wm_internal.h"
#include "wm_log.h"
#include "win_proto.h"
#include "query_abi.h"
#include "rt/sys.h"

static int g_w, g_h, g_hz;        // borrowed now; g_w 0 for none
static int g_desk_w, g_desk_h;    // the desktop's own size meanwhile
static int g_layout_owed;         // wm_layout_changed() was asked for meanwhile
static uint64_t g_retry_ns;       // the desktop's mode refused: asked again then
#define RETRY_NS 2000000000ull

void wm_desk_size(int *w, int *h) {
    *w = g_w ? g_desk_w : screen_w;
    *h = g_w ? g_desk_h : screen_h;
}

int wm_screenmode_defers_layout(void) {
    if (g_w) g_layout_owed = 1;
    return g_w != 0;
}

void wm_screenmode_ask(int idx, int w, int h, int hz, int any) {
    struct window *win = windows[idx];
    if (w <= 0 || h <= 0 || hz < 0) w = h = hz = 0;
    if (win->mode_w == w && win->mode_h == h && win->mode_hz == hz && win->mode_any == any) return;
    win->mode_w = w;
    win->mode_h = h;
    win->mode_hz = hz;
    win->mode_any = any;
    win->mode_no = 0;
}

// An analog monitor behind a driver that sets modes: a CRT, as near as a
// monitor says. A flat panel on a VGA cable says the same, and scales it.
static int is_crt(void) {
    struct query_display d;
    return sys_query_record(QUERY_DISPLAY, 0, &d, sizeof d) >= (int)sizeof d &&
           (d.caps & QUERY_DISPLAY_CAP_MODESET) && (d.flags & QUERY_DISPLAY_F_EDID) &&
           !(d.flags & QUERY_DISPLAY_F_DIGITAL);
}

static int fb_mode(int w, int h, int hz) {
    struct win_request_msg q;
    for (unsigned i = 0; i < sizeof q; i++) ((uint8_t *)&q)[i] = 0;
    q.type = WIN_REQ_FB_MODE;
    q.a = w;
    q.b = h;
    q.c = hz;
    int ok = sys_win_request(&q) == 0;
    wm_screen_adopt();   // a refusal re-mapped the buffers too
    return ok;
}

static void layout_if_owed(void) {
    if (!g_layout_owed) return;
    g_layout_owed = 0;
    wm_layout_changed();
}

void wm_screenmode_forget(void) {
    if (!g_w) return;
    g_w = g_h = g_hz = 0;
    wm_screen_adopt();
    layout_if_owed();
}

void wm_screenmode_end(void) {
    if (!g_w) return;
    uint64_t now = sys_monotonic_ns();
    if (now < g_retry_ns) return;
    if (!fb_mode(0, 0, 0)) {
        g_retry_ns = now + RETRY_NS;
        wm_logf("wm: the desktop's screen mode did not come back -- asked again in a moment\n");
        return;
    }
    g_w = g_h = g_hz = 0;
    wm_logf("wm: the desktop's screen mode is back, %dx%d\n", screen_w, screen_h);
    layout_if_owed();
}

// The fullscreen window in front, or the one whose own dialog is.
static struct window *front_fullscreen(void) {
    int f = wm_vt_hidden ? -1 : wm_focus_index();
    for (int hops = 0; f >= 0 && !windows[f]->fullscreen && windows[f]->dialog && hops < window_count; hops++)
        f = wm_dialog_owner_index(f);
    return f >= 0 && windows[f]->fullscreen && windows[f]->state != WIN_MINIMIZED ? windows[f] : 0;
}

void wm_screenmode_update(void) {
    struct window *w = front_fullscreen();
    if (!w || !w->mode_w || w->mode_no) { wm_screenmode_end(); return; }
    if (g_w == w->mode_w && g_h == w->mode_h && g_hz == w->mode_hz) return;
    if (w->mode_any || is_crt()) {
        int dw, dh;
        wm_desk_size(&dw, &dh);
        if (fb_mode(w->mode_w, w->mode_h, w->mode_hz)) {
            g_desk_w = dw;
            g_desk_h = dh;
            g_w = w->mode_w;
            g_h = w->mode_h;
            g_hz = w->mode_hz;
            wm_logf("wm: screen mode %dx%d %d Hz borrowed for pid %d\n", g_w, g_h, g_hz, w->client_pid);
            return;
        }
        wm_logf("wm: screen mode %dx%d refused by the display\n", w->mode_w, w->mode_h);
    }
    w->mode_no = 1;   // not asked every pass; another mode asks anew
    wm_screenmode_end();
}
