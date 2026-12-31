// Mouse click handling and the per-tick drag/resize update -- called
// from wm.c's wm_run() loop. See wm_internal.h for the shared state
// this reads and mutates (windows[], dragging/resizing, etc.) and
// wm.c's top comment for why that sharing is fine here.
#include "wm_tabdrag.h"
#include "wm_internal.h"
#include "wm_ptrlock.h"
#include "wm_setup_hold.h"
#include "wm_shell.h"
#include "wm_shellbar.h"
#include "wm_shelldesk.h"
#include "wm_dnd.h"
#include "wm_desklets.h" // a desktop press takes the keyboard from a desklet
#include "wm_shadow.h"
#include "wm_anim.h"   // wm_damage_window_rect(): a window's rect plus its shadow
#include "base/ustartstore.h"
#include "context_menu.h"
#include "taskbar_jumplist.h"
#include "wm_overlay.h"
#include "emoji_picker.h"
#include "wm_taskbar.h"
#include "wm_cards.h"
#include "confirm_dialog.h"
#include "desktop.h"
#include "ui/uui.h"
#include "rt/sys.h"   // sys_ticks(), for the title-bar double-click
#include "base/usetting.h" // desktop.move_mode / desktop.resize_mode
#include "base/udclick.h"  // the title bar's double-click
#include "wm_log.h"
#include "wm_snap.h"
#include "wm_geometry.h"
#include "wm_kbdmove.h"
#include "wm_winview.h"
#include "kapi.h"

// How long a window may take to BE the size that was asked for before
// `auto` stops asking it to keep up: a tenth of a second, the threshold
// below which a response reads as instantaneous and above which it
// reads as the machine lagging (Card, Robertson and Newell; Nielsen's
// 0.1 s).
#define RESIZE_AUTO_LAG_MS 100

// --- what a drag SHOWS: the window, or an outline ---------------------
//
// `desktop.move_mode` and `desktop.resize_mode` (kernel/lib/
// window_drag_config.c). Read ONCE when a drag begins rather than
// polled: a drag is short, a setting cannot usefully change during one,
// and one syscall per drag needs no generation tracking at all.

// The outline rect is thrown away and rebuilt as the pointer moves, so
// both the old and the new one have to be damaged. One helper, because
// a move and a resize differ only in which corner is pinned.
static void drag_outline_set(const struct window *win, int x, int y, int w, int h) {
    if (wm_ref_set(drag_outline_win)) {
        wm_damage_rect(drag_outline_x, drag_outline_y,
                       drag_outline_w, drag_outline_h);
    }
    drag_outline_win = wm_ref_of(win);
    drag_outline_x = x; drag_outline_y = y;
    drag_outline_w = w; drag_outline_h = h;
    if (win) wm_damage_rect(x, y, w, h);
    WM_REDRAW();
}

static void drag_outline_clear(void) { drag_outline_set(0, 0, 0, 0, 0); }

// "outline" from a setting; anything else -- including a value nothing
// recognises -- means show the window, which is the behaviour a machine
// with no /etc/desktop.conf gets.
static int mode_is_outline(const char *name) {
    char v[SETTING_ABI_VALUE_MAX];
    if (!usetting_get(name, v, sizeof v)) return 0;
    return k_strcmp(v, "outline") == 0;
}

static int mode_is_auto(const char *name) {
    char v[SETTING_ABI_VALUE_MAX];
    if (!usetting_get(name, v, sizeof v)) return 1;  // auto is the default
    return v[0] == '\0' || k_strcmp(v, "auto") == 0;
}


// Which window (if any) has a title-bar button under (mx, my), and
// which one -- mirrors the same top-to-bottom z-order search
// wm_handle_left_click() already does when hit-testing a window body,
// kept deliberately in sync with it (both walk windows[] back to front
// and stop at the first window whose bounding box contains the point).
// Returns the window index with *out_kind set to 0/1/2
// (minimize/maximize/close) on a button hit; returns -1 (out_kind
// untouched) if the point isn't over any window's title-bar button --
// including when it's over a window's title bar but not a button, or
// over the window body below the title bar entirely.
static void damage_title_buttons(int win);

// Whether tab `i` is in the bar -- not one an arrow stands for, whose name
// nobody can see and a middle click must not close.
static int tab_in_bar(const struct window *w, int i) {
    struct tab_rects t;
    title_tabs(w, &t);
    return title_tab_shown(&t, i);
}

// A point on a window's title-bar tabs: 3 a tab, 4 its close box, 5
// the "+", with the tab in *out_tab; -1 for none. The close box first:
// it sits inside its tab.
static int title_tab_hit(const struct window *w, int mx, int my, int *out_tab) {
    if (w->ntabs <= 0) return -1;
    struct tab_rects t;
    title_tabs(w, &t);
    *out_tab = -1;
    if (uui_hit(t.new_x, t.new_y, t.new_size, t.new_size, mx, my)) return 5;
    // An arrow is the tab just past its end (struct tab_rects).
    if (t.arrow_w && t.first > 0 && uui_hit(t.prev_x, t.y, t.arrow_w, t.h, mx, my)) {
        *out_tab = t.first - 1;
        return 3;
    }
    if (t.arrow_w && t.first + t.shown < t.n && uui_hit(t.next_x, t.y, t.arrow_w, t.h, mx, my)) {
        *out_tab = t.first + t.shown;
        return 3;
    }
    for (int i = t.first; i < t.first + t.shown; i++) {
        int x = title_tab_x(&t, i);
        if (!uui_hit(x, t.y, t.w, t.h, mx, my)) continue;
        *out_tab = i;
        return uui_hit(x + t.close_dx, t.close_y, t.close_size, t.close_size, mx, my) ? 4 : 3;
    }
    return -1;
}

// See wm_internal.h. A MAXIMIZED window's buttons reach the screen
// edges they sit against -- the top row for all three, the right
// column for close -- so a flick into the top-right corner closes it,
// as on Windows and KWin. Drawing is unchanged: those pixels are the
// hairline's.
int title_btn_at(const struct window *w, int mx, int my) {
    struct btn_rects r = title_buttons(w);
    int top = r.y, close_w = r.w;
    if (w->state == WIN_MAXIMIZED) {
        top = w->y;
        close_w = w->x + w->w - r.close_x;
    }
    int h = r.y + r.h - top;
    if (uui_hit(r.min_x, top, r.w, h, mx, my)) return 0;
    if (uui_hit(r.max_x, top, r.w, h, mx, my)) return 1;
    if (uui_hit(r.close_x, top, close_w, h, mx, my)) return 2;
    return -1;
}

static int title_btn_hit_test(int mx, int my, int *out_kind) {
    const int *zorder = wm_stacking(0);
    for (int z = window_count - 1; z >= 0; z--) {
        int i = zorder[z];
        struct window *w = windows[i];
        if (w->state == WIN_MINIMIZED) continue;
        if (!uui_hit(w->x, w->y, w->w, w->h, mx, my)) continue;
        if (!window_has_chrome(w)) return -1;      // fullscreen: nothing to press
        if (my >= window_content_y(w)) return -1; // topmost window here, but below its title bar
        int kind = title_btn_at(w, mx, my);
        if (kind >= 0) { *out_kind = kind; return i; }
        int tab;
        int k = title_tab_hit(w, mx, my, &tab);
        if (k >= 0) { *out_kind = k; title_tab_idx = tab; return i; }
        return -1; // over the title bar, but not a button
    }
    return -1;
}

int wm_find_resize_zone(int mx, int my, int *out_edges) {
    const int *zorder = wm_stacking(0);
    for (int z = window_count - 1; z >= 0; z--) {
        int i = zorder[z];
        struct window *w = windows[i];
        if (w->state == WIN_MINIMIZED) continue;

        int inside = uui_hit(w->x, w->y, w->w, w->h, mx, my);
        int near = uui_hit(w->x - RESIZE_OUTSIDE, w->y - RESIZE_OUTSIDE,
                           w->w + 2 * RESIZE_OUTSIDE, w->h + 2 * RESIZE_OUTSIDE,
                           mx, my);
        if (!near) continue;

        // **A WINDOW THAT CANNOT BE RESIZED HAS NO OUTSIDE BAND.** It
        // still owns what is genuinely inside it -- so the search stops
        // there, as it always did -- but it must not reach past its own
        // frame, or a fixed-size popup would silently swallow the resize
        // border of the window underneath it.
        int no_resize = (w->state == WIN_MAXIMIZED || w->fullscreen || w->no_decor ||
                         !w->resizable || wm_dialog_blocker(i) >= 0);
        if (no_resize) {
            if (inside) return -1;
            continue;
        }

        int edges = 0;
        if (mx < w->x + RESIZE_INSIDE)              edges |= WM_EDGE_LEFT;
        if (mx >= w->x + w->w - RESIZE_INSIDE)      edges |= WM_EDGE_RIGHT;
        if (my < w->y + RESIZE_INSIDE)              edges |= WM_EDGE_TOP;
        if (my >= w->y + w->h - RESIZE_INSIDE)      edges |= WM_EDGE_BOTTOM;

        // A CORNER IS BIGGER THAN ITS EDGES. Within RESIZE_CORNER of
        // one, the perpendicular edge joins in even though the pointer
        // is not in its strip -- so the diagonal drag has a square to
        // aim at rather than the point the two strips intersect in.
        // Every desktop does this; Windows names the zones HTTOPLEFT
        // and friends for the same reason.
        if (edges & (WM_EDGE_LEFT | WM_EDGE_RIGHT)) {
            if (my < w->y + RESIZE_CORNER)                edges |= WM_EDGE_TOP;
            else if (my >= w->y + w->h - RESIZE_CORNER)   edges |= WM_EDGE_BOTTOM;
        }
        if (edges & (WM_EDGE_TOP | WM_EDGE_BOTTOM)) {
            if (mx < w->x + RESIZE_CORNER)                edges |= WM_EDGE_LEFT;
            else if (mx >= w->x + w->w - RESIZE_CORNER)   edges |= WM_EDGE_RIGHT;
        }

        // Inside the frame and on no edge: the window body, and the
        // search stops here rather than falling through to a window
        // below. Outside it, `near` guarantees at least one edge, so
        // this cannot swallow a point the band was meant to catch.
        if (!edges) {
            if (inside) return -1;
            continue;
        }

        // THE TITLE BAR'S TOP STRIP RESIZES, THE REST OF IT DRAGS, and
        // that split is why this test comes after the edges rather than
        // before them: the top edge IS the title bar on every window
        // here, so refusing the whole bar (as this did) made the top
        // edge and both top corners unreachable. Windows and KWin carve
        // the same strip out of their own title bars.
        if (inside && my < window_content_y(w) && !(edges & WM_EDGE_TOP) &&
            !(edges & (WM_EDGE_LEFT | WM_EDGE_RIGHT)))
            return -1;

        *out_edges = edges;
        return i;
    }
    return -1;
}

