// The `gui` reports on WINDOWS and what the compositor holds: the window
// list, a client's named controls, what is at a point, `gui sync`'s round
// trip and `gui state`. See wm_debug.c for the layout.
#include "wm_tabdrag.h"
#include "wm_debug_internal.h"
#include "wm_cards.h"
#include "wm_anim.h"
#include "wm_taskbar.h"
#include "wm_overlay.h"
#include "crash_notice.h"
#include "wm_shell.h"
#include "wm_shellbar.h"
#include "wm_shelldesk.h"
#include "wm_snap.h"
#include "context_menu.h"
#include "confirm_dialog.h"
#include "leave_page.h"
#include "ui/uui_primitives.h"   // uui_hit() -- `gui sync`
#include "wm_rawin.h"

static const char *state_name(enum window_state s) {
    switch (s) {
        case WIN_MINIMIZED: return "minimized";
        case WIN_MAXIMIZED: return "maximized";
        default:            return "normal";
    }
}

// Start's surface between openings is no window to anyone but its shell:
// `gui shell` is where to ask after it. A pop-up's never is: it is the
// `notice` of `gui state`, as it was when the compositor drew it. Nor is the
// strip's: it is `gui shell`'s `bar`.
static int shell_hidden(const struct window *w) {
    return w->shell == WM_SHELL_TOAST || w->shell == WM_SHELL_BAR || w->shell == WM_SHELL_DESK || (w->shell && w->state == WIN_MINIMIZED);
}

// A WINDOW'S NUMBER HERE IS ITS PLACE IN `gui windows`, printed and taken:
// a tool indexes that list with it, and windows[] has an entry the list
// leaves out.
int wm_debug_nth(int i) {
    int n = 0;
    for (int k = 0; k < i && k < window_count; k++) n += !shell_hidden(windows[k]);
    return i < 0 ? i : n;
}

int wm_debug_from_nth(int n) {
    for (int i = 0; n >= 0 && i < window_count; i++)
        if (!shell_hidden(windows[i]) && n-- == 0) return i;
    return -1;
}

static int listed_count(void) { return wm_debug_nth(window_count); }

