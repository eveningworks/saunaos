// Client windows, presentation side: the window manager acting as
// **TWS -- the Toy Window Server** -- for ring-3 processes. The
// protocol it serves is TWP (abi/win_proto.h); the client library on
// the other side is Toykit (userland/libs/ui/).
//
// The kernel holds no window (abi/win_proto.h's top comment): a client's
// windows are this file's whole -- their ids, buffers and teardown as
// well as their slot in windows[], chrome, geometry, z-order and input
// routing. Everything a client says is a typed message from
// abi/win_proto.h, which is what let the server move from ring 0 to
// ring 3 with no message changing its meaning.
//
// Why this is a separate file rather than more of wm.c: it's a distinct
// concern with its own external contract, exactly the split that
// produced desktop.c/start_menu.c/context_menu.c. See wm.c's top
// comment.
#include "wm_watch.h" // WIN_EV_FSWATCH / WIN_EV_SETTING land there
#include <stdlib.h>   // malloc: the client widget map
#include <string.h>   // memcpy: a long title's pieces
#include "wm_kbdmove.h"
#include "wm_internal.h"
#include "wm_keep.h"
#include "base/uinitctl.h"   // INITCTL_EXIT_RESTART
#include "wm_login.h"
#include "leave_page.h"   // WIN_REQ_LEAVE
#include <errno.h>
#include <unistd.h>   // geteuid(): whose desktop this is, against a diag asker
#include "wm_prof.h"
#include "crash_notice.h"
#include "wm_thumb.h"
#include "wm_notify.h"
#include "wm_shadow.h"
#include "wm_anim.h"   // wm_damage_window_rect(): a window's rect plus its shadow
#include "wm_taskbar.h" // taskbar_damage(): a first frame lists a button
#include "wm_shortcut.h"
#include "wm_ptrlock.h"
#include "base/usaver.h"
#include "wm_background.h"
#include "wm_desklets.h"
#include "wm_shell.h"
#include "wm_cards.h"
#include "wm_toasts.h"
#include "wm_shellbar.h"
#include "wm_shelldesk.h"
#include "wm_winview.h"
#include "wm_idle.h"
#include "wm_dnd.h"
#include "diag_abi.h"
#include "base/udiag.h"
#include "base/uchan.h"
#include "base/upeer.h"
#include "base/uwmchan.h"
#include "wm_geometry.h"
#include "wm_overlay.h" // WM_POPUP_MARGIN -- a client popup keeps the same edge gap
#include "wm_rawin.h"
#include "wm_debug.h" // the diagnostic channel's WM end, below
#include "wm_screenshot.h"
#include "win_role.h"
#include "kapi.h"
#include "ui/utheme.h"
#include "ui/uui_primitives.h" // uui_hit() -- the popup route walk
#include "rt/sys.h"
#include "wm_log.h"

// --- delivering events to clients ------------------------------------
//
// Into the client's INBOX on its own channel ring (base/uwmchan.h) --
// this process writes, the client drains, and the kernel carries
// nothing. Returns 1 on success, 0 when the inbox is full or the client
// has no ring. A full inbox is the client not keeping up, which the
// compositor cannot fix; what it decides is whether the event is worth
// keeping until there is room (send_state below) or not (input).
static struct uchan_server g_chan;

static int win_events_push(int pid, const struct win_event *ev) {
    if (!ev) return 0;
    return uchan_server_send(&g_chan, pid, ev, sizeof *ev) == 0;
}

// Input to a client that could not take it. Counted on the window so
// `gui windows` can name the client that is behind, and logged once
// per window rather than per event.
static void note_dropped(struct window *win) {
    if (!win->ev_dropped++)
        wm_logf("wm: client pid %d is not draining its events\n", win->client_pid);
}

// --- input waiting for room: the WAITING LINE --------------------------
//
// INPUT IS NEVER DROPPED FOR A CLIENT THAT IS ONLY SLOW. The inbox is a
// fixed 64-slot ring the client drains, so a client busy for one long
// frame used to lose whatever arrived meanwhile -- a burst of typing is
// two events a key. Input the inbox cannot take now waits here, in
// order, and is moved in as the client makes room (each frame, from
// wm_client_flush_pending()); while anything waits, newer input joins
// the line rather than overtaking it. A MOVE following a move in the
// line replaces it, so motion collapses to the latest position only
// while the client is behind -- one that keeps up still gets every
// point of a stroke.
//
// PER PROCESS, not per window: a client's windows and popups share one
// inbox, and a line each could reorder input between them. It grows
// from empty to a 1 MiB cap -- KWin's limit on a libwayland connection,
// about half a minute of a client not reading -- and is freed once it
// drains, so a client that keeps up costs nothing. At the cap the
// OLDEST event goes, and the client's windows are marked not
// responding at once rather than after a ping times out.
#define WM_EV_LINE_FIRST 64
#define WM_EV_LINE_MAX ((1 << 20) / (int)sizeof(struct win_event))
#define WM_EV_LINES 32
int wm_ev_line_cap = WM_EV_LINE_MAX;   // a TEST lever: `gui evline <events>`

static struct ev_line {
    int pid;                    // 0: a free entry
    struct win_event *ev;       // a ring of `cap`
    int cap, head, count;
} g_lines[WM_EV_LINES];

static struct ev_line *line_of(int pid, int create) {
    struct ev_line *free_entry = NULL;
    for (int i = 0; i < WM_EV_LINES; i++) {
        if (g_lines[i].pid == pid) return &g_lines[i];
        if (!g_lines[i].pid && !free_entry) free_entry = &g_lines[i];
    }
    if (!create || !free_entry) return NULL;
    free_entry->pid = pid;
    free_entry->ev = NULL;
    free_entry->cap = free_entry->head = free_entry->count = 0;
    return free_entry;
}

static void line_free(struct ev_line *l) {
    free(l->ev);
    l->ev = NULL;
    l->pid = 0;
    l->cap = l->head = l->count = 0;
}

static struct win_event *line_at(struct ev_line *l, int i) {
    return &l->ev[(l->head + i) % l->cap];
}

// Room for one more: doubled while under the cap, unwrapped as it grows.
static int line_grow(struct ev_line *l) {
    if (l->count < l->cap) return 1;
    int cap = l->cap ? l->cap * 2 : WM_EV_LINE_FIRST;
    if (cap > wm_ev_line_cap) cap = wm_ev_line_cap;
    if (cap <= l->cap) return 0;
    struct win_event *n = malloc((size_t)cap * sizeof *n);
    if (!n) return 0;
    for (int i = 0; i < l->count; i++) n[i] = *line_at(l, i);
    free(l->ev);
    l->ev = n;
    l->cap = cap;
    l->head = 0;
    return 1;
}

// Every window of the client that could not keep up: marked now.
static void mark_not_responding(int pid) {
    for (int i = 0; i < window_count; i++) {
        struct window *w = windows[i];
        if (w->client_pid != pid || !wm_client_is_client_window(w) || w->not_responding) continue;
        w->not_responding = 1;
        wm_damage_titlebar(w);   // the title text changes
        WM_REDRAW();
        wm_logf("wm: client pid %d is not responding: its input backlog is full\n", pid);
    }
}

// Input for `win`'s client: straight into the inbox while nothing waits
// and there is room, otherwise to the back of the line.
static void send_input(struct window *win, const struct win_event *ev) {
    int pid = win->client_pid;
    struct ev_line *l = line_of(pid, 0);
    if ((!l || !l->count) && uchan_server_room(&g_chan, pid) > 0) {
        if (!win_events_push(pid, ev)) note_dropped(win);
        return;
    }
    if (!l) l = line_of(pid, 1);
    if (!l) {                    // every entry taken: the old behaviour
        if (!win_events_push(pid, ev)) note_dropped(win);
        return;
    }
    if (ev->type == WIN_EV_MOUSE_MOVE && l->count) {
        struct win_event *last = line_at(l, l->count - 1);
        if (last->type == WIN_EV_MOUSE_MOVE && last->window == ev->window) {
            *last = *ev;
            return;
        }
    }
    if (ev->type == WIN_EV_MOUSE_REL && l->count) {   // a delta waiting is a sum
        struct win_event *last = line_at(l, l->count - 1);
        if (last->type == WIN_EV_MOUSE_REL && last->window == ev->window) {
            last->a += ev->a;
            last->b += ev->b;
            return;
        }
    }
    if (!line_grow(l)) {
        l->head = (l->head + 1) % l->cap;   // full at the cap: the oldest goes
        l->count--;
        note_dropped(win);
        mark_not_responding(pid);
    }
    *line_at(l, l->count++) = *ev;
}

// Moves what the inbox has room for, in order; frees a drained line, and
// one whose client has no windows left.
static void flush_lines(void) {
    for (int i = 0; i < WM_EV_LINES; i++) {
        struct ev_line *l = &g_lines[i];
        if (!l->pid) continue;
        int alive = 0;
        for (int k = 0; k < window_count && !alive; k++)
            alive = windows[k]->client_pid == l->pid && wm_client_is_client_window(windows[k]);
        while (alive && l->count && uchan_server_room(&g_chan, l->pid) > 0) {
            if (!win_events_push(l->pid, line_at(l, 0))) break;
            l->head = (l->head + 1) % l->cap;
            l->count--;
        }
        if (!alive || !l->count) line_free(l);
    }
}

int wm_client_ev_backlog(int pid) {
    struct ev_line *l = line_of(pid, 0);
    return l ? l->count : 0;
}

// A STATE event: sent now if there is room, otherwise remembered and
// sent by wm_client_flush_pending() with the state as it is THEN. The
// caller fills the payload fields on the window before calling.
enum {
    WM_PEND_CLOSE  = 1 << 0,
    WM_PEND_RESIZE = 1 << 1,
    WM_PEND_FOCUS  = 1 << 2,
    WM_PEND_FONT   = 1 << 3,
    WM_PEND_SCREEN = 1 << 4,
    WM_PEND_SETTING = 1 << 5,
    WM_PEND_SUSPEND = 1 << 6,
    WM_PEND_PLACED = 1 << 7,   // a desklet's card, where it now is
};

static int send_state(struct window *win, const struct win_event *ev, uint32_t bit) {
    if (win_events_push(win->client_pid, ev)) {
        win->ev_pending &= ~bit;
        return 1;
    }
    win->ev_pending |= bit;
    return 0;
}

// A DESKLET'S PLACE IS A STATE: its host waits for a drag's end to show the
// strip again, so one that found the inbox full is sent when there is room.
static int send_placed(struct window *win) {
    struct win_event ev = {0};
    ev.type = WIN_EV_DIALOG_PLACED;
    ev.window = win->client_win;
    ev.a = win->x + win->card_x;
    ev.b = win->y + win->card_y;
    return send_state(win, &ev, WM_PEND_PLACED);
}

void wm_client_send_desklet_placed(struct window *win) { send_placed(win); }

static void send_popup_done(struct window *toplevel, uint32_t slot) {
    struct win_event ev = {0};
    ev.type = WIN_EV_POPUP_DONE;
    ev.window = slot;
    if (win_events_push(toplevel->client_pid, &ev)) toplevel->ev_popup_done &= ~(1u << slot);
    else toplevel->ev_popup_done |= 1u << slot;
}

static int find_client_window(int pid, uint32_t id);
static void send_release(struct window *win, int b);

// A configure's state, as xdg_toplevel.configure carries it.
static unsigned resize_state(const struct window *win) {
    return (win->state == WIN_MAXIMIZED ? WIN_RESIZE_MAXIMIZED : 0) | (win->fullscreen ? WIN_RESIZE_FULLSCREEN : 0);
}

void wm_client_flush_pending(void) {
    flush_lines();
    for (int i = 0; i < window_count; i++) {
        struct window *win = windows[i];
        if (!wm_client_is_client_window(win)) continue;
        if (!win->ev_pending && !win->ev_popup_done && !win->ev_release) continue;
        struct win_event ev = {0};
        ev.window = win->client_win;
        if (win->ev_pending & WM_PEND_CLOSE) {
            ev.type = WIN_EV_CLOSE;
            if (!send_state(win, &ev, WM_PEND_CLOSE)) continue;
        }
        if (win->ev_pending & WM_PEND_RESIZE) {
            ev.type = WIN_EV_RESIZE; ev.a = win->ev_resize_w; ev.b = win->ev_resize_h;
            ev.mods = resize_state(win);
            if (!send_state(win, &ev, WM_PEND_RESIZE)) continue;
            ev.mods = 0;
        }
        if (win->ev_pending & WM_PEND_FOCUS) {
            ev.type = WIN_EV_FOCUS; ev.a = (wm_focus_index() == i) ? 1 : 0; ev.b = 0;
            if (!send_state(win, &ev, WM_PEND_FOCUS)) continue;
        }
        if (win->ev_pending & WM_PEND_SCREEN) {
            ev.type = WIN_EV_SCREEN; ev.a = screen_w; ev.b = screen_h;
            if (!send_state(win, &ev, WM_PEND_SCREEN)) continue;
        }
        if (win->ev_pending & WM_PEND_FONT) {
            ev.type = WIN_EV_FONT; ev.a = 0; ev.b = 0;
            if (!send_state(win, &ev, WM_PEND_FONT)) continue;
        }
        if (win->ev_pending & WM_PEND_SETTING) {
            ev.type = WIN_EV_SETTING; ev.a = 0; ev.b = 0;
            if (!send_state(win, &ev, WM_PEND_SETTING)) continue;
        }
        if (win->ev_pending & WM_PEND_SUSPEND) {
            ev.type = WIN_EV_SUSPENDED; ev.a = win->ev_suspended; ev.b = 0;
            if (!send_state(win, &ev, WM_PEND_SUSPEND)) continue;
        }
        if ((win->ev_pending & WM_PEND_PLACED) && !send_placed(win)) continue;
        for (uint32_t slot = 1; slot < 32 && win->ev_popup_done; slot++)
            if (win->ev_popup_done & (1u << slot)) send_popup_done(win, slot);
        for (int b = 0; b < WIN_CLIENT_BUFS && win->ev_release; b++)
            if (win->ev_release & (1u << b)) send_release(win, b);
    }
}

// The session changed under every client -- the font, or the screen.
// One event per PROCESS: its popups are surfaces of the same app, and
// the toplevel's row is the one that outlives them.
static void broadcast_state(uint32_t type, int32_t a, int32_t b, uint32_t bit) {
    for (int i = 0; i < window_count; i++) {
        struct window *win = windows[i];
        // Start is a popup with no toplevel to hear it for it.
        if (!wm_client_is_client_window(win) || (win->popup && !win->shell)) continue;
        struct win_event ev = {0};
        ev.type = type;
        ev.window = win->client_win;
        ev.a = a;
        ev.b = b;
        send_state(win, &ev, bit);
    }
}

void wm_client_font_changed(void) { broadcast_state(WIN_EV_FONT, 0, 0, WM_PEND_FONT); }

// Finds the windows[] index for one client window, or -1. Linear, and
// it avoids caching an index that a close or a raise renumbers.
static int find_client_window(int pid, uint32_t id) {
    for (int i = 0; i < window_count; i++) {
        if (windows[i]->client_pid == pid && windows[i]->client_win == id) return i;
    }
    return -1;
}

// wm.h mirrors the ABI's id length rather than including it. If those
// two ever disagree the failure is silent and nasty: ids truncate to the
// shorter one, so two apps whose names share a prefix start matching
// each other and raising each other's windows.
_Static_assert(WM_TEXT_MAX == WIN_TEXT_MAX, "wm.h's WM_TEXT_MAX mirrors WIN_TEXT_MAX");
_Static_assert(WIN_TEXT_PIECES_MAX <= 0xff, "a piece count fits WIN_TEXT_PIECE's byte");
_Static_assert(WIN_APP_ID_MAX == WIN_APP_ID_LEN,
                "wm.h's WIN_APP_ID_MAX must match abi/win_proto.h's WIN_APP_ID_LEN");
_Static_assert(WM_PROCPATH_MAX == QUERY_PROCPATH_MAX,
                "wm.h's WM_PROCPATH_MAX must match abi/query_abi.h's QUERY_PROCPATH_MAX");

static int map_buf(struct window *win, int b, uint32_t gen, int w, int h);
static void unmap_client_window(struct window *win);

// The frame around a content size: chrome for a toplevel, none for a
// popup. The two adopt sites (create, present) must agree with
// window_content_*() in wm.c, and this is how they do.
static void adopt_content_size(struct window *win, int w, int h) {
    win->client_w = w;
    win->client_h = h;
    win->w = w + wm_chrome_w(win);
    win->h = h + wm_chrome_h(win);
}

void wm_client_content_size(struct window *win, int w, int h) { adopt_content_size(win, w, h); }