static void wm_toggle_maximize(int i);

// The last title-bar press, for the double-click below.
static int title_click_pid = 0;
static uint32_t title_click_win = 0;
static unsigned long title_click_tick = 0;

// The icon press that opened the window menu, for the second press that
// closes the window -- Windows' double-click on the system-menu icon.
// The window by open_seq, since raises renumber the indices.
static uint32_t sysmenu_click_seq = 0;
static unsigned long sysmenu_click_tick = 0;

// THE SECOND PRESS NEVER REACHES THE ICON: the menu the first one opened
// is an overlay, and an overlay takes every click outside it to dismiss
// itself. So it is caught here, before the overlays, and only while that
// menu is still up.
static int sysmenu_double_click(int mx, int my) {
    uint32_t seq = sysmenu_click_seq;
    sysmenu_click_seq = 0;   // any press ends the pair, matched or not
    if (!seq || !context_menu_open || sys_ticks() - sysmenu_click_tick > udclick_ticks())
        return 0;
    int i = wm_window_by_seq(seq);
    int ix, iy, isz;
    if (i < 0 || !title_icon(i, &ix, &iy, &isz) || !uui_hit(ix, iy, isz, isz, mx, my)) return 0;
    context_menu_close();
    wm_request_close(i);   // ASKED, like the menu's own Close
    WM_REDRAW();
    return 1;
}

// An edge resize of window ri begins, from the pointer at mx,my: a press
// in toywm's own resize zone, or a client asking (WIN_REQ_MOVE_START).
void wm_begin_resize(int ri, int edges, int mx, int my) {
    bring_to_front(ri);
    struct window *rw = windows[window_count - 1];
    dragging = WM_REF_NONE;
    resizing = wm_ref_of(rw);
    resize_edges = edges;
    resize_start_mx = mx;
    resize_start_my = my;
    resize_start_w = rw->w;
    resize_start_h = rw->h;
    // Resized by hand, a snapped window is a window of its own size again.
    rw->snap = 0;
    resize_start_x = rw->x;
    resize_start_y = rw->y;
    // WHAT THIS DRAG SHOWS, decided once, here.
    //
    // `auto` ASKS WHAT HAPPENED LAST TIME. A window already
    // measured as slow is outlined from the first pixel; one
    // that has never been measured starts live and is watched
    // (see wm_resize_shown()), which is the only way a window
    // nobody has dragged yet can be judged at all. Both
    // directions self-correct, because even an outlined drag
    // measures its one resize on release.
    resize_outline_mode = mode_is_outline("desktop.resize_mode");
    resize_auto = !resize_outline_mode && mode_is_auto("desktop.resize_mode");
    if (resize_auto && rw->resize_lag_ms > RESIZE_AUTO_LAG_MS)
        resize_outline_mode = 1;
    // A NEW DRAG FORGETS THE LAST ONE'S ASK. The ask outlives
    // the drag that made it (see resize_pump()), and anything
    // that resized this window since -- maximize, a restored
    // geometry -- did not go through it, so the remembered
    // "already sent" size can no longer be trusted.
    resize_sent_w = resize_sent_h = -1;
    resize_inflight = 0;
    WM_REDRAW();
}

// A MAXIMIZED OR SNAPPED WINDOW COMES OFF ITS ZONE once the drag has
// gone a few pixels -- at its own size, under the pointer at the same
// share of its width -- as on Windows and KWin; a press that does not
// move only raises it.
static int drag_unsnap;
// A press on a window's ONLY tab selects it, and moves the window only past
// the same few pixels: a click that trembles must not nudge the window.
static int drag_hold;
int drag_press_x, drag_press_y;
#define UNSNAP_SLOP 4

// A move of window i begins, the pointer at mx,my: a press on its title
// bar, or a client that draws its own asking (WIN_REQ_MOVE_START).
void wm_begin_move(int i, int mx, int my) {
    bring_to_front(i);
    resizing = WM_REF_NONE;
    struct window *w = windows[window_count - 1];
    dragging = wm_ref_of(w);
    drag_off_x = mx - w->x;
    drag_off_y = my - w->y;
    drag_press_x = mx;
    drag_press_y = my;
    drag_unsnap = w->state == WIN_MAXIMIZED || w->snap;
    drag_hold = 0;
    move_outline_mode = mode_is_outline("desktop.move_mode");
    if (wm_damage_pending()) WM_REDRAW();   // a raise damaged its rects; a front window changed nothing
}

// THE DRAG UNDONE: the window back at x, y, w, h (a keyboard move's Esc).
// A client is ASKED for its old size, as every resize asks.
static void resize_ask(int idx, int w, int h);

void wm_drag_cancel(int x, int y, int w, int h) {
    int sized = wm_ref_get(resizing) != 0;
    int idx = sized ? wm_ref_idx(resizing) : wm_ref_idx(dragging);
    struct window *win = idx >= 0 ? windows[idx] : 0;
    dragging = resizing = WM_REF_NONE;
    drag_outline_clear();
    wm_snap_preview(0);
    if (!win) return;
    wm_damage_window_rect(win->x, win->y, win->w, win->h);
    win->x = x;
    win->y = y;
    // ASKED EVEN AT THE SIZE IT SHOWS: a client may not have answered
    // the drag's last ask yet, and would grow after the Esc.
    if (sized && idx >= 0 && wm_client_is_client_window(win)) {
        resize_ask(idx, w - wm_chrome_w(win), h - wm_chrome_h(win));
    } else if (sized) {
        win->w = w;
        win->h = h;
    }
    wm_damage_window_rect(win->x, win->y, win->w, win->h);
    WM_REDRAW();
}

void wm_handle_left_click(int mx, int my) {
    udclick_note_press();   // the overlays' fields count clicks too
    if (wm_setup_hold_active()) return;   // nothing is shown to click (wm_setup_hold.h)
    // EVERY OVERLAY FIRST, most modal first, from the table in
    // wm_overlay.h -- a modal dialog takes a click before a menu does,
    // and both take one before a window. The two tray popups are asked
    // BEFORE the taskbar below, which is what makes a second click on
    // the clock or the speaker CLOSE the popup instead of reopening it:
    // the click is outside the panel, so the popup closes and stops,
    // and the tray hit-test never runs.
    if (sysmenu_double_click(mx, my)) return;
    if (wm_overlay_click(mx, my)) return;
    if (wm_shell_press()) return;

    // THE POPUP GRAB, before the taskbar and the windows: a press
    // anywhere but one of the owning client's own surfaces dismisses its
    // popups and goes no further -- Wayland's and Win32's rule both, and
    // what makes a click on the desktop behind an open menu close the
    // menu instead of also selecting an icon. A press inside the client's
    // other windows falls through and is delivered; the client decides
    // what it means, as it always has (ui/uui_menubar.c's press).
    {
        int owner = wm_client_popup_owner();
        if (owner && wm_client_popup_route(owner, mx, my) == 0) {
            wm_client_popups_dismiss(owner);
            return;
        }
    }

    // A side strip's inner edge is its resize handle, before its buttons.
    if (taskbar_resize_begin(mx, my)) return;
    // THE STRIP IS THE SHELL'S (wm_shellbar.h), its tray too: a press on it is
    // its surface's, and nothing is raised or focused by it -- with no shell,
    // the ground takes it.
    if (wm_shellbar_at(mx, my)) {
        wm_shellbar_press(mx, my, 0x1);
        return;
    }

    {
        int edges = 0;
        int ri = wm_ptrlock_in_force() ? -1 : wm_find_resize_zone(mx, my, &edges);   // a locked pointer's press
        if (ri >= 0) {                                                                // is its window's
            wm_begin_resize(ri, edges, mx, my);
            return;
        }
    }

    const int *zorder = wm_stacking(0);
    for (int z = window_count - 1; z >= 0; z--) {
        int i = zorder[z];
        struct window *w = windows[i];
        if (w->state == WIN_MINIMIZED) continue;
        if (!uui_hit(w->x, w->y, w->w, w->h, mx, my)) continue;

        // A WINDOW WITH A MODAL DIALOG UP TAKES NO PRESS -- the dialog
        // is raised and focused instead, and the press goes no further.
        // Win32 disables the owner HWND to the same end; KDE raises and
        // flashes. Not even the title bar: dragging a window whose
        // dialog stays put is how the two end up on opposite sides of
        // the screen with nothing to say they are related.
        int blocker = wm_dialog_blocker(i);
        if (blocker >= 0) {
            bring_to_front(blocker);
            WM_REDRAW();
            return;
        }

        if (window_has_chrome(w) && my < window_content_y(w)) {
            // Windows/KDE-style delayed commit: mouse-down here only
            // ARMS the button (shows a pressed visual) -- the actual
            // minimize/maximize/close only happens on release, and only
            // if the cursor's still over this same button then (see
            // wm_update_title_btn_press()). Deliberately doesn't
            // bring_to_front() here -- that happens only as part of the
            // committed action (maximize), so a press-then-drag-off-
            // then-release cancel has no visible side effect at all, not
            // even a restack. (A close raises nothing here either: only
            // a window with a modal dialog is brought forward by
            // wm_request_close(), and such a window never reaches this
            // press -- the blocker check above takes it.)
            int kind = title_btn_at(w, mx, my);
            if (kind >= 0) {
                title_btn_armed_win = wm_ref_of(w);
                damage_title_buttons(i);   // the pressed look arrives
                title_btn_armed_kind = kind;
                title_btn_pressed_active = 1;
                title_hover_win = WM_REF_NONE;
                title_hover_kind = -1;
                WM_REDRAW();
                return;
            }
            // THE TABS: a tab is chosen on PRESS (Explorer's and every
            // browser's) and the window raised, as any title-bar click
            // raises it; its close box and the "+" arm like the buttons
            // above and act on release. A drag of a tab puts it in another
            // place (wm_tabdrag.h) and never moves the window; the only tab
            // has no other place, and does. None of them counts toward a
            // double click.
            int tab;
            int tk = title_tab_hit(w, mx, my, &tab);
            if (tk == 3) {
                bring_to_front(i);
                w = windows[window_count - 1];
                wm_client_send_tab(w, tab, WIN_TAB_SELECT);
                wm_damage_titlebar(w);
                if (w->ntabs == 1) {
                    wm_begin_move(window_count - 1, mx, my);
                    drag_hold = 1;
                } else if (tab_in_bar(w, tab)) {   // not one an arrow stands for
                    title_hover_win = WM_REF_NONE;
                    title_hover_kind = -1;
                    wm_tabdrag_begin(w, tab, mx);
                }
                WM_REDRAW();
                return;
            }
            if (tk == 4 || tk == 5) {
                title_btn_armed_win = wm_ref_of(w);
                title_btn_armed_kind = tk;
                title_tab_idx = tab;
                title_btn_pressed_active = 1;
                title_hover_win = WM_REF_NONE;
                title_hover_kind = -1;
                damage_title_buttons(i);
                WM_REDRAW();
                return;
            }
            // THE APP ICON OPENS THE WINDOW MENU, on PRESS -- a menu
            // opens on button-down on every real desktop, and
            // docs/gui-guidelines.md names that as the documented
            // exception to arm-then-commit-on-release. Its items still
            // commit on release.
            //
            // Raised first, like any other title-bar click, so the
            // index the menu targets is the POST-raise one --
            // bring_to_front() moves the window to the end of the
            // array and every index above it shifts down.
            int ix, iy, isz;
            if (title_icon(i, &ix, &iy, &isz) && uui_hit(ix, iy, isz, isz, mx, my)) {
                bring_to_front(i);
                // Anchored under the icon rather than at the cursor,
                // which is what a menu attached to a fixed piece of
                // chrome does -- the same thing the menu bar does with
                // its own titles.
                wm_open_window_menu(window_count - 1, ix, iy + isz);
                sysmenu_click_seq = windows[window_count - 1]->open_seq;
                sysmenu_click_tick = sys_ticks();
                WM_REDRAW();
                return;
            }

            // DOUBLE-CLICK ON THE TITLE BAR TOGGLES MAXIMIZE, as on
            // Windows and KDE. The window is named by its client ids
            // rather than its index, which bring_to_front() moves.
            unsigned long now = sys_ticks();
            int same = w->client_pid == title_click_pid && w->client_win == title_click_win;
            if (same && now - title_click_tick <= udclick_ticks()) {
                title_click_pid = 0;   // a third click is a fresh first one
                bring_to_front(i);
                wm_toggle_maximize(window_count - 1);
                WM_REDRAW();
                return;
            }
            title_click_pid = w->client_pid;
            title_click_win = w->client_win;
            title_click_tick = now;

            wm_begin_move(i, mx, my);
            return;
        }

        bring_to_front(i);
        int fi = window_count - 1;
        // ARMED, so the drag's moves and the RELEASE route here: a
        // MOUSE_DOWN never followed by a MOUSE_UP commits no click.
        if (wm_client_is_client_window(windows[fi])) wm_press_arm(fi, 0x1, mx, my);
        wm_client_send_mouse(windows[fi], WIN_EV_MOUSE_DOWN, mx, my, 1);
        // A FRAME ONLY FOR WHAT CHANGED: a client draws its own press,
        // and a raise or a focus change has damaged its rects -- an
        // unconditional ask here was a full-screen frame per click.
        if (wm_damage_pending()) WM_REDRAW();
        return;
    }
    // Nothing else claimed it: the desktop's, or one of its icons.
    wm_desklets_unfocus();
    wm_shelldesk_press(mx, my, 0x1);
}