// windows[] is stored back-to-front: index 0 is the bottom of the
// z-order, window_count-1 the top (and therefore the focused one -- see
// wm.c's bring_to_front()). Reported explicitly rather than left for
// the reader to know.
void cmd_windows(struct dbg_out *o, int json) {
    int count = listed_count();
    if (json) {
        dbg_out_write(o, "{\"count\":");
        dbg_out_printf(o, "%d,\"focused\":%d,\"windows\":[", count,
                     wm_debug_nth(wm_focus_index()));
        // Enough for `],"listed":NNN,"truncated":true}` whatever happens
        // in the loop -- see dbg_out_reserve(). `count` above is the real
        // total, so a caller can always tell how much it is missing.
        dbg_out_reserve(o, 48);
        int listed = 0;
        for (int i = 0; i < window_count; i++) {
            if (o->overflow) break;
            if (shell_hidden(windows[i])) continue;
            int mark = dbg_out_mark(o);
            const struct window *w = windows[i];
            dbg_out_printf(o, "%s{\"z\":%d,\"title\":\"", listed ? "," : "", listed);
            dbg_out_jstr(o, w->title);
            dbg_out_printf(o, "\",\"app_id\":\"%s\",", w->app_id);
            dbg_out_printf(o, "\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,",
                         w->x, w->y, w->w, w->h);
            dbg_out_printf(o, "\"content\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d},",
                         window_content_x(w), window_content_y(w),
                         window_content_w(w), window_content_h(w));
            // client_pid: the owning process, which a test asserting
            // "this really is a ring-3 client" reads.
            dbg_out_printf(o, "\"client_pid\":%d,", w->client_pid);
            // A POPUP SURFACE and the slot it hangs off (abi/win_proto.h's
            // WIN_REQ_POPUP); -1 for an ordinary window. This is how a
            // test tells a menu that left its window from a window.
            dbg_out_printf(o, "\"popup\":%s,\"parent\":%d,",
                         w->popup ? "true" : "false",
                         w->popup ? (int)w->popup_parent : -1);
            // A DIALOG WINDOW and the slot it is owned by
            // (WIN_REQ_DIALOG), -1 for an ordinary window; `modal` says
            // whether that owner is taking input. A dialog is a toplevel
            // with chrome, so `popup` above cannot tell a test one from
            // an ordinary window.
            dbg_out_printf(o, "\"dialog\":%s,\"owner\":%d,\"modal\":%s,",
                         w->dialog ? "true" : "false",
                         w->dialog ? (int)w->dialog_owner : -1,
                         w->modal ? "true" : "false");
            // A PLACED dialog's offset from its owner's content (WIN_REQ_DIALOG_PLACE), null when not placed.
            if (w->placed) dbg_out_printf(o, "\"place\":{\"x\":%d,\"y\":%d},", w->place_dx, w->place_dy);
            else dbg_out_printf(o, "\"place\":null,");
            // The TITLE-BAR ICON'S OWN RECT, not a formula a tool can
            // re-derive: which square is drawn AND which square is
            // clickable is one answer (title_icon(), see
            // wm_internal.h), so a test reading it cannot drift from
            // what the compositor actually did. null when this window
            // shows no icon -- no app_id, no matching .desktop entry,
            // or no artwork on disk.
            {
                int ix, iy, isz;
                if (title_icon(i, &ix, &iy, &isz)) {
                    dbg_out_printf(o, "\"icon\":{\"name\":\"%s\",\"x\":%d,\"y\":%d,\"size\":%d},",
                                 wm_window_icon_name(i), ix, iy, isz);
                } else {
                    dbg_out_write(o, "\"icon\":null,");
                }
            }
            // The TABS' own rects (title_tabs(), what is drawn and hit),
            // for the same reason as the icon's: a test must not derive
            // geometry the compositor knows.
            {
                struct tab_rects t;
                title_tabs(w, &t);
                dbg_out_printf(o, "\"active_tab\":%d,\"tabs\":[", w->ntabs ? w->active_tab : -1);
                for (int k = 0; k < t.n; k++) {
                    dbg_out_printf(o, "%s{\"label\":\"", k ? "," : "");
                    dbg_out_jstr(o, w->tab[k]);
                    // One scrolled out of the bar has no rect: w 0.
                    // In a drag, where it is drawn (wm_tabdrag.h).
                    int in = title_tab_shown(&t, wm_tabdrag_slot_of(w, k)), x = in ? wm_tabdrag_x(w, &t, k) : 0;
                    dbg_out_printf(o, "\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"modified\":%s,"
                                 "\"close\":{\"x\":%d,\"y\":%d,\"size\":%d}}",
                                 x, t.y, in ? t.w : 0, t.h,
                                 w->tab_icon[k] & WIN_TAB_F_MODIFIED ? "true" : "false",
                                 in ? x + t.close_dx : 0, t.close_y, t.close_size);
                }
                if (t.n)
                    dbg_out_printf(o, "],\"new_tab\":{\"x\":%d,\"y\":%d,\"size\":%d},",
                                 t.new_x, t.new_y, t.new_size);
                else
                    dbg_out_write(o, "],\"new_tab\":null,");
            }
            // The FLAG, not the decorated title: wm_render.c appends
            // "(Not Responding)" at draw time, so the title here is the
            // client's own and a test looking for the suffix in it finds
            // nothing. Report the fact and let the test assert on that.
            dbg_out_printf(o, "\"not_responding\":%s,", w->not_responding ? "true" : "false");
            // Input waiting for room in its client's inbox (wm_client.c's
            // waiting line), and how much was ever dropped.
            dbg_out_printf(o, "\"backlog\":%d,\"dropped\":%u,", wm_client_ev_backlog(w->client_pid),
                           w->ev_dropped);
            // WHICH BUFFER OBJECT THIS PROCESS IS ACTUALLY READING.
            // `lswin` reports the same pair from the kernel's side, and
            // the generation is what a compositor that failed to re-open
            // a replaced buffer would disagree about -- see
            // docs/commands/lswin.md on reading the two together.
            // Always on Top, and where the window really is in the stack
            // -- the array index above is ACTIVATION order (wm_stacking()).
            const int *zpos;
            wm_stacking(&zpos);
            dbg_out_printf(o, "\"above\":%s,\"desklet\":%s,\"stack\":%d,", w->above ? "true" : "false",
                           w->desklet ? "true" : "false", zpos[i]);
            dbg_out_printf(o, "\"buf\":{\"front\":%d,\"gen\":%u},",
                         w->client_front, w->client_gen[w->client_front]);
            dbg_out_printf(o, "\"first_frame\":{\"w\":%d,\"h\":%d},", w->first_w, w->first_h);
            {
                char sn[24];
                wm_snap_name(w->snap, sn, sizeof sn);
                dbg_out_printf(o, "\"snap\":\"%s\",\"saved\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d},",
                               sn, w->saved_x, w->saved_y, w->saved_w, w->saved_h);
            }
            dbg_out_printf(o, "\"state\":\"%s\",\"focused\":%s,\"resizable\":%s}",
                         w->fullscreen ? "fullscreen" : state_name(w->state),
                         (i == wm_focus_index()) ? "true" : "false",
                         w->resizable ? "true" : "false");
            // ALL OR NOTHING: a half-written element in front of the
            // closing bracket is as unparseable as no bracket at all.
            if (o->overflow) { dbg_out_rollback(o, mark); break; }
            listed++;
        }
        int cut = o->overflow;
        o->overflow = 0;          // the ending is not a failure to write
        dbg_out_reserve(o, 0);
        dbg_out_printf(o, "],\"listed\":%d,\"truncated\":%s}\r\n",
                     listed, cut ? "true" : "false");
        return;
    }

    dbg_out_printf(o, "%d window(s), activation order, the focused one last; "
                 "\"on top\" ones are stacked above the rest\r\n", count);
    if (count == 0) return;
    dbg_out_write(o, "  z  title           x    y    w    h  | content x/y/w/h    state\r\n");
    for (int i = 0; i < window_count; i++) {
        const struct window *w = windows[i];
        if (shell_hidden(w)) continue;
        dbg_out_write(o, "  ");
        col_int(o, wm_debug_nth(i), 3);
        col_str(o, w->title, 16);
        col_int(o, w->x, 5); col_int(o, w->y, 5); col_int(o, w->w, 5); col_int(o, w->h, 5);
        dbg_out_write(o, "| ");
        col_int(o, window_content_x(w), 5); col_int(o, window_content_y(w), 5);
        col_int(o, window_content_w(w), 5); col_int(o, window_content_h(w), 5);
        dbg_out_write(o, " ");
        dbg_out_write(o, w->fullscreen ? "fullscreen" : state_name(w->state));
        if (w->popup) dbg_out_write(o, " popup");
        if (w->dialog) dbg_out_write(o, w->modal ? " dialog modal" : " dialog");
        if (w->above) dbg_out_write(o, " on top");
        dbg_out_write(o, (i == wm_focus_index()) ? " (focused)\r\n" : "\r\n");
    }
}