// A window its CLIENT grew stays inside the work area if it was all inside it before -- Mutter's
// constrain_fully_onscreen -- moved up and left just enough. Not the person's own resize drag, a
// maximized, snapped or fullscreen window, nor one without chrome (a popup its parent placed); and
// not one the person had put partly off the screen.
static void keep_in_work_area(int idx, int ox, int oy, int ow, int oh) {
    struct window *win = windows[idx];
    struct urect wa;
    wm_workarea(&wa);
    int wa_r = wa.x + wa.w, wa_b = wa.y + wa.h;
    if (!window_has_chrome(win) || win->state != WIN_NORMAL || win->fullscreen || win->snap ||
        wm_ref_is(resizing, win) || wm_ref_is(resize_asked, win))
        return;
    if (ox < wa.x || oy < wa.y || ox + ow > wa_r || oy + oh > wa_b) return;
    if (win->x + win->w > wa_r) win->x = wa_r - win->w > wa.x ? wa_r - win->w : wa.x;
    if (win->y + win->h > wa_b) win->y = wa_b - win->h > wa.y ? wa_b - win->h : wa.y;
}

static const char *identity_path(int identity);   // below, with the identity table
static int identity_for_pid(int pid);

static int on_window_created(int pid, uint32_t id,
                              int w, int h, unsigned hints,
                              const char *app_id, int app_identity) {
    // Grow the table instead of refusing at a fixed count. A refusal is
    // still a legal protocol outcome (the client sees the create fail),
    // but now it means the kernel is out of memory rather than that the
    // desktop already has six windows.
    if (!wm_windows_reserve(window_count + 1)) return 0;

    // Same "the window losing focus must repaint its title bar" damage
    // open_app() does, and for the same reason -- a new window steals
    // focus, and the old frontmost one's blue title bar would otherwise
    // stay blue until something unrelated repainted it. That exact bug
    // is documented in open_app().
    if (window_count > 0) {
        struct window *losing_focus = windows[window_count - 1];
        wm_damage_window_rect(losing_focus->x, losing_focus->y,
                               losing_focus->w, losing_focus->h);
    }

    struct window *win = windows[window_count];
    k_memset(win, 0, sizeof(*win));

    // The same cascade an app window gets.
    // Start's surface is always there and never seen: not a window to step past.
    int seen = 0;
    for (int i = 0; i < window_count; i++) seen += !windows[i]->shell;
    int cascade = (seen % 5) * 24;
    win->x = 60 + cascade;
    win->y = 40 + cascade;
    if (hints & WIN_HINT_NO_DECOR) {   // its content where a framed window's would be
        int cx = window_content_x(win), cy = window_content_y(win);
        win->no_decor = 1;
        win->x = cx;
        win->y = cy;
    }
    adopt_content_size(win, w, h);
    win->state = WIN_NORMAL;
    win->open = 1;
    win->client_pid = pid;
    win->client_win = id;
    win->client_front = 0;    // until the first present
    // BUFFER 0 AT GENERATION 0: a window's first object under each of
    // its two names. The other one is opened when a present first
    // points at it, which is also how every later object is picked up.
    if (!map_buf(win, 0, 0, w, h)) {
        wm_logf("wm: client pid %d window %u -- cannot open its buffer\n", pid, id);
        return 0;
    }
    win->client_buf = win->client_px[0];
    win->client_last_mx = INT32_MIN; // nothing delivered yet
    win->client_last_my = INT32_MIN;
    win->ev_pending = 0;
    win->ev_popup_done = 0;
    win->ev_dropped = 0;

    // The IDENTITY the taskbar groups by -- see wm.h. -1 means "no
    // identity", which groups with nothing.
    win->app_identity = app_identity;

    // As the create message carried it (`text`), and "" when the client
    // named nothing. A DISPLAY name only.
    if (app_id) {
        int i = 0;
        for (; app_id[i] && i < WIN_APP_ID_MAX - 1; i++) win->app_id[i] = app_id[i];
        win->app_id[i] = '\0';
    }
    wm_app_key(identity_path(app_identity), win->app_id, win->app_key, sizeof win->app_key);

    // A placeholder until the client sends WIN_REQ_TITLE. Deliberately
    // not left blank: an untitled window is indistinguishable from a
    // broken one on screen.
    wm_window_set_title(win, "Client");

    // A new window takes the focus unless wm_focus_admit() keeps it below;
    // wm_focus_sync() tells both clients.

    // OPEN ON THE LAST DESKTOP: back to its own place and depth, and no new
    // window to be kept from the focus.
    int kept = wm_keep_restore(win, w, h);
    if (!win->open_seq) win->open_seq = wm_next_open_seq();
    window_count++;
    int idx = kept ? wm_keep_restack(window_count - 1) : wm_focus_admit(window_count - 1);
    wm_focus_created(idx);
    // AFTER window_count++ (restoring addresses windows by index) and
    // after app_id is set, which is what the saved geometry is keyed
    // on. A client's SIZE cannot simply be assigned -- it owns its
    // buffer -- so this may send it a resize to ask for one; see
    // wm_geometry.c.
    if (!kept && !wm_geometry_restore(idx)) wm_geometry_fit(idx);
    WM_REDRAW();
    taskbar_damage(); // the strip re-ranks; its button waits for its first frame

    wm_logf("wm: client pid %d opened window %u (%dx%d)\n", pid, id, w, h);
    return 1;
}

// --- popup surfaces (abi/win_proto.h's WIN_REQ_POPUP) -----------------
//
// The positioner, resolved here rather than in the client because only
// this process knows where the parent is and where the taskbar is. Flip
// to the other side of the anchor when the preferred side does not fit,
// slide along the other axis, clamp last -- the arithmetic
// ui/uui_menubar.c resolves against a window, against the DOCK AREA. The
// right and bottom edges keep WM_POPUP_MARGIN like every WM popup
// (wm_popup_place()); the left and top do not, so a menu dropping from a
// title flush against the screen edge is not nudged off its title.
static void place_popup(const struct window *parent, const struct win_popup_pos *p,
                        int w, int h, int *out_x, int *out_y) {
    int ax = window_content_x(parent) + p->ax;
    int ay = window_content_y(parent) + p->ay;
    int aw = p->aw, ah = p->ah;
    struct urect pb, da;
    wm_popup_bounds(&pb);
    wm_dock_area(&da);
    int x0 = da.x, y0 = da.y, x1 = pb.x + pb.w, y1 = pb.y + pb.h;
    int x, y;
    if (p->gravity == WIN_POPUP_RIGHT) {
        x = ax + aw;
        y = ay;
        if (x + w > x1 && ax - w >= x0) x = ax - w;   // flip left
    } else {
        x = ax;
        y = ay + ah;
        if (y + h > y1 && ay - h >= y0) y = ay - h;  // flip above
    }
    if (x + w > x1) x = x1 - w;                      // slide
    if (x < x0) x = x0;                              // clamp
    if (y + h > y1) y = y1 - h;
    if (y < y0) y = y0;
    *out_x = x;
    *out_y = y;
}

// A popup joins windows[] AT THE TOP, as an ordinary client window with
// `popup` set: it inherits the blit, the damage tracking, the ping and
// the dead-client sweep for nothing, and the four accessors in wm.c make
// it chromeless. Nothing is told about focus -- the parent keeps it, see
// wm_focus_index() -- and no geometry is restored or saved.
static int on_popup_created(int pid, uint32_t id, uint32_t parent_id, int w, int h,
                            const struct win_popup_pos *pos, int *out_x, int *out_y) {
    if (w <= 0 || h <= 0) return 0;
    if (find_client_window(pid, parent_id) < 0) return 0;
    if (!wm_windows_reserve(window_count + 1)) return 0;
    // AFTER the reserve, which may move the pointer table.
    const struct window *parent = windows[find_client_window(pid, parent_id)];

    int sx, sy;
    place_popup(parent, pos, w, h, &sx, &sy);
    *out_x = sx - window_content_x(parent);
    *out_y = sy - window_content_y(parent);

    struct window *win = windows[window_count];
    k_memset(win, 0, sizeof(*win));
    win->popup = 1;
    win->popup_grab = (pos->flags & WIN_POPUP_GRAB) != 0;
    win->popup_glass = (pos->flags & WIN_POPUP_GLASS) != 0;
    win->popup_control = (pos->flags & WIN_POPUP_CONTROL) != 0;
    win->no_decor = (pos->flags & WIN_POPUP_NO_DECOR) != 0;
    win->popup_parent = parent_id;
    win->x = sx;
    win->y = sy;
    adopt_content_size(win, w, h);
    win->state = WIN_NORMAL;
    win->open = 1;
    win->client_pid = pid;
    win->client_win = id;
    win->app_identity = parent->app_identity;
    k_strlcpy(win->app_key, parent->app_key, sizeof win->app_key);
    if (!map_buf(win, 0, 0, w, h)) {
        wm_logf("wm: client pid %d popup %u -- cannot open its buffer\n", pid, id);
        return 0;
    }
    win->client_buf = win->client_px[0];
    win->client_last_mx = INT32_MIN;
    win->client_last_my = INT32_MIN;
    wm_window_set_title(win, "Popup");

    windows[window_count]->open_seq = wm_open_seq_for(pid);
    window_count++;
    WM_REDRAW();  // compute_window_damage() sees a new rect
    return 1;
}

// --- dialog windows (abi/win_proto.h's WIN_REQ_DIALOG) ---------------
//
// A second TOPLEVEL of the same client, so it joins windows[] as an
// ordinary window and keeps its chrome, its focus and its Alt+F4 -- the
// opposite of a popup, which is the same list entry with all three
// taken away. What it does NOT get: a taskbar button (wm_taskbar.c's
// unlisted(), as Win32 skips an owned window), saved geometry (a dialog
// opens where its owner is, not where the last one was), and a place in
// the stack below its owner (raise_with_dialogs(), wm.c).
static int on_dialog_created(int pid, uint32_t id, uint32_t owner_id,
                             int w, int h, int flags, const char *title) {
    if (w <= 0 || h <= 0) return 0;
    int unowned = owner_id == WIN_DIALOG_NO_OWNER;
    int oi = unowned ? -1 : find_client_window(pid, owner_id);
    // A DIALOG OF AN OWNED DIALOG IS REFUSED rather than flattened: the
    // owner chain is what `modal` is resolved against, and one level is
    // all the client side can express anyway (wm_can_own()).
    if (!unowned && (oi < 0 || !wm_can_own(windows[oi]))) return 0;
    if (!wm_windows_reserve(window_count + 1)) return 0;
    const struct window *owner = unowned ? 0 : windows[find_client_window(pid, owner_id)];

    struct window *win = windows[window_count];
    k_memset(win, 0, sizeof(*win));
    win->dialog = 1;
    win->dialog_owner = owner_id;
    win->modal = !unowned && (flags & WIN_DIALOG_MODAL) != 0;
    adopt_content_size(win, w, h);
    // CENTRED ON THE OWNER, unless it does not FIT over the owner -- a
    // chooser is usually wider than the little window that asked for it,
    // and centring on a narrower owner then clamps it hard against a
    // screen edge. Centre it on the work area instead, which is what it
    // would have looked like anyway.
    struct urect wa;
    wm_workarea(&wa);
    win->x = owner && win->w <= window_content_w(owner)
                 ? window_content_x(owner) + (window_content_w(owner) - win->w) / 2
                 : wa.x + (wa.w - win->w) / 2;
    win->y = owner && win->h <= window_content_h(owner)
                 ? window_content_y(owner) + (window_content_h(owner) - win->h) / 2
                 : wa.y + (wa.h - win->h) / 2;
    if (win->x + win->w > wa.x + wa.w) win->x = wa.x + wa.w - win->w;
    if (win->y + win->h > wa.y + wa.h) win->y = wa.y + wa.h - win->h;
    if (win->x < wa.x) win->x = wa.x;
    if (win->y < wa.y) win->y = wa.y;
    win->state = WIN_NORMAL;
    win->open = 1;
    win->client_pid = pid;
    win->client_win = id;
    if (owner) {
        win->app_identity = owner->app_identity;
        k_strlcpy(win->app_key, owner->app_key, sizeof win->app_key);
    } else {                                     // the process's own, as its toplevel will have
        win->app_identity = identity_for_pid(pid);
        wm_app_key(identity_path(win->app_identity), "", win->app_key, sizeof win->app_key);
    }
    if (!map_buf(win, 0, 0, w, h)) {
        wm_logf("wm: client pid %d dialog %u -- cannot open its buffer\n", pid, id);
        return 0;
    }
    win->client_buf = win->client_px[0];
    win->client_last_mx = INT32_MIN;
    win->client_last_my = INT32_MIN;
    wm_window_set_title(win, (title && title[0]) ? title : "Dialog");
    // START'S SURFACE IS NEVER AN ORDINARY WINDOW, not for a message: it would
    // take the focus and a number some app is coming back for.
    if (flags & WIN_DIALOG_SHELL) {
        wm_shell_adopt(window_count++);
        return 1;
    }
    if (flags & WIN_DIALOG_SHELL_CARD) {
        wm_cards_adopt(window_count++);
        return 1;
    }
    if (flags & WIN_DIALOG_SHELL_TOAST) {
        wm_toasts_adopt(window_count++);
        return 1;
    }
    if (flags & WIN_DIALOG_SHELL_BAR) {
        wm_shellbar_adopt(window_count++);
        return 1;
    }
    if (flags & WIN_DIALOG_SHELL_DESK) {
        wm_shelldesk_adopt(window_count++);
        return 1;
    }

    // The owner is losing focus to it (wm_focus_sync() says so), and its
    // title bar shows it. An unowned dialog can be the FIRST window (an
    // SDL program's), with nothing below it.
    if (window_count > 0) {
        const struct window *losing = windows[window_count - 1];
        wm_damage_window_rect(losing->x, losing->y, losing->w, losing->h);
    }

    int kept = wm_keep_restore(win, w, h);   // as on_window_created()
    if (!win->open_seq) win->open_seq = wm_open_seq_for(pid);
    window_count++;
    wm_focus_created(kept ? wm_keep_restack(window_count - 1) : wm_focus_admit(window_count - 1));
    WM_REDRAW();
    wm_logf("wm: client pid %d opened dialog %u (%dx%d) of %u\n", pid, id, w, h, owner_id);
    return 1;
}

int wm_dialog_blocker(int idx) {
    if (idx < 0 || idx >= window_count) return -1;
    const struct window *o = windows[idx];
    if (!wm_can_own(o) || !o->client_pid) return -1;
    for (int i = window_count - 1; i >= 0; i--)
        if (windows[i]->dialog && windows[i]->modal &&
            windows[i]->client_pid == o->client_pid &&
            windows[i]->dialog_owner == o->client_win) return i;
    return -1;
}

// Every dialog of this owner that is currently BELOW it, promoted in
// turn. Each promotion renumbers windows[], so the scan restarts rather
// than holding an index across one; a dialog already above its owner is
// left alone, which is what ends the loop.
void wm_dialogs_raise(int pid, uint32_t owner_win) {
    if (!pid) return;
    for (;;) {
        int oi = find_client_window(pid, owner_win);
        if (oi < 0) return;
        int d = -1;
        for (int i = 0; i < oi; i++)
            if (windows[i]->dialog && windows[i]->client_pid == pid &&
                windows[i]->dialog_owner == owner_win) { d = i; break; }
        if (d < 0) return;
        bring_to_front(d);
    }
}

// --- a placed dialog (WIN_REQ_DIALOG_PLACE) ----------------------------

// Its owner's content origin, the screen's for an unowned one; 0 with the owner gone.
static int place_origin(const struct window *d, int *ox, int *oy) {
    *ox = *oy = 0;
    if (d->dialog_owner == WIN_DIALOG_NO_OWNER) return 1;
    int oi = find_client_window(d->client_pid, d->dialog_owner);
    if (oi < 0) return 0;
    *ox = window_content_x(windows[oi]);
    *oy = window_content_y(windows[oi]);
    return 1;
}

static void place_at(struct window *d, int ox, int oy) {
    int nx = ox + d->place_dx - (window_content_x(d) - d->x);
    int ny = oy + d->place_dy - (window_content_y(d) - d->y);
    if (nx != d->x || ny != d->y) {
        wm_damage_window_rect(d->x, d->y, d->w, d->h);
        d->x = nx;
        d->y = ny;
        wm_damage_window_rect(d->x, d->y, d->w, d->h);
        WM_REDRAW();
    }
    d->place_ox = ox;
    d->place_oy = oy;
    d->place_x = d->x;
    d->place_y = d->y;
}

