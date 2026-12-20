// Desklets: the host's life, and a window becoming one -- see wm_desklets.h.
#include "wm_desklets.h"

#include "wm_internal.h"
#include "wm_shadow.h"   // wm_damage_window_rect()
#include "wm_spawn.h"    // the host starts off the frame
#include "wm_log.h"
#include "wm_watch.h"          // the filesystem's change counter
#include "base/udesklet_file.h"
#include "base/ugrow.h"
#include "base/uworker.h"
#include "rt/sys.h"
#include "kapi.h"
#include <stdio.h>
#include <string.h>

static int g_pid;               // the host we spawned, or 0
static int g_edit;              // edit mode (wm_desklets.h)
static int g_edit_told;         // the running host has heard g_edit
static void tell_edit(void);
static int g_verified;          // g_pid's spawn path checked: 1 ours, -1 not
static int g_starting;
static int g_failures;          // quick deaths in a row
static uint64_t g_started_at;   // ticks
static uint64_t g_retry_at;     // ticks; 0 = no restart pending

// IS ANYTHING SAVED: what starts the host with no add. Read on the worker at
// start and after a crash, whose desklets may have come or gone meanwhile; a
// host let go had none.
enum { SAVED_UNKNOWN = -1, SAVED_NONE, SAVED_SOME };
static int g_saved = SAVED_UNKNOWN;
static int g_saved_busy;

// ADDS NOT YET SENT, oldest first: none can be until the host has connected,
// nor to one that has been let go.
static struct owed_add { uint32_t hash; int x, y; } *g_owed;
static int g_nowed, g_owedcap;
static int g_sent;              // adds sent to this host
static int g_idle_pid, g_idle_adds;   // who last said it is idle, and after how many
static int g_leaving;           // this host was sent WIN_EV_DESKLET_QUIT

#define RETRY_TICKS 200          // 2 s between a death and the restart
#define QUICK_TICKS 1000         // dying within 10 s of starting counts
#define FAILURES_MAX 3           // then stop until a widget is added

// Not started again until the next add: what was owed goes, and edit mode.
static void give_up(void) {
    g_failures = FAILURES_MAX;
    g_nowed = 0;
    wm_desklets_set_edit(0);
}

static void started(int pid, void *ctx) {
    (void)ctx;
    g_starting = 0;
    if (pid <= 0) {
        wm_logf("wm: desklet host %s FAILED to start\n", WM_DESKLETS_HOST);
        give_up();   // a missing program will not appear by retrying
        return;
    }
    g_pid = pid;
    g_verified = 0;
    g_edit_told = 0;   // told once its channel is up (wm_desklets_poll())
    g_started_at = sys_ticks();
    wm_track_launched(pid);   // wm.c's reaper owns the zombie
    wm_logf("wm: desklet host started as pid %d\n", pid);
}

// --- the installed types -----------------------------------------------------

static struct udesklet_type *g_types;   // the frame's copy
static int g_ntypes;
static struct types_job {
    struct udesklet_type *t;
    int n;
} g_job;
static int g_job_busy;
static int g_types_stale = 1;   // read again at the next poll

static void types_run(void *ctx) {
    struct types_job *j = ctx;
    j->n = udesklet_types_list(UDESKLET_DIR, &j->t);
}

static void types_done(void *ctx) {
    struct types_job *j = ctx;
    udesklet_types_free(g_types, g_ntypes);
    g_types = j->t;
    g_ntypes = j->n;
    j->t = 0;
    j->n = 0;
    g_job_busy = 0;
}

int wm_desklets_types(const struct udesklet_type **out) {
    g_types_stale = 1;   // asked for a menu: look again for the next one
    *out = g_types;
    return g_ntypes;
}

// No watch covers /usr/share/desklets, so a component added or removed is
// seen at the next settings change -- or the next time the menu opens,
// which asks again (the menu shows what the last read found).
static void poll_types(void) {
    static uint64_t seen;
    uint64_t gen = wm_watch_config_gen() + wm_watch_gen(WM_TOPIC_APPS);
    if (gen != seen) g_types_stale = 1;
    if (g_job_busy || !g_types_stale) return;
    g_job_busy = uworker_call(types_run, types_done, &g_job);
    if (g_job_busy) { seen = gen; g_types_stale = 0; }
}

static void saved_run(void *ctx) { *(int *)ctx = udesklet_any_saved(); }

static void saved_done(void *ctx) {
    g_saved_busy = 0;
    g_saved = *(int *)ctx ? SAVED_SOME : SAVED_NONE;
}