// The client's own name for the control at this point, or NULL. TOPMOST
// WINS -- the map is in the order the toolkit walked it, which is
// containers before their children, so the LAST match is the innermost
// one and that is the thing a click would reach.
static const struct wm_widget *widget_at(const struct window *w, int px, int py) {
    if (!w->widgets) return 0;
    int cx = px - window_content_x(w), cy = py - window_content_y(w);
    const struct wm_widget *best = 0;
    for (int i = 0; i < w->widget_count; i++) {
        const struct wm_widget *e = &w->widgets[i];
        if (cx >= e->x && cx < e->x + e->w && cy >= e->y && cy < e->y + e->h)
            best = e;
    }
    return best;
}

// EVERY NAMED CONTROL OF THE FRONTMOST WINDOW, or of the one named.
// Content-relative, because that is the client's own frame of reference
// and it survives the window being moved; `screen` is the same rect in
// screen coordinates, so a test can click without doing the arithmetic.
//
// An empty list is the ordinary answer for a window whose client does
// not report one -- a client with no toolkit behind it -- and
// says so rather than looking like a failure.
static void cmd_widgets(struct dbg_out *o, const char *title, int json) {
    int hit = -1;
    for (int i = window_count - 1; i >= 0; i--) {
        if (title && title[0]) {
            if (k_strcmp(windows[i]->title, title) == 0) { hit = i; break; }
        } else if (windows[i]->state != WIN_MINIMIZED) { hit = i; break; }
    }
    if (hit < 0) {
        if (json) dbg_out_write(o, "{\"window\":-1,\"widgets\":[]}\r\n");
        else      dbg_out_write(o, "gui: no such window\r\n");
        return;
    }
    const struct window *w = windows[hit];
    int ox = window_content_x(w), oy = window_content_y(w);

    if (json) {
        dbg_out_printf(o, "{\"window\":%d,\"title\":\"", wm_debug_nth(hit));
        dbg_out_jstr(o, w->title);
        dbg_out_printf(o, "\",\"content\":{\"x\":%d,\"y\":%d},\"widgets\":[", ox, oy);
        for (int i = 0; i < w->widget_count; i++) {
            const struct wm_widget *e = &w->widgets[i];
            dbg_out_printf(o, "%s{\"name\":\"%s\",\"x\":%d,\"y\":%d,"
                         "\"w\":%d,\"h\":%d,\"screen\":{\"x\":%d,\"y\":%d}}",
                         i ? "," : "", e->name, e->x, e->y, e->w, e->h,
                         ox + e->x, oy + e->y);
        }
        dbg_out_write(o, "]}\r\n");
        return;
    }
    dbg_out_write(o, w->title);
    dbg_out_printf(o, " -- %d named widget(s), content-relative\r\n", w->widget_count);
    for (int i = 0; i < w->widget_count; i++) {
        const struct wm_widget *e = &w->widgets[i];
        dbg_out_printf(o, "  %-16s %4d %4d %4dx%-4d  screen %4d %4d\r\n",
                     e->name, e->x, e->y, e->w, e->h, ox + e->x, oy + e->y);
    }
    if (!w->widget_count)
        dbg_out_write(o, "  (this client reports none)\r\n");
}