// ---- right-click dispatch (see context_menu.h / wm_internal.h) ----

// The window menu's window, as its open_seq -- the menu stays up while
// windows open, close and raise, and an index would by then name a
// different window (Close on one window closed another). Every row
// resolves it through ctx_target(), and a window that has gone does
// nothing.
static uint32_t g_ctx_window_seq;
static struct context_menu_item g_window_menu[13];
static char g_close_all_label[32];

static int ctx_target(void *ctx) { return wm_window_by_seq(*(uint32_t *)ctx); }

// Goes through wm_request_close(), not close_window(). It used to call
// the latter, which for a ring-3 client destroyed its window without
// ever sending WIN_EV_CLOSE -- so right-click > Close skipped the
// handshake the X button had always honoured, and an app refusing to
// close was closed anyway. A WM feature that treats one window kind
// correctly and the other not; see wm_internal.h.
static void ctx_close_window(void *ctx) {
    int i = ctx_target(ctx);
    if (i >= 0) wm_request_close(i);
}

// Every window of its app, each asked as Close asks one (close_batch.h).
static void ctx_close_all(void *ctx) {
    int i = ctx_target(ctx);
    if (i >= 0) taskbar_close_app(i);
}

void wm_window_minimize(int i) {
    if (windows[i]->state == WIN_MINIMIZED) return;
    wm_anim_minimize(i);
    windows[i]->min_prev = windows[i]->state;
    windows[i]->state = WIN_MINIMIZED;
    wm_winview_dirty();
    wm_client_update_suspended();
    WM_REDRAW();
}

void wm_window_unminimize(int i) {
    if (windows[i]->state != WIN_MINIMIZED) return;
    wm_anim_restore(i);
    windows[i]->state = windows[i]->min_prev == WIN_MAXIMIZED ? WIN_MAXIMIZED : WIN_NORMAL;
    wm_winview_dirty();
    wm_client_update_suspended();
    WM_REDRAW();
}

int wm_window_maximized(const struct window *w) {
    return w->state == WIN_MAXIMIZED ||
           (w->state == WIN_MINIMIZED && w->min_prev == WIN_MAXIMIZED);
}

// The app's remembered placement goes, and this window saves no more:
// the next one opens where a new window would. This one stays put.
static void ctx_forget_geometry(void *ctx) {
    int i = ctx_target(ctx);
    if (i >= 0) wm_geometry_forget(windows[i]);
}

static void ctx_toggle_above(void *ctx) {
    int i = ctx_target(ctx);
    if (i >= 0) wm_set_above(i, !windows[i]->above);
}

static void ctx_minimize_window(void *ctx) {
    int i = ctx_target(ctx);
    if (i >= 0) wm_window_minimize(i);
}

// Maximize, or restore a maximized window. One implementation, called
// by both the title-bar button and the context menu -- they used to hold
// a copy each, and a CLIENT window is exactly the case where two copies
// of a rule stop agreeing.
//
// A CLIENT owns its own pixel buffer, so imposing a size
// produces precisely the failure abi/win_proto.h describes for the grip:
// full-screen chrome around a buffer still the old size, with undrawn
// desktop filling the difference. It did exactly that until this was
// fixed. So a client is PROPOSED the new content size, the same
// configure/ack the grip uses, and wm_client.c's on_window_resized()
// adopts w/h when the client answers.
unsigned max_present_ms, max_shown_ms, max_count;
static uint64_t max_ask_ns;
static int max_ask_pid;
static uint32_t max_ask_win;
static int max_stage;   // 0 idle, 1 waiting for the present, 2 for the frame

void wm_maximize_presented(int idx) {
    if (max_stage != 1 || windows[idx]->client_pid != max_ask_pid ||
        windows[idx]->client_win != max_ask_win) return;
    max_present_ms = (unsigned)((sys_monotonic_ns() - max_ask_ns) / 1000000);
    max_stage = 2;
}

void wm_maximize_frame_done(void) {
    if (max_stage != 2) return;
    max_shown_ms = (unsigned)((sys_monotonic_ns() - max_ask_ns) / 1000000);
    max_stage = 0;
    max_count++;
    if (max_shown_ms > 100)   // a slow one only: the ring is evidence, not a trace
        wm_logf("wm: slow maximize/restore: client presented after %ums, on screen "
                "after %ums\n", max_present_ms, max_shown_ms);
}

// THE SIZE A WINDOW IS HEADING TO: a client adopts a proposed size with
// its next present, so for a frame or two after one its w/h are the OLD
// size. A restore rect taken then -- a snapped window dragged off its
// zone and straight onto the top edge -- would keep the half.
void wm_window_heading_size(const struct window *w, int *ww, int *hh) {
    *ww = w->w;
    *hh = w->h;
    if (wm_client_is_client_window(w) && w->ev_resize_w > 0 &&
        (w->client_w != w->ev_resize_w || w->client_h != w->ev_resize_h)) {
        *ww = w->ev_resize_w + wm_chrome_w(w);
        *hh = w->ev_resize_h + wm_chrome_h(w);
    }
}

static void wm_toggle_maximize(int i) {
    if (!windows[i]->resizable) return; // same rule for both entry points
    int is_client = wm_client_is_client_window(windows[i]);
    if (is_client) {
        max_ask_ns = sys_monotonic_ns();
        max_ask_pid = windows[i]->client_pid;
        max_ask_win = windows[i]->client_win;
        max_stage = 1;
    }

    // Damage the rect the window is leaving, in both directions: the
    // window is about to move and resize, and nothing else repaints the
    // desktop it uncovers.
    wm_damage_window_rect(windows[i]->x, windows[i]->y, windows[i]->w, windows[i]->h);

    if (windows[i]->state == WIN_MAXIMIZED) {
        windows[i]->x = windows[i]->saved_x; windows[i]->y = windows[i]->saved_y;
        windows[i]->state = WIN_NORMAL;
        if (is_client) {
            wm_client_send_resize(windows[i], windows[i]->saved_w - wm_chrome_w(windows[i]),
                                   windows[i]->saved_h - wm_chrome_h(windows[i]));
        } else {
            windows[i]->w = windows[i]->saved_w; windows[i]->h = windows[i]->saved_h;
        }
    } else {
        // A SNAPPED window's saved_* already holds its own rect, which is
        // where Restore must land -- not the half it was in.
        if (!windows[i]->snap) {
            windows[i]->saved_x = windows[i]->x; windows[i]->saved_y = windows[i]->y;
            wm_window_heading_size(windows[i], &windows[i]->saved_w, &windows[i]->saved_h);
        }
        windows[i]->snap = 0;
        windows[i]->state = WIN_MAXIMIZED;
        wm_geometry_maximize(windows[i]);
    }
    wm_geometry_save(windows[i]);
    WM_REDRAW();
}

// A client's own Maximize or Restore (WIN_REQ_WINDOW_STATE): the same
// toggle as the title bar's, asked as a state so a repeat does nothing.
void wm_set_maximized(int i, int on) {
    if (windows[i]->state == WIN_MINIMIZED || windows[i]->fullscreen) return;
    if ((windows[i]->state == WIN_MAXIMIZED) != (on != 0)) wm_toggle_maximize(i);
}