static void poll_saved(void) {
    static int found;
    if (g_saved != SAVED_UNKNOWN || g_saved_busy) return;
    g_saved_busy = uworker_call(saved_run, saved_done, &found);
}

// What the running host is owed: the mode, the adds, or leave to go. Each
// push fails until the host has connected, and is tried again.
static void tell_host(void) {
    if (!g_pid || g_leaving) return;
    if (!g_edit_told && g_edit) tell_edit();
    while (g_nowed) {
        struct win_event ev;
        k_memset(&ev, 0, sizeof ev);
        ev.type = WIN_EV_DESKLET_ADD;
        ev.a = g_owed[0].x;
        ev.b = g_owed[0].y;
        ev.mods = g_owed[0].hash;
        if (!wm_client_push_event(g_pid, &ev)) return;
        g_sent++;
        g_nowed--;
        memmove(g_owed, g_owed + 1, (size_t)g_nowed * sizeof *g_owed);
    }
    // LET GO ONLY HAVING HANDLED EVERY ADD SENT: one may have crossed its
    // request (abi/win_proto.h's WIN_REQ_DESKLET_IDLE).
    if (g_idle_pid != g_pid || g_idle_adds != g_sent) return;
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_DESKLET_QUIT;
    g_leaving = wm_client_push_event(g_pid, &ev);
}

void wm_desklets_idle(int from, int adds) {
    // Its pid may not be back from the spawn yet (started()).
    if (from != g_pid && !g_starting) return;
    g_idle_pid = from;
    g_idle_adds = adds;
    tell_host();
}

void wm_desklets_poll(void) {
    // NOT IN THE GREETER: the sign-in screen has no desktop to put them on.
    if (wm_greeter) return;
    poll_types();
    tell_host();
    if (g_pid || g_starting || g_failures >= FAILURES_MAX) return;
    poll_saved();
    if (!g_nowed && g_saved != SAVED_SOME) {
        if (g_saved == SAVED_NONE) wm_desklets_set_edit(0);
        return;
    }
    if (g_retry_at && sys_ticks() < g_retry_at) return;
    g_retry_at = 0;
    g_starting = 1;
    g_sent = 0;
    g_idle_pid = 0;
    wm_spawn(WM_DESKLETS_HOST, 0, started, 0);
}

void wm_desklets_client_gone(int pid) {
    if (!pid || pid != g_pid) return;
    g_pid = 0;
    g_verified = 0;
    if (g_leaving) {
        wm_logf("wm: desklet host (pid %d) left: no desklet to show\n", pid);
        g_leaving = 0;
        g_failures = 0;
        g_saved = SAVED_NONE;
        return;
    }
    int quick = sys_ticks() - g_started_at < QUICK_TICKS;
    wm_logf("wm: desklet host (pid %d) exited\n", pid);
    g_saved = SAVED_UNKNOWN;
    g_failures = quick ? g_failures + 1 : 0;
    if (g_failures < FAILURES_MAX) g_retry_at = sys_ticks() + RETRY_TICKS;
    else {
        wm_logf("wm: desklet host keeps failing -- not restarted until a widget is added\n");
        give_up();
    }
}

int wm_desklets_is_host(int pid) {
    if (!pid || pid != g_pid) return 0;
    if (!g_verified) g_verified = wm_pid_exec_is(pid, WM_DESKLETS_HOST) ? 1 : -1;
    return g_verified > 0;
}

static void tell_edit(void) {
    if (!g_pid || g_leaving) return;
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_DESKLET_EDIT;
    ev.a = g_edit;
    g_edit_told = wm_client_push_event(g_pid, &ev);
}

int wm_desklets_editing(void) { return g_edit; }

void wm_desklets_set_edit(int on) {
    on = !!on;
    if (on == g_edit) return;
    g_edit = on;
    wm_logf("wm: desklets %s edit mode\n", on ? "in" : "out of");
    tell_edit();
}

// Its whole rect kept on the screen; one bigger than the screen keeps its corner.
static void clamp_onscreen(struct window *w) {
    if (w->x > screen_w - w->w) w->x = screen_w - w->w;
    if (w->y > screen_h - w->h) w->y = screen_h - w->h;
    if (w->x < 0) w->x = 0;
    if (w->y < 0) w->y = 0;
}