// What is at this point? Answers the question a failed click actually
// raises -- "did my coordinate land where I thought" -- without a
// screenshot. Regions are named the same way wm_input.c's hit-testing
// thinks about them, so the answer maps onto the code that would run.
static void cmd_probe(struct dbg_out *o, int px, int py, int json) {
    const char *region = "desktop";
    int hit = -1;

    // Topmost first, matching wm_handle_left_click()'s own order.
    const int *zorder = wm_stacking(0);
    for (int z = window_count - 1; z >= 0; z--) {
        int i = zorder[z];
        const struct window *w = windows[i];
        if (w->state == WIN_MINIMIZED) continue;
        if (px < w->x || px >= w->x + w->w || py < w->y || py >= w->y + w->h) continue;

        hit = i;
        // ASK THE HIT-TEST, never re-derive it. This open-coded the
        // edge test and so reported the pre-2026-09-16 zones -- a
        // debug view that disagrees with the code it describes is
        // worse than none.
        int edges = 0;
        if (wm_find_resize_zone(px, py, &edges) == i) {
            region = "resize-edge";
        } else if (window_has_chrome(w) && py < window_content_y(w)) {
            static const char *const btn[] = {
                "minimize-button", "maximize-button", "close-button"};
            int kind = title_btn_at(w, px, py);
            region = kind >= 0 ? btn[kind] : "title-bar";
        } else {
            region = "content";
        }
        break;
    }

    // Overlays are checked after, and reported separately, because they
    // sit ABOVE every window and would swallow the click regardless of
    // what the window hit-test above says.
    const char *overlay = "none";
    if (confirm_dialog_open)   overlay = "confirm-dialog";
    else if (leave_page_open)  overlay = "leave-page";
    else if (context_menu_open) overlay = "context-menu";
    else if (wm_shell_start_up() && wm_shell_over(px, py)) overlay = "start-menu";
    else if (taskbar_band_hit(px, py)) overlay = "taskbar";

    if (json) {
        // THE MASK AND THE SHAPE, because "resize-edge" cannot tell a
        // top edge from a top-LEFT corner -- which is the whole
        // question when a corner is reported too eagerly.
        int pedges = 0;
        (void)wm_find_resize_zone(px, py, &pedges);
        dbg_out_printf(o, "{\"x\":%d,\"y\":%d,\"window\":%d,\"title\":\"", px, py, wm_debug_nth(hit));
        dbg_out_jstr(o, hit >= 0 ? windows[hit]->title : "");
        dbg_out_printf(o, "\",\"region\":\"%s\",\"overlay\":\"%s\","
                     "\"edges\":%d,\"cursor\":%d", region, overlay,
                     pedges, (int)wm_cursor_kind_at(px, py));
        if (hit >= 0) {
            const struct window *w = windows[hit];
            dbg_out_printf(o, ",\"content_rel\":{\"x\":%d,\"y\":%d}",
                         px - window_content_x(w), py - window_content_y(w));
            const struct wm_widget *e = widget_at(w, px, py);
            if (e)
                dbg_out_printf(o, ",\"widget\":\"%s\",\"widget_rect\":"
                             "{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}",
                             e->name, e->x, e->y, e->w, e->h);
        }
        dbg_out_write(o, "}\r\n");
        return;
    }

    dbg_out_printf(o, "(%d,%d): %s", px, py, region);
    if (hit >= 0) {
        const struct wm_widget *e = widget_at(windows[hit], px, py);
        if (e) dbg_out_printf(o, " [%s]", e->name);
    }
    if (hit >= 0) {
        const struct window *w = windows[hit];
        dbg_out_printf(o, " of window %d \"", hit);
        dbg_out_write(o, w->title);
        dbg_out_printf(o, "\"; content-relative (%d,%d)",
                     px - window_content_x(w), py - window_content_y(w));
    }
    if (k_strcmp(overlay, "none") != 0) {
        dbg_out_printf(o, "  [%s is above everything and would take this click]", overlay);
    }
    dbg_out_write(o, "\r\n");
}