static void req_dialog_place(int from, struct wmchan_msg *m) {
    int i = find_client_window(from, m->window);
    int ox, oy;
    if (i < 0 || !windows[i]->dialog || !place_origin(windows[i], &ox, &oy)) return;
    windows[i]->placed = 1;
    windows[i]->place_dx = m->a;
    windows[i]->place_dy = m->b;
    place_at(windows[i], ox, oy);
}

// Once a loop: whatever moved a placed dialog's owner -- a drag, a snap, a
// maximize, a new screen size -- moves the dialog after it, and a dialog
// moved by anything else was moved by the person (a drag, a snap, the
// keyboard), so its offset is the new one and its client is told. One in
// the middle of its own drag or resize waits for the drop: a left-edge
// resize moves x every frame.
void wm_dialogs_follow(void) {
    for (int i = 0; i < window_count; i++) {
        struct window *d = windows[i];
        int ox, oy;
        if (!d->placed || !d->open || wm_ref_is(dragging, d) || wm_ref_is(resizing, d) ||
            !place_origin(d, &ox, &oy)) continue;
        if (d->x != d->place_x || d->y != d->place_y) {
            d->place_dx += d->x - d->place_x;
            d->place_dy += d->y - d->place_y;
            d->place_x = d->x;
            d->place_y = d->y;
            struct win_event ev = {0};
            ev.type = WIN_EV_DIALOG_PLACED;
            ev.window = d->client_win;
            ev.a = d->place_dx;
            ev.b = d->place_dy;
            win_events_push(d->client_pid, &ev);
        }
        if (ox != d->place_ox || oy != d->place_oy) place_at(d, ox, oy);
    }
}

int wm_dialog_of(int idx, int after) {
    if (idx < 0 || idx >= window_count) return -1;
    const struct window *o = windows[idx];
    if (!wm_can_own(o) || !o->client_pid) return -1;
    for (int i = after + 1; i < window_count; i++)
        if (windows[i]->dialog && windows[i]->client_pid == o->client_pid &&
            windows[i]->dialog_owner == o->client_win) return i;
    return -1;
}

// ONLY A GRABBING POPUP OWNS THE POINTER. A tooltip is a popup with no
// grab, and answering with its pid would make every press anywhere
// dismiss it and be consumed -- which is a tooltip swallowing the click
// that was meant for a button.
int wm_client_popup_owner(void) {
    for (int i = window_count - 1; i >= 0; i--)
        if (windows[i]->popup && windows[i]->popup_grab) return windows[i]->client_pid;
    return 0;
}

// The same topmost-first walk wm_handle_left_click() does, so the two
// agree on which window a press is "in".
int wm_client_popup_route(int owner, int mx, int my) {
    const int *zorder = wm_stacking(0);
    for (int z = window_count - 1; z >= 0; z--) {
        int i = zorder[z];
        const struct window *w = windows[i];
        if (w->state == WIN_MINIMIZED) continue;
        if (!uui_hit(w->x, w->y, w->w, w->h, mx, my)) continue;
        if (w->client_pid != owner) return 0;
        if (w->popup) return 1;
        return uui_hit(window_content_x(w), window_content_y(w),
                       window_content_w(w), window_content_h(w), mx, my) ? 2 : 0;
    }
    return 0;
}

// Downward, because close_window() shifts everything above the slot.
void wm_client_popups_dismiss(int owner) {
    for (int i = window_count - 1; i >= 0; i--) {
        if (i >= window_count) continue;
        struct window *w = windows[i];
        if (!w->popup || w->client_pid != owner) continue;
        if (w->shell == WM_SHELL_START) { wm_shell_start_close(); continue; }   // hidden, never destroyed
        if (w->shell == WM_SHELL_CARDS) { wm_cards_close(); continue; }
        if (w->shell == WM_SHELL_TOAST || w->shell == WM_SHELL_BAR || w->shell == WM_SHELL_DESK) continue;   // never dismissed
        // Through the TOPLEVEL's bookkeeping: this row is about to go,
        // and a dismissal the inbox had no room for must still arrive.
        // A client with no toplevel (the desklet host, the shell) has no slot
        // 0: its popup's parent stands in.
        int top = find_client_window(owner, 0);
        if (top < 0) top = find_client_window(owner, w->popup_parent);
        if (top >= 0) send_popup_done(windows[top], w->client_win);
        unmap_client_window(w);
        w->client_pid = 0;
        close_window(i);
    }
    WM_REDRAW();
}

// `front` is which of the window's two buffers now holds finished
// pixels -- the kernel flipped it inside WIN_REQ_PRESENT, before this
// event was queued, so by the time this runs the client is already
// drawing into the other one.
static void send_release(struct window *win, int b) {
    struct win_event ev = {0};
    ev.type = WIN_EV_BUF_RELEASE;
    ev.window = win->client_win;
    ev.a = b;
    ev.b = (int32_t)win->client_gen[b];
    ev.mods = win->client_seq[b];
    // OWED, NOT DROPPED: the client holds this buffer until told, and a
    // lost release costs it a frame-time guess (uapp's forced reuse).
    if (win_events_push(win->client_pid, &ev)) win->ev_release &= ~(1u << b);
    else win->ev_release |= 1u << b;
}

// Presents whose damage named nothing on screen, so drew no frame --
// `gui compositor` reports it (tools/tests/gui/occlusion_test.py reads it).
static unsigned g_presents_unchanged;
unsigned wm_client_presents_unchanged(void) { return g_presents_unchanged; }
// Presents that would have asked for a frame with NO damage box -- a full
// repaint for nothing -- measured from the box itself after the present's
// own damage calls, and given no frame. None should; counted where the
// request is made, so nothing else that empties or resets the box later
// (a first frame, an overlay, a screenshot) is charged to a present.
static unsigned g_presents_full;
unsigned wm_client_presents_full(void) { return g_presents_full; }

static void on_window_present(int pid, uint32_t id, int front, uint32_t gen,
                              int w, int h, uint32_t seq, const struct win_damage *dmg) {
    int idx = find_client_window(pid, id);
    if (idx < 0) return;
    wm_scanout_client_presented(pid);   // a present from its OWN buffer

    struct window *win = windows[idx];
    // THE FIRST FRAME is when the window appears, and so when it
    // animates in (wm_anim.h) -- after this present is adopted, since
    // the ghost is a snapshot of what arrived.
    int first = 1;
    for (int b = 0; b < WIN_CLIENT_BUFS; b++)
        if (win->client_gen[b]) first = 0;
    // EVERY PRESENT DROPPED BELOW arms client_damage_all: the client has
    // already taken the dropped frame as the one on screen, so the next
    // one's damage list is relative to pixels this compositor never showed.
    // (A window not found above has no frame on screen at all; its first
    // known present is a `first` one, which repaints it whole.)
    if (front < 0 || front >= WIN_CLIENT_BUFS) { win->client_damage_all = 1; return; }

    // **THE GENERATION IS WHAT SAYS "RE-OPEN THE NAME".** The name is
    // the slot and never changes; the object under it does, on every
    // resize. Getting a stale one costs a frame; not noticing at all
    // would be this process blitting an object nobody is drawing into.
    // A failed open leaves the last good frame on screen -- see
    // map_buf() on why the size is checked by mapping it.
    if (!map_buf(win, front, gen, w, h)) { win->client_damage_all = 1; return; }
    if (win->desklet) wm_desklet_presented(idx);   // a place owed to this frame
    if (win->shell == WM_SHELL_START) idx = wm_shell_presented(idx, w, h);   // shown by it, and on top
    else if (win->shell == WM_SHELL_CARDS) idx = wm_cards_presented(idx, w, h);
    else if (win->shell == WM_SHELL_TOAST) idx = wm_toasts_presented(idx, w, h);
    else if (win->shell == WM_SHELL_BAR) idx = wm_shellbar_presented(idx, w, h);
    else if (win->shell == WM_SHELL_DESK) idx = wm_shelldesk_presented(idx, w, h);
    // THE FIRST FRAME IS ALSO WHAT LISTS ITS TASKBAR BUTTON (shown_now()
    // in wm_taskbar.c), so the strip is damaged with it. Without this the
    // button was composed but never PRESENTED -- a page flip copies only
    // damaged rects -- and appeared 1-4 s later with whatever next touched
    // the strip, on the ASUS; a full-frame display (QEMU's) hid it.
    if (first) {
        win->first_w = w;
        win->first_h = h;
        taskbar_damage();
    }
    int old = win->client_front;
    win->client_front = front;
    win->client_buf = win->client_px[front];
    win->client_seq[front] = seq;
    win->ev_release &= ~(1u << front);   // on screen again: not free after all
    // THE OLD FRONT IS FREE NOW, and only now: nothing reads it after
    // this, and no composite is in flight while a message is handled.
    // Without this the client redrew it while a preempted composite was
    // still reading it -- a half-painted window on screen.
    if (old != front) send_release(win, old);
    wm_thumb_presented(win->open_seq);   // its thumbnails are stale
    // THE FRAME BRINGS ITS OWN SIZE, and this is where a resize lands.
    // Adopting it when the client ACCEPTED the proposal instead would
    // put the chrome around a buffer with nothing in it yet -- a whole
    // window of black for the length of the client's repaint. See
    // abi/win_proto.h's configure/ack.
    if (w > 0 && h > 0 && (w != win->client_w || h != win->client_h)) {
        int ox = win->x, oy = win->y, ow = win->w, oh = win->h;
        wm_damage_window_rect(ox, oy, ow, oh);   // the rect being left
        adopt_content_size(win, w, h);
        if (win->shell == WM_SHELL_DESK) wm_shelldesk_ink(win, 0);
        if (!first) keep_in_work_area(idx, ox, oy, ow, oh);
        wm_damage_window_rect(win->x, win->y, win->w, win->h);
        win->client_damage_all = 0;   // the whole window, just now
        wm_maximize_presented(idx);
        if (first && !win->kept) wm_anim_open(idx);
        WM_REDRAW();
        // An interactive resize sends its next proposal now: one FRAME
        // in flight at a time, so the client's real repaint sets the
        // pace rather than its syscall latency.
        wm_resize_shown(idx, 1);
        return;
    }

    if (win->shell == WM_SHELL_DESK) wm_shelldesk_ink(win, first || win->client_damage_all ? 0 : dmg);

    // Damage only the CONTENT area, not the whole window: the chrome
    // hasn't changed, and over-damaging is how a compositor quietly
    // stops being a compositor. EXCEPT THE FIRST: nothing of a window --
    // chrome, corners, shadow -- is drawn before its first present
    // (draw_one_window), so that is when all of it appears; the damage
    // its creation declared was spent on a frame that drew none of it.
    // AND ONLY WHAT THE CLIENT SAYS CHANGED, when it says (abi/win_proto.h's
    // struct win_damage): a caret blink repaints a caret, not a window
    // through every window under it. Clipped to the content, so a client
    // cannot damage its way over its neighbours.
    if (first) {
        wm_damage_window_rect(win->x, win->y, win->w, win->h);
        taskbar_damage();   // its button, now
    } else if (dmg && (dmg->flags & WIN_DAMAGE_LIST) && !win->client_damage_all) {
        int cx = window_content_x(win), cy = window_content_y(win);
        int cw = window_content_w(win), ch = window_content_h(win);
        int added = 0;
        for (int k = 0; k < dmg->n && k < WIN_DAMAGE_MAX; k++) {
            int x0 = dmg->r[k].x, y0 = dmg->r[k].y;
            int x1 = x0 + dmg->r[k].w, y1 = y0 + dmg->r[k].h;
            if (x1 > cw) x1 = cw;
            if (y1 > ch) y1 = ch;
            if (x1 > x0 && y1 > y0) { wm_damage_rect(cx + x0, cy + y0, x1 - x0, y1 - y0); added = 1; }
        }
        // NOTHING ON SCREEN CHANGED, SO NO FRAME: redraw_pending with no
        // damage box is a FULL repaint, which would make the cheapest
        // present -- an unchanged re-present -- the most expensive frame.
        if (!added) {
            g_presents_unchanged++;
            wm_resize_shown(idx, 0);
            return;
        }
    } else {
        wm_damage_rect(window_content_x(win), window_content_y(win),
                        window_content_w(win), window_content_h(win));
    }
    win->client_damage_all = 0;
    if (first && !win->kept) wm_anim_open(idx);
    // MEASURED, NOT ASSUMED: with no damage box after the calls above, a
    // frame would be a full repaint for nothing this present put there --
    // so it is counted, and no frame is asked for.
    int dx, dy, dw, dh;
    wm_debug_damage(&dx, &dy, &dw, &dh);
    if (dw <= 0 || dh <= 0) {
        g_presents_full++;
        wm_resize_shown(idx, 0);
        return;
    }
    WM_REDRAW();
    wm_resize_shown(idx, 0);
}

// --- the client's widget map -----------------------------------------
//
// The client reports it; nothing here derives it. See
// abi/win_proto.h's WIN_REQ_WIDGET -- a compositor cannot see inside a
// window, so this is the client exporting its own tree the way an
// AT-SPI client does.
// The batch goes into `widgets_pending`; readers see `widgets`, which
// only a COMMIT replaces -- unless the client predates the commit
// (`buffered` 0), whose rects go straight into `widgets` as they come.
static void on_widget_reset(int pid, uint32_t id, int buffered) {
    int idx = find_client_window(pid, id);
    if (idx < 0) return;
    struct window *w = windows[idx];
    struct wm_widget **buf = buffered ? &w->widgets_pending : &w->widgets;
    w->pending_open = 0;
    w->widgets_live = 0;
    if (!*buf) {
        *buf = malloc(sizeof **buf * WIN_WIDGET_MAX);
        if (!*buf) return;   // debug data; a machine short of memory
    }                        // has better uses for it than this
    if (buffered) {
        w->pending_count = 0;
        w->pending_open = 1;
    } else {
        w->widget_count = 0;
        w->widgets_live = 1;
    }
}

static void on_widget(int pid, uint32_t id, const struct wmchan_msg *m) {
    int idx = find_client_window(pid, id);
    if (idx < 0) return;
    struct window *w = windows[idx];
    // NO RESET SEEN YET, so there is nowhere to put it. Dropping is
    // right: a map that began mid-batch would be a partial set claiming
    // to be whole.
    struct wm_widget *e;
    if (w->pending_open && w->pending_count < WIN_WIDGET_MAX)
        e = &w->widgets_pending[w->pending_count++];
    else if (w->widgets_live && w->widget_count < WIN_WIDGET_MAX)
        e = &w->widgets[w->widget_count++];
    else
        return;
    unsigned k = 0;
    while (m->text[k] && k < sizeof e->name - 1) { e->name[k] = m->text[k]; k++; }
    e->name[k] = '\0';
    e->x = m->a;
    e->y = m->b;
    e->w = WIN_WIDGET_W(m->c);
    e->h = WIN_WIDGET_H(m->c);
}

// Swapped, not copied: the old map's buffer is the next batch's.
static void on_widget_commit(int pid, uint32_t id, int sent) {
    int idx = find_client_window(pid, id);
    if (idx < 0) return;
    struct window *w = windows[idx];
    if (!w->pending_open) return;
    w->pending_open = 0;
    if (w->pending_count != sent) return;   // a rect lost on the way: keep the old map
    struct wm_widget *old = w->widgets;
    w->widgets = w->widgets_pending;
    w->widget_count = w->pending_count;
    w->widgets_pending = old;
}

static void on_window_destroyed(int pid, uint32_t id) {
    int idx = find_client_window(pid, id);
    if (idx < 0) return;
    wm_anim_close(idx);   // the ghost snapshots the buffers BEFORE they are unmapped below
    wm_keep_forget(pid, id);

    // AN OWNER TAKES ITS DIALOGS WITH IT. The owner is re-found each
    // time round: close_window() renumbers windows[], so an index held
    // across one names whatever slid into that slot.
    for (;;) {
        int d = wm_dialog_of(idx, -1);
        if (d < 0) break;
        wm_keep_forget(pid, windows[d]->client_win);
        unmap_client_window(windows[d]);
        windows[d]->client_pid = 0;
        close_window(d);
        idx = find_client_window(pid, id);
        if (idx < 0) return;
    }

    // AND ITS POPUPS, for the same reason and by the same re-find: a
    // popup anchored to a window that is going away cannot be placed or
    // drawn against anything. Only reachable by destroying a toplevel
    // with one still open -- a client that DIES is swept whole, by pid
    // -- which is why nothing had noticed the row being left behind.
    for (;;) {
        int p = -1;
        for (int i = 0; i < window_count; i++)
            if (windows[i]->popup && windows[i]->client_pid == pid &&
                windows[i]->popup_parent == id) { p = i; break; }
        if (p < 0) break;
        unmap_client_window(windows[p]);
        windows[p]->client_pid = 0;
        close_window(p);
        idx = find_client_window(pid, id);
        if (idx < 0) return;
    }

    // The pixels stay readable until this process lets go: the object
    // is the client's and this mapping holds it alive, whatever the
    // kernel's window table does. Dropping it here rather than later is
    // still right -- nothing composites a closed window.
    unmap_client_window(windows[idx]);
    windows[idx]->client_pid = 0;
    close_window(idx);
    wm_logf("wm: client pid %d closed window %u\n", pid, id);
}