static void ctx_toggle_maximize_window(void *ctx) {
    int i = ctx_target(ctx);
    if (i >= 0) wm_toggle_maximize(i);
}

// Fullscreen: the whole screen, no chrome, no taskbar. The window's
// state stays what it was -- fs_prev remembers it -- so leaving lands
// back on the maximized or the saved rect. A client is PROPOSED the
// size, as for maximize; the lease (wm_scanout.c) waits until it has
// adopted it. `asked`: the client's own request, which a window that is
// not resizable gets too -- it draws its picture into the proposal, as a
// Wayland client may (a Win16 game centred on black); the person's toggle
// is for resizable windows and a fixed one that says WIN_HINT_FULLSCREEN
// (a DOS program's), which learns it from the proposal's state.
void wm_set_fullscreen(int i, int on, int asked) {
    if (i < 0 || i >= window_count) return;
    struct window *w = windows[i];
    if ((!w->resizable && !w->fullscreen_ok && !asked) || w->popup) return;
    on = on ? 1 : 0;
    if (w->fullscreen == on) return;
    int is_client = wm_client_is_client_window(w);

    wm_damage_window_rect(w->x, w->y, w->w, w->h);
    if (on) {
        w->fs_prev = w->state;
        if (w->state != WIN_MAXIMIZED && !w->snap) {
            w->saved_x = w->x; w->saved_y = w->y;
            wm_window_heading_size(w, &w->saved_w, &w->saved_h);
        }
        w->snap = 0;
        w->fullscreen = 1;
        w->x = 0; w->y = 0;
        if (is_client) wm_client_send_resize(w, screen_w, screen_h);
        else { w->w = screen_w; w->h = screen_h; }
        bring_to_front(i);
        w = windows[window_count - 1];   // the raise moved it
    } else {
        w->fullscreen = 0;
        wm_screenmode_end();   // first: its size on the desktop is no share of a game's screen
        if (w->fs_prev == WIN_MAXIMIZED) {
            w->state = WIN_MAXIMIZED;
            wm_geometry_maximize(w);
        } else {
            w->state = WIN_NORMAL;
            w->x = w->saved_x; w->y = w->saved_y;
            if (is_client)
                wm_client_send_resize(w, w->saved_w - wm_chrome_w(w), w->saved_h - wm_chrome_h(w));
            else { w->w = w->saved_w; w->h = w->saved_h; }
        }
    }
    wm_damage_window_rect(w->x, w->y, w->w, w->h);
    WM_REDRAW();
}

static void ctx_toggle_fullscreen_window(void *ctx) {
    int i = ctx_target(ctx);
    if (i >= 0) wm_set_fullscreen(i, !windows[i]->fullscreen, 0);
}

static void ctx_move_window(void *ctx) {
    int i = ctx_target(ctx);
    if (i >= 0) wm_kbdmove_start(i, 0);
}

static void ctx_size_window(void *ctx) {
    int i = ctx_target(ctx);
    if (i >= 0) wm_kbdmove_start(i, 1);
}

// Launching DISMISSES the Start menu, which is what a left-click on the
// same row does and what every desktop does when a window opens. "Add to
// desktop" deliberately does not: it is a non-launching verb, and
// Windows leaves Start up after one so you can do another.
static void ctx_open_app(void *ctx) {
    wm_shell_start_close();
    open_app((const struct gui_app *)ctx);
}
static void ctx_add_to_desktop(void *ctx) { wm_shelldesk_add_launcher(((const struct gui_app *)ctx)->app_id); }

// THE WINDOW MENU: one menu for the whole window, mirroring the
// title-bar buttons' actions rather than requiring a click to land
// exactly on one of those small squares -- which is the whole point of
// offering it as a menu at all.
//
// TWO WAYS IN, ONE IMPLEMENTATION. A right-click anywhere on the window
// opens it, and so does a LEFT-click on the title bar's app icon, which
// is what Windows' system menu and Plasma's window-menu button do. They
// used to be one call site; a second one is exactly where two copies of
// a rule stop agreeing -- Close in particular has to stay
// wm_request_close() (ASK the client) rather than close_window() (seize
// it), which is a bug this file has already shipped once.
static void ctx_restore_window(void *ctx) {
    int i = ctx_target(ctx);
    if (i < 0 || windows[i]->state != WIN_MINIMIZED) return;
    wm_window_unminimize(i);
    wm_ensure_reachable(i);
    raise_with_dialogs(i);
    WM_REDRAW();
}

int wm_window_ops_rows(int idx, struct context_menu_item *items) {
    if (idx < 0 || idx >= window_count) return 0;
    const struct window *w = windows[idx];
    if (!windows[idx]->open_seq) windows[idx]->open_seq = wm_next_open_seq();
    g_ctx_window_seq = w->open_seq;
    int n = 0;
    // A MINIMIZED window -- reachable only from its taskbar button --
    // offers the way back instead of a Minimize that would do nothing.
    // The glyphs are the caption buttons', so a row and the button it
    // stands for look alike.
    if (w->state == WIN_MINIMIZED)
        items[n++] = (struct context_menu_item){ .label = "Restore", .on_select = ctx_restore_window,
                                                 .ctx = &g_ctx_window_seq, .icon = "tb-restore" };
    else
        items[n++] = (struct context_menu_item){ .label = "Minimize", .on_select = ctx_minimize_window,
                                                 .ctx = &g_ctx_window_seq, .icon = "tb-minimize" };
    // Nothing that sizes a window it cannot see: maximizing or going
    // fullscreen from minimized would leave it resized and still hidden.
    if (w->resizable && w->state != WIN_MINIMIZED) {
        int max = w->state == WIN_MAXIMIZED;
        items[n++] = (struct context_menu_item){ .label = max ? "Restore" : "Maximize",
                                                 .on_select = ctx_toggle_maximize_window,
                                                 .ctx = &g_ctx_window_seq,
                                                 .icon = max ? "tb-restore" : "tb-maximize" };
    }
    if ((w->resizable || w->fullscreen_ok) && w->state != WIN_MINIMIZED) {
        items[n++] = (struct context_menu_item){ .label = w->fullscreen ? "Exit Fullscreen" : "Fullscreen",
                                                 .on_select = ctx_toggle_fullscreen_window,
                                                 .ctx = &g_ctx_window_seq,
                                                 .icon = w->fullscreen ? "tb-unfullscreen" : "tb-fullscreen",
                                                 .tint = UTHEME_ACT_VIEW };
    }
    // Move and Size from the keyboard (wm_kbdmove.h): grey where
    // wm_kbdmove_start() would refuse, as Windows greys them.
    {
        int fixed = w->state != WIN_NORMAL || w->fullscreen;
        items[n++] = (struct context_menu_item){ .label = "Move", .on_select = ctx_move_window,
                                                 .ctx = &g_ctx_window_seq, .accel = "Alt+F7",
                                                 .disabled = fixed };
        items[n++] = (struct context_menu_item){ .label = "Size", .on_select = ctx_size_window,
                                                 .ctx = &g_ctx_window_seq, .accel = "Alt+F8",
                                                 .disabled = fixed || !w->resizable };
    }
    // Ticked while on, as KWin's "Keep Above Others" is.
    items[n++] = (struct context_menu_item){ .label = "Always on Top", .on_select = ctx_toggle_above,
                                             .ctx = &g_ctx_window_seq, .icon = "tb-pin",
                                             .checked = w->above, .accel = "Ctrl+Super+T" };
    // Greyed when there is nothing to forget, or remembering is off.
    items[n++] = (struct context_menu_item){ .label = "Forget Saved Position",
                                             .on_select = ctx_forget_geometry,
                                             .ctx = &g_ctx_window_seq,
                                             .disabled = !wm_geometry_saved(w) };
    return n;
}

int wm_window_close_rows(int idx, struct context_menu_item *items) {
    if (idx < 0 || idx >= window_count) return 0;
    int n = 0;
    items[n++] = (struct context_menu_item){ .label = "Close", .on_select = ctx_close_window,
                                             .ctx = &g_ctx_window_seq, .icon = "tb-close",
                                             .tint = UTHEME_ACT_DANGER, .accel = "Alt+F4" };
    return n + wm_app_close_all_row(idx, items + n);
}

// Only when the app has other windows -- Windows' jump list offers
// "Close all windows" on the same terms.
int wm_app_close_all_row(int idx, struct context_menu_item *item) {
    int all = taskbar_app_windows(idx);
    if (all <= 1) return 0;
    if (!windows[idx]->open_seq) windows[idx]->open_seq = wm_next_open_seq();
    g_ctx_window_seq = windows[idx]->open_seq;
    k_snprintf(g_close_all_label, sizeof g_close_all_label, "Close all %d windows", all);
    *item = (struct context_menu_item){ .label = g_close_all_label, .on_select = ctx_close_all,
                                        .ctx = &g_ctx_window_seq, .icon = "tb-close-all",
                                        .tint = UTHEME_ACT_DANGER };
    return 1;
}

// The window menu: its controls, the pin when a taskbar button opened it
// for a window with no entry's jump list, then Close apart, as Windows'
// window menu sets it, with the key that does it.
static void window_menu(int idx, int mx, int my, int from_taskbar) {
    struct context_menu_item *items = g_window_menu;
    int n = wm_window_ops_rows(idx, items);
    if (!n) return;
    const struct gui_app *app = from_taskbar ? wm_window_entry(idx) : 0;
    if (app && app->app_id)
        items[n++] = (struct context_menu_item){ .label = taskbar_pin_label(app),
                                                 .on_select = taskbar_pin_toggle,
                                                 .ctx = (void *)app, .icon = "tb-pin" };
    items[n++] = (struct context_menu_item){ .separator = 1 };
    n += wm_window_close_rows(idx, items + n);
    context_menu_open_at(mx, my, items, n);
}

void wm_open_window_menu(int idx, int mx, int my) { window_menu(idx, mx, my, 0); }
// A button of an app with an entry opens its JUMP LIST (taskbar_jumplist.h),
// the window's controls under More; a window no entry claims, the menu.
void wm_open_taskbar_window_menu(int idx, int mx, int my) {
    const struct gui_app *app = idx >= 0 && idx < window_count ? wm_window_entry(idx) : 0;
    if (app && app->app_id) taskbar_jumplist_open(app, idx, mx, my);
    else window_menu(idx, mx, my, 1);
}