int run_widgets(struct dbg_out *o, char *p) {
    // The title is optional and MAY CONTAIN SPACES, so the rest of
    // the line is taken whole -- after wants_json() has removed its
    // own flag from it.
    int json = take_json_flag(p);
    while (*p == ' ') p++;
    cmd_widgets(o, p, json);
    return 1;
}

int run_probe(struct dbg_out *o, char *p) {
    char *ax = next_tok(&p), *ay = next_tok(&p);
    int x, y;
    if (!parse_int(ax, &x) || !parse_int(ay, &y)) {
        dbg_out_write(o, "usage: gui probe X Y [--json]\r\n");
        return 1;
    }
    cmd_probe(o, x, y, wants_json(p));
    return 1;
}

// --- `gui sync`: a round trip through the clients the input went to ---
//
// THE CLIENTS A TEST'S INPUT REACHES ARE ASKED, NOT TIMED: the window
// with the keyboard and the one under the pointer each get WIN_EV_SYNC,
// queued BEHIND the input already delivered, and answer once it is
// handled and its frame presented (uapp); the sync is done when every
// one has answered and no frame is still owed here. Wayland's
// wl_display.sync, extended to the client's present. One sync at a time:
// a new serial forgets the old one.
static uint32_t g_sync_serial, g_sync_done;
static int g_sync_pid[4], g_sync_answered[4], g_sync_n;

// The window at (x, y) or, where there is none, the shell's surface there.
static const struct window *sync_at(int x, int y) {
    // THE STRIP'S SURFACE first: the walk of the stack passes it (it is never in
    // it, wm_shellbar.h).
    int bar = wm_shellbar_at(x, y) ? wm_shellbar_target() : -1;
    if (bar >= 0) return windows[bar];
    const int *zorder = wm_stacking(0);
    for (int z = window_count - 1; z >= 0; z--) {
        const struct window *w = windows[zorder[z]];
        if (w->state != WIN_MINIMIZED && uui_hit(w->x, w->y, w->w, w->h, x, y)) return w;
    }
    int desk = wm_shelldesk_at(x, y) ? wm_shelldesk_target() : -1;
    return desk >= 0 ? windows[desk] : 0;
}

// The focused window, the one under the pointer, the one the last INJECTED
// event went to (the pointer is not there) and, given a TITLE, that window: one
// that is none of these -- just opened, behind another -- is not waited for. The
// shell only where the input was: asked always, one a test has stopped held
// every sync to its timeout, and a card owed past its deadline.
static void cmd_sync(struct dbg_out *o, const char *title) {
    if (++g_sync_serial == 0) g_sync_serial = 1;
    g_sync_n = 0;
    const struct window *ask[4] = { 0, 0, 0, 0 };
    int f = wm_focus_index();
    if (f >= 0) ask[0] = windows[f];
    int cx, cy;
    uint8_t buttons;
    wm_rawin_mouse(&cx, &cy, &buttons);
    ask[1] = sync_at(cx, cy);
    if (wm_debug_injected_at(&cx, &cy)) ask[3] = sync_at(cx, cy);
    for (int i = window_count - 1; title && title[0] && i >= 0; i--)
        if (k_strcmp(windows[i]->title, title) == 0) { ask[2] = windows[i]; break; }
    for (int k = 0; k < 4; k++) {
        int dup = 0;
        for (int j = 0; ask[k] && j < g_sync_n; j++) dup |= g_sync_pid[j] == ask[k]->client_pid;
        if (!ask[k] || dup) continue;
        if (!wm_client_send_sync(ask[k], g_sync_serial)) continue;
        g_sync_pid[g_sync_n] = ask[k]->client_pid;
        g_sync_answered[g_sync_n++] = 0;
    }
    // Nobody to ask (the desktop alone): nothing is owed
    // but this compositor's own frame, which the next pass settles.
    dbg_out_printf(o, "{\"serial\":%u,\"clients\":%d}\r\n", g_sync_serial, g_sync_n);
}

void wm_debug_sync_answer(int pid, uint32_t serial) {
    if (serial != g_sync_serial) return;
    for (int k = 0; k < g_sync_n; k++)
        if (g_sync_pid[k] == pid) g_sync_answered[k] = 1;
}

void wm_debug_sync_frame(int owed) {
    if (!g_sync_serial || g_sync_done == g_sync_serial || owed) return;
    for (int k = 0; k < g_sync_n; k++)
        if (!g_sync_answered[k]) return;
    g_sync_done = g_sync_serial;
}

int run_sync(struct dbg_out *o, char *p) {
    while (*p == ' ') p++;
    cmd_sync(o, p);
    return 1;
}