// Stored and nothing else -- no damage: the sprite is not part of the
// scene the damage tracker describes, and wm.c redraws it from
// wm_cursor_shape_changed() instead.
static void on_window_cursor(int pid, uint32_t id, int cursor) {
    int idx = find_client_window(pid, id);
    if (idx < 0) return;
    windows[idx]->client_cursor = cursor;
}

static void on_window_title(int pid, uint32_t id, const char *title) {
    int idx = find_client_window(pid, id);
    if (idx < 0) return;

    wm_window_set_title(windows[idx], title);

    // The title bar -- see on_window_present() on over-damaging.
    wm_damage_titlebar(windows[idx]);
    // AND THE TASKBAR STRIP, because the button carries this title too
    // (wm_taskbar.c's make_label). Damaging only the title bar left the
    // button showing the placeholder "Client" until something unrelated
    // repainted the strip -- every ring-3 window sets its real title
    // just after it opens, so this was the common path, not an edge.
    // Found by `gui damage verify on` once the client-content noise
    // stopped drowning it out (docs/decisions.md).
    taskbar_damage();
    WM_REDRAW();
}

// The client declaring how its window should behave. This is the other
// half of resizability living on the window (see wm.h): a client has no
// `gui_app` to carry it, so it says so itself.
static void on_window_hints(int pid, uint32_t id, unsigned flags, int min_w, int min_h) {
    int idx = find_client_window(pid, id);
    if (idx < 0) return;

    int was_x = window_content_x(windows[idx]), was_y = window_content_y(windows[idx]), was_frame = wm_frame_w(windows[idx]);
    windows[idx]->resizable = (flags & WIN_HINT_RESIZABLE) ? 1 : 0;
    windows[idx]->scanout_ok = (flags & WIN_HINT_SCANOUT) ? 1 : 0;
    windows[idx]->phys_keys = (flags & WIN_HINT_PHYS_KEYS) ? 1 : 0;
    windows[idx]->no_shadow = (flags & WIN_HINT_NO_SHADOW) ? 1 : 0;
    windows[idx]->fullscreen_ok = (flags & WIN_HINT_FULLSCREEN) ? 1 : 0;
    windows[idx]->min_w = min_w;
    windows[idx]->min_h = min_h;
    // A DESKLET IS PLACED BY ITS CLIENT ALONE (WIN_REQ_DESKLET): hints that
    // arrive after it -- the toolkit's CENTRED for an unowned window --
    // must not move it, or it jumps from where it was added.
    if (windows[idx]->desklet) { windows[idx]->no_shadow = 1; return; }
    // A restored maximized/snapped state waits for this (wm_geometry.h).
    if (!windows[idx]->first_w) wm_geometry_apply_state(idx);
    else windows[idx]->geom_state = 0;

    // Drawing its own frame changes what the window's rect means, and so
    // does a theme's thinner border on a fixed-size window: keep the
    // CONTENT where it is and let the frame toywm drew change round it.
    int no_decor = (flags & WIN_HINT_NO_DECOR) ? 1 : 0;
    if (no_decor != windows[idx]->no_decor || wm_frame_w(windows[idx]) != was_frame) {
        struct window *w = windows[idx];
        // A window put back where it was over a desktop restart: its rect is
        // the right one already, and only the border inside it was not.
        int stays = w->kept && !w->first_w && no_decor == w->no_decor;
        wm_damage_window_rect(w->x, w->y, w->w, w->h);
        w->no_decor = no_decor;
        if (!stays) {
            w->x += was_x - window_content_x(w);
            w->y += was_y - window_content_y(w);
        }
        adopt_content_size(w, w->client_w, w->client_h);
        // BEFORE ITS FIRST FRAME the saved geometry was restored at create,
        // for a frame toywm was going to draw; restore it again for this
        // one, or a client-framed window drifts by the chrome each launch.
        if (!w->first_w && !w->kept) wm_geometry_restore(idx);
    }

    // Centred before the first frame only: after it, the window is where
    // the person has seen it.
    if ((flags & WIN_HINT_CENTRED) && !windows[idx]->first_w && !windows[idx]->kept) {
        struct window *w = windows[idx];
        struct urect wa;
        wm_workarea(&wa);
        w->x = wa.x + (wa.w - w->w) / 2;
        w->y = wa.y + (wa.h - w->h) / 2;
        if (w->x < wa.x) w->x = wa.x;
        if (w->y < wa.y) w->y = wa.y;
    }

    // Maximize greys or comes back with this, so the chrome
    // has to be repainted -- the frame only, not the content.
    wm_damage_window_rect(windows[idx]->x, windows[idx]->y, windows[idx]->w, windows[idx]->h);
    WM_REDRAW();
}

// Defined below with the rest of the liveness code, which reads more
// naturally next to the ping that provokes it than up here.
static void on_window_pong(int pid, uint32_t id, uint32_t serial);

// The diagnostic channel's WM end (Milestone 41, stage 3). The `gui`
// commands arrive here as protocol messages now, instead of the serial
// console calling wm_debug_dispatch() directly across the kernel/apps
// boundary -- which is what has to stop before the WM can be a process.
//
// The command line is copied because wm_debug_dispatch_out() tokenises
// it IN PLACE, and what arrives is the message buffer.
//
// The ring-0 WM answered a `gui` command by being called back; a ring-3
// one is SENT the command and sends the OUTPUT BACK. That reply is not
// optional -- every GUI test tool reads it, so the desktop is
// unverifiable without it -- and it is the one path here that genuinely
// wants a round trip, because the console is waiting on the answer.
//
// Exported rather than deleted so the gap is stated once, here, instead
// of surfacing as an unused-function warning that reads like dead code.
// See docs/design/wm-ring3-design.md.
int wm_client_debug_command(const char *line, char *out, int cap) {
    char buf[DIAG_CMD_LEN];
    k_strlcpy(buf, line ? line : "", sizeof buf);

    struct dbg_out o = { .buf = out, .cap = cap, .len = 0, .overflow = 0 };
    if (!wm_debug_dispatch_out(buf, &o)) return -1;
    if (o.overflow) dbg_out_write(&o, "gui: (output truncated)\r\n");
    return o.len;
}

// Asks every window owned by `pid` to close, through the same polite
// close the X button uses -- so a client may decline -- but QUIETLY, as
// a batch: nothing is raised and focus does not move.
//
// RECORDED BY open_seq FIRST, then asked: a close can remove a window
// and renumber windows[], so walking indices while asking could skip
// one or ask another twice. DIALOGS FIRST: the client sees their closes
// before its owner's, so the owner is not refused for a dialog that was
// on its way out (uapp_question_open()).
int wm_end_task(int pid) {
    int n = 0;
    for (int i = 0; i < window_count; i++)
        n += windows[i]->client_pid == pid && !windows[i]->popup;   // a menu: nothing to ask
    if (n == 0) return 0;   // not logged: a caller may ask until there is one
    uint32_t *seq = malloc((size_t)n * sizeof *seq);
    if (!seq) return 0;
    int k = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < window_count && k < n; i++) {
            if (windows[i]->client_pid != pid || windows[i]->popup) continue;
            if ((pass == 0) != (windows[i]->dialog != 0)) continue;
            if (!windows[i]->open_seq) windows[i]->open_seq = wm_next_open_seq();
            seq[k++] = windows[i]->open_seq;
        }
    int asked = 0;
    for (int j = 0; j < k; j++) {
        int i = wm_window_by_seq(seq[j]);
        if (i < 0) continue;   // gone with an earlier one
        wm_request_close_quiet(i);
        asked++;
    }
    free(seq);
    wm_logf("wm: end task pid %d: asked %d window(s)\n", pid, asked);
    return asked;
}

// Raise the window carrying `app_id`. See WIN_REQ_ACTIVATE.
//
// This is the RAISE half of single-instance; the deciding half is in the
// client, which asks before it opens anything. So this deliberately says
// nothing about whether a second copy may run -- it answers "here it is"
// or "nobody there", and a caller that ignores the answer and opens a
// window anyway is behaving legally.
//
// Searches from the front so that if two windows somehow carry the same
// id (the create/ask race WIN_REQ_ACTIVATE documents, or two clients
// that simply chose the same name), the one the user saw most recently
// is the one that comes back.
// Raises windows[i] -- split out so the same raise can be entered from
// either end.
//
// In ring 0 the WM was asked "is there a window with this app id?", so
// it searched its own list. The KERNEL holds the app_ids now and answers
// that itself, sending the compositor the window it found -- which
// arrives as (pid, id), not as a name. One body with two doors, because
// two copies of a raise is two chances for the focus damage below to be
// right in only one of them.
static int raise_window_at(int i) {
    if (i < 0 || i >= window_count || !windows[i]->open) return 0;

    // The window that is losing focus has to repaint its title bar,
    // exactly as on_window_created() and open_app() do -- otherwise
    // the old frontmost one keeps its focused blue until something
    // unrelated redraws it.
    if (window_count > 0 && i != window_count - 1) {
        struct window *losing = windows[window_count - 1];
        wm_damage_window_rect(losing->x, losing->y, losing->w, losing->h);
    }

    wm_window_unminimize(i);
    bring_to_front(i);
    // bring_to_front() renumbers, so the window is at the top now --
    // damage it there rather than at the index just used.
    struct window *w = windows[window_count - 1];
    wm_damage_window_rect(w->x, w->y, w->w, w->h);
    // A window dragged somewhere unreachable is exactly as useless
    // as no window at all, and this path is the only handle a
    // second launch gives the user -- same reasoning as the taskbar
    // button's, so it uses the same repair.
    wm_ensure_reachable(window_count - 1);
    WM_REDRAW();
    return 1;
}

static int identity_for_pid(int pid);   // below, with the identity table

// **THE DECIDING HALF AND THE RAISING HALF ARE BOTH HERE NOW.** The
// kernel answered this while it held an identity per window; with that
// gone (stage 6a) the question is the compositor's again, and it is the
// same question the ring-0 WM used to answer -- only the identity comes
// from the process rather than from a string the client declared.
//
// A TWIN IS THE SAME APP KEY, NOT ONLY THE SAME PROGRAM: path and the
// asker's app_id, composed as each window's own is (wm_app_key()). One
// program can be several apps -- Retro Launcher's calls window and Run
// card are its binary too, and matched by path alone they were raised in
// place of the launcher it was asked to open. The path half is still the
// kernel's, so no program can name its way onto another's windows.
//
// Searches from the FRONT, so if two windows somehow share a key the one
// the user saw most recently is the one that comes back. The asker's OWN
// windows are skipped: it is asking whether a TWIN exists, and matching
// itself would make every single-instance app refuse its own first
// window.
//
// Returns 1 if a twin was found, 0 if nobody is there. It is raised, or --
// for an asker that may not take the focus (wm_attention.c) -- its button
// lights; either way it is the one window the app has. The
// caller reads a 1 as "you are the second copy, exit quietly", so a
// wrong 1 is an app that never appears -- which is why an unknown
// identity (-1) matches nothing rather than everything.
static int activate_twin_of(int asking_pid, const char *app_id) {
    int self = identity_for_pid(asking_pid);
    if (self < 0) return 0;
    char id[WIN_APP_ID_MAX], key[WM_APP_KEY_MAX];
    k_strlcpy(id, app_id, sizeof id);   // truncated as a window's app_id is
    wm_app_key(identity_path(self), id, key, sizeof key);
    for (int i = window_count - 1; i >= 0; i--) {
        if (!windows[i]->open) continue;
        if (windows[i]->client_pid == asking_pid) continue;
        if (windows[i]->app_identity != self) continue;
        if (k_strcmp(windows[i]->app_key, key) != 0) continue;
        if (!wm_may_take_focus(asking_pid)) {
            wm_logf("wm: pid %d's window not raised for pid %d\n", windows[i]->client_pid, asking_pid);
            wm_attention_set(i, 1);
            wm_client_send_asked(windows[i], asking_pid);
            return 1;
        }
        if (!raise_window_at(i)) continue;
        i = window_count - 1;                    // where the raise put it
        wm_logf("wm: raised the existing window of pid %d for pid %d\n",
                windows[i]->client_pid, asking_pid);
        wm_client_send_asked(windows[i], asking_pid);
        return 1;
    }
    return 0;
}

// WIN_REQ_ACTIVATE_OWN: one of the client's own windows brought forward. Granted in answer to a
// SINGLE close sent within ACTIVATE_OWN_TICKS, once (a refused close's question; never for a batch's
// close, wm.h's close_single) -- or while the client HAS THE FOCUS, moving it among its own windows
// as Windows' SetForegroundWindow lets the foreground process. From a client in the background it
// lights the window's button instead, as there.
#define ACTIVATE_OWN_TICKS (5 * USER_HZ)
static int activate_own(int pid, uint32_t win) {
    int i = find_client_window(pid, win);
    if (i < 0) return 0;
    int f = wm_focus_index();
    int focused = f >= 0 && wm_client_is_client_window(windows[f]) && windows[f]->client_pid == pid;
    int answer = windows[i]->close_single && windows[i]->close_asked_tick &&
                 sys_ticks() - windows[i]->close_asked_tick <= ACTIVATE_OWN_TICKS;
    if (!answer && !focused) { wm_attention_set(i, 1); return 0; }
    if (answer) windows[i]->close_single = 0;   // once per close
    if (f == i) return 1;
    wm_bring_forward(i);
    wm_logf("wm: brought pid %d's window %u forward (%s)\n", pid, (unsigned)win, answer ? "its question" : "its own focus");
    return 1;
}

// The client arming or cancelling its repeating timer (WIN_REQ_TIMER).
// Milliseconds in, nanoseconds kept: the kernel's timers are one-shot
// deadlines now, so a 16 ms request is 16 ms rather than the next 10 ms
// tick after it.
static void on_window_timer(int pid, uint32_t id, unsigned ms) {
    int idx = find_client_window(pid, id);
    if (idx < 0) return;

    windows[idx]->timer_period_ns = (uint64_t)ms * 1000000ull;
    windows[idx]->timer_due_ns = ms ? sys_monotonic_ns() + windows[idx]->timer_period_ns : 0;
}

// The earliest client timer deadline, or 0 if no window has one armed.
// The frame loop's wait must not outlast this, or a client that asked
// to be woken every 16 ms would be woken on the compositor's
// housekeeping cadence instead.
uint64_t wm_client_next_timer_due(void) {
    uint64_t soonest = 0;
    for (int i = 0; i < window_count; i++) {
        struct window *win = windows[i];
        if (!win->open || !win->timer_period_ns) continue;
        if (!wm_client_is_client_window(win)) continue;
        if (!soonest || win->timer_due_ns < soonest) soonest = win->timer_due_ns;
    }
    uint64_t bg = wm_bg_timer_due();
    if (bg && (!soonest || bg < soonest)) soonest = bg;
    return soonest;
}

// Once per frame: deliver WIN_EV_TIMER to every client whose interval
// has come round.
void wm_client_check_timers(void) {
    uint64_t now = sys_monotonic_ns();
    for (int i = 0; i < window_count; i++) {
        struct window *win = windows[i];
        if (!win->open || !win->timer_period_ns) continue;
        if (!wm_client_is_client_window(win)) continue;
        if (now < win->timer_due_ns) continue;

        struct win_event ev = {0};
        ev.type = WIN_EV_TIMER;
        ev.window = win->client_win;
        if (!win_events_push(win->client_pid, &ev)) note_dropped(win);
        win->timer_due_ns += win->timer_period_ns;
        if (win->timer_due_ns <= now) win->timer_due_ns = now + win->timer_period_ns;
    }
    wm_bg_check_timer(now);
}

// WM_SERVER_OPS is GONE. It was the kernel's way of calling INTO the WM,
// which a ring-3 process cannot be. Every slot it held is now an event
// the compositor receives -- see wm_client_handle_event() above.

