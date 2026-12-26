// The window list published for the desktop shell, and its requests -- see
// wm_winview.h.
#include "wm_winview.h"

#include "wm_internal.h"
#include "wm_shell.h"
#include "wm_shellbar.h"
#include "wm_taskbar.h"
#include "wm_log.h"
#include "base/uwinview.h"
#include "base/ugrow.h"
#include "win_proto.h"
#include "kapi.h"
#include <stdio.h>
#include <stdlib.h>
#include "kappend.h"

static struct win_view *g_view;
static uint32_t g_gen;
static int g_for = -1;     // the shell's pid the object was made (and granted) for; 0 none
static int g_dirty = 1;
static int g_owed;         // the shell has not been told of the view as it is
static int g_failed;       // the last make failed: said once, tried again on the next change

static struct win_view_row *g_rows;   // the frame's rows, built before they are compared
static int g_rows_cap;
static int *g_order;                  // windows[] indices, in open order
static int g_order_cap;

void wm_winview_dirty(void) { g_dirty = 1; }

static int build(void) {
    if (!UGROW(g_order, g_order_cap, window_count)) return -1;
    int n = 0;
    for (int i = 0; i < window_count; i++) {
        if (!taskbar_lists_window(i)) continue;
        // Stamped where it is made; one that was not is stamped here, as the
        // strip's layout does, or it would be missing until the next change.
        struct window *w = windows[i];
        if (!w->open_seq) w->open_seq = wm_open_seq_for(w->client_pid);
        if (!w->task_rank) w->task_rank = wm_open_seq_for(w->client_pid);
        // THE STRIP'S ORDER, which a drag changes, not the order they opened.
        int k = n++;
        while (k > 0 && windows[g_order[k - 1]]->task_rank > w->task_rank) {
            g_order[k] = g_order[k - 1];
            k--;
        }
        g_order[k] = i;
    }
    if (!UGROW(g_rows, g_rows_cap, n ? n : 1)) return -1;
    // A window has no row before its first frame, so until then the button of the
    // one below it stays lit: not a strip with nothing lit, blinking at every
    // window that opens and dark in the screenshot tool's picture.
    int f = wm_focus_drawn_index();
    for (int k = 0; k < n; k++) {
        int i = g_order[k];
        const struct window *w = windows[i];
        struct win_view_row *r = &g_rows[k];
        k_memset(r, 0, sizeof *r);   // the padding too: rows are compared whole
        r->open_seq = w->open_seq;
        r->rank = w->task_rank;
        // Among the rows, not windows[]: a menu or a tooltip opening moves no row.
        for (int j = 0; j < i; j++) r->z += (uint32_t)taskbar_lists_window(j);
        // taskbar_same_app()'s rule as a value: the identity, else the pid.
        r->group = w->app_identity >= 0 ? (uint32_t)w->app_identity + 1u
                 : w->client_pid ? 0x80000000u | (uint32_t)w->client_pid : 0xC0000000u | w->open_seq;
        r->flags = (i == f ? WIN_VIEW_FOCUSED : 0) | (w->state == WIN_MINIMIZED ? WIN_VIEW_MINIMIZED : 0) |
                   (w->above ? WIN_VIEW_ABOVE : 0) | (w->attention ? WIN_VIEW_ATTENTION : 0);
        r->progress = w->tb_progress;
        r->permille = w->tb_permille;
        r->badge = w->tb_badge;
        r->attention_ns = w->attention ? w->attention_ns : 0;
        k_strlcpy(r->title, w->title ? w->title : "", sizeof r->title);
        k_strlcpy(r->app_id, w->app_id, sizeof r->app_id);
        k_strlcpy(r->app_key, w->app_key, sizeof r->app_key);
        k_strlcpy(r->path, wm_identity_path(w->app_identity), sizeof r->path);
    }
    return n;
}