// THE REPORTED NAME, which is not always the table's. Four overlays are
// spelled differently in `gui state` from how wm_overlay.c names them,
// and every tool that parses either form uses the longer spelling --
// deriving the report from the table without this renamed them and
// broke two tools that scan for `start_menu=`. One function, so the
// text and the JSON cannot drift apart either.
static const char *overlay_label(int i) {
    const char *nm = wm_overlay_name(i);
    if (k_strcmp(nm, "start") == 0) return "start_menu";
    if (k_strcmp(nm, "context") == 0) return "context_menu";
    if (k_strcmp(nm, "confirm") == 0) return "confirm_dialog";
    if (k_strcmp(nm, "cards") == 0 && wm_cards_shows()) return wm_cards_name(wm_cards_shows());
    return nm;
}

// THE TRAY'S CARDS BY NAME, as when each was a row of the overlay table: the
// desktop shell draws them now (wm_cards.h), and tools ask `quick=` and
// `network=`. The keyboard layout's row is still the switcher's too.
static int overlay_open(int i) {
    int open = wm_overlay_is_open(i);
    if (!k_strcmp(wm_overlay_name(i), "layout")) open |= wm_cards_open_as(WIN_CARD_LAYOUT);
    return open;
}

static void cards_by_name(struct dbg_out *o, int json) {
    for (int c = 1; c < WIN_CARD_COUNT; c++) {
        if (c == WIN_CARD_LAYOUT) continue;
        if (json) dbg_out_printf(o, ",\"%s\":%s", wm_cards_name(c), wm_cards_open_as(c) ? "true" : "false");
        else dbg_out_printf(o, " %s=%d", wm_cards_name(c), wm_cards_open_as(c));
    }
}