void wm_window_menu_forget(int idx) {
    if (windows[idx]->open_seq == g_ctx_window_seq &&
        (context_menu_showing(g_window_menu) || taskbar_jumplist_showing()))
        context_menu_close();
}

// Pin or unpin, and leave the Start menu UP: this changes what the menu
// shows rather than launching anything, and dismissing it would hide
// the result of the click. The sidebar gains or loses its Favourites
// folder on the next frame, which is the feedback.
static void ctx_toggle_pin(void *ctx) {
    const struct gui_app *app = (const struct gui_app *)ctx;
    if (!app || !app->app_id) return;
    int on = !start_store_is_pinned(app->app_id);
    if (on) start_store_pin(app->app_id);
    else start_store_unpin(app->app_id);
    wm_shell_pin_changed(app->app_id, on);
}

// A THUMB BUTTON GOES STRAIGHT TO THE CLIENT UNDER THE POINTER, and
// does no window management on the way: it does not raise, focus, drag,
// or touch the chrome. That is Wayland's rule for a button the
// compositor has no policy for -- and it is also what makes the button
// usable, since navigating back in a window you are already looking at
// should not reorder the desktop.
//
// DELIVERED BY POSITION, NOT BY FOCUS, which is what both Windows
// (mouse messages go to the window under the cursor) and Wayland
// (pointer focus IS the surface under the pointer) do.
//
// THE PRESS ARMS content_pressed, as the right button's does, so its
// release goes to the window that heard the press -- and is a chord's
// partial release when another button is still held there.
void wm_handle_thumb_button(int mx, int my, unsigned btn) {
    // The strip is drawn over any window reaching under it, so it takes
    // the press first, as wm_handle_left_click() lets it: it is the shell's
    // (a middle press opens a new window there; the tray hears nothing).
    if (wm_shellbar_at(mx, my)) {
        wm_shellbar_press(mx, my, btn);
        return;
    }
    if (taskbar_band_hit(mx, my) && !wm_top_covers_screen()) return;
    if (btn == WIN_MOUSE_BTN_MIDDLE && wm_title_tab_middle_press(mx, my)) return;
    const int *zorder = wm_stacking(0);
    for (int z = window_count - 1; z >= 0; z--) {
        int i = zorder[z];
        struct window *w = windows[i];
        if (w->state == WIN_MINIMIZED) continue;
        if (!uui_hit(w->x, w->y, w->w, w->h, mx, my)) continue;
        if (wm_dialog_blocker(i) >= 0) return;   // a modal owner takes nothing
        // CONTENT ONLY. A press on the title bar or a border is chrome,
        // and the client has no business hearing about it.
        int cx = mx - window_content_x(w), cy = my - window_content_y(w);
        if (cx < 0 || cy < 0 || cx >= w->w || cy >= w->h) return;
        if (wm_client_is_client_window(w)) {
            wm_press_arm(i, btn, mx, my);
            wm_client_send_mouse(w, WIN_EV_MOUSE_DOWN, mx, my, btn);
        }
        return;   // the topmost window here takes it, hit or not
    }
    wm_shelldesk_press(mx, my, btn);
}

// Arms the content press on windows[fi] for `bit`, or joins the one held
// there. A press still recorded on ANOTHER window is one whose buttons all
// came up in this same sample, its release not yet handled: it ends now,
// or that window never hears its MOUSE_UP.
int content_press_x, content_press_y;

void wm_press_arm(int fi, unsigned bit, int mx, int my) {
    struct window *o = wm_ref_get(content_pressed);
    if (o && o != windows[fi]) {
        wm_client_send_mouse(o, WIN_EV_MOUSE_UP, mx, my, 0);
        o = 0;
    }
    if (!o) { content_press_x = mx; content_press_y = my; }
    content_pressed_btn = o ? (content_pressed_btn | (int)bit) : (int)bit;
    content_pressed = wm_ref_of(windows[fi]);
}

// A CHORD IS ONE PRESS, AND IT BELONGS TO THE WINDOW THAT HAS IT: a
// button pressed while another is held on a client goes to THAT client,
// wherever the pointer is, and joins the press -- X11's and Wayland's
// implicit grab, which lasts until every button is up. None of the WM's
// own meaning for it (a raise, the window menu, a click on another
// window): that window would hear a press whose release went elsewhere,
// and the first one's release would never come. A WM-drawn window takes
// a left-only press, so another button is swallowed while it lasts.
unsigned wm_press_join(int mx, int my, unsigned downs, uint8_t buttons) {
    // A modal overlay takes what a held press would: the WM's own paths
    // decide (the left's reaches the overlay, the others are dropped).
    struct window *w = wm_ref_get(content_pressed);
    if (!downs || !w || wm_overlay_modal_open()) return 0;
    if (!((unsigned)buttons & (unsigned)content_pressed_btn)) return 0;   // that press is over
    if (!wm_client_is_client_window(w)) return downs;
    for (unsigned bit = 1; bit <= WIN_MOUSE_BTN_EXTRA; bit <<= 1) {
        if (!(downs & bit)) continue;
        content_pressed_btn |= (int)bit;
        wm_client_send_mouse(w, WIN_EV_MOUSE_DOWN, mx, my, bit);
    }
    return downs;
}

// THE START MENU STAYS UP UNDER ITS OWN ROW'S MENU, as on Windows: naming it
// the popup's parent is what stops context_menu_open_at()'s close_others()
// taking it down. A row that LAUNCHES still dismisses it (ctx_open_app),
// because opening a window is what closes Start everywhere else.
void wm_start_row_menu(struct gui_app *app, int mx, int my) {
    static struct context_menu_item item[4];
    wm_overlay_set_parent("start");
    item[0] = (struct context_menu_item){ .label = "Open", .on_select = ctx_open_app, .ctx = app,
                                          .icon = "tb-open", .tint = UTHEME_ACT_NAV };
    // PIN IS A TOGGLE WITH TWO NAMES, not a checkmark: the row says what the
    // click will DO, which is how Windows and KDE both word this. A ticked
    // "Pinned" would need a second click to discover what it means.
    item[1] = (struct context_menu_item){
        .label = start_store_is_pinned(app->app_id) ? "Unpin from Start" : "Pin to Start",
        .on_select = ctx_toggle_pin, .ctx = app, .icon = "tb-pin" };
    item[2] = (struct context_menu_item){ .label = taskbar_pin_label(app), .on_select = taskbar_pin_toggle,
                                          .ctx = app, .icon = "tb-pin" };
    item[3] = (struct context_menu_item){ .label = "Add to desktop", .on_select = ctx_add_to_desktop,
                                          .ctx = app, .icon = "tb-desktop-add", .tint = UTHEME_ACT_CREATE };
    context_menu_open_at(mx, my, item, 4);
}

void wm_handle_right_click(int mx, int my) {
    if (wm_setup_hold_active()) return;
    // The emoji picker's own: a cell's skin tones, not a dismissal.
    if (emoji_picker_right_click(mx, my)) return;
    // A row's own menu -- a jump list's file -- rather than a dismissal.
    if (context_menu_secondary(mx, my)) return;
    // A right-click always resolves to at most one popup -- close
    // whatever's already open before deciding what (if anything) the
    // new click should show, so right-clicks never stack menus.
    if (wm_shell_press()) return;
    // A right-click anywhere dismisses a popup, as a menu does -- but the
    // shell's Start, a window, only from outside it: asked before it closes.
    {
        int owner = wm_client_popup_owner();
        int in = owner ? wm_client_popup_route(owner, mx, my) : 0;
        wm_overlay_close_others(in && wm_shell_start_up() ? "start" : 0);
        // And a client's popup, by the same rule as the primary button --
        // see wm_handle_left_click().
        if (owner && !in) {
            wm_client_popups_dismiss(owner);
            return;
        }
    }

    if (wm_shellbar_at(mx, my)) {
        wm_shellbar_press(mx, my, 0x2);
        return;
    }
    if (taskbar_band_hit(mx, my) && !wm_top_covers_screen()) return;

    const int *zorder = wm_stacking(0);
    for (int z = window_count - 1; z >= 0; z--) {
        int i = zorder[z];
        struct window *w = windows[i];
        if (w->state == WIN_MINIMIZED) continue;
        if (!uui_hit(w->x, w->y, w->w, w->h, mx, my)) continue;

        // BLOCKED BY A MODAL DIALOG, exactly as the primary button is
        // (wm_handle_left_click()). A secondary click that still opened
        // the app's context menu would be a live control on a window
        // whose every other control is refused.
        int blocker = wm_dialog_blocker(i);
        if (blocker >= 0) {
            bring_to_front(blocker);
            WM_REDRAW();
            return;
        }

        // THE CONTENT AREA BELONGS TO THE CLIENT, THE FRAME BELONGS TO
        // THE WM. A secondary click inside a client's own pixels is
        // delivered to it as WIN_EV_MOUSE_DOWN with button bit 0x2,
        // exactly as the primary one is; the window menu stays on the
        // title bar, the app icon, the border, the taskbar button and
        // Alt+F4. That is the split Windows, X11 and Wayland all make --
        // a right-click in Notepad's text area opens Notepad's menu, not
        // the system menu -- and this used to be the one place SaunaOS
        // was the outlier, seizing the button over the whole window and
        // leaving a client with no secondary click at all.
        //
        // What it COSTS, stated plainly: the window menu is no longer
        // reachable from the middle of an app's window. Four other ways
        // in remain (above), which is the same bargain every real
        // desktop makes.
        if (wm_client_is_client_window(w) &&
            uui_hit(window_content_x(w), window_content_y(w),
                     window_content_w(w), window_content_h(w), mx, my)) {
            bring_to_front(i);
            int fi = window_count - 1;
            // Armed exactly like the left button's press, or the
            // MOUSE_UP below would never be sent -- see the same
            // reasoning in wm_handle_left_click().
            // A CHORD JOINS the press held on this window rather than
            // replacing it, or the left button's release would never
            // reach the client (wm_internal.h's content_pressed_btn).
            wm_press_arm(fi, 0x2, mx, my);
            wm_client_send_mouse(windows[fi], WIN_EV_MOUSE_DOWN, mx, my, 2);
            WM_REDRAW();
            return;
        }

        wm_open_window_menu(i, mx, my);
        return;
    }

    wm_shelldesk_press(mx, my, 0x2);   // nothing else claimed it: the desktop's, whose menu is its own
}