// Claims the compositor role. Everything else the WM is allowed to do
// with the screen is gated on holding it -- the framebuffer grant
// (WIN_REQ_FB_MAP) is refused to anyone else, and raw input is
// delivered only to the holder.
//
// A REQUEST, not a registration. The ring-0 WM handed the kernel a
// `struct win_server_ops` and the kernel called back into it; ring 3
// cannot be called into, so the relationship inverts -- the WM claims
// the role and then RECEIVES what it used to be asked. See
// wm_rawin.c for the input half.
// --- client requests, received (M41 stage 4d) -------------------------
//
// The inbound half of the inversion. The kernel used to CALL a ring-0
// presentation layer's callbacks; a ring-3 compositor is TOLD instead,
// one WIN_EV_CLIENT_* event per callback, and reads back the detail it
// needs.
//
// Why the events are thin and this asks for the rest: struct win_event
// is 24 bytes and a title is 32, so carrying the detail inline would
// have meant widening every event in the protocol for the one that
// needs it. The kernel already HAS these facts (it received them), so
// it keeps them and answers WIN_REQ_WINDOW_INFO.


// query_app_id() IS GONE with WIN_REQ_WINDOW_APPID. The app id was read
// back from the kernel because a create EVENT is 24 bytes and could not
// carry it; a create MESSAGE can, so it arrives with the window.

// --- application identity ---------------------------------------------
//
// WHAT PROGRAM A CLIENT IS, which is the taskbar's grouping key and the
// whole of single instance. It comes from the process's SPAWN PATH
// (QUERY_PROCPATH), never from anything the client said: two apps
// declaring the same app_id would otherwise raise each other's windows,
// and a single-instance app told its twin is up exits without ever
// drawing.
//
// Interned to an int because both readers COMPARE it, and because the
// paths are FS_PATH_MAX and a window is not the place to keep 64 bytes
// of string. Never reclaimed: entries are program paths, of which a
// running system has a handful, and a refcount would exist to save
// nothing. Each path is its own allocation, so a pointer identity_path()
// handed out survives the table growing; out of memory leaves the
// window ungrouped, which is a degradation rather than a failure.
static char **g_ident_path;
static int  g_ident_count, g_ident_cap;

static const char *identity_path(int identity) {
    return identity >= 0 && identity < g_ident_count ? g_ident_path[identity] : "";
}

const char *wm_identity_path(int identity) { return identity_path(identity); }

static int intern_identity(const char *path) {
    if (!path || !path[0]) return -1;
    for (int i = 0; i < g_ident_count; i++)
        if (k_strcmp(g_ident_path[i], path) == 0) return i;
    if (g_ident_count == g_ident_cap) {
        int cap = g_ident_cap ? g_ident_cap * 2 : 32;
        char **n = realloc(g_ident_path, (size_t)cap * sizeof *n);
        if (!n) {
            wm_logf("wm: no memory for a program identity -- window ungrouped\n");
            return -1;
        }
        g_ident_path = n;
        g_ident_cap = cap;
    }
    uint32_t len = k_strlen(path) + 1;
    char *copy = malloc(len);
    if (!copy) {
        wm_logf("wm: no memory for a program identity -- window ungrouped\n");
        return -1;
    }
    k_memcpy(copy, path, len);
    g_ident_path[g_ident_count] = copy;
    return g_ident_count++;
}

// A LINEAR SCAN of the process list per call, and that is fine: it runs
// when a window is created and when a single-instance app starts, never
// per frame. -1 for a process the kernel has no path for, which matches
// nothing -- the safe direction for both readers.
static int identity_for_pid(int pid) {
    struct query_procpath r;
    QUERY_FOREACH(QUERY_PROCPATH, r, i) {
        if (r.pid == pid) return intern_identity(r.path);
    }
    return -1;
}

// Whether `pid` was spawned from exactly `path` -- the kernel's word for it, as above.
int wm_pid_is_program(int pid, const char *path) {
    struct query_procpath r;
    QUERY_FOREACH(QUERY_PROCPATH, r, i) {
        if (r.pid == pid) return k_strcmp(r.path, path) == 0;
    }
    return 0;
}

// Whether `pid` was spawned out of the screensaver directory. The same
// linear scan and the same rule as identity_for_pid() above: what a
// program IS comes from the path it was spawned from, never from
// anything it said about itself.
int wm_pid_is_screensaver(int pid) {
    struct query_procpath r;
    uint32_t n = (uint32_t)k_strlen(SCREENSAVER_DIR);
    QUERY_FOREACH(QUERY_PROCPATH, r, i) {
        if (r.pid != pid) continue;
        return k_strncmp(r.path, SCREENSAVER_DIR, n) == 0 && r.path[n] == '/';
    }
    return 0;
}

// Whether `pid` was spawned from `exec` -- the same scan and rule as
// above, for a request only one program may make.
int wm_pid_exec_is(int pid, const char *exec) {
    struct query_procpath r;
    QUERY_FOREACH(QUERY_PROCPATH, r, i) {
        if (r.pid == pid) return k_strcmp(r.path, exec) == 0;
    }
    return 0;
}

// Maps a client's buffer into this process, so the compositor can read
// its pixels. Idempotent, and must be re-done after a resize: the frames
// are reallocated, and the old mapping is revoked with them.
// --- TWP over a channel ----------------------------------------------
//
// See base/uwmchan.h. A request that arrives here reached this process
// directly, carrying its payload -- no kernel copy and no read-back.
void wm_client_chan_open(void) {
    if (uchan_server_open(&g_chan, WMCHAN_SERVICE) < 0)
        wm_logf("wm: no client channel -- no client can open a window\n");
}

int wm_client_chan_ready(void) { return g_chan.beacon != 0; }

struct wmchan_keep *wm_client_keep(int pid) { return uchan_server_keep(&g_chan, pid); }

int wm_client_keep_at(int i, struct wmchan_keep **out) {
    if (i < 0 || i >= g_chan.count) return 0;
    *out = (struct wmchan_keep *)g_chan.c[i].ring->keep;
    return 1;
}

void wm_client_chan_wait(int timeout_ms) {
    // **ZERO MEANS DO NOT PARK, AND THE TWO CALLS BELOW DISAGREE ABOUT
    // THAT.** sys_wait_ready(0) returns at once; sys_futex_wait(w, v, 0)
    // means NO DEADLINE and parks until somebody wakes it. The WM asks
    // for 0 on every frame it already owes a repaint, so passing it
    // through parked the compositor until a client happened to send
    // something -- the desktop stalled, the watchdog fired, and init
    // restarted it in a loop.
    if (timeout_ms <= 0) return;

    // THE EVENT QUEUE IS CHECKED FIRST, and not parking when it has
    // something is the whole of what this adds over uchan_server_wait():
    // that call watches the rings and the wakeword, and an event queued
    // just before it would otherwise wait out the whole timeout.
    if (sys_wait_ready(0)) return;
    uchan_server_wait(&g_chan, timeout_ms);
}

// THE PAYLOAD IS HERE, which is the point: each of these took a
// "something changed" event through the kernel and then a
// WIN_REQ_WINDOW_INFO to read the detail back, because struct
// win_event is 24 bytes and none of them fits.
// The whole text a TITLE or TAB message completes (`key`: -1 the title,
// else the tab), or NULL while pieces are still coming or after a
// sequence was dropped. A one-message text lands in `one`; a pieced one
// is the window's `text_part`, which the caller frees with
// text_part_done() once it has copied it.
static const char *text_of(struct window *w, int key, const struct wmchan_msg *m,
                           char one[WIN_TITLE_LEN]) {
    if (m->c == 0) {
        memcpy(one, m->text, WIN_TITLE_LEN - 1);
        one[WIN_TITLE_LEN - 1] = '\0';
        return one;
    }
    int i = WIN_TEXT_PIECE_I(m->c), n = WIN_TEXT_PIECE_N(m->c);
    const char *why = 0;
    if (n < 1 || n > WIN_TEXT_PIECES_MAX || i >= n) why = "a piece count past WIN_TEXT_MAX";
    else if (i == 0) {
        free(w->text_part);
        w->text_part = malloc((size_t)n * (WIN_TITLE_LEN - 1) + 1);
        w->text_part_len = 0;
        w->text_part_key = key;
        w->text_part_next = 0;
        if (!w->text_part) why = "no memory";
    } else if (!w->text_part || w->text_part_key != key || w->text_part_next != i)
        why = "a piece out of order";
    if (why) {
        wm_logf("wm: '%s' -- a long title or label dropped: %s\n", w->title, why);
        free(w->text_part);
        w->text_part = 0;
        return 0;
    }
    int k = 0;
    while (k < WIN_TITLE_LEN - 1 && m->text[k]) k++;
    memcpy(w->text_part + w->text_part_len, m->text, (size_t)k);
    w->text_part_len += k;
    w->text_part_next++;
    if (i < n - 1) return 0;
    w->text_part[w->text_part_len] = '\0';
    return w->text_part;
}

// Only a text text_of() assembled is freed: a one-message one must not
// end another text's pieces still in flight.
static void text_part_done(struct window *w, const char *t) {
    if (t != w->text_part) return;
    free(w->text_part);
    w->text_part = 0;
}

static void req_title(int from, struct wmchan_msg *m) {
    int idx = find_client_window(from, m->window);
    if (idx < 0) return;
    char one[WIN_TITLE_LEN];
    const char *t = text_of(windows[idx], -1, m, one);
    if (!t) return;
    on_window_title(from, m->window, t);
    text_part_done(windows[idx], t);
}

// TITLE-BAR TABS: the count and the active one, then the labels one
// request each (a request carries WIN_TITLE_LEN of text). The bar is
// damaged per label, so the strip fills in as they arrive.
static void req_tabs(int from, struct wmchan_msg *m) {
    int idx = find_client_window(from, m->window);
    if (idx < 0) return;
    struct window *w = windows[idx];
    int n = m->a < 0 ? 0 : m->a > WIN_TABS_LIMIT ? WIN_TABS_LIMIT : m->a;
    if (!wm_window_reserve_tabs(w, n)) n = n < w->ntabs ? n : w->ntabs;
    for (int i = w->ntabs; i < n; i++) {
        wm_window_set_tab(w, i, "");
        w->tab_icon[i] = WIN_TAB_ICON_FOLDER;
    }
    w->ntabs = n;
    w->active_tab = m->b >= 0 && m->b < n ? m->b : 0;
    struct tab_rects t;   // where the strip has scrolled to is kept, so it moves no more than it must
    title_tabs(w, &t);
    w->tab_first = t.first;
    wm_damage_titlebar(w);
    WM_REDRAW();
}

static void req_tab(int from, struct wmchan_msg *m) {
    int idx = find_client_window(from, m->window);
    if (idx < 0 || m->a < 0 || m->a >= windows[idx]->ntabs) return;
    struct window *w = windows[idx];
    char one[WIN_TITLE_LEN];
    const char *t = text_of(w, m->a, m, one);
    if (!t) return;
    wm_window_set_tab(w, m->a, t);
    text_part_done(w, t);
    w->tab_icon[m->a] = m->b;
    wm_damage_titlebar(w);
    WM_REDRAW();
}

void wm_client_send_tab(struct window *win, int tab, int action) {
    if (!wm_client_is_client_window(win)) return;
    struct win_event ev = {0};
    ev.type = WIN_EV_TAB;
    ev.window = win->client_win;
    ev.a = tab;
    ev.b = action;
    send_input(win, &ev);
}

// A notification, a field piece at a time (abi/win_proto.h); END is
// answered with its id.
static void req_notify(int from, struct wmchan_msg *m) {
    int id = 0;
    if (!wm_notify_piece(from, m->a, m->b, m->c, m->text, &id)) return;
    struct wmchan_msg r;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_NOTIFY;
    r.a = id;
    uchan_server_reply(&g_chan, from, &r, sizeof r);
}

// A program started for the client (WIN_REQ_LAUNCH, wm_launch.c); the last piece is answered --
// at once when refused, else when the spawn thread is done.
void wm_client_launch_answer(int conn, int pid) {
    struct wmchan_msg r;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_LAUNCH;
    r.a = pid;
    uchan_server_reply(&g_chan, conn, &r, sizeof r);
}

static void req_launch(int from, struct wmchan_msg *m) {
    int pid = 0;
    if (wm_launch_piece(from, m->a, m->text, &pid)) wm_client_launch_answer(from, pid);
}

// WIN_REQ_LEAVE: a root program's Restart (or soft restart, or desktop
// restart), run through the Leave page so
// every app is asked first. Anyone else is refused -- an app that could
// restart the machine would not need the person.
static void req_leave(int from, struct wmchan_msg *m) {
    struct upeer p;
    int root = upeer_of(uchan_server_peer_pid(&g_chan, from), &p) && p.euid == 0;
    struct wmchan_msg r;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_LEAVE;
    enum leave_action act = m->a == WIN_LEAVE_SOFT_RESTART ? LEAVE_SOFT_RESTART
                          : m->a == WIN_LEAVE_DESKTOP ? LEAVE_DESKTOP : LEAVE_RESTART;
    r.a = !root ? -EPERM
        : m->a != WIN_LEAVE_RESTART && m->a != WIN_LEAVE_SOFT_RESTART && m->a != WIN_LEAVE_DESKTOP
        ? -EINVAL : 0;
    if (!r.a && leave_page_run(act) < 0) r.a = -EBUSY;
    if (r.a) wm_logf("leave: refused a request from pid %d (%d)\n", from, r.a);
    uchan_server_reply(&g_chan, from, &r, sizeof r);
}

static void req_notify_close(int from, struct wmchan_msg *m) {
    wm_notify_close_request(from, (uint32_t)m->a);
}

static void req_notice(int from, struct wmchan_msg *m) {
    crash_notice_piece(from, m->a, m->b, (unsigned)m->c, m->text);
    // The LAST piece is answered (abi/win_proto.h): its sender may exit
    // next, and its ring goes with it.
    int idx = m->a & 0xff, pieces = (m->a >> 8) & 0xff;
    if (idx == pieces - 1) {
        struct wmchan_msg r;
        k_memset(&r, 0, sizeof r);
        r.type = WIN_REQ_NOTICE;
        uchan_server_reply(&g_chan, from, &r, sizeof r);
    }
}

static void req_hints(int from, struct wmchan_msg *m) {
    on_window_hints(from, m->window, (unsigned)m->a, m->b, m->c);
}

static void req_window_state(int from, struct wmchan_msg *m) {
    int idx = find_client_window(from, m->window);
    if (idx < 0 || windows[idx]->popup) return;
    if (m->a == WIN_STATE_MINIMIZE) {
        if (windows[idx]->state != WIN_MINIMIZED) wm_window_minimize(idx);
    } else if (m->a == WIN_STATE_MAXIMIZE || m->a == WIN_STATE_RESTORE) {
        wm_set_maximized(idx, m->a == WIN_STATE_MAXIMIZE);
    } else if (m->a == WIN_STATE_ABOVE || m->a == WIN_STATE_NOT_ABOVE) {
        wm_set_above(idx, m->a == WIN_STATE_ABOVE);
    }
}

static void req_set_pointer(int from, struct wmchan_msg *m) {
    int idx = find_client_window(from, m->window);
    if (idx < 0 || idx != wm_focus_index() || windows[idx]->state == WIN_MINIMIZED) return;
    struct window *win = windows[idx];
    if (m->a < 0 || m->b < 0 || m->a >= window_content_w(win) || m->b >= window_content_h(win)) return;
    struct win_request_msg q;
    k_memset(&q, 0, sizeof q);
    q.type = WIN_REQ_WARP_POINTER;   // the compositor's own: it alone may move the pointer
    q.a = window_content_x(win) + m->a;
    q.b = window_content_y(win) + m->b;
    sys_win_request(&q);
}

static void req_pointer_lock(int from, struct wmchan_msg *m) {
    wm_ptrlock_request(find_client_window(from, m->window), m->a != 0);
}

static void req_fullscreen(int from, struct wmchan_msg *m) {
    int idx = find_client_window(from, m->window);
    if (idx >= 0) wm_set_fullscreen(idx, m->a, 1);
}

static void req_screen_mode(int from, struct wmchan_msg *m) {
    int idx = find_client_window(from, m->window);
    if (idx >= 0) wm_screenmode_ask(idx, m->a, m->b, m->c & 0xFFFF, (m->c & WIN_SCREEN_MODE_ANY) != 0);
}

static void req_cursor(int from, struct wmchan_msg *m) {
    on_window_cursor(from, m->window, m->a);
}

// A ROUND TRIP: the client unlinks its object once this says the pixels
// are copied (abi/win_proto.h, WIN_REQ_CURSOR_IMAGE).
static void req_cursor_image(int from, struct wmchan_msg *m) {
    struct wmchan_msg r;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_CURSOR_IMAGE;
    r.a = wm_cursor_img_define(from, m->a);
    if (r.a == 0) WM_REDRAW();   // the shape under the pointer may be this one
    uchan_server_reply(&g_chan, from, &r, sizeof r);
}