// Everything else the WM is holding: which overlays are up, where the
// cursor is, what's armed, and this frame's damage rect. The last one
// is the thing you want when a repaint looks wrong -- it's otherwise
// completely invisible.
void cmd_state(struct dbg_out *o, int json) {
    int cx, cy;
    uint8_t buttons;
    wm_rawin_mouse(&cx, &cy, &buttons);
    int dx, dy, dw, dh;
    wm_debug_damage(&dx, &dy, &dw, &dh);

    if (json) {
        dbg_out_printf(o, "{\"screen\":{\"w\":%d,\"h\":%d},\"taskbar_h\":%d,",
                     screen_w, screen_h, taskbar_thick);
        // The frontmost window, named by its client's pid, so "which
        // window is on top" can be asked WITHOUT pulling the whole
        // window list -- which is capped at WIN_DEBUG_REPLY_MAX and
        // truncates past about twenty-five windows (docs/roadmap/bugs.md).
        // -1 when there are no windows at all.
        // The fontd generation this compositor has mapped and repainted
        // with -- what a test waits on after a font change, since fontd
        // republishing is not the desktop having caught up.
        dbg_out_printf(o, "\"font_gen\":%u,", (unsigned)ugfx_font_generation());
        dbg_out_printf(o, "\"windows\":%d,\"front_pid\":%d,",
                     listed_count(),
                     wm_focus_index() >= 0 ? windows[wm_focus_index()]->client_pid : -1);
        // `shape` is the resolved WM_CURSOR_* (wm_internal.h), which is
        // how a test checks what a client asked for without having to
        // recognise a sprite in a screenshot.
        // `image` is the client image's id when shape is WM_CURSOR_CLIENT,
        // else -1.
        enum wm_cursor_kind shape = wm_cursor_kind_at(cx, cy);
        const struct wm_cursor_img *ci = shape == WM_CURSOR_CLIENT ? wm_render_client_cursor() : 0;
        dbg_out_printf(o, "\"cursor\":{\"x\":%d,\"y\":%d,\"buttons\":%u,\"shape\":%d,\"image\":%d},",
                     cx, cy, (unsigned)buttons, (int)shape, ci ? ci->id : -1);
        // WALKED, not enumerated: the hand-written list had already
        // lost `osk`, and a tool asking about an overlay that is simply
        // missing from the object cannot tell that from "closed".
        dbg_out_write(o, "\"overlays\":{");
        for (int i = 0; i < wm_overlay_count(); i++)
            dbg_out_printf(o, "%s\"%s\":%s", i ? "," : "", overlay_label(i),
                         overlay_open(i) ? "true" : "false");
        cards_by_name(o, 1);
        dbg_out_write(o, "},");
        int det[4], reo[4];
        const char *nt = crash_notice_describe(det, reo);
        if (nt) {
            dbg_out_printf(o, "\"notice\":{\"title\":\"%s\",\"details\":[%d,%d,%d,%d],"
                              "\"reopen\":[%d,%d,%d,%d],", nt,
                           det[0], det[1], det[2], det[3], reo[0], reo[1], reo[2], reo[3]);
            const char *np = crash_notice_path();
            const char *ns = crash_notice_sub();
            int rx = 0, ry = 0, rw = 0, rh = 0;
            crash_notice_rect(&rx, &ry, &rw, &rh);
            int cl[4] = { 0, 0, 0, 0 };
            crash_notice_close_rect(cl);
            dbg_out_printf(o, "\"path\":\"%s\",\"sub\":\"%s\",\"covered\":%s,\"rect\":[%d,%d,%d,%d],"
                              "\"close\":[%d,%d,%d,%d],\"buttons\":[", np ? np : "", ns ? ns : "",
                           crash_notice_covered() ? "true" : "false", rx, ry, rw, rh,
                           cl[0], cl[1], cl[2], cl[3]);
            int first = 1;
            for (int b = 1; b <= 4; b++) {
                int r[4];
                const char *lb = crash_notice_button(b, r);
                if (!lb) continue;
                dbg_out_printf(o, "%s{\"label\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}",
                               first ? "" : ",", lb, r[0], r[1], r[2], r[3]);
                first = 0;
            }
            dbg_out_write(o, "]},");
        }
        dbg_out_printf(o, "\"dragging\":%d,\"resizing\":%d,\"content_pressed\":%d,",
                     wm_debug_nth(wm_ref_idx(dragging)), wm_debug_nth(wm_ref_idx(resizing)),
                     wm_debug_nth(wm_ref_idx(content_pressed)));
        // Resize proposals sent since boot -- see wm.c. One per drag
        // would mean the window only resizes on release.
        dbg_out_printf(o, "\"resizes_asked\":%u,", resize_asks);
        // WHAT THE LAST DRAG ACTUALLY SHOWED, not what the setting
        // says: `auto` resolves to one or the other while the drag runs
        // (wm_input.c), and nothing else can report which way it went.
        dbg_out_printf(o, "\"resize_paint\":\"%s\",\"move_paint\":\"%s\",",
                     resize_outline_mode ? "outline" : "live",
                     move_outline_mode ? "outline" : "live");
        dbg_out_printf(o, "\"resize_lag_ms\":%u,", resize_lag_ms);
        dbg_out_printf(o, "\"maximize_ms\":{\"present\":%u,\"shown\":%u,\"n\":%u},",
                     max_present_ms, max_shown_ms, max_count);
        dbg_out_printf(o, "\"redraw_pending\":%s,\"frame_owed\":%s,\"pending\":%d,",
                     redraw_pending ? "true" : "false",
                     wm_overlay_close_pending() ? "true" : "false", wm_debug_input_pending());
        dbg_out_printf(o, "\"scene_repaints\":%u,\"clock_ticks\":%u,",
                     wm_scene_frames(), wm_clock_ticks());
        // The display scale this compositor draws at -- fontd's beacon,
        // published once every font is re-rendered: a test that changes
        // display.scale waits on this, since no sync can see fontd.
        dbg_out_printf(o, "\"scale\":%d,", ugfx_scale_pct());
        dbg_out_printf(o, "\"hwcursor\":%s,",
                     wm_hwcursor_active() ? "true" : "false");
        // Ghosts in flight (wm_anim.h): a test that reads pixels waits
        // for zero, the same way it waits for `pending`.
        dbg_out_printf(o, "\"anims\":%d,\"anims_started\":%u,\"anim_last_ms\":%u,",
                     wm_anim_active(), wm_anim_started(), wm_anim_last_ms());
        // The last finished ghost's whole path, as drawn: on a slow guest a
        // ghost can start and land between two of a test's polls.
        dbg_out_printf(o, "\"anim_last\":[");
        for (int i = 0; ; i++) {
            int x, y, w, h, al;
            if (!wm_anim_last_path(i, &x, &y, &w, &h, &al)) break;
            dbg_out_printf(o, "%s[%d,%d,%d,%d,%d]", i ? "," : "", x, y, w, h, al);
        }
        dbg_out_printf(o, "],\"anim_last_pieces\":%d,\"anim_last_seq\":%u,",
                       wm_anim_last_pieces(), wm_anim_last_seq());
        // `gui sync`'s last serial and the last one complete, and the
        // present count beside them: the frame a sync promised is still
        // the one shown while `gui fb`'s presents has not moved on.
        dbg_out_printf(o, "\"sync\":{\"serial\":%u,\"done\":%u,\"presents\":%u},",
                       g_sync_serial, g_sync_done, g_wm_screen.presents);
        // Where each ghost is this frame, so a test can watch one move
        // instead of racing a screenshot against 150 ms.
        dbg_out_printf(o, "\"anim_rects\":[");
        {
            int n = 0;
            for (int i = 0; i < WM_ANIM_MAX; i++) {
                int x, y, w, h, al;
                int kind = wm_anim_rect(i, &x, &y, &w, &h, &al);
                if (!kind) continue;
                dbg_out_printf(o, "%s{\"kind\":%d,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                             "\"alpha\":%d,\"pieces\":%d}",
                             n ? "," : "", kind, x, y, w, h, al,
                             wm_anim_pieces(i));
                n++;
            }
        }
        dbg_out_printf(o, "],");
        // Always 0, and kept in the grammar on purpose. It reported
        // wm.c's pending_proc -- the process a WINDOW was waiting on --
        // which only window_start_process() ever set, and nothing has
        // called that since M41 stage 0 retired the kernel-space
        // Terminal. Stage 4c DELETED that machinery outright (R9): a
        // ring-3 WM is a process and can simply block, so the whole
        // one-step-per-frame dance went with it.
        //
        // The field stays because the test tools parse this object and a
        // key vanishing is a harness failure that looks like a WM bug.
        // Use "launched" below for the real question -- whether a process
        // the desktop started is alive.
        dbg_out_printf(o, "\"proc_pid\":%d,", 0);
        // Every pid the desktop launched that is still running -- the
        // WM's own reaped launch table (wm.c's g_launched). This is the
        // host-observable way to tell that a client process and the WM
        // are alive AT THE SAME TIME: proving the desktop stays
        // responsive while a process runs needs the process's liveness
        // from the same answer, and asking the WM is the "ask, don't
        // measure a screenshot" principle the rest of this file is built
        // on. See tools/tests/gui/sched_gui_test.py.
        dbg_out_write(o, "\"launched\":[");
        int first = 1;
        for (int i = 0; i < wm_launched_max(); i++) {
            int pid = wm_launched_pid(i);
            if (!pid) continue;
            dbg_out_printf(o, "%s%d", first ? "" : ",", pid);
            first = 0;
        }
        dbg_out_write(o, "],");
        dbg_out_printf(o, "\"damage\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}}\r\n",
                     dx, dy, dw, dh);
        return;
    }

    dbg_out_printf(o, "screen %dx%d, taskbar %dpx\r\n", screen_w, screen_h, taskbar_thick);
    dbg_out_printf(o, "cursor (%d,%d) buttons=0x%x shape=%d\r\n", cx, cy,
                 (unsigned)buttons, (int)wm_cursor_kind_at(cx, cy));
    const char *top = wm_overlay_topmost();
    if (top && !k_strcmp(top, "cards") && wm_cards_shows()) top = wm_cards_name(wm_cards_shows());
    dbg_out_printf(o, "overlays: topmost=%s\r\n", top ? top : "none");
    dbg_out_write(o, "overlays:");
    for (int i = 0; i < wm_overlay_count(); i++)
        dbg_out_printf(o, " %s=%d", overlay_label(i), overlay_open(i));
    cards_by_name(o, 0);
    dbg_out_write(o, "\r\n");
    dbg_out_printf(o, "dragging=%d resizing=%d content_pressed=%d redraw_pending=%d\r\n",
                 wm_debug_nth(wm_ref_idx(dragging)), wm_debug_nth(wm_ref_idx(resizing)),
                     wm_debug_nth(wm_ref_idx(content_pressed)), redraw_pending);
    dbg_out_printf(o, "resize proposals sent: %u\r\n", resize_asks);
    dbg_out_printf(o, "last resize lag: %ums\r\n", resize_lag_ms);
    dbg_out_printf(o, "last drag showed: resize=%s move=%s\r\n",
                 resize_outline_mode ? "outline" : "live",
                 move_outline_mode ? "outline" : "live");
    dbg_out_printf(o, "injected events pending: %d\r\n", wm_debug_input_pending());
    dbg_out_printf(o, "scene repaints: %u\r\n", wm_scene_frames());
    dbg_out_printf(o, "frame owed: %d (an overlay closed, its frame not drawn)\r\n",
                 wm_overlay_close_pending());
    dbg_out_printf(o, "clock ticks: %u\r\n", wm_clock_ticks());
    dbg_out_write(o, "launched (still running):");
    int any = 0;
    for (int i = 0; i < wm_launched_max(); i++) {
        int pid = wm_launched_pid(i);
        if (!pid) continue;
        dbg_out_printf(o, " %d", pid);
        any = 1;
    }
    dbg_out_write(o, any ? "\r\n" : " none\r\n");
    dbg_out_printf(o, "damage rect: x=%d y=%d w=%d h=%d%s\r\n", dx, dy, dw, dh,
                 dw <= 0 ? "  (none this frame -- full-screen repaint)" : "");
}