void wm_desklet_request(int idx, int x, int y, unsigned flags) {
    struct window *w = windows[idx];
    // A toplevel, or the unowned dialog a client with no main window opens
    // (the host is one: ui/uapp.h's UAPP_NO_TOPLEVEL).
    if (w->popup || (w->dialog && w->dialog_owner != WIN_DIALOG_NO_OWNER)) return;
    int ox = w->x, oy = w->y, ow = w->w, oh = w->h;
    int first = !w->desklet;
    if (first) {
        // OUT OF EVERYTHING A WINDOW IS: no frame, shadow or state, and
        // the bottom of the activation order, so the window that had the
        // focus keeps it. A create kept from the focus lit an attention
        // mark the desklet must not keep (wm_attention.c).
        wm_attention_set(idx, 0);
        w->desklet = 1;
        w->desklet_focus = 0;
        w->dialog = 0;
        w->modal = 0;
        w->no_decor = 1;
        w->no_shadow = 1;
        w->resizable = 0;
        w->above = 0;
        w->snap = 0;
        w->state = WIN_NORMAL;
        w->w = w->client_w;
        w->h = w->client_h;
        for (int i = idx; i > 0; i--) windows[i] = windows[i - 1];
        windows[0] = w;
        wm_logf("wm: pid %d's window %u is a desklet\n", w->client_pid, w->client_win);
    }
    w->desklet_blur = (flags & WIN_DESKLET_BLUR) ? 1 : 0;
    w->x = x;
    w->y = y;
    clamp_onscreen(w);
    // MOVED ONTO THE SCREEN: its host is told, or it saves where it is not.
    if (w->x != x || w->y != y) wm_desklet_moved(first ? 0 : idx);   // renumbered above
    wm_damage_window_rect(ox, oy, ow, oh);
    wm_damage_window_rect(w->x, w->y, w->w, w->h);
    if (first) wm_focus_sync();
    WM_REDRAW();
}

void wm_desklet_moved(int idx) {
    const struct window *w = windows[idx];
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_DIALOG_PLACED;
    ev.window = w->client_win;
    ev.a = w->x;
    ev.b = w->y;
    wm_client_push_event(w->client_pid, &ev);
}

void wm_desklets_add(uint32_t type_hash, int x, int y) {
    if (!UGROW(g_owed, g_owedcap, g_nowed + 1)) return;
    g_owed[g_nowed++] = (struct owed_add){ type_hash, x, y };
    if (g_failures >= FAILURES_MAX) g_failures = 0;   // the person asks: tried again
    wm_desklets_set_edit(1);   // KDE 6's: adding is editing, ended by Done
    tell_host();
}

int wm_desklets_any(void) {
    for (int i = 0; i < window_count; i++)
        if (windows[i]->desklet) return 1;
    return 0;
}

int wm_desklets_wheel(int mx, int my, int wheel) {
    const int *z = wm_stacking(0);
    for (int k = window_count - 1; k >= 0; k--) {
        const struct window *w = windows[z[k]];
        if (w->state == WIN_MINIMIZED) continue;
        if (mx < w->x || my < w->y || mx >= w->x + w->w || my >= w->y + w->h) continue;
        if (!w->desklet) return 0;   // a window over it has the point
        wm_client_send_wheel(windows[z[k]], wheel);
        return 1;
    }
    return 0;
}

void wm_desklets_unfocus(void) {
    int any = 0;
    for (int i = 0; i < window_count; i++)
        if (windows[i]->desklet && windows[i]->desklet_focus) windows[i]->desklet_focus = 0, any = 1;
    if (any) wm_focus_sync();
}

void wm_desklets_screen_changed(void) {
    for (int i = 0; i < window_count; i++) {
        struct window *w = windows[i];
        if (!w->desklet) continue;
        int ox = w->x, oy = w->y;
        clamp_onscreen(w);
        if (w->x != ox || w->y != oy) wm_desklet_moved(i);
    }
}

int wm_desklets_describe(char *out, int cap) {
    int n = snprintf(out, (size_t)cap, "{\"host\":%d,\"failures\":%d,\"desklets\":[", g_pid, g_failures);
    int first = 1;
    for (int i = 0; i < window_count && n < cap; i++) {
        const struct window *w = windows[i];
        if (!w->desklet) continue;
        n += snprintf(out + n, (size_t)(cap - n),
                      "%s{\"win\":%u,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"blur\":%d,\"focus\":%d,"
                      "\"suspended\":%d,\"present\":%u}",
                      first ? "" : ",", w->client_win, w->x, w->y, w->w, w->h, w->desklet_blur,
                      w->desklet_focus, w->ev_suspended, w->client_seq[w->client_front]);
        first = 0;
    }
    if (n < cap) n += snprintf(out + n, (size_t)(cap - n), "]}");
    return n < cap ? n : cap - 1;
}