static void req_drag_start(int from, struct wmchan_msg *m) {
    wm_dnd_start(from, m->window, m->a);
}

static void req_drag_end(int from, struct wmchan_msg *m) {
    wm_dnd_end(from);
}

static void req_drag_feedback(int from, struct wmchan_msg *m) {
    m->text[sizeof m->text - 1] = '\0';
    wm_dnd_feedback(from, m->a != 0, m->b != 0, m->text);
}

// A CAPTURE ROUND-TRIPS, because the client has to know what it
// got: a WINDOW capture's size is the compositor's answer, not
// the client's question, and a refusal has to be told apart
// from an unwritten buffer.
// THE CAPTURE RULE (wm_screenshot_allowed()), said for the first few
// refusals: a program whose capture fails with no line anywhere looks
// like a broken compositor.
static int capture_allowed(int from) {
    int pid = uchan_server_peer_pid(&g_chan, from);
    if (wm_screenshot_allowed(from, pid)) return 1;
    static int said;
    if (said < 8) {
        said++;
        wm_logf("wm: capture refused for pid %d -- not this desktop's account, root or remoted\n", pid);
    }
    return 0;
}

static void req_screenshot(int from, struct wmchan_msg *m) {
    struct wmchan_msg r;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_SCREENSHOT;
    r.shot = m->shot;
    if (!capture_allowed(from))
        r.a = -EPERM;
    else if (m->a == WIN_SHOT_SCREEN && ((unsigned)m->b & WIN_SHOT_DAMAGE)) {
        r.a = wm_screenshot_damage(from, (unsigned)m->b, m->c, &r.shot, &r.damage);
        wm_screenshot_pointer(&r.b, &r.c);   // WIN_SHOT_POINTER_POS's answer
    } else
        r.a = wm_screenshot_capture(from, m->a, (unsigned)m->b, m->c, &r.shot);
    uchan_server_reply(&g_chan, from, &r, sizeof r);
}

// A screen sharer's clipboard, under the capture rule (abi/win_proto.h).
static void req_clipboard(int from, struct wmchan_msg *m) {
    struct wmchan_msg r;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_CLIPBOARD;
    uint32_t serial = 0;
    if (!capture_allowed(from)) r.a = -EPERM;
    else r.a = wm_screenshot_clipboard(from, m->a, m->b, m->c, &serial);
    r.b = (int32_t)serial;
    uchan_server_reply(&g_chan, from, &r, sizeof r);
}

// **CREATE IS THE ONLY REQUEST THAT ALLOCATES.** The client
// proposes a slot -- its buffer objects are already named after
// it -- and this accepts unless that (pid, slot) is already
// open. Refusing is a -1 rather than silence: a client with no
// answer would sit out its whole timeout and then open nothing,
// which is the same outcome reached slowly.
static void req_create(int from, struct wmchan_msg *m) {
    struct wmchan_msg r;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_CREATE;
    r.a = -1;
    int bg_ok = 0;
    if (wm_bg_create(from, m->window, m->a, m->b, &bg_ok)) {   // wm_background.h
        if (bg_ok) { r.a = (int)m->window; wm_keep_never(from); }
        uchan_server_reply(&g_chan, from, &r, sizeof r);
        return;
    }
    if (find_client_window(from, m->window) < 0 &&
        on_window_created(from, m->window, m->a, m->b, (unsigned)m->c,
                          m->text, identity_for_pid(from))) {
        r.a = (int)m->window;
        // A SAVER IS A SAVER WHOEVER STARTED IT (wm_idle.h), so
        // the Test button and a shell prompt get the same
        // dismiss-on-input the idle clock's own does.
        if (wm_pid_is_screensaver(from)) { wm_idle_adopt_saver(from); wm_keep_never(from); }
    }
    uchan_server_reply(&g_chan, from, &r, sizeof r);
}

// **THE FRAME BRINGS ITS OWN GEOMETRY**, which is what retired
// WIN_REQ_RESIZE and WIN_REQ_BUFFER: there is no second record
// of a buffer's size to keep in step, so there is none to go
// stale. Ownership is checked the way every request here is --
// `from` is the ring's pid and cannot be forged.
static void req_present(int from, struct wmchan_msg *m) {
    if (wm_bg_present(from, m->window, WIN_PRESENT_BUF(m->a), WIN_PRESENT_GEN(m->a),
                      WIN_PRESENT_W((uint32_t)m->b), WIN_PRESENT_H((uint32_t)m->b),
                      (uint32_t)m->c)) return;
    on_window_present(from, m->window, WIN_PRESENT_BUF(m->a),
                      WIN_PRESENT_GEN(m->a),
                      WIN_PRESENT_W((uint32_t)m->b),
                      WIN_PRESENT_H((uint32_t)m->b), (uint32_t)m->c, &m->damage);
}

static void req_popup(int from, struct wmchan_msg *m) {
    // The third round trip: the client draws its menu at the
    // answer, so it has to have one. Refused as -1 for a parent
    // that is not the sender's, a slot already open, or nothing
    // to map.
    struct wmchan_msg r;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_POPUP;
    r.a = -1;
    int px = 0, py = 0;
    if (find_client_window(from, m->window) < 0 &&
        on_popup_created(from, m->window, (uint32_t)m->c, m->a, m->b,
                         &m->pos, &px, &py)) {
        r.a = (int)m->window;
        r.b = px;
        r.c = py;
    }
    uchan_server_reply(&g_chan, from, &r, sizeof r);
}

// The bound place_popup() fits a popup into, as a height from the top.
static void req_work_area(int from, struct wmchan_msg *m) {
    struct wmchan_msg r;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_WORK_AREA;
    struct urect pb;
    if (m->a) wm_workarea(&pb);
    else wm_popup_bounds(&pb);
    r.a = pb.h;
    r.pos.ax = pb.x;
    r.pos.ay = pb.y;
    r.pos.aw = pb.w;
    r.pos.ah = pb.h;
    uchan_server_reply(&g_chan, from, &r, sizeof r);
}

static int from_shell(int from) {
    if (wm_shell_is_host(from)) return 1;
    static int told;   // one line per boot, as req_desklet()'s
    if (!told++) wm_logf("wm: pid %d asked for the shell's surface and is not the shell -- ignored\n", from);
    return 0;
}

static void req_dialog(int from, struct wmchan_msg *m) {
    // Answers, as CREATE and POPUP do: the client has already
    // made this slot's buffers and needs to know whether to
    // draw into them or release them again.
    struct wmchan_msg r;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_DIALOG;
    r.a = -1;
    int flags = (int)WIN_DIALOG_FLAGS(m->c);
    const int shell_kinds = WIN_DIALOG_SHELL | WIN_DIALOG_SHELL_CARD | WIN_DIALOG_SHELL_TOAST | WIN_DIALOG_SHELL_BAR |
                            WIN_DIALOG_SHELL_DESK;
    if ((flags & shell_kinds) && !from_shell(from)) flags &= ~shell_kinds;
    if (find_client_window(from, m->window) < 0 &&
        on_dialog_created(from, m->window, WIN_DIALOG_OWNER(m->c), m->a, m->b,
                          flags, m->text))
        r.a = (int)m->window;
    uchan_server_reply(&g_chan, from, &r, sizeof r);
}

static void req_destroy(int from, struct wmchan_msg *m) {
    if (wm_bg_destroy(from, m->window)) return;
    on_window_destroyed(from, m->window);
}

static void req_widget_reset(int from, struct wmchan_msg *m) {
    on_widget_reset(from, m->window, m->a == WIN_WIDGET_BUFFERED);
}

static void req_widget(int from, struct wmchan_msg *m) {
    on_widget(from, m->window, m);
}

static void req_widget_commit(int from, struct wmchan_msg *m) {
    on_widget_commit(from, m->window, m->a);
}

static void req_timer(int from, struct wmchan_msg *m) {
    if (wm_bg_timer(from, m->window, (unsigned)m->a)) return;
    on_window_timer(from, m->window, (unsigned)m->a);
}

static void req_inhibit_shortcuts(int from, struct wmchan_msg *m) {
    // **RESOLVED TO THE COMPOSITOR'S INDEX, not stored raw.**
    // `m->window` is the slot as the CLIENT numbers it; every
    // other handler here goes through find_client_window() for
    // exactly that reason, and comparing a client's id against
    // wm_focus_index() matches by accident or not at all.
    wm_shortcut_inhibit(find_client_window(from, m->window), m->a != 0);
}

static void req_caret_rect(int from, struct wmchan_msg *m) {
    int i = find_client_window(from, m->window);
    if (i < 0) return;
    windows[i]->caret_x = m->a;
    windows[i]->caret_y = m->b;
    windows[i]->caret_w = WIN_WIDGET_W(m->c);
    windows[i]->caret_h = WIN_WIDGET_H(m->c);
}

// The taskbar button's progress and count: stored on the window, which
// the strip's layout reads; only a change damages the strip.
static void req_taskbar_progress(int from, struct wmchan_msg *m) {
    int i = find_client_window(from, m->window);
    if (i < 0) return;
    int st = m->a >= WIN_PROGRESS_NONE && m->a <= WIN_PROGRESS_BUSY ? m->a : WIN_PROGRESS_NONE;
    int pm = m->b < 0 ? 0 : m->b > 1000 ? 1000 : m->b;
    if (st == WIN_PROGRESS_NONE || st == WIN_PROGRESS_BUSY) pm = 0;
    if (windows[i]->tb_progress == st && windows[i]->tb_permille == pm) return;
    windows[i]->tb_progress = st;
    windows[i]->tb_permille = pm;
    taskbar_damage();
}

static void req_taskbar_badge(int from, struct wmchan_msg *m) {
    int i = find_client_window(from, m->window);
    if (i < 0) return;
    int n = m->a < 0 ? 0 : m->a;
    if (windows[i]->tb_badge == n) return;
    windows[i]->tb_badge = n;
    taskbar_damage();
}

static void req_attention(int from, struct wmchan_msg *m) {
    int i = find_client_window(from, m->window);
    if (i >= 0) wm_attention_set(i, m->a != 0);
}

// Only the desklet host's toplevels (wm_desklets.h).
static void req_desklet(int from, struct wmchan_msg *m) {
    int i = find_client_window(from, m->window);
    if (i < 0) return;
    if (!wm_desklets_is_host(from)) {
        static int told;   // one line per boot: a client retrying must not flood the log
        if (!told++) wm_logf("wm: pid %d asked for a desklet and is not the host -- ignored\n", from);
        return;
    }
    wm_keep_never(from);   // the next desktop starts a host of its own
    wm_desklet_request(i, m->a, m->b, (unsigned)m->c, &m->card);
}

static void req_desklet_edit(int from, struct wmchan_msg *m) {
    if (wm_desklets_is_host(from)) wm_desklets_set_edit(m->a != 0);
}

static void req_desklet_idle(int from, struct wmchan_msg *m) { wm_desklets_idle(from, m->a); }

static void req_shell_start(int from, struct wmchan_msg *m) {
    if (from_shell(from)) wm_shell_request(m->a, (uint32_t)m->b, &m->ground);
}

static void req_shell_row(int from, struct wmchan_msg *m) {
    if (from_shell(from)) wm_shell_row(m->a, &m->row, m->b);
}

static void req_shell_act(int from, struct wmchan_msg *m) {
    if (from_shell(from)) wm_shell_act(m->a);
}

static void req_shell_card(int from, struct wmchan_msg *m) {
    if (from_shell(from)) wm_cards_request(m->a, (uint32_t)m->b, m->c);
}

static void req_shell_toast(int from, struct wmchan_msg *m) {
    int i = from_shell(from) ? find_client_window(from, m->window) : -1;
    if (i >= 0) wm_toasts_request(i, (uint32_t)m->a, m->b, m->c, &m->toast);
}

static void req_shell_win(int from, struct wmchan_msg *m) {
    if (from_shell(from)) wm_winview_request(m->a, (uint32_t)m->b, m->c, &m->rect);
}

static void req_shell_notify(int from, struct wmchan_msg *m) {
    if (from_shell(from)) wm_notify_shell_request(m->a, (uint32_t)m->b);
}

static void req_shell_settings(int from, struct wmchan_msg *m) {
    m->text[sizeof m->text - 1] = '\0';
    if (from_shell(from)) wm_shell_settings(m->a, m->text, m->b);
}

static void req_pong(int from, struct wmchan_msg *m) {
    on_window_pong(from, m->window, (uint32_t)m->a);
}

static void req_sync_done(int from, struct wmchan_msg *m) {
    wm_debug_sync_answer(from, (uint32_t)m->a);
}

_Static_assert(WIN_EDGE_LEFT == WM_EDGE_LEFT && WIN_EDGE_RIGHT == WM_EDGE_RIGHT &&
               WIN_EDGE_TOP == WM_EDGE_TOP && WIN_EDGE_BOTTOM == WM_EDGE_BOTTOM,
               "WIN_REQ_MOVE_START's edges are toywm's own");

// A client that draws its own frame asks toywm to run a move or resize
// (xdg_toplevel.move). ONLY while a button is down on that same window:
// a request with no press behind it would let a client drag itself
// around under a still pointer.
static void req_move_start(int from, struct wmchan_msg *m) {
    int idx = find_client_window(from, m->window);
    // Its own control menu's Move or Size: the keyboard's, for the focused window (wm_kbdmove.h).
    if (idx >= 0 && (m->a & (WIN_KBD_MOVE | WIN_KBD_SIZE))) {
        if (idx == wm_focus_index() && !windows[idx]->popup) wm_kbdmove_start(idx, (m->a & WIN_KBD_SIZE) != 0);
        return;
    }
    if (idx < 0) return;
    if (!windows[idx]->no_decor || windows[idx]->popup || !(wm_ptr_buttons & 0x1) ||
        !wm_ref_is(content_pressed, windows[idx])) {
        // TOO LATE, the button already up: a desklet's host has hidden its
        // buttons for the drag and waits to hear where it ended.
        if (windows[idx]->desklet) wm_desklet_moved(idx);
        return;
    }
    // The drag is toywm's now: the client hears its press END here (0:
    // nothing still held, every button of it), as a Wayland client hears
    // wl_pointer.leave, or it stays pressed.
    wm_client_send_mouse(windows[idx], WIN_EV_MOUSE_UP, wm_ptr_x, wm_ptr_y, 0);
    content_pressed = WM_REF_NONE;
    unsigned edges = (unsigned)m->a & (WIN_EDGE_LEFT | WIN_EDGE_RIGHT | WIN_EDGE_TOP | WIN_EDGE_BOTTOM);
    // FROM THE PRESS (wm_internal.h): the next motion catches the window up.
    if (!edges) wm_begin_move(idx, content_press_x, content_press_y);
    else if (windows[idx]->resizable && windows[idx]->state != WIN_MAXIMIZED)
        wm_begin_resize(idx, (int)edges, wm_ptr_x, wm_ptr_y);
}

static void req_close_pid(int from, struct wmchan_msg *m) {
    // NOT about the sender's own window: it names another
    // process. Unprivileged, as it was through the kernel, and
    // strictly weaker than SYS_KILL -- every window it reaches
    // is ASKED, and may refuse. Answered, if `b` says so, with how
    // many it asked: 0 is an app whose window is not on this desktop yet.
    int asked = wm_end_task(m->a);
    if (!m->b) return;
    struct wmchan_msg r;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_CLOSE_PID;
    r.a = asked;
    uchan_server_reply(&g_chan, from, &r, sizeof r);
}

// one-way: nothing is sent back
static void req_activate_own(int from, struct wmchan_msg *m) {
    activate_own(from, m->window);
}

static void req_activate(int from, struct wmchan_msg *m) {
    // **THE ONE MESSAGE HERE THAT ANSWERS.** A single-instance
    // app asks this before it opens anything; the reply decides
    // whether it draws or exits, so it is always sent, including
    // the "nobody there" case -- a client left waiting spends
    // its whole timeout and then opens a duplicate.
    struct wmchan_msg r;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_ACTIVATE;
    r.a = activate_twin_of(from, m->text);
    uchan_server_reply(&g_chan, from, &r, sizeof r);
}

// Always answered: the asker is about to exit and waits for it.
static void req_activation_token(int from, struct wmchan_msg *m) {
    struct wmchan_msg r;
    (void)m;
    k_memset(&r, 0, sizeof r);
    r.type = WIN_REQ_ACTIVATION_TOKEN;
    r.a = wm_activation_grant(from, r.text);
    uchan_server_reply(&g_chan, from, &r, sizeof r);
}

static void req_activation_redeem(int from, struct wmchan_msg *m) { wm_activation_redeem(from, m->text); }