// Pulls a window back to where its title bar can be grabbed again.
//
// Dragging may leave a window with its title bar off the side or
// entirely BEHIND the taskbar (both deliberate -- see the clamp in
// wm_update_drag_resize()). Windows and KDE allow the same, and both
// have keyboard escapes for it (Alt+Space then Move, Win+arrow). This
// desktop has neither, so without this a window pushed under the
// taskbar would be visible only as a taskbar button and impossible to
// move ever again.
//
// Called when a taskbar button activates a window -- that button is the
// one handle such a window still has. A window that is already
// reachable is left exactly where it is, including one deliberately
// hanging off an edge: the clamps below only bite past the point where
// nothing grabbable is left.
int wm_ensure_reachable(int idx) {
    if (idx < 0 || idx >= window_count) return 0;
    struct window *w = windows[idx];

    int keep = ugfx_char_w() * 8;
    if (keep > w->w) keep = w->w;

    struct urect wa;   // the title bar stays clear of the taskbar, on any edge
    wm_workarea(&wa);
    int min_x = wa.x + keep - w->w;
    int max_x = wa.x + wa.w - keep;
    int max_y = wa.y + wa.h - WM_TITLEBAR_H;

    int nx = w->x, ny = w->y;
    if (nx < min_x) nx = min_x;
    if (nx > max_x) nx = max_x;
    if (ny < wa.y) ny = wa.y;
    if (ny > max_y) ny = max_y;

    if (nx == w->x && ny == w->y) return 0; // already reachable, leave it

    wm_damage_window_rect(w->x, w->y, w->w, w->h); // vacated
    w->x = nx;
    w->y = ny;
    wm_damage_window_rect(w->x, w->y, w->w, w->h); // arrived
    return 1;
}

// --- the interactive resize's ask ------------------------------------
//
// A client owns its buffer, so the WM cannot simply widen its window:
// it proposes a size and the client answers (abi/win_proto.h). What
// makes that feel like Windows' and KDE's live resize rather than a
// rubber-band outline is doing it DURING the drag -- and what keeps it
// from drowning a slow app is that only one proposal is outstanding.

// A proposal is with the client until it acks, and ignoring one is
// legal, so an unanswered proposal cannot be allowed to take the grip
// with it.
#define RESIZE_ACK_TIMEOUT_TICKS (USER_HZ / 2)

// The window the ask names, as its index now, or -1.
static int resize_ask_target(void) { return wm_ref_idx(resize_asked); }

// Send the next proposal, if the drag has asked for a size the client
// has not been told about and nothing is outstanding.
static void resize_pump(void) {
    int idx = resize_ask_target();
    if (idx < 0 || resize_want_w <= 0) return;
    if (resize_want_w == resize_sent_w && resize_want_h == resize_sent_h) return;
    // A PROPOSAL FOR THE SIZE IT ALREADY IS IS NOT A RESIZE. The press
    // that begins a drag is itself a motion, with a delta of zero, so
    // this is the first thing a drag would otherwise ask for -- and the
    // answer is a present that changes nothing, which is the one thing
    // the pacing below cannot use.
    if (resize_want_w == windows[idx]->client_w &&
        resize_want_h == windows[idx]->client_h) {
        resize_sent_w = resize_want_w;
        resize_sent_h = resize_want_h;
        return;
    }
    if (resize_inflight && sys_ticks() - resize_sent_tick < RESIZE_ACK_TIMEOUT_TICKS)
        return;

    wm_client_send_resize(windows[idx], resize_want_w, resize_want_h);
    resize_asks++;
    resize_sent_w = resize_want_w;
    resize_sent_h = resize_want_h;
    resize_inflight = 1;
    resize_sent_tick = sys_ticks();
}

// THE CLIENT HAS SHOWN THE SIZE IT WAS ASKED FOR. Called from the
// PRESENT that adopts it, not from the ack -- and that distinction is
// the whole measurement. A client acks a proposal the moment it gets
// one, from inside uapp's event handler, and only then draws; so the
// ack times a syscall round trip (a few ms for anything) while the
// present times what the user actually waits for. Pacing on it is also
// what Wayland does: a compositor waits for the COMMIT, not for the
// ack_configure.
void wm_resize_shown(int idx, int size_changed) {
    if (idx != resize_ask_target()) return;

    // CLEARED BY ANY PRESENT, not only by one that changed the size. A
    // client may present for its own reasons, and it may answer a
    // proposal with a size the server clamped to what it already had --
    // and a rule that waited for a CHANGE would then wait forever, with
    // the drag's remaining sizes queued behind it. Sending the next
    // proposal a frame early is harmless; never sending it is a wedged
    // drag.
    resize_inflight = 0;

    // The MEASUREMENT still needs a real one, or an unrelated repaint
    // arriving late would read as the client lagging.
    if (!size_changed) { resize_pump(); return; }
    resize_lag_ms = (unsigned)((sys_ticks() - resize_sent_tick) * (1000 / USER_HZ));
    windows[idx]->resize_lag_ms = resize_lag_ms;

    // ONE STRIKE, AND NO WAY BACK WITHIN THE DRAG. A client that missed
    // one deadline will miss the next -- the cost is its own repaint --
    // and a window alternating between following the pointer and being
    // an outline mid-drag would be worse than either. The next drag
    // re-reads the setting and starts live again.
    struct window *rw = wm_ref_get(resizing);
    if (resize_auto && rw && resize_lag_ms > RESIZE_AUTO_LAG_MS) {
        resize_auto = 0;
        resize_outline_mode = 1;
        drag_outline_set(rw, rw->x, rw->y, rw->w, rw->h);
        wm_logf("wm: resize fell back to an outline -- the window took %ums "
                "to become the size it was asked for\n", resize_lag_ms);
    }
    resize_pump();
}

// Point the ask at a window and give it a size. `w`/`h` are CONTENT
// pixels -- a client knows nothing about chrome.
void wm_resize_client(int idx, int w, int h);

static void resize_ask(int idx, int w, int h) {
    if (idx != resize_ask_target()) {
        resize_asked = wm_ref_of(windows[idx]);
        resize_sent_w = resize_sent_h = -1;
        resize_inflight = 0;
    }
    resize_want_w = w;
    resize_want_h = h;
    resize_pump();
}

// **A WINDOW CAN BE RESIZED WITHOUT A POINTER.** `gui resize` reaches
// this; nothing else does. It exists because a test had no way to
// resize a window at all -- dragging the grip needs a real pointer the
// compositor tracks across frames, which is exactly the case gui_debug's
// injected input cannot drive -- so every resize behaviour on the client
// side was untestable, which is how a broken one shipped.
//
// The SAME resize_ask() the grip uses, so this drives the real path
// (propose, the client answers, adopt) rather than a second one.
void wm_resize_client(int idx, int w, int h) {
    if (idx < 0 || idx >= window_count) return;
    if (!wm_client_is_client_window(windows[idx])) return;
    resize_ask(idx, w, h);
}

int wm_ptr_x, wm_ptr_y;
uint8_t wm_ptr_buttons;

static void unsnap_for_drag(int mx, int my) {
    struct window *w = wm_ref_get(dragging);
    if (!w) return;
    int along = mx - w->x, was_w = w->w > 0 ? w->w : 1;
    int to_w = w->saved_w;
    int di = wm_ref_idx(dragging);
    if (w->state == WIN_MAXIMIZED) wm_set_maximized(di, 0);
    else wm_snap_window(di, 0);
    w->x = mx - along * to_w / was_w;
    w->y = my - drag_off_y;
    drag_off_x = mx - w->x;
    drag_unsnap = 0;
    WM_REDRAW();
}