// A NEW OBJECT, for a new shell or a list the old one cannot hold: room for
// twice the rows, so a window opened next does not make another.
static int make(int rows) {
    struct win_view *v = win_view_create(g_gen + 1, (uint32_t)(rows < 8 ? 16 : 2 * rows));
    if (!v) {
        if (!g_failed++) wm_logf("winview: no object for %d windows -- the shell's list stays as it was\n", rows);
        return 0;
    }
    // UNGRANTED IS NO OBJECT: the shell could never read it, and a later
    // change would rewrite it rather than make one it can.
    if (!win_view_grant(v, g_for)) {
        if (!g_failed++) wm_logf("winview: the window list was not granted to the shell (pid %d)\n", g_for);
        win_view_release(v);
        return 0;
    }
    g_failed = 0;
    g_gen++;
    win_view_release(g_view);
    g_view = v;
    return 1;
}

static void publish(void) {
    int n = build();
    // A FAILURE IS TRIED AGAIN NEXT FRAME, not at the next change: the shell
    // would have no list until something moved.
    if (n < 0) {
        if (!g_failed++) wm_logf("winview: out of memory for %d windows\n", window_count);
        g_dirty = 1;
        return;
    }
    int fresh = 0;
    if (!g_view || (uint32_t)n > g_view->cap) {
        if (!make(n)) { g_dirty = 1; return; }
        fresh = 1;
    }
    if (!fresh && g_view->count == (uint32_t)n && !k_memcmp(g_view->r, g_rows, (size_t)n * sizeof *g_rows))
        return;
    win_view_begin(g_view);
    k_memcpy(g_view->r, g_rows, (size_t)n * sizeof *g_rows);
    g_view->count = (uint32_t)n;
    win_view_commit(g_view);
    g_owed = 1;
}

void wm_winview_frame(void) {
    int host = wm_shell_host_pid();
    if (host != g_for) {
        win_view_release(g_view);
        g_view = 0;
        g_for = host;
        g_owed = 0;
        g_dirty = 1;
    }
    if (!host) return;
    // REBUILT EVERY FRAME, written only when a row differs: the strip is the
    // shell's, and a change no caller marked (a raise, the focus moving) would
    // otherwise leave it showing the old one. A few rows, compared whole.
    g_dirty = 0;
    publish();
    if (!g_owed || !g_view) return;
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_SHELL_NEWS;
    ev.a = WIN_SHELL_NEWS_WINDOWS;
    ev.b = (int32_t)g_view->serial;
    ev.mods = g_view->gen;
    if (wm_client_push_event(host, &ev)) g_owed = 0;   // no ring yet, or a full inbox: next frame
}

void wm_winview_request(int what, uint32_t seq, int c, const struct win_shell_rect *r) {
    // ONLY A WINDOW THE STRIP LISTS: the shell cannot reach a menu, a desklet
    // or another of its own surfaces by guessing a number.
    int i = wm_window_by_seq(seq);
    switch (what) {
    case WIN_SHELL_WIN_ACTIVATE:  if (taskbar_lists_window(i)) wm_bring_forward(i); break;
    case WIN_SHELL_WIN_MINIMIZE:  if (taskbar_lists_window(i)) wm_window_minimize(i); break;
    case WIN_SHELL_WIN_CLOSE:     if (taskbar_lists_window(i)) wm_request_close(i); break;
    case WIN_SHELL_WIN_CLOSE_APP: if (taskbar_lists_window(i)) taskbar_close_app(i); break;
    default: wm_shellbar_request(what, seq, c, r); break;   // the strip's own asks
    }
    // TOLD AGAIN WHETHER IT CHANGED OR NOT: the shell draws a click's answer
    // before asking (deskshell's bar.c), and an ask that did nothing -- a
    // window that would not come forward -- must put its truth back.
    if (what == WIN_SHELL_WIN_CLICK) {
        g_dirty = 1;
        g_owed = 1;
    }
}

int wm_winview_describe(char *out, int cap) {
    int n = snprintf(out, (size_t)cap, "\"win\":{\"gen\":%u,\"serial\":%u,\"rows\":%u,\"rects\":[",
                     g_view ? g_view->gen : 0, g_view ? g_view->serial : 0, g_view ? g_view->count : 0);
    if (n < cap) n += wm_shellbar_rects_describe(out + n, cap - n);
    if (n < cap) n += (int)k_strlcpy(out + n, "]}", (size_t)(cap - n));
    return n < cap ? n : cap - 1;
}

uint32_t wm_winview_serial(void) { return g_view ? g_view->serial : 0; }