// One row per request, indexed by type; a hole is a type this build
// does not know.
static void (*const wm_req_table[])(int, struct wmchan_msg *) = {
    [WIN_REQ_TITLE] = req_title,
    [WIN_REQ_NOTICE] = req_notice,
    [WIN_REQ_NOTIFY] = req_notify,
    [WIN_REQ_NOTIFY_CLOSE] = req_notify_close,
    [WIN_REQ_LAUNCH] = req_launch,
    [WIN_REQ_LEAVE] = req_leave,
    [WIN_REQ_TABS] = req_tabs,
    [WIN_REQ_TAB] = req_tab,
    [WIN_REQ_HINTS] = req_hints,
    [WIN_REQ_MOVE_START] = req_move_start,
    [WIN_REQ_FULLSCREEN] = req_fullscreen,
    [WIN_REQ_SCREEN_MODE] = req_screen_mode,
    [WIN_REQ_WINDOW_STATE] = req_window_state,
    [WIN_REQ_SET_POINTER] = req_set_pointer,
    [WIN_REQ_POINTER_LOCK] = req_pointer_lock,
    [WIN_REQ_CURSOR] = req_cursor,
    [WIN_REQ_CURSOR_IMAGE] = req_cursor_image,
    [WIN_REQ_DRAG_START] = req_drag_start,
    [WIN_REQ_DRAG_END] = req_drag_end,
    [WIN_REQ_DRAG_FEEDBACK] = req_drag_feedback,
    [WIN_REQ_SCREENSHOT] = req_screenshot,
    [WIN_REQ_CLIPBOARD] = req_clipboard,
    [WIN_REQ_CREATE] = req_create,
    [WIN_REQ_PRESENT] = req_present,
    [WIN_REQ_POPUP] = req_popup,
    [WIN_REQ_WORK_AREA] = req_work_area,
    [WIN_REQ_DIALOG] = req_dialog,
    [WIN_REQ_DIALOG_PLACE] = req_dialog_place,
    [WIN_REQ_DESTROY] = req_destroy,
    [WIN_REQ_WIDGET_RESET] = req_widget_reset,
    [WIN_REQ_WIDGET] = req_widget,
    [WIN_REQ_WIDGET_COMMIT] = req_widget_commit,
    [WIN_REQ_TIMER] = req_timer,
    [WIN_REQ_INHIBIT_SHORTCUTS] = req_inhibit_shortcuts,
    [WIN_REQ_CARET_RECT] = req_caret_rect,
    [WIN_REQ_TASKBAR_PROGRESS] = req_taskbar_progress,
    [WIN_REQ_TASKBAR_BADGE] = req_taskbar_badge,
    [WIN_REQ_ATTENTION] = req_attention,
    [WIN_REQ_DESKLET] = req_desklet,
    [WIN_REQ_DESKLET_EDIT] = req_desklet_edit,
    [WIN_REQ_DESKLET_IDLE] = req_desklet_idle,
    [WIN_REQ_SHELL_START] = req_shell_start,
    [WIN_REQ_SHELL_ROW] = req_shell_row,
    [WIN_REQ_SHELL_ACT] = req_shell_act,
    [WIN_REQ_SHELL_SETTINGS] = req_shell_settings,
    [WIN_REQ_SHELL_CARD] = req_shell_card,
    [WIN_REQ_SHELL_NOTIFY] = req_shell_notify,
    [WIN_REQ_SHELL_TOAST] = req_shell_toast,
    [WIN_REQ_SHELL_WIN] = req_shell_win,
    [WIN_REQ_PONG] = req_pong,
    [WIN_REQ_SYNC_DONE] = req_sync_done,
    [WIN_REQ_CLOSE_PID] = req_close_pid,
    [WIN_REQ_ACTIVATE_OWN] = req_activate_own,
    [WIN_REQ_ACTIVATE] = req_activate,
    [WIN_REQ_ACTIVATION_TOKEN] = req_activation_token,
    [WIN_REQ_ACTIVATION_REDEEM] = req_activation_redeem,
};

// Drains everything queued. Called AFTER the event queue is pumped --
// see base/uwmchan.h on why that order is load-bearing rather than
// tidy.
void wm_client_chan_pump(void) {
    if (!g_chan.beacon) return;

    // **THE SCAN IS HOW A DEAD CLIENT'S WINDOWS CLOSE.** A client's ring
    // is an shm object it created, and the kernel unlinks a dead
    // creator's objects -- so a name that no longer resolves IS the
    // death notification, arriving on the transport this process
    // already polls every frame. The kernel used to send an event,
    // which meant it had to know a window existed; it does not any more
    // (docs/design/winserver-ring3-design.md, stage 6b).
    //
    // A SMALL FIXED CAP, because this runs every frame: the scan keeps
    // a death that does not fit and reports it next frame.
    #define WM_CHAN_GONE_MAX 16
    int gone[WM_CHAN_GONE_MAX];
    int n = uchan_server_scan(&g_chan, gone, WM_CHAN_GONE_MAX);
    for (int i = 0; i < n; i++) {
        wm_bg_client_gone(gone[i]);
        wm_desklets_client_gone(gone[i]);
        wm_shell_client_gone(gone[i]);
        wm_screenshot_client_gone(gone[i]);   // its screen-sharing slot
        wm_cursor_img_client_gone(gone[i]);
        wm_dnd_end(gone[i]);                  // the files it carried go nowhere
        wm_launch_forget(gone[i]);            // a launch it was half way through sending
        crash_notice_client_gone(gone[i]);    // who it was, while its windows still say
        // An owner takes its dialogs and popups with it, so window_count may
        // fall by MORE than one a round: `w` is checked against it each time.
        for (int w = window_count - 1; w >= 0; w--)
            if (w < window_count && windows[w]->client_pid == gone[i])
                on_window_destroyed(gone[i], windows[w]->client_win);
    }
    wm_screenshot_clip_watch();   // a screen sharer hears of a new copy

    // BOUNDED, as wm_rawin_pump() is: clients refill their rings while
    // this drains them, and "until empty" can starve the frame. What is
    // left keeps the loop from parking (uchan_server_wait()).
    #define WM_CHAN_DRAIN_MAX 256
    int from;
    struct wmchan_msg m;
    for (int budget = WM_CHAN_DRAIN_MAX;
         budget > 0 && (from = uchan_server_recv(&g_chan, &m, sizeof m)) != 0; budget--) {
        m.text[sizeof m.text - 1] = '\0';
        // ONE CONNECTION PER CLIENT PROCESS: windows, buffers ("buf.<pid>")
        // and Force Quit name the client by pid, which is the id of a
        // process's FIRST ring only (base/uchan.h). A further ring is
        // refused, not served under an id that names no process.
        if (from >= UCHAN_CONN_EXTRA) {
            static int said;
            if (!said++)
                wm_logf("wm: a second compositor connection from pid %d -- ignored (one per process)\n",
                      uchan_server_peer_pid(&g_chan, from));
            continue;
        }
        // A message this build does not know is dropped rather than
        // guessed at -- a client speaking a later protocol is not an
        // error the compositor can fix.
        if (m.type < sizeof wm_req_table / sizeof wm_req_table[0] &&
            wm_req_table[m.type])
            wm_req_table[m.type](from, &m);
    }
}

// --- a client's pixels, opened by NAME --------------------------------
//
// The kernel does not map a window into this process any more: the
// buffer is an shm object its client created and granted to us, and
// this opens it like any other. Nothing can be revoked underneath a
// mapping made here, which is what retired the poison page -- the
// object stays alive until this process munmaps it, however dead its
// window is.

// Drops one buffer's mapping. **THE MAPPING IS WHAT KEEPS A DEAD
// WINDOW'S FRAMES ALIVE**, so skipping it leaks them for as long as
// this process runs -- visible as a stranded row in `lsshm`.
static void unmap_buf(struct window *win, int b) {
    if (!win->client_mapped[b]) return;
    // PAGE-ROUNDED, because SYS_MUNMAP refuses anything else and a
    // window is w * h * 4 -- which is almost never a whole number of
    // pages. The same trap cost the client side a leaked buffer per
    // resize; `client_bytes` is the rounded length that was mapped.
    sys_munmap(win->client_px[b], win->client_bytes[b]);
    win->client_px[b] = 0;
    win->client_bytes[b] = 0;
    win->client_mapped[b] = 0;
}

static void unmap_client_window(struct window *win) {
    for (int b = 0; b < WIN_CLIENT_BUFS; b++) unmap_buf(win, b);
    win->client_buf = 0;
}

// Makes sure buffer `b` of this window is mapped at generation `gen`,
// big enough for `w` x `h`. A different generation means the client
// replaced the object behind the name, so the old mapping is dropped
// and the name re-opened.
//
// **THE SIZE IS CHECKED BY MAPPING IT.** The kernel takes a client's
// word for how big its buffer is -- it does not hold the object -- so a
// claim larger than the object would walk this process off the end of
// it. Asking mmap for exactly the claimed extent puts the check in the
// one place that knows both numbers: SYS_MMAP refuses a length past an
// shm object's own pages (-EINVAL), so a lying client costs its own
// window a frame and nothing else.
//
// **THE OLD MAPPING GOES ONLY ONCE THE NEW ONE IS IN.** `b` can be the
// slot on screen, and client_buf points into it: unmapped first, a
// failed replacement left the renderer blitting from a hole.
static int map_buf(struct window *win, int b, uint32_t gen, int w, int h) {
    if (w <= 0 || h <= 0) return 0;
    uint64_t bytes = ((uint64_t)w * (uint64_t)h * 4 + 4095) & ~4095ULL;
    if (win->client_mapped[b] && win->client_gen[b] == gen
        && win->client_bytes[b] >= bytes) return 1;

    char nm[WIN_BUF_NAME_MAX];
    k_snprintf(nm, sizeof nm, WIN_BUF_NAME_FMT,
               win->client_pid, (int)win->client_win, b);
    int fd = sys_shm_open(nm, 0, 0);
    if (fd < 0) return 0;
    // READ-ONLY, as the kernel's mapping was: a compositor composites
    // OUT of a client buffer and never writes one, so a write here is a
    // bug worth faulting on rather than a client's pixels quietly
    // changing under it.
    void *p = sys_mmap(0, bytes, SYS_PROT_READ, SYS_MAP_SHARED, fd, 0);
    sys_close(fd);
    if (p == (void *)-1) {
        // SAY WHICH FAILURE. "does not fit its object" is only true of
        // the oversize case (-EINVAL); the other one is the mapping
        // TABLE being full (-ENOMEM), where the object is exactly the
        // right size and nothing about this window is wrong. Reporting
        // the first for the second sent a session looking at buffer
        // sizes while the compositor was out of regions.
        wm_logf("wm: pid %d window %u buffer %d: cannot map %dx%d (%s)\n",
                win->client_pid, win->client_win, b, w, h,
                "no free mapping slot, or the object is the wrong size");
        return 0;
    }

    unmap_buf(win, b);
    win->client_px[b] = (uint32_t *)p;
    win->client_bytes[b] = bytes;
    win->client_gen[b] = gen;
    win->client_mapped[b] = 1;
    if (b == win->client_front && win->client_buf) win->client_buf = win->client_px[b];
    return 1;
}

// One event in, one callback out. Returns 1 if the event was a client
// request this handled, so the caller can tell it apart from raw input.
// The `gui` command channel, POLLED once per frame rather than driven
// by an event -- and the reason is worth keeping.
//
// It WAS an event (WIN_EV_CLIENT_DEBUG), and that worked perfectly right
// up until the first client window existed. A client presents every
// frame, each present is an event, and the compositor's queue is 32 deep
// and drops the OLDEST when it overflows -- so a busy client silently
// flooded the debug event out of the queue and the console timed out
// forever, while the desktop carried on drawing perfectly.
//
// That is not something to tune away with a bigger queue. The diagnostic
// channel is how all 22 GUI test tools reach the WM, so it must not
// share a lossy queue with ordinary traffic whose rate a CLIENT
// controls. Polling costs one request per frame and cannot be starved.
//
// DIAG_TAKE answers 0 when nothing is pending, which is the common case
// and the whole cost.
//
// **THE COMPOSITOR IS A REGISTERED PROVIDER NAMED `gui`**, not a
// hardwired endpoint -- see abi/diag_abi.h. The claim is made here on
// the first poll rather than at startup, so it survives the kernel
// forgetting it (a provider is dropped when its pid dies, and a
// restarted desktop is a new pid).
static int answer_debug(const struct diag_msg *ask, char *out, int cap) {
    wm_debug_unprivileged = (ask->flags & DIAG_F_UNPRIVILEGED) != 0;
    wm_debug_foreign = ask->uid != 0 && ask->uid != (uint32_t)geteuid();
    int n = wm_client_debug_command(ask->text, out, cap);
    wm_debug_unprivileged = 0;
    wm_debug_foreign = 0;
    return n;
}

void wm_client_poll_debug(void) { udiag_serve("gui", answer_debug); }

int wm_client_handle_event(const struct win_event *ev) {
    if (!ev) return 0;

    switch (ev->type) {
    // **NO WIN_EV_CLIENT_* ARM SURVIVES.** Every request a client makes
    // of this process arrives on its own channel ring now, carrying its
    // payload (base/uwmchan.h) -- create, present, destroy, title, hints,
    // cursor, timer, pong, close-pid and activate alike. What the
    // kernel's queue still carries is what the KERNEL owns: raw input,
    // the font moving, the screen changing mode, and a `gui` command.
    case WIN_EV_FONT:
        // The metrics moved under us. Everything this compositor draws
        // is derived from ugfx_char_w()/ugfx_char_h() FRESH each frame
        // (chrome, the taskbar, the icon grid, menu rows), so re-mapping
        // the font and forcing one full repaint is the whole job -- no
        // cached geometry to invalidate, which is a property worth not
        // losing. wm_render_reset() is what makes the next frame
        // unconditional rather than damage-limited.
        ugfx_font_init();
        wm_render_reset();
        wm_fonts_prepare();
        wm_logf("wm: font changed -- %dx%d cell\n", ugfx_char_w(), ugfx_char_h());
        // And every client's, which the kernel told only this process.
        broadcast_state(WIN_EV_FONT, 0, 0, WM_PEND_FONT);
        break;
    case WIN_EV_VT:
        wm_vt_shown(ev->a);
        break;
    case WIN_EV_SCREEN:
        wm_screen_changed();
        broadcast_state(WIN_EV_SCREEN, screen_w, screen_h, WM_PEND_SCREEN);
        break;
    // Pushed configuration: move a topic's counter and let its poller
    // re-read on the next frame (wm_watch.h).
    case WIN_EV_FSWATCH:
        wm_watch_fired(ev->a);
        break;
    case WIN_EV_SETTING:
        wm_watch_setting();
        // Forwarded, because the kernel tells only this process: an app
        // showing a date re-reads the zone and the region (ui/uapp.c).
        broadcast_state(WIN_EV_SETTING, 0, 0, WM_PEND_SETTING);
        break;
    default:
        return 0; // not ours -- raw input, see wm_rawin.c
    }
    return 1;
}

int wm_claim_compositor(void) {
    struct win_request_msg req;
    for (unsigned i = 0; i < sizeof req; i++) ((uint8_t *)&req)[i] = 0;
    req.type = WIN_REQ_SET_COMPOSITOR;
    req.a = 1; // claim
    return sys_win_request(&req) == 1;
}

void wm_compositor_handover(int on) {
    struct win_request_msg req;
    for (unsigned i = 0; i < sizeof req; i++) ((uint8_t *)&req)[i] = 0;
    req.type = WIN_REQ_SET_COMPOSITOR;
    req.a = on ? WIN_ROLE_HANDOVER : WIN_ROLE_STAY;
    sys_win_request(&req);
}

void wm_client_init(void) {
    // WM_SERVER_OPS is not registered any more -- see wm_claim_compositor()
    // above. The callbacks it named become events the WM receives; the
    // table itself is what stage 4c's remaining work replaces.
}

void wm_client_shutdown(void) {
    wm_keep_leaving(wm_exit_code == INITCTL_EXIT_RESTART);
    // Released on the way out so a client request made after the desktop
    // has exited is refused, rather than dispatched into a window list
    // nobody is drawing. Dropping the role also revokes the framebuffer
    // grant -- the kernel does that wherever the role is cleared, which
    // is one place, so a clean exit, a kill and a fault are the same
    // path (see kernel/proc/win_surface.c).
    struct win_request_msg req;
    for (unsigned i = 0; i < sizeof req; i++) ((uint8_t *)&req)[i] = 0;
    req.type = WIN_REQ_SET_COMPOSITOR;
    req.a = 0; // release
    sys_win_request(&req);
}

int wm_client_is_client_window(const struct window *win) {
    return win && win->client_pid != 0 && win->client_buf != 0;
}