void wm_update_drag_resize(int mx, int my, uint8_t buttons) {
    wm_ptr_x = mx;
    wm_ptr_y = my;
    wm_ptr_buttons = buttons;
    // A KEYBOARD MOVE OR SIZE IS THIS DRAG WITH THE BUTTON HELD FOR IT
    // (wm_kbdmove.h); everything below reads `buttons` for the drag alone.
    wm_kbdmove_tick(mx, my);
    if (wm_kbdmove_holds()) buttons |= 0x1;
    if (wm_ref_get(dragging) && (buttons & 0x1) && (drag_unsnap || drag_hold)) {
        int dx = mx - drag_press_x, dy = my - drag_press_y;
        if (dx * dx + dy * dy >= UNSNAP_SLOP * UNSNAP_SLOP) {
            drag_hold = 0;
            if (drag_unsnap) unsnap_for_drag(mx, my);
        }
    }
    struct window *dw = wm_ref_get(dragging);
    if (dw && !((drag_unsnap || drag_hold) && (buttons & 0x1))) {
        if (buttons & 0x1) {
            struct window *w = dw;
            // THE DROP TARGETS: an edge, a corner or the top, shown as the
            // preview while the pointer is there (wm_snap.h).
            wm_snap_preview(w->resizable && !w->popup && !w->fullscreen ? wm_snap_zone_at(mx, my) : 0);
            int nx = mx - drag_off_x;
            int ny = my - drag_off_y;

            // A window may hang off the left, right and bottom edges,
            // the way it can on Windows and KDE -- partially hiding a
            // window is a normal thing to want, and the old clamp
            // (fully on screen, always) made it impossible. What is
            // still enforced is that the window stays REACHABLE:
            //
            //  - enough of the title bar stays on screen to grab it
            //    back, horizontally;
            //  - the title bar never goes above the top edge, so it can
            //    never be dragged somewhere the pointer cannot follow.
            //    Windows enforces the same asymmetry, and for the same
            //    reason: every other edge can be recovered by dragging
            //    the title bar, but the title bar cannot recover
            //    itself.
            //  - dragged DOWN, the window slides UNDER the taskbar --
            //    the taskbar is drawn last, so it is already on top;
            //    what used to stop this was purely this clamp. The
            //    window stays reachable from its taskbar button even
            //    when the title bar itself is behind the taskbar, which
            //    is exactly the bargain Windows and KDE make.
            //
            // Font-derived rather than a pixel constant, per
            // docs/gui-guidelines.md -- at 14pt this is ~64px of
            // grabbable title bar.
            int keep = ugfx_char_w() * 8;
            if (keep > w->w) keep = w->w; // a very narrow window stays whole

            int min_x = keep - w->w;             // mostly off the LEFT
            int max_x = screen_w - keep;         // mostly off the RIGHT
            int max_y = screen_h - WM_TITLEBAR_H; // down BEHIND the taskbar

            // ...but never UNDER a strip on the top edge: a title bar
            // there could not be grabbed again.
            struct urect wa;
            wm_workarea(&wa);
            if (w->desklet) {
                wm_desklet_drag(w, mx, my, &nx, &ny);   // no title bar to fetch it back by: all on the screen
            } else {
                if (nx < min_x) nx = min_x;
                if (nx > max_x) nx = max_x;
                if (ny < wa.y) ny = wa.y;
                if (ny > max_y) ny = max_y;
            }

            // CLAMPED FIRST, whichever is shown. An outline that
            // wandered somewhere the window may not go would be lying
            // about where the window will land.
            if (move_outline_mode && !w->desklet) {
                drag_outline_set(w, nx, ny, w->w, w->h);
            } else if (nx != w->x || ny != w->y) {
                // Only a real move: this runs every pass while the title
                // is held, and a still or edge-clamped window asked for
                // a full-screen frame of nothing each time.
                w->x = nx;
                w->y = ny;
                WM_REDRAW();
            }
        } else {
            // RELEASED: the window goes where the outline was -- or into
            // the zone the pointer let go over.
            uint16_t zone = wm_snap_preview_zone();
            wm_snap_preview(0);
            if (move_outline_mode && wm_ref_is(drag_outline_win, dw)) {
                struct window *w = dw;
                wm_damage_window_rect(w->x, w->y, w->w, w->h);   // vacated
                w->x = drag_outline_x;
                w->y = drag_outline_y;
                wm_damage_window_rect(w->x, w->y, w->w, w->h);   // arrived
                drag_outline_clear();
            }
            int was = wm_ref_idx(dragging);
            dragging = WM_REF_NONE;
            if (windows[was]->desklet) wm_desklet_moved(was);   // its host saves where it is
            else if (zone == WM_SNAP_MAXIMIZE) wm_set_maximized(was, 1);
            else if (zone) wm_snap_window_assisted(was, zone);
            else wm_geometry_save(windows[was]);   // a snap or maximize saves itself
        }
    }

    struct window *rsw = wm_ref_get(resizing);
    if (rsw) {
        struct window *w = rsw;
        int ri = wm_ref_idx(resizing);
        int is_client = wm_client_is_client_window(w);

        if (buttons & 0x1) {
            int dx = mx - resize_start_mx;
            int dy = my - resize_start_my;
            int neww = w->w, newh = w->h;
            int newx = w->x, newy = w->y;
            int min_w = MIN_CONTENT_W + wm_chrome_w(w);
            if (window_has_chrome(w) && min_w < title_least_w()) min_w = title_least_w();
            int min_h = MIN_CONTENT_H + wm_chrome_h(w);

            if (resize_edges & WM_EDGE_RIGHT) {
                neww = resize_start_w + dx;
                if (neww < min_w) neww = min_w;
                if (w->x + neww > screen_w) neww = screen_w - w->x;
            }
            // THE OPPOSITE EDGE IS THE ANCHOR, so the minimum size and
            // the screen edge both clamp the ORIGIN, not the extent: a
            // left drag that has hit the minimum must stop moving x, or
            // the window walks away while staying the same size.
            if (resize_edges & WM_EDGE_LEFT) {
                int right = resize_start_x + resize_start_w;
                newx = resize_start_x + dx;
                if (newx < 0) newx = 0;
                if (right - newx < min_w) newx = right - min_w;
                neww = right - newx;
            }
            if (resize_edges & WM_EDGE_BOTTOM) {
                newh = resize_start_h + dy;
                if (newh < min_h) newh = min_h;
                struct urect wa;
                wm_workarea(&wa);
                if (w->y + newh > wa.y + wa.h) newh = wa.y + wa.h - w->y;
            }
            if (resize_edges & WM_EDGE_TOP) {
                int bottom = resize_start_y + resize_start_h;
                newy = resize_start_y + dy;
                // Never above the top of the screen -- the same rule the
                // title-bar drag above enforces, and for the same
                // reason: a title bar the pointer cannot reach cannot
                // recover itself.
                struct urect wa;
                wm_workarea(&wa);
                if (newy < wa.y) newy = wa.y;
                if (bottom - newy < min_h) newy = bottom - min_h;
                newh = bottom - newy;
            }

            // The window MOVES as it sizes, and a client sizes itself a
            // frame or two later (resize_pump()), so the anchored edge
            // can visibly lag on a slow client. `desktop.resize_mode =
            // outline` is the answer for anyone it bothers.
            if (!resize_outline_mode && (newx != w->x || newy != w->y)) {
                wm_damage_window_rect(w->x, w->y, w->w, w->h);
                w->x = newx;
                w->y = newy;
                wm_damage_window_rect(w->x, w->y, w->w, w->h);
                WM_REDRAW();
            }

            if (resize_outline_mode) {
                // The window keeps its size; the outline says what it
                // will become. A non-client window is outlined too --
                // the setting is about what a DRAG looks like, and the
                // WM owning those pixels is no reason to answer
                // differently.
                drag_outline_set(w, newx, newy, neww, newh);
            } else if (is_client) {
                // ASK, every step of the drag. The window changes size
                // when the client presents a frame at the new one, so it
                // follows the pointer at the client's own latency
                // instead of jumping on release.
                resize_ask(ri, neww - wm_chrome_w(w), newh - wm_chrome_h(w));
            } else {
                w->w = neww;
                w->h = newh;
                WM_REDRAW();
            }
        } else {
            // RELEASED. In outline mode this is the only size anyone is
            // told about; otherwise the last size asked for is already
            // queued, and the ask outlives the drag on purpose -- a
            // client still answering the previous proposal gets the
            // final one when it does.
            if (resize_outline_mode && wm_ref_is(drag_outline_win, w)) {
                int fw = drag_outline_w, fh = drag_outline_h;
                int fx = drag_outline_x, fy = drag_outline_y;
                drag_outline_clear();
                // THE ORIGIN LANDS FIRST, and for a client it lands even
                // though the size arrives later -- a left/top drag moved
                // the outline, and leaving x behind would put the window
                // back where the drag started.
                if (fx != w->x || fy != w->y) {
                    wm_damage_window_rect(w->x, w->y, w->w, w->h);
                    w->x = fx;
                    w->y = fy;
                    wm_damage_window_rect(w->x, w->y, w->w, w->h);
                    WM_REDRAW();
                }
                if (is_client) {
                    resize_ask(ri, fw - wm_chrome_w(w), fh - wm_chrome_h(w));
                } else {
                    wm_damage_window_rect(w->x, w->y, w->w, w->h);
                    w->w = fw;
                    w->h = fh;
                    wm_damage_window_rect(w->x, w->y, w->w, w->h);
                    WM_REDRAW();
                }
            } else if (is_client) {
                resize_pump();
            }
            // REMEMBERED NOW, not at close: a crash keeps it. A client's
            // size is the last one asked for, which it has not drawn yet.
            if (is_client && resize_want_w > 0)
                wm_geometry_save_size(w, resize_want_w + wm_chrome_w(w), resize_want_h + wm_chrome_h(w));
            else
                wm_geometry_save(w);
            resizing = WM_REF_NONE;
        }
    }

    struct window *cpw = wm_ref_get(content_pressed);
    if (cpw) {
        struct window *w = cpw;
        if (wm_dnd_off_desk()) mx = my = -32000;   // on none of its icons, whatever covers them
        // The buttons that ARMED this press are the ones whose release
        // ends it -- see wm_internal.h's content_pressed_btn. One of a
        // chord coming up is its own MOUSE_UP, naming those STILL held.
        unsigned held = (unsigned)buttons & (unsigned)content_pressed_btn;
        if (held && held != (unsigned)content_pressed_btn) {
            wm_client_send_mouse(w, WIN_EV_MOUSE_UP, mx, my, held);
            content_pressed_btn = (int)held;
        }
        if (held) {
            // The drag as MOUSE_MOVE with the button held, so the
            // client's widgets re-hit-test and un-press off a control.
            wm_client_send_mouse(w, WIN_EV_MOUSE_MOVE, mx, my,
                                  (unsigned)content_pressed_btn);
        } else {
            // The release COMMITS a click; a press dragged off its control
            // was cleared by the moves above (docs/gui-guidelines.md).
            wm_client_send_mouse(w, WIN_EV_MOUSE_UP, mx, my, 0);
            content_pressed = WM_REF_NONE;
            if (wm_damage_pending()) WM_REDRAW();   // as the press
        }
    }
}

// Drives title_btn_pressed_active while a title-bar button is armed
// (wm_ref_get(title_btn_armed_win)), and fires its action on release -- see
// wm_internal.h's comment on title_btn_armed_win for the full contract.
// Mirrors wm_update_drag_resize()'s content_pressed handling above:
// every tick while held, recompute whether the cursor is still over the
// armed button (only redraw when that actually changes); on release,
// commit the action if it's still over the button, cancel silently if
// not.
static struct wm_ref g_mid_win;   // the window a middle press armed a tab of (none: zero)
static int g_mid_tab = -1;

int wm_title_tab_middle_press(int mx, int my) {
    int kind = -1, i = title_btn_hit_test(mx, my, &kind);
    if (i < 0 || (kind != 3 && kind != 4)) return 0;
    if (wm_dialog_blocker(i) >= 0) return 1;   // a modal owner takes nothing, its tabs included
    if (!tab_in_bar(windows[i], title_tab_idx)) return 1;
    g_mid_win = wm_ref_of(windows[i]);
    g_mid_tab = title_tab_idx;
    return 1;
}

void wm_title_tab_middle_update(int mx, int my, uint8_t buttons) {
    struct window *w = wm_ref_get(g_mid_win);
    if (!w || (buttons & WIN_MOUSE_BTN_MIDDLE)) return;
    int tab = -1, kind = title_tab_hit(w, mx, my, &tab);
    if ((kind == 3 || kind == 4) && tab == g_mid_tab && tab_in_bar(w, tab)) wm_client_send_tab(w, tab, WIN_TAB_CLOSE);
    g_mid_win = WM_REF_NONE;
    g_mid_tab = -1;
}