void wm_client_draw(const struct window *win) {
    if (!wm_client_is_client_window(win)) return;
    int was = wm_stage(WMS_CLIENT);
    int x0 = window_content_x(win), y0 = window_content_y(win);
    ugfx_blit(wm_surface(), x0, y0, win->client_w, win->client_h, win->client_buf, win->client_w);
    wm_stage(was);
    struct ugfx_clip cl;                 // what the blit copied, for gui compositor
    ugfx_clip_save(wm_surface(), &cl);
    int x1 = x0 + win->client_w, y1 = y0 + win->client_h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > wm_surface()->w) x1 = wm_surface()->w;
    if (y1 > wm_surface()->h) y1 = wm_surface()->h;
    if (cl.active) {
        if (x0 < cl.x0) x0 = cl.x0;
        if (y0 < cl.y0) y0 = cl.y0;
        if (x1 > cl.x1) x1 = cl.x1;
        if (y1 > cl.y1) y1 = cl.y1;
    }
    if (x1 > x0 && y1 > y0) wm_note_client_px((unsigned long long)(x1 - x0) * (unsigned)(y1 - y0));
}

// --- input routing ----------------------------------------------------
//
// The WM decides WHO an event belongs to (focus, hit-testing, z-order)
// and the protocol decides WHAT it says. These two functions are the
// whole of the first half for clients: everything else about routing --
// which window is frontmost, whether the click landed on chrome -- is
// wm_input.c's existing logic, unchanged.

void wm_client_send_key(struct window *win, int key, unsigned mods) {
    if (!wm_client_is_client_window(win)) return;
    struct win_event ev = {0};
    ev.type = WIN_EV_KEY;
    ev.window = win->client_win;
    ev.a = key;
    ev.mods = mods;
    send_input(win, &ev);
}

void wm_client_send_paste(struct window *win) {
    if (!wm_client_is_client_window(win)) return;
    struct win_event ev = {0};
    ev.type = WIN_EV_PASTE;
    ev.window = win->client_win;
    send_input(win, &ev);
}

void wm_client_send_asked(struct window *win, int pid) {
    struct win_event ev = {0};
    ev.type = WIN_EV_ASKED;
    ev.window = win->client_win;
    ev.a = pid;
    send_input(win, &ev);                        // queued for a busy one: the asker is gone, nobody asks again
}

// The other edge. A separate function rather than a `down` flag on the
// one above, because the two have different ROUTING rules a few lines up
// in wm.c -- a press can be claimed by the WM as a shortcut and a
// release never is -- and a flag would invite a caller to pass the wrong
// one at a site that had not thought about which.
void wm_client_send_key_up(struct window *win, int key, unsigned mods) {
    if (!wm_client_is_client_window(win)) return;
    struct win_event ev = {0};
    ev.type = WIN_EV_KEY_UP;
    ev.window = win->client_win;
    ev.a = key;
    ev.mods = mods;
    send_input(win, &ev);
}

// A key BY POSITION (abi/win_proto.h's WIN_EV_KEY_PHYS), to the focused
// window if it asked for them. **A PRESS WHILE AN OVERLAY IS OPEN IS NOT
// ITS**: the Start menu is being typed into, and a game behind it must
// not walk. A release always goes, or a key held as the menu opened
// would stay down in the game.
void wm_client_route_phys_key(int keycode, int down, unsigned mods) {
    int f = wm_focus_index();
    if (f < 0 || !wm_client_is_client_window(windows[f]) || !windows[f]->phys_keys) return;
    if (down && wm_overlay_any_open()) return;
    if (wm_keys_private()) return;   // not even a release: a password is being typed
    struct win_event ev = {0};
    ev.type = WIN_EV_KEY_PHYS;
    ev.window = windows[f]->client_win;
    ev.a = keycode;
    ev.b = down;
    ev.mods = mods;
    send_input(windows[f], &ev);
}

void wm_client_send_input(struct window *win, const struct win_event *ev) {
    if (wm_client_is_client_window(win)) send_input(win, ev);
}

void wm_client_send_mouse(struct window *win, int type, int x, int y, unsigned buttons) {
    if (!wm_client_is_client_window(win)) return;

    // A move to where the cursor already is carries no information.
    // Dropping it matters more than it sounds: wm_update_content_hover()
    // runs every frame, so without this a motionless cursor wakes the
    // client at frame rate forever -- and under the scheduler's
    // rotation a client woken every frame takes half the CPU to decide
    // nothing changed. Presses and releases are never suppressed; only
    // redundant motion is.
    if (type == WIN_EV_MOUSE_MOVE) {
        if (x == win->client_last_mx && y == win->client_last_my) return;
        win->client_last_mx = x;
        win->client_last_my = y;
    }
    struct win_event ev = {0};
    ev.type = (uint32_t)type;
    ev.window = win->client_win;
    // Window-relative, not screen coordinates: a client knows nothing
    // about where the WM put it, and telling it would make every client
    // re-derive the same subtraction.
    ev.a = x - window_content_x(win);
    ev.b = y - window_content_y(win);
    // The buttons in the low byte, the LIVE keyboard modifiers in the
    // next one -- see WIN_MOUSE_MODS_SHIFT. Read here rather than passed
    // in because every caller would otherwise read the same global.
    ev.mods = WIN_MOUSE_BUTTONS(buttons) |
              ((unsigned)wm_rawin_pointer_mods() << WIN_MOUSE_MODS_SHIFT);
    send_input(win, &ev);
}

// Propose a new CONTENT size. Deliberately a proposal: the WM does not
// resize a client's window, because the buffer belongs to the client
// and only it can decide when that changes. If the client agrees it
// answers with WIN_REQ_RESIZE and on_window_resized() above adopts the
// result; if it ignores this, nothing happens and the window stays as
// it was. Same politeness as the close button.
void wm_client_send_scanout(struct window *win, int on, uint32_t pitch, int count, int back) {
    if (!wm_client_is_client_window(win)) return;
    struct win_event ev = {0};
    ev.type = WIN_EV_SCANOUT;
    ev.window = win->client_win;
    ev.a = on ? 1 : 0;
    ev.b = (int32_t)pitch;
    ev.mods = (uint32_t)(count & 0xFF) | ((uint32_t)back << 8);
    if (!win_events_push(win->client_pid, &ev)) note_dropped(win);
}

void wm_client_send_resize(struct window *win, int w, int h) {
    if (!wm_client_is_client_window(win)) return;

    int min_w = win->min_w > 0 ? win->min_w : 1;
    int min_h = win->min_h > 0 ? win->min_h : 1;
    if (w < min_w) w = min_w;
    if (h < min_h) h = min_h;

    struct win_event ev = {0};
    ev.type = WIN_EV_RESIZE;
    ev.window = win->client_win;
    ev.a = w;
    ev.b = h;
    ev.mods = resize_state(win);
    win->ev_resize_w = w;
    win->ev_resize_h = h;
    send_state(win, &ev, WM_PEND_RESIZE);
}

// Keyboard focus arrived or left: a client sees nothing but its own
// event queue, so it is told.
void wm_client_send_focus(struct window *win, int focused) {
    if (!wm_client_is_client_window(win)) return;
    struct win_event ev = {0};
    ev.type = WIN_EV_FOCUS;
    ev.window = win->client_win;
    ev.a = focused ? 1 : 0;
    send_state(win, &ev, WM_PEND_FOCUS);
}

void wm_client_update_suspended(void) {
    for (int i = 0; i < window_count; i++) {
        struct window *win = windows[i];
        if (!win->open || win->popup || !wm_client_is_client_window(win)) continue;
        int s = wm_vt_hidden || win->state == WIN_MINIMIZED || (win->desklet && wm_desklet_covered(i));
        if (s == win->ev_suspended) continue;
        win->ev_suspended = s;   // owed until sent: the flush sends the latest
        struct win_event ev = {0};
        ev.type = WIN_EV_SUSPENDED;
        ev.window = win->client_win;
        ev.a = s;
        send_state(win, &ev, WM_PEND_SUSPEND);
        wm_logf("wm: pid %d window %u %s\n", win->client_pid, (unsigned)win->client_win,
                s ? "suspended" : "resumed");
    }
}

// Wheel notches, to the window wm_wheel_target() chose.
void wm_client_send_wheel(struct window *win, int notches) {
    if (!wm_client_is_client_window(win)) return;
    struct win_event ev = {0};
    ev.type = WIN_EV_WHEEL;
    ev.window = win->client_win;
    ev.a = notches;
    ev.mods = wm_rawin_mods_now();
    send_input(win, &ev);
}

void wm_client_send_close(struct window *win) {
    if (!wm_client_is_client_window(win)) return;
    struct win_event ev = {0};
    ev.type = WIN_EV_CLOSE;
    ev.window = win->client_win;
    send_state(win, &ev, WM_PEND_CLOSE);

    // Ask whether it is even listening, at the same moment. A close that
    // goes unanswered means one of two very different things -- the app
    // declined, or the app is wedged -- and only the ping can tell them
    // apart. Getting that wrong in either direction is bad: offering to
    // force-quit an app that deliberately refused is obnoxious, and
    // refusing to offer it for one that is hung is the whole problem.
    win->close_asked_tick = sys_ticks();
    wm_client_ping(win);
}

// ---------------------------------------------------------------------
// Is it still there?
// ---------------------------------------------------------------------
//
// An unresponsive client is invisible from out here. It holds its
// window, its buffer stays mapped, and it sends nothing -- which is
// also an exact description of a client that is idle and perfectly
// healthy. Nothing the WM can observe separates them.
//
// So it asks. WIN_EV_PING carries a serial, the client's event loop
// echoes it back in WIN_REQ_PONG (uapp does this, so no application
// contains ping code), and a client that does not answer within
int wm_ping_timeout_ticks = WM_PING_TIMEOUT_DEFAULT;
int wm_ping_interval_ticks = WM_PING_INTERVAL_DEFAULT;

// wm_ping_timeout_ticks is not answering its queue at all. That is
// xdg_shell's ping and ICCCM's _NET_WM_PING, for the same reason.
//
// The serial is not decoration: without it a late pong from a previous
// ping would clear the current one, so an app answering every check one
// round behind -- exactly what a badly overloaded app does -- would
// always look healthy.

static uint32_t g_next_serial = 1;

int wm_client_send_sync(const struct window *win, uint32_t serial) {
    if (!wm_client_is_client_window(win)) return 0;
    struct win_event ev = {0};
    ev.type = WIN_EV_SYNC;
    ev.window = win->client_win;
    ev.a = (int)serial;
    return win_events_push(win->client_pid, &ev);
}

void wm_client_ping(struct window *win) {
    if (!wm_client_is_client_window(win)) return;
    if (win->ping_serial) return; // one outstanding at a time

    if (++g_next_serial == 0) g_next_serial = 1; // 0 means "none"

    struct win_event ev = {0};
    ev.type = WIN_EV_PING;
    ev.window = win->client_win;
    ev.a = (int)g_next_serial;
    // A ping the inbox could not take was never asked, so no serial is
    // left outstanding and the liveness check asks again. How long it
    // has been refused is kept: a client that never drains its inbox is
    // as hung as one that never answers (wm_client_check_liveness()).
    if (!win_events_push(win->client_pid, &ev)) {
        if (!win->ping_blocked_tick) win->ping_blocked_tick = sys_ticks();
        return;
    }
    win->ping_blocked_tick = 0;
    win->ping_serial = g_next_serial;
    win->ping_sent_tick = sys_ticks();
    win->ping_sent_ns = sys_monotonic_ns();
    win->ping_sent_tsc = __builtin_ia32_rdtsc();
}

static unsigned long long g_ping_last_us, g_ping_max_us, g_ping_sum_us;
static unsigned long long g_ping_last_cyc, g_ping_max_cyc, g_ping_sum_cyc;
static unsigned g_ping_n;
// The same round trip as a distribution, and resettable -- the running
// average above is lifetime-of-boot, so it cannot answer "before and
// after the load started" within one session.
static struct wmwd_dist g_ping_dist;

void wm_client_ping_stats(unsigned long long *last_us, unsigned long long *max_us,
                          unsigned long long *avg_us, unsigned *n) {
    *last_us = g_ping_last_us;
    *max_us = g_ping_max_us;
    *avg_us = g_ping_n ? g_ping_sum_us / g_ping_n : 0;
    *n = g_ping_n;
}

const struct wmwd_dist *wm_client_ping_dist(void) { return &g_ping_dist; }

void wm_client_ping_reset(void) {
    struct wmwd_dist zero = {0};
    g_ping_dist = zero;
    g_ping_last_us = g_ping_max_us = g_ping_sum_us = 0;
    g_ping_last_cyc = g_ping_max_cyc = g_ping_sum_cyc = 0;
    g_ping_n = 0;
}

void wm_client_ping_cycles(unsigned long long *last, unsigned long long *max,
                           unsigned long long *avg) {
    *last = g_ping_last_cyc;
    *max = g_ping_max_cyc;
    *avg = g_ping_n ? g_ping_sum_cyc / g_ping_n : 0;
}

static void on_window_pong(int pid, uint32_t id, uint32_t serial) {
    int idx = find_client_window(pid, id);
    if (idx < 0) return;
    struct window *w = windows[idx];
    if (serial != w->ping_serial) return; // stale -- see above
    w->ping_serial = 0;
    unsigned long long rtt = (sys_monotonic_ns() - w->ping_sent_ns) / 1000;
    unsigned long long cyc = __builtin_ia32_rdtsc() - w->ping_sent_tsc;
    g_ping_last_us = rtt;
    if (rtt > g_ping_max_us) g_ping_max_us = rtt;
    g_ping_sum_us += rtt;
    g_ping_last_cyc = cyc;
    if (cyc > g_ping_max_cyc) g_ping_max_cyc = cyc;
    g_ping_sum_cyc += cyc;
    g_ping_n++;
    wmwd_dist_add(&g_ping_dist, rtt);
    if (w->not_responding) {
        w->not_responding = 0;
        // The title bar said "(Not Responding)": DAMAGE it, do not just
        // ask for a frame. A frame that also carries other damage is
        // limited to that damage, and the title text then changed
        // outside it -- damage_sweep.py caught it under a ghost.
        wm_damage_titlebar(w);
        WM_REDRAW();
    }
}

// Called once per frame from wm_run(). Returns the index of a window
// that has just been found unresponsive WHILE BEING ASKED TO CLOSE, or
// -1 -- which is the only case that warrants interrupting the user.
int wm_client_check_liveness(void) {
    uint64_t now = sys_ticks();
    int report = -1;

    for (int i = 0; i < window_count; i++) {
        struct window *w = windows[i];
        if (!wm_client_is_client_window(w)) continue;
        if (!w->ping_serial) {
            // ASK, on a cadence. ping_sent_tick doubles as "when the
            // last one went out" -- it outlives the serial the pong
            // clears -- so the interval is measured from the last ASK,
            // not the last answer.
            if (now - w->ping_sent_tick >= (uint64_t)wm_ping_interval_ticks)
                wm_client_ping(w);
            // AN INBOX FULL FOR A WHOLE TIMEOUT is a client not reading
            // it: hung, though no ping could be outstanding to time out.
            if (!w->ping_blocked_tick ||
                now - w->ping_blocked_tick < (uint64_t)wm_ping_timeout_ticks) continue;
        } else if (now - w->ping_sent_tick < (uint64_t)wm_ping_timeout_ticks) {
            continue;
        }

        if (!w->not_responding) {
            w->not_responding = 1;
            wm_damage_titlebar(w); // the title text changes
            WM_REDRAW();
            wm_logf("wm: client pid %d is not responding\r\n", w->client_pid);
        }
        // Only a window the user has actually asked to close earns a
        // dialog, and only once per ask. An app that hangs while nobody
        // is trying to do anything with it gets the title-bar mark and
        // nothing more -- a modal appearing on its own, over whatever
        // the user was doing, for a window they never touched, would be
        // worse than the hang.
        if (w->close_asked_tick &&
            w->close_asked_tick != w->force_quit_offered_tick) {
            w->force_quit_offered_tick = w->close_asked_tick;
            report = i;
        }
    }
    return report;
}

// --- the same buffer handling, for wm_background.c's surface ------------
//
// Its surface is not in windows[] (wm_background.h says why), so it is
// handed these rather than reaching the statics above.
int wm_client_map_buf(struct window *win, int b, uint32_t gen, int w, int h) {
    return map_buf(win, b, gen, w, h);
}
void wm_client_unmap(struct window *win) { unmap_client_window(win); }
void wm_client_release_buf(struct window *win, int b) { send_release(win, b); }
int wm_client_push_event(int pid, const struct win_event *ev) { return win_events_push(pid, ev); }