void wm_update_title_btn_press(int mx, int my, uint8_t buttons) {
    int ai = wm_ref_idx(title_btn_armed_win);
    if (ai < 0) return;
    struct window *w = windows[ai];
    int now_over = title_btn_at(w, mx, my) == title_btn_armed_kind;
    if (title_btn_armed_kind >= 4) {   // a tab's close box, or the "+"
        int tab = -1;
        now_over = title_tab_hit(w, mx, my, &tab) == title_btn_armed_kind &&
                   (title_btn_armed_kind == 5 || tab == title_tab_idx);
    }

    if (buttons & 0x1) {
        if (now_over != title_btn_pressed_active) {
            title_btn_pressed_active = now_over;
            damage_title_buttons(ai);
            WM_REDRAW();
        }
        return;
    }

    // Released -- commit if still over the button, otherwise this was a
    // press-then-drag-off cancel and nothing happens. The pressed look is
    // damaged FIRST: a close moves the window out from under `ai`.
    damage_title_buttons(ai);   // the pressed look leaves
    if (now_over && title_btn_armed_kind >= 4) {
        if (title_btn_armed_kind == 5) bring_to_front(ai);   // a new tab is to be used
        wm_client_send_tab(w,
                           title_btn_armed_kind == 5 ? -1 : title_tab_idx,
                           title_btn_armed_kind == 5 ? WIN_TAB_NEW : WIN_TAB_CLOSE);
    } else if (now_over) {
        int idx = ai;
        if (title_btn_armed_kind == 0) {
            wm_window_minimize(idx);
        } else if (title_btn_armed_kind == 1) {
            // A fixed-size window gets a disabled maximize button: focus the window like any other
            // click on it, but don't touch its geometry.
            // wm_toggle_maximize() enforces that itself, and is shared
            // with the context menu's Maximize/Restore item.
            wm_toggle_maximize(idx);
            bring_to_front(idx);
        } else {
            // A client's window is the CLIENT's to close: it may have
            // unsaved state, and the WM tearing it down behind the
            // process's back would leave that process drawing into a
            // buffer that is no longer on screen. So the X is a
            // request (WIN_EV_CLOSE), and the client answers with
            // WIN_REQ_DESTROY -- the same polite-close handshake every
            // real windowing system uses.
            //
            // A client that ignores it keeps its window, which is the
            // honest consequence of the handshake. Force-closing an
            // unresponsive client needs a "not responding" timeout and
            // a way to kill the process, neither of which exists yet --
            // see docs/roadmap/roadmap.md's Milestone 41.
            //
            // That whole decision now lives in wm_request_close() rather
            // than here, because the X button was not the only way a
            // user closes a window and the other ways were not honouring
            // it. May shift windows[] -- nothing below may touch
            // windows[idx] again.
            wm_request_close(idx);
        }
    }

    title_btn_armed_win = WM_REF_NONE;
    title_btn_armed_kind = -1;
    title_btn_pressed_active = 0;
    WM_REDRAW();
}

struct wm_ref content_hover_win;

// Tells the window under the cursor that it's hovered, and the one the
// cursor just left that it isn't.
//
// Deliberately delivered to the topmost window under the cursor whether
// or not it has focus. A control that stays inert until you've clicked its
// window first is exactly the deadness hover exists to remove.
// Is the bare desktop under the point -- no overlay, taskbar or window
// on top of it? The desktop's hover wash asks, and nothing else must
// light an icon through a window.
int wm_point_on_desktop(int mx, int my) {
    if (wm_overlay_under(mx, my)) return 0;
    if (taskbar_band_hit(mx, my) && !wm_top_covers_screen()) return 0;
    const int *zorder = wm_stacking(0);
    for (int z = window_count - 1; z >= 0; z--) {
        int i = zorder[z];
        const struct window *w = windows[i];
        if (w->state == WIN_MINIMIZED) continue;
        if (uui_hit(w->x, w->y, w->w, w->h, mx, my)) return 0;
    }
    return 1;
}

void wm_update_content_hover(int mx, int my, uint8_t buttons) {
    // While anything is held or armed, the press visual owns the
    // feedback and hover must not fight it -- same deference
    // wm_update_title_hover() shows title_btn_armed_win.
    //
    // A HELD BUTTON FREEZES THE HOVERED WINDOW -- no leave, no enter --
    // Wayland's implicit grab. A leave mid-press reaches a client as a
    // move to (-1,-1) with NO button held, which reads as a release and
    // ends any drag it was tracking. The release re-runs this.
    if ((buttons & 0x1) || wm_ref_get(content_pressed) ||
        wm_ref_get(dragging) || wm_ref_get(resizing) || wm_ref_get(title_btn_armed_win))
        return;

    int now = -1;
    // UNDER AN OVERLAY, NO WINDOW IS HOVERED: the menu or panel is on top
    // and takes the pointer, as a client's own popup already does (below).
    if (!wm_overlay_under(mx, my)) {
        // While a client has a popup up, motion reaches only ITS
        // surfaces (the grab, abi/win_proto.h): sliding along its menu
        // bar still switches menus, but nothing else lights up.
        int owner = wm_client_popup_owner();
        // THE STRIP THE SHELL'S: over it, its surface is hovered -- or, with no
        // shell, nothing is -- and no window reaching under it.
        int on_bar = wm_shellbar_at(mx, my);
        int bar = on_bar ? wm_shellbar_target() : -1;
        if (bar >= 0 && (!owner || windows[bar]->client_pid == owner)) now = bar;
        const int *zorder = wm_stacking(0);
        for (int z = on_bar ? -1 : window_count - 1; z >= 0; z--) {
            int i = zorder[z];
            struct window *w = windows[i];
            if (w->state == WIN_MINIMIZED) continue;
            if (!uui_hit(w->x, w->y, w->w, w->h, mx, my)) continue;
            if (owner && w->client_pid != owner) break;
            if (w->shell == WM_SHELL_START && context_menu_open) break;   // Start under its own row's menu
            // Over this window, but the title bar isn't app content -- and a
            // window without toywm's frame has none: its top rows are the
            // client's (w16's 3.1 caption and resize border).
            if (w->popup || !window_has_chrome(w) || my >= window_content_y(w)) now = i;
            break; // topmost hit wins either way -- windows below are covered
        }
        if (now < 0 && wm_shelldesk_at(mx, my)) {
            int desk = wm_shelldesk_target();
            if (!owner || windows[desk]->client_pid == owner) now = desk;
        }
    }

    struct window *prev = wm_ref_get(content_hover_win);
    if ((now >= 0 ? windows[now] : 0) != prev) {
        // The window being left hears (-1,-1) so it can clear its own
        // hover state; without this a control stays lit after the
        // cursor has moved on, which looks like a stuck highlight.
        if (prev) {
            // A move to (-1,-1) in its own coordinates, which its
            // widgets hit-test as "nothing" and clear their highlight from.
            if (wm_client_is_client_window(prev)) {
                wm_client_send_mouse(prev, WIN_EV_MOUSE_MOVE,
                                      window_content_x(prev) - 1,
                                      window_content_y(prev) - 1, 0);
            }
        }
        content_hover_win = now >= 0 ? wm_ref_of(windows[now]) : WM_REF_NONE;
    }

    if (now < 0) return;
    struct window *w = windows[now];
    // **A BLOCKED WINDOW GETS NO MOTION EITHER**, and that is not
    // tidiness: hover is the only thing that tells a person a control is
    // live, so an owner whose menu bar still highlighted under the
    // cursor while refusing every click would be advertising controls
    // that do nothing. Win32 gets this free by disabling the owner HWND.
    if (wm_dialog_blocker(now) >= 0) return;
    wm_client_send_mouse(w, WIN_EV_MOUSE_MOVE, mx, my, 0);
}

// The same walk as the hover above, so a notch lands in the window whose
// controls light up and the client's pointer position is already there.
int wm_wheel_target(int mx, int my) {
    if (wm_ref_get(content_pressed)) return wm_ref_idx(content_pressed);
    // A CARD UP IS THE SHELL'S GRAB, and its strip is the shell's too: a notch
    // over the speaker steps the volume with its card open, as it did when
    // the compositor drew the tray.
    if (wm_cards_up() && wm_shellbar_at(mx, my)) return wm_shellbar_target();
    if (wm_ptrlock_in_force() || wm_client_popup_owner()) {
        int kt = wm_key_target(wm_focus_index());
        return kt >= 0 && wm_client_is_client_window(windows[kt]) ? kt : -1;
    }
    if (wm_overlay_under(mx, my)) return -1;
    if (wm_shellbar_at(mx, my)) return wm_shellbar_target();
    if (taskbar_band_hit(mx, my) && !wm_top_covers_screen()) return -1;
    const int *zorder = wm_stacking(0);
    for (int z = window_count - 1; z >= 0; z--) {
        int i = zorder[z];
        const struct window *w = windows[i];
        if (w->state == WIN_MINIMIZED || w->popup) continue;   // only a tooltip is up: it takes no input
        if (!uui_hit(w->x, w->y, w->w, w->h, mx, my)) continue;
        if (window_has_chrome(w) && my < window_content_y(w)) return -1;
        return wm_dialog_blocker(i) < 0 && wm_client_is_client_window(w) ? i : -1;
    }
    return wm_shelldesk_at(mx, my) ? wm_shelldesk_target() : -1;
}

// Recomputes title_hover_win/kind from the live mouse position -- see
// wm_internal.h's comment on title_hover_win. A no-op while a button's
// armed (the press visual owns the drawing then, not hover).
// A TITLE-BUTTON STATE CHANGE MUST DAMAGE ITS RECT, not only ask for a
// frame. `redraw_pending` alone repaints everything ONLY when nothing
// else declared damage that iteration; a client presenting a frame
// (Shapes, every tick) declares its own rect, the render is clipped to
// it, and a hover or press on that window's title bar was never
// painted -- or a highlight that had been painted never left. Seen on
// every flipping display and under KVM, where client presents are
// frequent enough to collide every time.
static void damage_title_buttons(int win) {
    if (win < 0 || win >= window_count) return;
    if (windows[win]->ntabs > 0) {   // a tab's hover lives anywhere along the bar
        wm_damage_titlebar(windows[win]);
        return;
    }
    struct btn_rects r = title_buttons(windows[win]);
    wm_damage_rect(r.min_x, r.y, (r.close_x + r.w) - r.min_x, r.h);
}

void wm_update_title_hover(int mx, int my) {
    if (wm_ref_get(title_btn_armed_win) || wm_tabdrag_held()) return;
    int kind = -1, was_tab = title_tab_idx;
    title_tab_idx = -1;
    int win = title_btn_hit_test(mx, my, &kind);
    int was = wm_ref_idx(title_hover_win);
    if (win != was || kind != title_hover_kind || title_tab_idx != was_tab) {
        damage_title_buttons(was);   // the one losing its highlight
        damage_title_buttons(win);   // the one gaining it
        title_hover_win = win >= 0 ? wm_ref_of(windows[win]) : WM_REF_NONE;
        title_hover_kind = kind;
        WM_REDRAW();
    }
}
