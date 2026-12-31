// The window manager: owns the screen once gui_main() hands off to it.
// Keeps the windows in z-order (index 0 = back, highest index =
// front/focused) and drives everything through a single event loop --
// mouse clicks, dragging, keyboard routed to the focused window, and a
// frame whenever something changes.
//
// This file holds the shared state, window lifecycle (open/close/focus)
// and wm_run()'s main loop -- the "core" a reader should start at.
// Mouse/keyboard handling is wm_input.c; all drawing is wm_render.c;
// wm_internal.h is the private glue between them.
//
// A frame repaints only its DAMAGE: every change reports the rect it
// touched (wm_damage_rect()), windows outside it are skipped, and a
// window is drawn only where it can be seen (wm_render.c, and
// docs/decisions.md's "A window is drawn only where it can be seen"). A
// WM_REDRAW() with no damage reported is a full-screen frame, charged to
// its call site (`gui frames`).
#include "wm_watch.h" // the config pollers' change counters
#include "wm_recent.h"
#include <limits.h>
#include <stdlib.h>   // free: the client widget map; realloc: the window table
#include <string.h>   // a window's title, copied to fit
#include "base/ugrow.h"
#include "wm_internal.h"
#include "wm_keep.h"
#include "wm_spawn.h"   // launches start off the frame
#include <stdio.h>      // asprintf
#include "base/ulog.h"   // ulogf: a line is one write
#include "wm_conf.h"   // writes behind: poll and drain
#include "base/uopen.h"     // uopen_exec_argv(): an entry's Exec= line as words
#include "wm_shadow.h"
#include "wm_glass.h"
#include "wm_anim.h"   // wm_damage_window_rect(): a window's rect plus its shadow
#include "wm_idle.h"
#include "wm_apps_worker.h"
#include "ui/uui_menubar.h"   // uui_menubar_icon_px(): the menus' icons warmed at start
#include "base/uworker.h"
#include "wm_background.h"
#include "wm_desklets.h"
#include "wm_shell.h"
#include "wm_cards.h"
#include "wm_dnd.h"
#include "wm_geometry.h"
#include "wm_debug.h"
#include "win_role.h"
#include "base/ustartstore.h"
#include "wm_tooltip.h"
#include "context_menu.h"
#include "crash_notice.h"
#include "wm_setup_hold.h"
#include "wm_flash.h"
#include "wm_tabdrag.h"
#include "close_batch.h"
#include "network_popup.h"
#include "drives_popup.h"
#include "battery_popup.h"
#include "wm_lid.h"
#include "wm_thermal.h"
#include "layout_popup.h"
#include "wm_switcher.h"
#include "wm_snap.h"
#include "wm_snaplayout.h"
#include "wm_notify.h"
#include "wm_overlay.h"
#include "osk.h"
#include "emoji_picker.h"
#include "wm_priv.h"
#include "wm_login.h"
#include "confirm_dialog.h"
#include "leave_page.h"
#include "desktop.h"
#include "wm_tray.h"
#include "wm_taskbar.h"
#include "wm_shellbar.h"
#include "wm_shelldesk.h"
#include "wm_showdesk.h"
#include "wm_shortcut.h"

// SUPER'S GESTURE IS ARMED ON THE PRESS AND SPENT BY ANY OTHER KEY.
// Cleared when Super goes down, set by anything pressed while it is
// held, and read on the release -- see the key loop in wm_run().
static int g_super_used;

// THE KEY ABOVE TAB, for Alt+`: keys reach the compositor already mapped
// (input-policy-design.md), so the position is matched by what that key
// types on the common layouts -- US ` ~, Nordic § ½, German ^ °,
// French ². GNOME binds the position (Above_Tab); KDE binds `.
static int switcher_app_key(int key) {
    switch (key) {
    case '`': case '~': case 0xA7: case 0xBD: case '^': case 0xB0: case 0xB2:
        return 1;
    default:
        return 0;
    }
}
#include "cursor_theme.h"
#include "kapi.h"
#include "rt/sys.h"
#include "wm_log.h"
#include "wm_rawin.h"
#include "wm_ptrlock.h"
#include "wm_kbdmove.h"
#include "wm_winview.h"   // the shell's window list: a row changed

struct window **windows = NULL;
int window_count = 0;
static int windows_cap = 0;
static int *g_stack, *g_stack_pos;   // wm_stacking()'s answers, windows_cap long
static int *g_own, *g_lay;           // ...and its scratch: each window's dialog owner and layer

static struct window **g_dead;   // retired by close_window(), freed by wm_windows_reap()
static int g_ndead, g_dead_cap;

// The slot past the end, allocated for the caller about to append.
static int spare_slot(void) {
    if (windows[window_count]) return 1;
    windows[window_count] = calloc(1, sizeof *windows[window_count]);
    if (windows[window_count]) return 1;
    sys_eprint("wm: out of memory for a window\n");
    return 0;
}

// Grows the window table by doubling, and allocates the window about to
// be appended (wm_internal.h).
int wm_windows_reserve(int n) {
    // A full table with nothing being appended has no spare slot to fill.
    if (n <= windows_cap) return window_count < windows_cap ? spare_slot() : 1;

    int cap = windows_cap ? windows_cap : WM_WINDOWS_INITIAL;
    while (cap < n && cap <= INT_MAX / 2) cap *= 2;
    struct window **grown = cap >= n ? realloc(windows, (size_t)cap * sizeof *grown) : 0;
    if (!grown) {
        // The only way a window can be refused now. Logged rather than
        // silent: the old fixed-table refusal did nothing at all and
        // read as a dead Start menu.
        sys_eprint("wm: out of memory growing the window table\n");
        return 0;
    }
    k_memset(grown + windows_cap, 0, (size_t)(cap - windows_cap) * sizeof *grown);
    windows = grown;
    // GROWN HERE, never in wm_stacking(): a caller walking the order may
    // ask again inside its loop, and a realloc there would free its array.
    int *stack = realloc(g_stack, (size_t)cap * sizeof *stack);
    if (stack) g_stack = stack;
    int *pos = stack ? realloc(g_stack_pos, (size_t)cap * sizeof *pos) : 0;
    if (!pos) {
        sys_eprint("wm: out of memory growing the window table\n");
        return 0;
    }
    g_stack_pos = pos;
    int *own = realloc(g_own, (size_t)cap * sizeof *own);
    if (own) g_own = own;
    int *lay = own ? realloc(g_lay, (size_t)cap * sizeof *lay) : 0;
    if (!lay) {
        sys_eprint("wm: out of memory growing the window table\n");
        return 0;
    }
    g_lay = lay;
    windows_cap = cap;
    return spare_slot();
}

void wm_windows_reap(void) {
    for (int i = 0; i < g_ndead; i++) {
        wm_window_free_text(g_dead[i]);
        free(g_dead[i]);
    }
    g_ndead = 0;
}

// Parks a closed window for wm_windows_reap(). With nowhere to park it,
// it is kept rather than freed under a pointer this frame may hold.
static void bury(struct window *w) {
    if (g_ndead == g_dead_cap) {
        int cap = g_dead_cap ? g_dead_cap * 2 : 4;
        struct window **d = realloc(g_dead, (size_t)cap * sizeof *d);
        if (!d) { sys_eprint("wm: out of memory retiring a window -- kept\n"); return; }
        g_dead = d;
        g_dead_cap = cap;
    }
    g_dead[g_ndead++] = w;
}

int wm_ref_idx(struct wm_ref r) { return r.seq ? wm_window_by_seq(r.seq) : -1; }

struct window *wm_ref_get(struct wm_ref r) {
    int i = wm_ref_idx(r);
    return i >= 0 ? windows[i] : 0;
}

int screen_w, screen_h;
int taskbar_thick;

// Title-bar minimize/maximize/close button state -- see
// wm_internal.h's comment on title_btn_armed_win for the full
// press-hover-commit-on-release story.
struct wm_ref title_btn_armed_win;
int title_btn_armed_kind = -1;
int title_btn_pressed_active = 0;
struct wm_ref title_hover_win;
int title_hover_kind = -1;
int title_tab_idx = -1;   // the tab a hover or an armed press is on

int wm_exit_requested = 0;
int wm_exit_code = 0;
int wm_greeter = 0;

struct wm_ref dragging;   // see wm_internal.h
int drag_off_x, drag_off_y;

struct wm_ref resizing;
int resize_edges = 0;
int resize_start_mx, resize_start_my;
int resize_start_w, resize_start_h;
int resize_start_x, resize_start_y;

// THE INTERACTIVE RESIZE, at most one at a time. A client's window
// follows the pointer like any other (as it does on Windows and in
// KDE), but it does so by ASKING: `want` is the content size the drag
// implies, `sent` is the last size actually proposed, and only one
// proposal is with the client at a time so a slow app sets the pace.
// See wm_input.c's resize_pump().
struct wm_ref resize_asked;
int resize_want_w = -1, resize_want_h = -1;
int resize_sent_w = -1, resize_sent_h = -1;
int resize_inflight = 0;
uint64_t resize_sent_tick = 0;

// THE OUTLINE A DRAG IS SHOWING, or window index -1 when the drag is
// moving the real window (which is the default for both). Screen
// coordinates, frame size -- wm_render.c draws exactly this rect and
// decides nothing.
struct wm_ref drag_outline_win;
int drag_outline_x, drag_outline_y, drag_outline_w, drag_outline_h;

// What THIS drag is showing, resolved once when it starts from
// `desktop.move_mode` / `desktop.resize_mode`. `resize_auto` is the
// third resize choice still watching: live until the client misses a
// deadline, an outline after that (see wm_input.c's resize_pump()).
int move_outline_mode = 0;
int resize_outline_mode = 0;
int resize_auto = 0;

// The last ask-to-shown latency, in MILLISECONDS: how long the window
// took to become a size it was asked for. `auto` compares this against
// its threshold; `gui state` reports it, because the number is the
// whole basis of that decision and nothing else can see it.
unsigned resize_lag_ms = 0;
// Proposals sent, ever. Monotonic, and reported by `gui state`,
// because whether a resize is INTERACTIVE is a count rather than
// anything a screenshot can show: a WM that only asked on release
// would move this by exactly one per drag.
unsigned resize_asks = 0;

struct wm_ref content_pressed;   // see wm_internal.h
int content_pressed_btn = 1; // the buttons held on it -- see wm_internal.h

int redraw_pending = 1;

// A POPUP HAS NO CHROME, and these four are the one place that fact
// lives: the blit, the hit-tests, the damage and the client coordinate
// translation all go through them, so nothing else needs to know.
// A FULLSCREEN window has none either.
int window_has_chrome(const struct window *win) {
    return !win->popup && !win->fullscreen && !win->no_decor;
}
// The border toywm draws round a window, each side: the theme's. A theme
// that has a wide one loses it on a MAXIMIZED window, whose edges have
// nothing to be told apart from -- Windows hangs it off the screen there.
int wm_frame_w(const struct window *win) {
    if (!window_has_chrome(win)) return 0;
    int w = utheme_frame_w(!win->resizable);
    return w > 1 && wm_window_maximized(win) ? 0 : w;
}
int wm_chrome_w(const struct window *win) { return 2 * wm_frame_w(win); }
int wm_chrome_h(const struct window *win) { return window_has_chrome(win) ? WM_TITLEBAR_H + 2 * wm_frame_w(win) : 0; }
int window_content_x(const struct window *win) { return win->x + wm_frame_w(win); }
int window_content_y(const struct window *win) { return window_has_chrome(win) ? win->y + WM_TITLEBAR_H + wm_frame_w(win) : win->y; }
int window_content_w(const struct window *win) { return win->w - wm_chrome_w(win); }
int window_content_h(const struct window *win) { return win->h - wm_chrome_h(win); }

// THE FOCUSED WINDOW IS THE TOPMOST TOPLEVEL, not the topmost entry: a
// popup sits above its parent and the parent keeps the active title
// bar, its taskbar button and the WM shortcuts (Alt+F4 must not ask a
// menu to close). -1 with nothing to focus.
//
// A WINDOW A SCREENSHOT IS HIDING (WIN_SHOT_NO_SELF) IS SKIPPED, for the
// one frame it is hidden: the capture tool opened, and so took focus,
// moments before -- and the picture must show the window that had it.
static int focus_index(int drawn) {
    int hidden = wm_render_hidden_pid();
    for (int i = window_count - 1; i >= 0; i--) {
        if (windows[i]->state == WIN_MINIMIZED || windows[i]->popup) continue;
        if (hidden && wm_client_is_client_window(windows[i]) && windows[i]->client_pid == hidden)
            continue;
        // A DESKLET HAS THE KEYBOARD ONLY AFTER A PRESS IN IT: otherwise the
        // focus falls past it, as it falls to the desktop on KDE.
        if (windows[i]->desklet && !windows[i]->desklet_focus) continue;
        if (drawn && wm_client_is_client_window(windows[i]) && !windows[i]->first_w) continue;
        return i;
    }
    return -1;
}
int wm_focus_index(void) { return focus_index(0); }
int wm_focus_drawn_index(void) { return focus_index(1); }

// ---- stacking (wm_internal.h's wm_stacking()) ----

// The window a dialog belongs to, or -1.
int wm_dialog_owner_index(int i) {
    for (int j = 0; j < window_count; j++)
        if (j != i && windows[j]->client_pid == windows[i]->client_pid &&
            windows[j]->client_win == windows[i]->dialog_owner && wm_can_own(windows[j]))
            return j;
    return -1;
}

// A FOCUSED FULLSCREEN WINDOW GOES OVER Always on Top, as KWin's active
// layer does: a fullscreen screenshot overlay or video would otherwise
// sit under a pinned clock. Focus on one of its dialogs counts.
// `o` is a dialog's owner (wm_dialog_owner_index()), -1 for anything else.
// DESKLETS ARE THE BOTTOM LAYER (wm_desklets.h): over the desktop's
// icons, under every window, whichever was pressed last.
static int layer_of(int i, int o, int focus, int focus_owner) {
    const struct window *w = windows[i];
    if (w->shell == WM_SHELL_TOAST) return 5;   // over the menus, as the compositor's own card was
    if (w->popup) return 4;
    if (w->desklet) return 0;
    if (w->dialog && o >= 0) i = o, w = windows[o];
    if (w->fullscreen && (i == focus || i == focus_owner)) return 3;
    return w->above ? 2 : 1;
}

// AN OWNED DIALOG IS STACKED OVER ITS OWNER, whichever of them was raised last: each one is drawn,
// and hit, straight after its owner, as Windows keeps an owned window above it and xdg_toplevel's
// parent asks a compositor to. FOCUS STILL FOLLOWS windows[] (wm_focus_index()), so a click into the
// owner makes it active while its dialog stays in view -- a Win16 program's second window, the Windows
// Tutorial's Program Manager, went under the tutorial on its next click. A dialog in a layer of its
// own (its owner's Always on Top differs) keeps its place in that layer.
const int *wm_stacking(const int **pos) {
    int focus = wm_focus_index();
    int focus_owner = focus >= 0 && windows[focus]->dialog ? wm_dialog_owner_index(focus) : -1;
    // Each window's owner and layer once: this runs for every pointer event's hit test.
    for (int i = 0; i < window_count; i++) g_own[i] = windows[i]->dialog ? wm_dialog_owner_index(i) : -1;
    for (int i = 0; i < window_count; i++) g_lay[i] = layer_of(i, g_own[i], focus, focus_owner);
    int n = 0;
    for (int layer = 0; layer < 6; layer++)
        for (int i = 0; i < window_count; i++) {
            if (g_lay[i] != layer) continue;
            if (g_own[i] >= 0 && g_lay[g_own[i]] == layer) continue;   // drawn with its owner
            g_stack_pos[i] = n, g_stack[n++] = i;
            if (!wm_can_own(windows[i])) continue;
            for (int k = 0; k < window_count; k++)
                if (g_own[k] == i && g_lay[k] == layer) g_stack_pos[k] = n, g_stack[n++] = k;
        }
    if (pos) *pos = g_stack_pos;
    return g_stack;
}

void wm_set_above(int idx, int above) {
    if (idx < 0 || idx >= window_count || windows[idx]->popup || windows[idx]->desklet) return;
    above = !!above;
    if (windows[idx]->above == above) return;
    windows[idx]->above = above;
    wm_winview_dirty();
    wm_logf("wm: '%s' %s always on top\n", windows[idx]->title, above ? "now" : "no longer");
    // Its whole footprint changes depth, and so does every window it
    // overlaps -- a full repaint is the honest damage for a rare event.
    wm_damage_rect(0, 0, screen_w, screen_h);
    WM_REDRAW();
}

// Does popup p hang, through any chain of popups, off windows[focus]?
static int popup_of(int p, int focus) {
    int pid = windows[focus]->client_pid;
    for (int depth = 0; depth < 8 && windows[p]->popup; depth++) {
        if (windows[p]->popup_parent == windows[focus]->client_win) return 1;
        int up = -1;
        for (int j = 0; j < window_count; j++)
            if (windows[j]->client_pid == pid && windows[j]->client_win == windows[p]->popup_parent)
                up = j;
        if (up < 0) return 0;
        p = up;
    }
    return 0;
}

// Where a KEY goes: the focused window's topmost GRABBING popup if it
// has one up -- an open menu owns the keyboard, as xdg_popup's grab gives
// the popup keyboard focus -- else the window itself. A popup without
// the grab (a tooltip) takes no input at all (abi/win_proto.h).
int wm_key_target(int focus) {
    int shell = wm_shell_key_target();   // Start's, whatever has the focus under it
    if (shell < 0) shell = wm_cards_key_target();   // ...or a tray card's
    if (shell < 0) shell = wm_shelldesk_menu();     // ...or the desktop's menu, a press on it having focused nothing
    if (shell >= 0) return shell;
    if (focus < 0) return -1;
    for (int i = window_count - 1; i > focus; i--)
        if (windows[i]->popup && windows[i]->popup_grab && windows[i]->state != WIN_MINIMIZED &&
            windows[i]->client_pid == windows[focus]->client_pid && popup_of(i, focus))
            return i;
    return focus;
}

// THE CLIENTS' VIEW OF FOCUS FOLLOWS wm_focus_index(), by identity. It
// used to be sent from each mutation on the assumption that the last
// slot is focused, which a minimized window or a popup there falsified:
// a close told a minimized window it had focus, and a minimize told no
// one. Called after every mutation that can move focus and once a frame;
// a no-op when nothing changed.
static uint32_t g_focus_told;

void wm_focus_sync(void) {
    int f = wm_focus_index();
    // A WINDOW HAS THE FOCUS: no desklet keeps a claim on it, or closing
    // that window would hand the keyboard back to a clock (wm_desklets.h).
    if (f >= 0 && !windows[f]->desklet)
        for (int i = 0; i < window_count; i++) windows[i]->desklet_focus = 0;
    if (f >= 0 && !windows[f]->open_seq) windows[f]->open_seq = wm_next_open_seq();
    wm_attention_focused(f);
    uint32_t seq = f >= 0 ? windows[f]->open_seq : 0;
    if (seq == g_focus_told) return;
    int old = wm_window_by_seq(g_focus_told);
    if (old >= 0) wm_client_send_focus(windows[old], 0);
    if (f >= 0) wm_client_send_focus(windows[f], 1);
    g_focus_told = seq;
    // BOTH TITLE BARS CHANGE COLOUR, and the taskbar's lit button moves:
    // damaged here, where focus changes, rather than left to whichever
    // click asked for a full-screen frame (wm_redraw.c found those).
    if (old >= 0) wm_damage_window_rect(windows[old]->x, windows[old]->y, windows[old]->w, windows[old]->h);
    if (f >= 0) wm_damage_window_rect(windows[f]->x, windows[f]->y, windows[f]->w, windows[f]->h);
    taskbar_damage();
    WM_REDRAW();
    // AN INHIBITOR DIES WITH ITS WINDOW'S FOCUS (abi/win_proto.h).
    wm_shortcut_focus_changed(f);
}

// A NEW WINDOW, told where it stands at once. A client starts out
// believing it has focus (uapp does), so one created behind another --
// or two created before the next sync -- would otherwise keep that belief.
void wm_focus_created(int idx) {
    wm_focus_sync();
    if (idx != wm_focus_index() && !windows[idx]->popup)
        wm_client_send_focus(windows[idx], 0);
}

// Which icon a WINDOW should show: its entry's, matched by key (entry_of()
// below) -- the program's path, which the client cannot misdeclare, plus
// the sub-app it names (AppId=, freedesktop's StartupWMClass). That is
// what lets a window be given artwork the WM did not launch it with.
//
// NULL for a window that belongs to no entry -- a stand-alone test
// client, say. Those keep the plain text they have always had.
//
// It lived in wm_taskbar.c while the taskbar was the only asker. It is
// here now because the title bar asks the same question (see
// title_icon() in wm_render.c), and "which app is this window" is a
// property of the window, not of the strip that happens to draw it.
const char *wm_window_icon_name(int idx) {
    if (idx < 0 || idx >= window_count) return 0;
    return wm_window_icon_name_of(windows[idx]);
}

// The entry a window belongs to, by key (wm_app_key()): the same program
// and sub-app first, else the program's own entry -- a second window of
// a program that names its modes (Crash Reports' "crashview") still
// wears the program's icon. NULL for a window whose program has none.
const struct gui_app *wm_entry_of_key(const char *key) {
    if (!key[0]) return 0;
    for (int i = 0; i < gui_app_registry_count; i++)
        if (gui_app_registry[i].key && k_strcmp(gui_app_registry[i].key, key) == 0)
            return &gui_app_registry[i];
    const char *colon = k_strchr(key, ':');
    if (!colon || key[0] != '/') return 0;
    size_t n = (size_t)(colon - key);
    for (int i = 0; i < gui_app_registry_count; i++) {
        const char *k = gui_app_registry[i].key;
        if (k && k_strlen(k) == n && k_strncmp(k, key, n) == 0) return &gui_app_registry[i];
    }
    return 0;
}

static const struct gui_app *entry_of(const struct window *w) {
    return wm_entry_of_key(w->app_key[0] ? w->app_key : w->app_id);
}

const struct gui_app *wm_window_entry(int idx) {
    return idx >= 0 && idx < window_count ? entry_of(windows[idx]) : 0;
}

const char *wm_window_icon_name_of(const struct window *w) {
    const struct gui_app *a = entry_of(w);
    return a ? a->icon_name : 0;
}

// The registry's NAME for a window's app ("Notepad"), or NULL when it
// belongs to no entry -- the same lookup as the icon's.
const char *wm_window_app_name_of(const struct window *w) {
    const struct gui_app *a = entry_of(w);
    return a ? a->name : 0;
}

// ---- window lifecycle ----

// windows[idx] is CLOSING: what the WM shows for a capture on it is put
// away. The held refs need nothing -- a closed window resolves to none --
// but are cleared so `gui state` says so at once. A capture's client is
// going, so it is owed no release.
static void wm_window_closing(int idx) {
    const struct window *w = windows[idx];
    if (wm_ref_is(drag_outline_win, w))
        wm_damage_rect(drag_outline_x, drag_outline_y, drag_outline_w, drag_outline_h);
    if (wm_ref_is(title_btn_armed_win, w)) {
        title_btn_armed_kind = -1;
        title_btn_pressed_active = 0;
    }
    if (wm_ref_is(title_hover_win, w)) title_hover_kind = -1;
    struct wm_ref *held[] = { &dragging, &resizing, &drag_outline_win, &resize_asked,
                              &content_pressed, &content_hover_win, &title_btn_armed_win,
                              &title_hover_win };
    for (unsigned k = 0; k < sizeof held / sizeof held[0]; k++)
        if (wm_ref_is(*held[k], w)) *held[k] = WM_REF_NONE;
}

void bring_to_front(int idx) {
    if (idx >= 0 && idx < window_count && windows[idx]->desklet) windows[idx]->desklet_focus = 1;
    if (idx == window_count - 1) { wm_focus_sync(); return; }

    // A real reorder -- this window's own footprint is now drawn on
    // top of whatever it overlaps instead of wherever it was in
    // z-order before, so it needs repainting even though its geometry
    // isn't changing (compute_window_damage()'s geometry diff,
    // wm_render.c, wouldn't notice this on its own). This alone is
    // sufficient for the floating windows' OCCLUSION: bring_to_front()
    // only ever promotes ONE window to the front, shifting others down
    // a slot without changing their relative order to each OTHER, so
    // no other window's stacking relative to another changes. But the
    // previously-frontmost window's own titlebar tint (focused blue vs.
    // unfocused gray, draw_window_chrome()'s `focused` param) DOES
    // change even though its geometry doesn't -- it needs its own rect
    // damaged too, not just the newly-promoted window's. (Was missed
    // when this file's damage reporting first shipped -- harmless back
    // then since every window's chrome still got *drawn*, just clipped
    // away outside the damage rect; became a real visible bug once
    // wm_render.c's Phase 3 started skipping the draw call entirely for
    // undamaged windows -- see docs/decisions.md.) The taskbar strip is
    // a separate matter too -- draw_taskbar()'s per-button tint depends
    // on which window is frontmost, so both the newly- and
    // previously-frontmost buttons need a repaint.
    struct window *prev_front = windows[window_count - 1];
    wm_damage_window_rect(prev_front->x, prev_front->y, prev_front->w, prev_front->h);
    wm_damage_window_rect(windows[idx]->x, windows[idx]->y, windows[idx]->w, windows[idx]->h);
    taskbar_damage();

    struct window *tmp = windows[idx];
    for (int i = idx; i < window_count - 1; i++) windows[i] = windows[i + 1];
    windows[window_count - 1] = tmp;
    wm_focus_sync();
}

// A window AND its dialogs, promoted together -- the dialogs last, so
// they end up above the window that owns them.
//
// **SEPARATE FROM bring_to_front(), and that separation is the point.**
// Its contract is that the promoted window ends up at window_count - 1,
// and four call sites in wm_input.c index by exactly that to start a
// drag or a resize. Raising the dialogs inside it broke that silently:
// the owner's title bar still armed a drag, and the thing dragged was
// the dialog. Callers that must not care about the z-order underneath
// them use this; everything that needs the index uses the other.
void raise_with_dialogs(int idx) {
    if (idx < 0 || idx >= window_count) return;
    int pid = windows[idx]->client_pid;
    uint32_t win = windows[idx]->client_win;
    int owner = wm_can_own(windows[idx]);
    bring_to_front(idx);
    if (owner) wm_dialogs_raise(pid, win);
}

// A launch's pid, on the frame (wm_spawn.h). No pid means no free process
// slot, or the binary is missing: said in the log rather than failing
// silently -- from the desktop the only symptom is a menu item that does
// nothing, which is indistinguishable from a missed click.
static void launched(int pid, void *ctx) {
    char *what = ctx;
    wm_logf("wm: launched %s as pid %d\n", what ? what : "an app", pid);
    if (pid > 0) wm_track_launched(pid);
    else wm_logf("wm: launch FAILED -- no process slot, or no program for %s\n", what ? what : "it");
    free(what);
}

// The frame's takes of finished worker jobs, for wm_conf_drain() at exit.
static void drain_polls(void) {
    wm_spawn_poll();
    uworker_calls_poll();
    wm_icons_poll();
}

void open_app(const struct gui_app *app) { open_app_line(app, app ? app->exec_path : 0, 0); }

void open_app_line(const struct gui_app *app, const char *line, const char *path) {
    // Spawn it and get out of the way: the program builds its own window
    // over the windowing protocol (wm_client.c), and the window server
    // tears it down when the process dies.
    //
    // RECORDED HERE, not in the Start menu: this is the one place a
    // launcher starts anything, so the desktop's icons and the context
    // menu's Open count too. A "recent" list that disagreed with what
    // you just did would not be worth keeping.
    if (!app) return;
    if (start_store_recent_on()) start_store_record_launch(app->app_id);

    if (!line) return;
    // Exec= is a command line (`scummvm --games`), not a path.
    char *words, **argv = uopen_exec_argv(line, path, &words);
    // "name (exec)", for the line launched() writes once it has a pid.
    char *what = 0;
    if (argv && asprintf(&what, "%s (%s)", app->name, line) < 0) what = 0;
    if (argv) wm_spawn_argv(argv, 0, launched, what);
    else launched(-1, what);
    free(argv);
    if (argv) free(words);
}

// Pids this desktop launched, so their slots can be reaped.
//
// A process that exits stays SCHED_ZOMBIE until somebody polls it
// (scheduler.h). The Terminal's children are reaped by the ring-3
// shell's waitpid; a Start-menu launch has no shell, so nothing was
// polling these at all and every open-then-close of a launched app
// burned a slot permanently. With MAX_PROCS at 4, as it was then, that
// was four launches per boot, after which the desktop silently opened
// nothing -- measured, not deduced: the fifth `gui open Shapes` simply
// never produced a window. (MAX_PROCS is 64 now, which raises the
// ceiling without removing the need to reap.)
//
// Reaping is also what makes force-quit repeatable rather than a
// four-shot escape hatch.
// Sized by the PROCESS limit (sys_proc_max(), at first use), not by the
// window count: it tracks processes the desktop launched, so the
// scheduler's table is its real bound.
static int *g_launched;
static int g_launched_cap;

static int launched_ready(void) {
    if (!g_launched && (g_launched_cap = sys_proc_max()) > 0)
        g_launched = calloc((size_t)g_launched_cap, sizeof *g_launched);
    return g_launched != 0;
}

// Slot i's pid, or 0 if free. For `gui state`, which is how a test sees
// that a process the desktop launched is still alive -- the WM reaps
// this table every iteration, so a non-zero entry means "running as of
// the last loop pass" without the test needing a second liveness call.
int wm_launched_pid(int slot) {
    if (!g_launched || slot < 0 || slot >= g_launched_cap) return 0;
    return g_launched[slot];
}

int wm_launched_max(void) { return g_launched_cap; }

void wm_track_launched(int pid) {
    wm_attention_launched(pid);
    if (!launched_ready()) return;
    for (int i = 0; i < g_launched_cap; i++) {
        if (g_launched[i] == 0) { g_launched[i] = pid; return; }
    }
    // Full: every slot is a pid still running. Dropping the newest is
    // the honest outcome -- it just means this one is not reaped until
    // the next boot, which is where we started.
    sys_eprint("wm: launch table full -- this pid will not be reaped\n");
}

static void wm_reap_launched(void) {
    for (int i = 0; i < g_launched_cap; i++) {
        if (!g_launched[i]) continue;
        int code = 0;
        // sys_waitpid_NOHANG(), and that distinction is the whole
        // desktop. The blocking sys_waitpid() PARKS until the child
        // exits, so reaping a client that is merely RUNNING stopped the
        // WM dead on its first window -- no crash, no fault, no log --
        // and the comment that used to sit here asserted it was
        // "non-blocking in the same sense scheduler_poll() was". It was
        // not, and SYS_WAITPID's own first ABI line said "BLOCKS".
        //
        // SYS_RETRY means "still running" here rather than "ask again",
        // which is what the flag buys; looping on it would restore the
        // bug exactly.
        if (sys_waitpid_nohang(g_launched[i], &code) != SYS_RETRY) {
            // A helper that died before it connected has no ring whose going
            // says so (wm_client_chan_pump()); both ignore any other pid.
            wm_desklets_client_gone(g_launched[i]);
            wm_shell_client_gone(g_launched[i]);
            g_launched[i] = 0; // reaped (or already gone) -- slot is free again
        }
    }
}

// --- force quit -------------------------------------------------------
//
// The window a force-quit dialog is currently about. An index would go
// stale the moment any other window closed (close_window() reshuffles
// windows[], which has bitten pending_write/read/proc for exactly this
// reason), and the dialog outlives several frames, so this holds the
// pid instead -- which nothing reshuffles.
static int g_force_quit_pid;

static void wm_force_quit_yes(void) {
    if (!g_force_quit_pid) return;
    wm_logf("wm: force-quitting pid %d\r\n", g_force_quit_pid);

    // Killing the process is what takes the window down: its channel
    // ring is unlinked with it, and the next scan closes its windows
    // through the same path a normal exit uses. Removing the window
    // here as well would be a second teardown of the same thing.
    // SIGKILL: a client that has stopped answering its event queue is
    // exactly the case a catchable signal cannot reach.
    wm_priv_kill(g_force_quit_pid, SIGKILL);   // an elevated window's too
    g_force_quit_pid = 0;
    WM_REDRAW();
}

static void wm_force_quit_no(void) {
    // "Wait" restarts the clock rather than giving up: an app that was
    // merely slow gets another chance, and a wedged one is offered again
    // the next time the user asks it to close.
    //
    // CLEARING close_asked_tick IS WHAT RE-ARMS THAT -- the offer is now
    // once per ASK (force_quit_offered_tick), so a later Alt+F4 stamps a
    // new tick and qualifies again. Clearing not_responding beside it is
    // cosmetic: the periodic ping re-flags a still-wedged window within
    // interval + timeout, which is honest, since it really is still hung.
    for (int i = 0; i < window_count; i++) {
        if (windows[i]->client_pid == g_force_quit_pid) {
            windows[i]->close_asked_tick = 0;
            windows[i]->force_quit_offered_tick = 0;
            windows[i]->ping_serial = 0;
            windows[i]->ping_blocked_tick = 0;
            windows[i]->not_responding = 0;
            break;
        }
    }
    WM_REDRAW(); // the title bar drops "(Not Responding)" for now
    g_force_quit_pid = 0;
    WM_REDRAW();
}

static void wm_offer_force_quit(int idx) {
    if (confirm_dialog_open) return;   // already asking about something
    if (idx < 0 || idx >= window_count) return;

    static char msg[WM_TEXT_MAX + 32];
    k_snprintf(msg, sizeof msg, "%s is not responding.", windows[idx]->title);

    g_force_quit_pid = windows[idx]->client_pid;
    confirm_dialog_open_labelled(msg, "Force Quit", "Wait",
                                  wm_force_quit_yes, wm_force_quit_no);
}

// See wm_internal.h. The reasoning lives in wm_input.c's X-button
// comment, which this was extracted from -- a client's window is the
// CLIENT's to close, because it may have unsaved state and because the
// process would otherwise go on drawing into a buffer that is no longer
// on screen.
static void send_close(int idx, int quiet) {
    if (idx < 0 || idx >= window_count) return;
    if (wm_client_is_client_window(windows[idx])) {
        windows[idx]->close_single = (uint8_t)!quiet;
        wm_client_send_close(windows[idx]);   // stamps close_asked_tick
        return;
    }
    close_window(idx); // shifts windows[] -- no caller may touch idx again
}

void wm_request_close_quiet(int idx) { send_close(idx, 1); }

void wm_bring_forward(int idx) {
    if (idx < 0 || idx >= window_count) return;
    wm_window_unminimize(idx);
    wm_ensure_reachable(idx);
    raise_with_dialogs(idx);
    WM_REDRAW();
}

void wm_request_close(int idx) {
    if (idx < 0 || idx >= window_count) return;
    if (wm_client_is_client_window(windows[idx]) && wm_dialog_blocker(idx) >= 0) {
        // Held by open_seq: the raise reorders windows[].
        if (!windows[idx]->open_seq) windows[idx]->open_seq = wm_next_open_seq();
        uint32_t seq = windows[idx]->open_seq;
        wm_bring_forward(idx);
        idx = wm_window_by_seq(seq);
    }
    send_close(idx, 0);
}

// What a title or label points at when there is no memory for one: never
// freed, so a window's text is always a string.
static char g_no_text[] = "";

static char *text_copy(const char *s, const char *what) {
    size_t n = strlen(s ? s : "") + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s ? s : "", n);
    else wm_logf("wm: no memory for a %u-byte %s -- the old one stays\n", (unsigned)n, what);
    return p;
}

static void text_free(char *p) {
    if (p && p != g_no_text) free(p);
}

void wm_window_set_title(struct window *w, const char *s) {
    char *p = text_copy(s, "title");
    if (!p) { if (!w->title) w->title = g_no_text; return; }
    text_free(w->title);
    w->title = p;
    wm_winview_dirty();
}

// Room for `n` tabs, new slots empty. 0 when memory is out: the old ones stand.
int wm_window_reserve_tabs(struct window *w, int n) {
    int was = w->tab_cap;
    if (!UGROW(w->tab_icon, w->tab_icon_cap, n) || !UGROW(w->tab, w->tab_cap, n)) return 0;
    for (int i = was; i < w->tab_cap; i++) w->tab[i] = 0;
    return 1;
}

void wm_window_set_tab(struct window *w, int i, const char *s) {
    if (i < 0 || i >= w->tab_cap) return;
    char *p = text_copy(s, "tab label");
    if (!p) { if (!w->tab[i]) w->tab[i] = g_no_text; return; }
    text_free(w->tab[i]);
    w->tab[i] = p;
}

void wm_window_free_text(struct window *w) {
    text_free(w->title);
    w->title = 0;
    for (int i = 0; i < w->tab_cap; i++) text_free(w->tab[i]);
    free(w->tab);
    free(w->tab_icon);
    w->tab = 0;
    w->tab_icon = 0;
    w->tab_cap = w->tab_icon_cap = w->ntabs = 0;
    free(w->text_part);
    w->text_part = 0;
}

void close_window(int idx) {
    // WHERE THIS WINDOW WAS, for the next launch. Here rather than at
    // the five places geometry actually changes: a drag rewrites x/y
    // every frame, so saving there would be hundreds of whole-file
    // rewrites per drag. This is the one chokepoint that sees the final
    // answer, and it still has the live slot -- the array shift at the
    // bottom of this function is what would lose it.
    if (!windows[idx]->popup && !windows[idx]->dialog) wm_geometry_save(windows[idx]);

    // Report the closing window's own rect as damage BEFORE the array
    // shift below removes it -- whatever's now revealed there (desktop
    // or another window) needs repainting. Skipped if it was minimized
    // (not drawn there in the first place, so nothing to reveal). The
    // taskbar strip always needs it too, regardless of minimized state
    // -- its button disappears and every later button shifts left.
    if (windows[idx]->state != WIN_MINIMIZED) {
        wm_damage_window_rect(windows[idx]->x, windows[idx]->y, windows[idx]->w, windows[idx]->h);
    }
    taskbar_damage();

    // Closing the FRONTMOST window hands focus to the one below it, and
    // that window's title bar changes (focused blue vs. unfocused gray,
    // draw_window_chrome()'s `focused` param) without its geometry
    // changing at all -- so compute_window_damage() (wm_render.c) can't
    // notice it, and the rect damaged above only covers it where the
    // two happened to overlap. This is bring_to_front()'s prev_front gap
    // seen from the other end, and it has the same consequence now that
    // wm_render.c's Phase 3 skips an undamaged window's chrome entirely:
    // the inheriting window keeps drawing as unfocused until something
    // else repaints it. Found by `gui damage verify on` (via
    // tools/tests/manual/damage_sweep.py): "11038 px changed outside the damage rect,
    // first at (109,89)" on closing the front window, (109,89) being the
    // title bar of the one underneath.
    //
    // Only the last slot matters -- closing any other window shifts
    // slots down without changing which one is frontmost. A minimized
    // inheritor isn't drawn, so it needs nothing beyond the taskbar
    // strip already damaged above.
    if (idx == window_count - 1 && window_count >= 2) {
        struct window *inheritor = windows[window_count - 2];
        if (inheritor->state != WIN_MINIMIZED) {
            wm_damage_window_rect(inheritor->x, inheritor->y, inheritor->w, inheritor->h);
        }
    }

    ulogf("wm: closed %s\n", windows[idx]->title);   // one write, so no other line lands inside it

    wm_window_menu_forget(idx);
    wm_window_closing(idx);

    struct window *dead = windows[idx];
    free(dead->widgets);
    free(dead->widgets_pending);
    dead->widgets = 0;
    dead->widgets_pending = 0;
    dead->widget_count = 0;
    dead->pending_count = 0;
    dead->pending_open = 0;
    dead->widgets_live = 0;
    dead->open = 0;   // its title stays readable until wm_windows_reap()

    for (int i = idx; i < window_count - 1; i++) windows[i] = windows[i + 1];
    window_count--;
    // The slot past the end is a spare (wm_windows_reserve()), never the
    // dead window's pointer, which moved down with the others.
    windows[window_count] = 0;
    bury(dead);
    WM_REDRAW();
    wm_focus_sync();   // whoever inherits it is told, minimized or not

}


// compositor_raw() is GONE (M41 stage 4c, R9).
//
// It pushed every raw input the WM had just polled to the REGISTERED
// compositor, so a second consumer could exist alongside the ring-0
// desktop -- stage 2's whole point, and what `compositor_test.py`
// proves by asserting each injected event twice. In ring 3 the WM IS
// the registered compositor, so that call forwarded input to itself.
// Input now arrives the other way round: see wm_rawin.c.

// ---- live reload of /usr/wm/applications ----
//
// Drop a .desktop file in and it appears, the way KDE and Explorer watch
// their desktop folders -- through a kernel WATCH on the directory
// (wm_watch.h), so the counter compared here moves only when something
// in /usr/wm/applications changed. The idle cost is one integer compare
// per frame and no I/O at all. It was the global fs generation, which
// every write anywhere moved; under a disk-heavy program that put a
// directory read on the render path every 500 ms, queued behind the
// program's disk wait for the filesystem lock.
// A finished reload goes in only when nothing points into the registry.
static void install_desktop_entries(void) {
    // A context menu draws its rows' labels from the entries (a jump
    // list's Tasks): the install frees them. Deferring costs nothing --
    // the result waits.
    if (context_menu_open) return;

    struct gui_apps_set set;
    struct icon_batch icons;
    uint32_t build_ms = 0;
    if (!wm_apps_reload_take(&set, &icons, &build_ms)) return;
    uint64_t t0 = sys_monotonic_ns();
    icon_cache_install(&icons);   // first: no frame draws a new entry undecoded
    gui_apps_install(&set);
    // The read itself ran on the worker. Timed in two halves because a
    // slow one is worth a line naming WHICH.
    start_store_load();        // an entry that just arrived has history to find
    wm_shell_apps_changed();   // the shell reads them for itself
    uint32_t layout_ms = (uint32_t)((sys_monotonic_ns() - t0) / 1000000u);
    if (build_ms + layout_ms >= 100) {
        wm_logf("wm: desktop reload took %u ms (read %u ms on the worker, layout %u ms)\n",
                build_ms + layout_ms, build_ms, layout_ms);
    }
    wm_damage_workarea();
    WM_REDRAW();
}

static void poll_desktop_entries(void) {
    static uint64_t seen_gen;
    static uint64_t quiet_until;
    static int primed;

    // First call adopts the current value rather than treating the whole
    // boot as a change -- the registry was just loaded from this very
    // directory.
    if (!primed) {
        primed = 1;
        seen_gen = wm_watch_gen(WM_TOPIC_APPS);
        return;
    }

    install_desktop_entries();

    // THE GPL SWITCH (software.show_gpl) changes what the registry shows
    // with no file in the directory changing: a settings change asks it,
    // and a flip is kept until the reload below can run.
    static uint64_t seen_settings;
    static int view_due;
    uint64_t sgen = wm_watch_gen(WM_TOPIC_SETTINGS);
    if (sgen != seen_settings) {
        seen_settings = sgen;
        if (gui_apps_view_stale()) view_due = 1;
    }

    uint64_t gen = wm_watch_gen(WM_TOPIC_APPS);
    if (gen == seen_gen && !view_due) return; // the common case, and it is free

    // One reload at a time; a change that came in meanwhile keeps the
    // generation unseen, so it is asked for once this one is in.
    if (wm_apps_reload_busy()) return;

    uint64_t now = sys_ticks();
    if (now < quiet_until) return;
    quiet_until = now + 50; // ~500ms at the PIT's 100Hz

    // A change in the directory is not necessarily a new entry (and the
    // fallback, when the watch was refused, is the global generation):
    // the worker asks the directory's fingerprint before re-reading
    // every entry, which froze the desktop for 2.5 s under KVM.
    seen_gen = gen;
    wm_apps_reload_request(view_due);
    view_due = 0;
}

// ---- main loop ----

// A press nobody above claimed, to windows[kt] -- or to Start while it opens,
// kept for it when it has no surface to send to yet. 1 when somebody took it.
static int key_to_window(int kt, int key, uint8_t mods) {
    if (wm_shell_key(key, mods)) return 1;
    if (kt < 0 || !wm_client_is_client_window(windows[kt])) return 0;
    wm_client_send_key(windows[kt], key, mods);
    return 1;
}

int wm_vt_hidden;

void wm_vt_shown(int on) {
    wm_vt_hidden = !on;
    if (!on) wm_screenmode_forget();   // the kernel gave a borrowed mode back before the switch
    wm_client_update_suspended();
    if (!on) {
        wm_logf("wm: another virtual terminal has the screen\n");
        return;
    }
    // What is on screen is the frame before the switch, or the text VT's
    // where that buffer was the console's: everything is redrawn.
    wm_render_reset();
    wm_hwcursor_invalidate();
    wm_damage_rect(0, 0, screen_w, screen_h);
    WM_REDRAW();
    wm_logf("wm: back on screen\n");
}

static uint64_t g_frame_ns;        // one refresh; 0 until asked

// WIN_EV_SCREEN. Unlike the font, the screen's size IS cached in
// places: the grant and the back buffer, the pointer's seed, the icon
// grid's rows, every window's position, and a maximized window's size.
// Each is re-derived here; the overlays are simply closed, since they
// re-clamp on their next open, and the last thing is an unconditional
// frame.
static int take_screen(void) {
    if (!ugfx_screen_remode(&g_wm_screen)) {
        wm_logf("wm: screen changed but the grant could not be re-mapped\n");
        return 0;
    }
    screen_w = g_wm_screen.back.w;
    screen_h = g_wm_screen.back.h;
    g_frame_ns = 0;   // another mode may have another refresh: asked again
    wm_rawin_clamp(screen_w, screen_h);
    return 1;
}

int wm_screen_adopt(void) {
    if (!take_screen()) return 0;
    wm_overlay_close_others(0);
    for (int i = 0; i < window_count; i++) {
        struct window *w = windows[i];
        if (!w->fullscreen) continue;
        w->x = w->y = 0;
        if (w->client_pid > 0) wm_client_send_resize(w, screen_w, screen_h);
    }
    wm_hwcursor_invalidate();
    wm_render_reset();
    WM_REDRAW();
    return 1;
}

void wm_screen_changed(void) {
    wm_screenmode_forget();
    if (!take_screen()) return;
    wm_layout_changed();
    wm_hwcursor_invalidate();
    wm_logf("wm: screen changed -- %dx%d, %d scanout(s)\n", screen_w, screen_h,
            g_wm_screen.buffers);
    wm_bg_screen_changed();
}

// The usable area moved -- a new screen size, or a new taskbar height
// (wm_taskbar.c). Everything derived from the work area is
// re-derived here: the icon grid's rows, each maximized window's size,
// every other window's clamp, and the overlays, which are simply closed
// since they re-clamp on their next open.
static uint32_t g_open_seq;
uint32_t wm_next_open_seq(void) { return ++g_open_seq; }
void wm_open_seq_past(uint32_t seq) { if (seq > g_open_seq) g_open_seq = seq; }

uint32_t wm_open_seq_for(int pid) {
    static uint32_t own = WM_SEQ_APPS_MAX;
    return wm_shell_is_host(pid) || wm_desklets_is_host(pid) ? ++own : wm_next_open_seq();
}

int wm_window_by_seq(uint32_t seq) {
    if (!seq) return -1;
    for (int i = 0; i < window_count; i++)
        if (windows[i]->open_seq == seq) return i;
    return -1;
}

// THE SCALE MOVED: every window keeps its place and grows (or shrinks)
// by new/old -- what Windows' WM_DPICHANGED suggests -- so a window laid
// out for 100% still fits its content at 150%. Its restore size too; a
// maximized, snapped or fullscreen window takes its rect from the work
// area, in wm_layout_changed().
static void windows_rescale(int was, int now) {
#define RS(v) ((int)(((long)(v) * now + was / 2) / was))
    for (int i = 0; i < window_count; i++) {
        struct window *w = windows[i];
        if (w->popup) continue;
        if (w->saved_w > 0) { w->saved_w = RS(w->saved_w); w->saved_h = RS(w->saved_h); }
        if (w->fullscreen || w->snap || wm_window_maximized(w)) continue;
        int cw, chh;
        // The WHOLE window scales, then the chrome -- already at the new
        // size -- comes off, so the content grows by the same ratio.
        wm_window_heading_size(w, &cw, &chh);
        cw = RS(cw) - wm_chrome_w(w);
        chh = RS(chh) - wm_chrome_h(w);
        struct urect wa;
        wm_workarea(&wa);
        if (cw > wa.w - wm_chrome_w(w)) cw = wa.w - wm_chrome_w(w);
        if (chh > wa.h - wm_chrome_h(w)) chh = wa.h - wm_chrome_h(w);
        wm_damage_window_rect(w->x, w->y, w->w, w->h);
        // ...and moves up and left as far as it must to stay in the work area.
        int tw = cw + wm_chrome_w(w), th = chh + wm_chrome_h(w);
        if (w->x + tw > wa.x + wa.w) w->x = wa.x + wa.w - tw > wa.x ? wa.x + wa.w - tw : wa.x;
        if (w->y + th > wa.y + wa.h) w->y = wa.y + wa.h - th > wa.y ? wa.y + wa.h - th : wa.y;
        if (wm_client_is_client_window(w)) wm_client_send_resize(w, cw, chh);
        else { w->w = cw + wm_chrome_w(w); w->h = chh + wm_chrome_h(w); }
    }
#undef RS
}

void wm_scale_changed(int was, int now) {
    if (was <= 0 || now <= 0 || was == now) return;
    windows_rescale(was, now);
    wm_logf("wm: display scale %d%% -> %d%%\n", was, now);
}

struct wm_chrome_size wm_chrome_size(void) {
    return (struct wm_chrome_size){ WM_TITLEBAR_H, utheme_frame_w(0), utheme_frame_w(1) };
}

// THE FRAME'S SIZE MOVED (a theme, desktop.titlebar): every window keeps
// its PAGE's size, so it is the window that grows or shrinks -- a
// fixed-size app has no row to spare. `was` is the frame before.
void wm_chrome_changed(struct wm_chrome_size was) {
    struct wm_chrome_size now = wm_chrome_size();
    if (now.bar == was.bar && now.frame == was.frame && now.fixed == was.fixed) return;
    struct urect wa;
    wm_workarea(&wa);
    for (int i = 0; i < window_count; i++) {
        struct window *w = windows[i];
        if (w->popup || w->desklet || w->no_decor) continue;
        int dw = 2 * (w->resizable ? now.frame - was.frame : now.fixed - was.fixed), dh = now.bar - was.bar + dw;
        if (w->saved_w > 0) { w->saved_w += dw; w->saved_h += dh; }
        if (w->fullscreen || w->snap || wm_window_maximized(w)) continue;   // wm_layout_changed(), below
        w->w += dw;
        w->h += dh;
        if (w->h > wa.h && wm_client_is_client_window(w))
            wm_client_send_resize(w, w->w - wm_chrome_w(w), wa.h - wm_chrome_h(w));
        if (w->y + w->h > wa.y + wa.h) w->y = wa.y + wa.h - w->h;
        if (w->y < wa.y) w->y = wa.y;
    }
    wm_layout_changed();
}

void wm_layout_changed(void) {
    wm_overlay_close_others(0);
    if (wm_screenmode_defers_layout()) { WM_REDRAW(); return; }

    wm_desklets_layout_changed();
    for (int i = 0; i < window_count; i++) {
        struct window *w = windows[i];
        if (w->desklet) continue;   // just above: no title bar to keep
        int is_client = w->client_pid > 0;
        if (w->fullscreen) {
            w->x = 0; w->y = 0;
            if (is_client) wm_client_send_resize(w, screen_w, screen_h);
            else { w->w = screen_w; w->h = screen_h; }
            continue;
        }
        if (w->snap && w->state != WIN_MINIMIZED) continue;   // wm_snap_relayout(), below
        if (wm_window_maximized(w)) {
            wm_geometry_maximize(w);
            continue;
        }
        // The drag clamp's rule: keep a grip's worth of the title bar on
        // screen and the whole bar clear of the taskbar.
        struct urect wa;
        wm_workarea(&wa);
        int keep = ugfx_char_w() * 8;
        if (keep > w->w) keep = w->w;
        if (w->x > wa.x + wa.w - keep) w->x = wa.x + wa.w - keep;
        if (w->x < wa.x + keep - w->w) w->x = wa.x + keep - w->w;
        int max_y = wa.y + wa.h - WM_TITLEBAR_H;
        if (w->y > max_y) w->y = max_y;
        if (w->y < wa.y) w->y = wa.y;
    }
    wm_snap_relayout();   // a zone is a share of the work area, which moved
    wm_render_reset();
    WM_REDRAW();
}

// A drawn overlay has closed and its frame is owed (wm_overlay.h's close
// contract). Not during a scanout lease: no frame is drawn then, so the
// close stays owed and asking every iteration would spin the loop.
static int overlay_close_frame(void) {
    return wm_overlay_close_pending() && !wm_scanout_active();
}

// FRAMES ARE PACED TO THE REFRESH, NOT TO THE INPUT. While changes keep
// coming -- a drag, a scroll, a fast mouse waking the loop hundreds of
// times a second -- everything that arrives within a refresh is folded
// into ONE frame; the flip is a mailbox, so a frame composed sooner than
// the next vblank needs was never seen. The hardware cursor is never
// held back.
//
// Where the display says where the beam is (QUERY_VBLANK: Intel, not
// QEMU), each frame STARTS JUST BEFORE THE VBLANK it is for -- the next
// one, less what a frame costs and a margin -- so it carries the newest
// input and lands on the refresh it was meant for, as Mutter's frame
// clock and KWin's RenderLoop schedule it. Elsewhere the first change
// after a quiet moment goes at once and the next waits one refresh after
// the last (WM_PACING_REFRESH), which cannot know the phase.
static uint64_t g_last_frame_ns;   // when the last composed frame began
static int g_pacing = WM_PACING_VBLANK;   // `gui pacing` compares the modes
static unsigned g_frames_paced;    // passes that owed a frame and waited
static int g_cursor_owed;          // a software cursor move held back

// A wait rounds UP to a whole millisecond and the wake is a little late
// besides; a frame started later than its cost plus this before the
// vblank misses it.
#define VB_MARGIN_NS 2000000ull
#define VB_LAG_RING 1024

static int g_vb_known = -1;        // -1 until the first read; 0 while the display cannot say
static uint64_t g_vb_retry_ns;     // when to ask a display that could not say again
static struct query_vblank g_vb;   // the last reading
#define VB_COST_RING 16
static uint64_t g_render_ns;       // what a frame costs: the most of the last VB_COST_RING
static uint64_t g_cost[VB_COST_RING];
static unsigned g_cost_pos;
static uint64_t g_shown_ns;        // the vblank the last frame is shown from
static uint64_t g_owed_ns;         // when the frame now owed was first owed
static unsigned g_vb_shown, g_vb_dropped;
static uint32_t g_vb_lag[VB_LAG_RING];   // owed -> shown, us
static unsigned g_vb_lag_n, g_vb_lag_pos;

// ASKED AGAIN ONCE A SECOND after a "cannot say": a screen that is off
// cannot say either, and a desktop that first asked then would otherwise
// never pace on the vblank once the screen came back.
static int vb_read(void) {
    if (!g_vb_known && sys_monotonic_ns() < g_vb_retry_ns) return 0;
    int ok = sys_query_record(QUERY_VBLANK, 0, &g_vb, sizeof g_vb) >= (int)sizeof g_vb &&
             g_vb.known && g_vb.period_ns;
    g_vb_known = ok;
    if (!ok) g_vb_retry_ns = sys_monotonic_ns() + 1000000000ull;
    return ok;
}

// The monitor's refresh from its EDID, else 60 Hz. The NATIVE timing's:
// a mode faster than the panel's own is not one SaunaOS sets.
static uint64_t frame_interval_ns(void) {
    if (!g_frame_ns) {
        struct query_display d;
        g_frame_ns = 1000000000ull / 60;
        if (sys_query_record(QUERY_DISPLAY, 0, &d, sizeof d) >= (int)sizeof d &&
            d.now_mhz >= 24000 && d.now_mhz <= 360000)
            g_frame_ns = 1000000000000ull / d.now_mhz;
    }
    return g_frame_ns;
}

// How long until a frame may be composed: 0 when one may go now.
static uint64_t frame_wait_ns(uint64_t now) {
    if (!g_pacing) return 0;
    // A FRAME OWED FOR THREE REFRESHES GOES NOW: pacing chooses when in a
    // refresh, never whether (KWin's fallback timer). A correct vblank
    // wait is under two; a beam the display misreported once held a
    // restarted desktop's first frame for minutes.
    if (g_owed_ns && now - g_owed_ns >= 3 * frame_interval_ns()) return 0;
    if (g_pacing == WM_PACING_VBLANK && vb_read() &&
        g_render_ns + VB_MARGIN_NS < g_vb.period_ns) {
        uint64_t P = g_vb.period_ns, V = g_vb.last_ns + P;
        while (V <= now) V += P;
        while (g_shown_ns && V < g_shown_ns + P / 2) V += P;   // one frame per refresh
        uint64_t start = V - g_render_ns - VB_MARGIN_NS;
        if (now < start) return start - now;
        if (now + g_render_ns < V) return 0;   // inside the margin, but it still makes V
        return start + P - now;
    }
    if (!g_last_frame_ns) return 0;
    uint64_t due = g_last_frame_ns + frame_interval_ns();
    return now >= due ? 0 : due - now;
}

// After a present: which vblank shows it, whether it replaced a frame
// that never reached the panel, and how long its change waited.
static void vb_frame_shown(uint64_t began_ns, uint64_t flipped_ns) {
    g_cost[g_cost_pos] = flipped_ns - began_ns;
    g_cost_pos = (g_cost_pos + 1) % VB_COST_RING;
    g_render_ns = 0;
    for (unsigned i = 0; i < VB_COST_RING; i++)
        if (g_cost[i] > g_render_ns) g_render_ns = g_cost[i];
    // THE OWED FRAME IS PAID WHETHER OR NOT THE BEAM IS KNOWN: left set,
    // frame_wait_ns()'s escape would let every later frame go unpaced.
    uint64_t owed = g_owed_ns;
    g_owed_ns = 0;
    if (!vb_read()) return;
    uint64_t P = g_vb.period_ns;
    uint64_t V = g_vb.last_ns > flipped_ns ? g_vb.last_ns : g_vb.last_ns + P;
    if (g_shown_ns && V < g_shown_ns + P / 2) g_vb_dropped++;
    g_vb_shown++;
    if (owed && V > owed) {
        uint64_t us = (V - owed) / 1000;
        g_vb_lag[g_vb_lag_pos] = us > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)us;
        g_vb_lag_pos = (g_vb_lag_pos + 1) % VB_LAG_RING;
        if (g_vb_lag_n < VB_LAG_RING) g_vb_lag_n++;
    }
    g_shown_ns = V;
}

void wm_vblank_stats(struct wm_vblank_stats *out) {
    static uint32_t s[VB_LAG_RING];
    unsigned n = g_vb_lag_n;
    for (unsigned i = 0; i < n; i++) {   // insertion sort: on request only
        uint32_t v = g_vb_lag[i];
        unsigned j = i;
        for (; j > 0 && s[j - 1] > v; j--) s[j] = s[j - 1];
        s[j] = v;
    }
    out->known = g_vb_known > 0;
    out->period_us = g_vb_known > 0 ? (unsigned)(g_vb.period_ns / 1000) : 0;
    out->render_us = (unsigned)(g_render_ns / 1000);
    out->shown = g_vb_shown;
    out->dropped = g_vb_dropped;
    out->lag_n = n;
    out->lag_p50 = n ? s[(n - 1) * 50 / 100] : 0;
    out->lag_p99 = n ? s[(n - 1) * 99 / 100] : 0;
}

void wm_vblank_stats_reset(void) {
    g_vb_shown = g_vb_dropped = 0;
    g_vb_lag_n = g_vb_lag_pos = 0;
}

unsigned wm_frames_paced(void) { return g_frames_paced; }
int wm_pacing(void) { return g_pacing; }
void wm_set_pacing(int mode) { g_pacing = mode; }
// 0: the monitor's own again, asked at the next frame.
void wm_set_pacing_hz(int hz) { g_frame_ns = hz > 0 ? 1000000000ull / (unsigned)hz : 0; }

// The tray clock's once-a-second updates, for `gui state`: a test that
// must tell a frame it caused from the clock's own lines up on these.
static unsigned g_clock_ticks;
unsigned wm_clock_ticks(void) { return g_clock_ticks; }

void wm_run(void) {
    // Claim the compositor role, then take the framebuffer grant it
    // gates. Both can be refused -- another process may already hold the
    // role, and the grant is refused to anyone who does not -- so this
    // returns rather than faulting, and says which half failed.
    //
    // There is no vga_write() counterpart here any more: the text
    // console belongs to the kernel, which restores it when the
    // compositor goes away (R7). A ring-3 WM that cannot start says so
    // on stderr and exits; the kernel is what puts the user back at a
    // shell.
    if (!wm_claim_compositor()) {
        sys_eprint("wm: cannot enter GUI mode -- compositor role refused "
                   "(another desktop holds the screen)\n");
        return;
    }
    wm_watch_init();   // the kernel only takes watches from the compositor
    if (!ugfx_screen_init(&g_wm_screen)) {
        sys_eprint("wm: cannot enter GUI mode -- no framebuffer grant "
                   "(not the compositor, unsupported pixel format, or no "
                   "room for a back buffer)\n");
        return;
    }

    // Allocate the window table up front so `windows` is never NULL
    // while the desktop is up. Every loop over it is bounded by
    // window_count and so is already safe at zero, but a desktop that
    // cannot hold one window is not a desktop -- fail here, where there
    // is somewhere to say so, rather than at the first Start-menu click.
    if (!wm_windows_reserve(WM_WINDOWS_INITIAL)) {
        sys_eprint("wm: out of memory for the window table\n");
        return;
    }

    // THE FONT. A ring-3 process has no glyph tables of its own -- they
    // are ~11,800 lines of kernel .rodata, mapped READ-ONLY on request
    // (WIN_REQ_FONT) so a client's text cannot drift from the desktop's.
    // Every window client gets this inside uapp_run(); the WM is not a
    // uapp, so it has to ask for itself.
    //
    // Without it ugfx_char_h() is 0, and the failure is not "no text" --
    // it is that plus every font-derived measurement collapsing:
    // WM_TITLEBAR_H is `ugfx_char_h() + 8`, so chrome becomes 8px, the
    // taskbar becomes a sliver, and icon labels vanish while their boxes
    // still draw. That exact picture is what the first person to run
    // `gui3` saw.
    if (!ugfx_font_init()) {
        sys_eprint("wm: cannot enter GUI mode -- the server refused the font\n");
        return;
    }
    wm_fonts_prepare();   // the sized faces on the worker, ahead of the first lock

    screen_w = g_wm_screen.back.w;
    screen_h = g_wm_screen.back.h;
    // The configured height, if any, arrives on the first
    // taskbar_poll_config() before the first frame.
    taskbar_thick = taskbar_default_h();

    // Registers the two cursor settings and loads the configured theme.
    // Before the first frame, so the pointer is themed from the moment
    // it is first drawn rather than snapping a frame later.
    cursor_theme_init();

    // Seed the pointer now that the screen's size is known -- this is
    // what mouse_init() used to do by resetting the device to centre.
    wm_rawin_init(screen_w, screen_h);

    wm_logf("wm: entering GUI mode (%dx%d)\n", screen_w, screen_h);

    // No gfx_set_double_buffered() here, and there cannot be one: a
    // compositor's back buffer is not a MODE it can turn off. It is the
    // surface it owns, allocated by ugfx_screen_init() above, and
    // drawing straight at the granted framebuffer instead is not a
    // degraded fallback but a correctness error -- that mapping is
    // write-combining, where every anti-aliased glyph's read-back is an
    // uncached round trip. If the buffer could not be allocated,
    // ugfx_screen_init() already failed and we returned.
    //
    // Mouse bounds and mouse_init() are gone with it. The pointer's
    // position arrives as WIN_EV_RAW_MOUSE, already in screen
    // coordinates and already bounded by whoever owns the device -- a
    // ring-3 compositor does not initialise hardware.

    // Start accepting client windows. Registered here rather than at
    // boot so a ring-3 client that runs outside GUI mode is refused
    // (SYS_WIN_REQUEST returns -1) instead of drawing into a buffer
    // nothing will ever composite -- see wm_client.c.
    wm_client_init();
    // AFTER the compositor role is claimed, so a client that finds the
    // beacon has a compositor able to serve it.
    wm_client_chan_open();

    // Build the app list from /usr/wm/applications/ before anything draws a
    // menu or an icon. Data on disk, not a compiled-in table -- see
    // apps/uappreg.c.
    if (!wm_greeter) gui_apps_load();
    // AFTER the registry: the store asks it which apps exist, so their
    // history can be found by id (start_store.c).
    start_store_use(&(struct start_store_io){ wm_conf_load, wm_conf_set, wm_conf_unset });
    if (!wm_greeter) start_store_load();

    window_count = 0;
    wm_overlay_close_others(0);
    dragging = WM_REF_NONE;
    resizing = WM_REF_NONE;
    content_pressed = WM_REF_NONE;
    content_pressed_btn = 1;
    title_btn_armed_win = WM_REF_NONE;
    title_btn_armed_kind = -1;
    title_btn_pressed_active = 0;
    title_hover_win = WM_REF_NONE;
    title_hover_kind = -1;
    WM_REDRAW();
    wm_exit_requested = 0;

    wm_render_reset(); // first frame must be a full repaint -- see wm_render.c
    // Nothing open, nothing drawn -- at session START only: a mid-session
    // full repaint (a font, a mode) must not make an open overlay look
    // freshly opened.
    wm_overlay_reset();
    if (wm_greeter) {
        // THE LOGIN SCREEN ALONE: no tray, no setup hold, no notices -- the
        // greeter draws one overlay over a wallpaper (wm_login.h).
        wm_login_show(WM_LOGIN_GREETER);
    } else {
        // THE TRAY IS THE DESKTOP SHELL'S (wm_tray.h): what is read here is
        // what toywm still does with the facts behind it.
        layout_init();         // the layouts, for Super+Space's switcher
        wm_notify_init();      // notifications and Do Not Disturb
        crash_notice_init();   // after the app list: a notice names the app
        wm_setup_hold_begin();  // First-boot setup on its way: no desktop until it is up
        drives_init();         // the sticks already in are not news
        battery_init();        // the low notice, not news at sign-in
    }

    // Announced once per run of this loop. Reset here rather than
    // declared static-and-forgotten, because `gui` can re-enter it:
    // announcing again after an "Exit to shell" and a restart is
    // correct, and the kernel treats a repeat announcement as the same
    // announcement anyway.
    int announced_ready = 0;

    int mx, my;
    uint8_t buttons;
    wm_rawin_mouse(&mx, &my, &buttons);
    int prev_mx = mx, prev_my = my;
    uint8_t prev_buttons = buttons;

    for (;;) {
        wm_windows_reap();   // last iteration's closed windows: nothing holds one now
        // The ring-0 loop halted here until the next interrupt. `hlt` is
        // PRIVILEGED, so in ring 3 it is a #GP -- and it was the first
        // thing this desktop hit on its very first run.
        //
        // What replaces it is a WAIT WITH A DEADLINE, because a
        // compositor has both kinds of wake source at once: input and
        // client requests arrive as EVENTS, while the clock, the pings
        // and its clients' timers are work nobody sends it an event for.
        // Waiting on only the events stops the clock; waiting on only a
        // deadline is the poll this used to be. `poll()` with a timeout
        // is how every Wayland compositor and the X server spell it.
        //
        // What it bought is smaller than it sounds -- 42% of a host core
        // to 37% over an idle 30 s -- because the kernel's idle context
        // spins rather than halting (docs/roadmap/roadmap.md).
        //
        // READINESS, not delivery: sys_wait_ready() consumes nothing, so
        // wm_rawin_pump() below still drains the whole queue. A wait that
        // returned an event would hide one from the pump every time.
        //
        // THREE THINGS MUST DEFEAT THE WAIT, all invisible to the kernel.
        // Input already in ring-3 memory -- injected from the debug
        // console, or real input the pump drained into wm_rawin's queues
        // -- wakes nobody, and the loop takes one key and one button
        // edge per iteration, so a press would block with its release
        // still queued. And a repaint we already owe should not wait
        // 100 ms to happen, which also keeps the first frame prompt.
        {
            uint32_t wait_ms = WM_IDLE_WAIT_MS;
            uint64_t due = wm_client_next_timer_due();
            uint64_t drag_due = wm_debug_paced_due_ns();
            if (drag_due && (!due || drag_due < due)) due = drag_due;
            if (due) {
                // ROUNDED UP: a wait that ends short of the deadline
                // finds nothing due and waits 0 ms -- a spin, not a timer.
                uint64_t now_ns = sys_monotonic_ns();
                uint64_t in_ms = due > now_ns ? (due - now_ns + 999999) / 1000000 : 0;
                if (in_ms < wait_ms) wait_ms = (uint32_t)in_ms;
            }
            if (wm_debug_work_pending() || wm_rawin_pending()) {
                wait_ms = 0;
            } else if (redraw_pending || overlay_close_frame() || g_cursor_owed) {
                // A frame is owed: park until it is due, not until the
                // next input -- ROUNDED UP, as the timer above is.
                uint64_t w = frame_wait_ns(sys_monotonic_ns());
                uint32_t ms = (uint32_t)((w + 999999) / 1000000);
                if (ms < wait_ms) wait_ms = ms;
            }
            // A ghost in flight wants a frame every WM_ANIM_FRAME_MS, not
            // the idle park (wm_anim.h).
            if (wm_anim_active() && wait_ms > WM_ANIM_FRAME_MS)
                wait_ms = WM_ANIM_FRAME_MS;
            {
                int tw = wm_tabdrag_wait_ms();
                if (tw >= 0 && (uint32_t)tw < wait_ms) wait_ms = (uint32_t)tw;
                int fw = wm_flash_wait_ms();
                if (fw >= 0 && (uint32_t)fw < wait_ms) wait_ms = (uint32_t)fw;
            }
            {
                int nw = taskbar_numbers_wait_ms();
                if (nw >= 0 && (uint32_t)nw < wait_ms) wait_ms = (uint32_t)nw;
                int hw = taskbar_autohide_wait_ms();   // an auto-hiding strip's delay or slide
                if (hw >= 0 && (uint32_t)hw < wait_ms) wait_ms = (uint32_t)hw;
            }
            // A field's caret blinks: wake for its next flip.
            {
                int tip = wm_tooltip_wait_ms();   // a tooltip's delay
                if (tip >= 0 && (uint32_t)tip < wait_ms) wait_ms = (uint32_t)tip;
                int ew = emoji_picker_wait_ms();
                if (ew >= 0 && (uint32_t)ew < wait_ms) wait_ms = (uint32_t)ew;
                int ow = wm_overlay_caret_wait_ms();   // the login screen's, a dialog's
                if (ow >= 0 && (uint32_t)ow < wait_ms) wait_ms = (uint32_t)ow;
            }
            // Snap layouts opens after a rest on Maximize, and closes after
            // a grace once the pointer has left it.
            {
                int lw = wm_snaplayout_wait_ms();
                if (lw >= 0 && (uint32_t)lw < wait_ms) wait_ms = (uint32_t)lw;
            }
            // The login screen's trial countdown moves.
            {
                int lw = wm_login_wait_ms();
                if (lw >= 0 && (uint32_t)lw < wait_ms) wait_ms = (uint32_t)lw;
            }
            // A notification's timeout line moves.
            {
                int nw = crash_notice_wait_ms();
                if (nw >= 0 && (uint32_t)nw < wait_ms) wait_ms = (uint32_t)nw;
            }
            // Alt+Tab's card is due when its tap delay ends.
            {
                int sw = wm_switcher_wait_ms();
                if (sw >= 0 && (uint32_t)sw < wait_ms) wait_ms = (uint32_t)sw;
            }

            // Through the channel when there is one, so a client's
            // message defeats this park exactly as a kernel event does
            // -- one wait over both, which is what the wakeword is for.
            //
            // BRACKETED, not just excluded: how much longer than
            // `wait_ms` this takes is the only measurement that sees a
            // stall nobody here caused (wm_watchdog.c).
            wmwd_park_begin(wait_ms);
            if (wm_client_chan_ready()) wm_client_chan_wait((int)wait_ms);
            else sys_wait_ready(wait_ms);
        }

        // Everything from here to wmwd_frame_end() is this frame's WORK.
        // The WAIT above is deliberately outside it: time spent parked
        // is time the WM was not asked to do anything, and counting it
        // would turn every idle frame into a slow one -- and, worse,
        // would stop a silent watchdog from meaning "the stall was not
        // ours". See wm_watchdog.c.
        wmwd_frame_begin();
        wm_spawn_poll();   // pids of launches the worker has started
        wm_conf_poll();    // config writes, to the worker
        uworker_calls_poll();   // one-off worker jobs done: their frame halves
        wm_icons_poll();        // icons first asked for: decoded on the worker
        if (!wm_greeter) drives_frame();   // the drives list the worker read

        wmwd_phase("anim");
        wm_anim_step();   // advance the ghosts; damages, sets redraw_pending
        taskbar_autohide_step(); // and an auto-hiding strip's slide

        // Picks up a cursor theme or size changed from Control Panel or
        // by editing /etc/saunaos.conf. One generation compare per frame
        // and no I/O unless it moved -- the same trick the `.desktop`
        // reload above uses.
        // The config pollers below see a change once the worker has
        // re-read the files they will ask for (wm_watch.c).
        wmwd_phase("config_refresh");
        wm_watch_poll();
        if (!wm_greeter) wm_recent_poll();   // the jump lists' recent files, re-read on the worker

        wmwd_phase("cursor_theme");
        cursor_theme_poll();

        // The kernel's idle work is NOT called from here any more, and
        // this is the deletion `scheduler_idle()` was created to make
        // possible. In ring 0 this loop was what kept the serial debug
        // console answering while the desktop was up -- and every GUI
        // test tool arrives over that console, so moving the WM out
        // would have taken the whole test harness with it. Naming the
        // work kernel-side first (M41 stage 4a, R5) meant the migration
        // deletes a CALL rather than the capability: the kernel drains
        // the console from its own idle path, whoever is running.
        wmwd_phase("idle");

        // One integer compare unless the filesystem actually changed.
        wmwd_phase("desktop_entries");
        poll_desktop_entries();
        wm_shortcut_poll();   // its own counter -- see wm_shortcut.c

        // The wallpaper, on the same generation counter. Its own
        // watchdog phase because it is the one that can be SLOW: a
        // decode is ~180 ms for a 1280x720 JPEG under TCG, and a slow
        // frame blamed on 'desktop_entries' would send the next reader
        // to the wrong file.
        wmwd_phase("wallpaper");
        desktop_poll_config();
        wm_icons_config_poll();   // a new menu or tray size: its icons warmed again
        wm_bg_poll();   // the live background follows the picture's settings
        wm_desklets_poll();   // the desklet host, running while there is a desklet
        wm_shell_poll();      // the Start menu's process

        // The Start button's appearance, on the same counter. Its own
        // phase for the watchdog's sake but not because it is slow --
        // unchanged it is one compare, and a change costs one icon
        // decode that the cache then keeps.
        wmwd_phase("startbutton");
        taskbar_poll_config();
        taskbar_autohide_poll(); // after the mode it reads, before the frame it moves
        wm_shadow_poll_config(); // `desktop.shadows`, same poll
        wm_glass_poll_config();  // `desktop.transparency*`, same poll
        wm_anim_poll_config();   // `desktop.animations`, same poll
        // The tray's and the notices' state: none of it is set up in the
        // greeter (wm_run()'s start), and polling it there faults.
        if (!wm_greeter) {
            crash_notice_poll();
            wm_notify_poll();        // Do Not Disturb's settings, and its end
            wm_setup_hold_poll();
        }
        layout_poll();           // the layout list, or the active one -- the login screen's too
        leave_page_poll();       // the apps asked to close: gone yet?
        close_all_poll();        // ...and a Close all's
        if (!wm_greeter) wm_priv_poll();   // privd's questions, as the Authentication Required dialog
        wm_login_poll();         // the login or lock screen's sign-in, and its clock

        // Drain everything the kernel has queued for us, then read the
        // position out of it. One pump per frame, fully draining -- see
        // wm_rawin.c on why partial draining backs up.
        wmwd_phase("input");
        wm_rawin_pump();
        // AFTER the event queue, never before: a window is created
        // through the kernel and announced there, while its title
        // arrives on the channel. See base/uwmchan.h.
        wm_client_chan_pump();
        wm_screenmode_update();  // a game's own mode, once its window and the focus are known
        wm_rawin_mouse(&mx, &my, &buttons);
        wm_ptrlock_frame(&mx, &my);   // a held pointer: where it is held


        // The `gui` command channel. Polled, not event-driven -- see
        // wm_client_poll_debug(). Every GUI test tool arrives here.
        wm_client_poll_debug();

        // ...and so is the session font, for the same reason: WIN_EV_FONT
        // fires when the SETTING changes and fontd rebuilds a moment
        // later, so the event alone re-maps the atlas about to be
        // replaced. A memory read per frame (abi/font_shm.h's beacon).
        // The scale this desktop was LAID OUT at: what the first frame
        // finds, so a boot at 150% does not grow its windows again.
        static int last_scale;
        if (!last_scale) last_scale = ugfx_scale_pct();
        struct wm_chrome_size chrome = wm_chrome_size();
        ugfx_font_relook();   // a font service started again
        if (ugfx_font_recheck()) {
            // The same job WIN_EV_FONT does: everything this compositor
            // draws is derived from the cell FRESH each frame, so one
            // unconditional repaint is the whole of it.
            wm_render_reset();
            wm_fonts_prepare();
            // Every client too, now that fontd HAS published: a client that
            // draws only on its own events (the taskbar) rechecks on none.
            if (ugfx_scale_pct() != last_scale) {
                // The taskbar FIRST: a window's new rect is kept above it.
                taskbar_rescale();     // its height, and the work area with it
                wm_scale_changed(last_scale, ugfx_scale_pct());
                last_scale = ugfx_scale_pct();
                cursor_theme_rescale();
                wm_layout_changed();
            } else {
                wm_chrome_changed(chrome);   // the title bar is as tall as its font
            }
            wm_client_font_changed();
            wm_logf("wm: font changed -- %dx%d cell\n",
                    ugfx_char_w(), ugfx_char_h());
        }

        // Synthetic input from the serial debug console's `gui click` /
        // `gui drag` (wm_debug_drive.c), consumed at most one event
        // per iteration so each becomes its own tick -- which is what
        // puts a press and its release on separate frames, as every
        // arm-on-press/commit-on-release control here requires.
        //
        // Overrides the real mouse for this iteration only; it does not
        // move the actual cursor, so once the queue drains the pointer
        // is wherever the user left it. Fine for the scripted-test use
        // this exists for, and worth knowing before reading a `gui
        // state` cursor position mid-sequence.
        {
            int ix, iy;
            uint8_t ib;
            if (wm_debug_next_input(&ix, &iy, &ib)) {
                mx = ix; my = iy; buttons = ib;
            } else {
                buttons |= wm_debug_held_buttons();
            }
        }
        int mouse_moved = (mx != prev_mx || my != prev_my) | wm_debug_take_warped();

        // Only on a CHANGE. This loop runs on every timer tick, so an
        // unconditional push would overflow a 32-deep queue in a
        // fraction of a second and report constant drops while the user
        // sat still. See WIN_EV_RAW_MOUSE.
        // A press already held on a client takes every new one first
        // (wm_press_join(): a chord is one press, the window's).
        unsigned downs = (unsigned)(buttons & ~prev_buttons);
        downs &= ~wm_press_join(mx, my, downs, buttons);
        int left_edge_down = (downs & 0x1) != 0;
        if (left_edge_down) wm_handle_left_click(mx, my);

        // bit1 = right button (see mouse.h's mouse_get_state()) -- same
        // edge-triggered pattern as the left button above, dispatching
        // to context_menu.h's popup instead of a window action.
        int right_edge_down = (downs & 0x2) != 0;
        if (right_edge_down && !wm_overlay_modal_open()) wm_handle_right_click(mx, my);

        // MIDDLE AND THE TWO THUMB BUTTONS. Unlike the two above these
        // do no window management at all -- they are handed to the
        // client under the pointer and nothing else. The PRESS only: it
        // arms content_pressed, and the release is that press's, in
        // wm_update_drag_resize(), like the left's and the right's. A
        // client that does not want them ignores them; that is the whole
        // of the compositor's policy here.
        //
        // MIDDLE IS IN THIS LIST BECAUSE IT WAS IN NO LIST. Nothing
        // tested bit 2 anywhere in the WM, so a middle click travelled
        // the whole way up from the driver and was dropped here, having
        // never reached a client. It is delivered on the same terms as
        // the thumb buttons: what it MEANS is the app's business --
        // X11 pastes the primary selection, browsers and file managers
        // open in a new tab, and neither is the compositor's call.
        static const unsigned PASSTHRU[] = {
            WIN_MOUSE_BTN_MIDDLE, WIN_MOUSE_BTN_SIDE, WIN_MOUSE_BTN_EXTRA,
        };
        for (unsigned t = 0; t < sizeof PASSTHRU / sizeof PASSTHRU[0]; t++) {
            unsigned bit = PASSTHRU[t];
            if ((downs & bit) && !wm_overlay_modal_open()) wm_handle_thumb_button(mx, my, bit);
        }

        // A Start-menu action (currently just "Exit to shell") may have
        // just set this -- bail out the same way Esc used to, before
        // touching drag/resize state for a click that was never about a
        // window in the first place. Deferred while a write is pending
        // (below still runs, so the write keeps stepping to completion
        // -- wm_exit_requested stays set and this fires on the very next
        // tick after it finishes) rather than abandoning it mid-write:
        // pending_write's handle owns kernel heap state (see TFS2's
        // struct tfs_write_step) that only gets freed on a terminal
        // fs_write_range_step() result. Same reasoning for pending_read
        // (struct tfs_read_step), and for pending_proc: whichever window
        // started it (apps/terminal.c) has an active vga_sink installed
        // (vga.h) pointing at ITS scrollback -- exiting GUI mode with
        // that still installed would silently swallow the physical
        // shell's own prompt output the moment control returned to it
        // (see vga.h's struct vga_sink doc comment on why a stale sink
        // is dangerous), not just abandon the process.
        if (wm_exit_requested) {
            sys_eprint("wm: exiting GUI mode, returning to shell\n");
            wm_conf_drain(drain_polls);   // what was asked of the worker lands before we go
            // Stop accepting client windows before the desktop stops
            // drawing them -- same reasoning as the pending_* guards
            // above, one layer down: a request serviced after this
            // point would attach a window to a list nobody repaints.
            wm_client_shutdown();
            // Hand the screen back to the console, which owns its own
            // double buffering (see vga.h's vga_present()) rather than
            // inheriting whatever the WM left the flag set to. This used
            // to turn buffering OFF, which left the console drawing --
            // and, when it scrolled, READING -- the framebuffer directly.
            // No vga_resume(). The text console belongs to the kernel,
            // which restores it when it sees the compositor deregister --
            // cleanly, by a kill, or by a fault, all one path (R7). A
            // ring-3 WM resuming it would be reaching for a device it
            // does not own.
            return;
        }

        // Per-frame poll for a pending process (Milestone 1 phase 4b,
        // docs/roadmap/roadmap.md) -- same pending_proc_win accuracy guarantee
        // from bring_to_front()/close_window() as the two blocks above.
        // Unlike those, this poll isn't what makes the process's own
        // output appear -- that already streams straight into the
        // owning window's scrollback via vga_putc()'s active sink
        // (vga.h) the instant each SYS_WRITE syscall runs, driven by
        // scheduler_tick() on every timer interrupt regardless of
        // whether wm_run() happens to be looping right now. This poll
        // only detects completion (SCHED_POLL_EXITED) so the window can
        // be told, and redraws unconditionally while a process is
        // pending so output that streamed in between two mouse-move
        // events still shows up promptly instead of waiting for some
        // unrelated redraw to happen to fire.
        wmwd_phase("clients");
        wm_reap_launched();

        // Client timers, once per frame. This is what a client blocks
        // on instead of polling -- see WIN_REQ_TIMER.
        wm_client_check_timers();
        wm_dialogs_follow();
        wm_client_flush_pending();

        // Liveness, once per frame. Only reports a window that has gone
        // unresponsive WHILE being asked to close -- see
        // wm_client_check_liveness().
        {
            int hung = wm_client_check_liveness();
            if (hung >= 0) wm_offer_force_quit(hung);
        }

        // Mouse movement alone takes wm_render_cursor_move()'s cheap
        // path below (cursor sprite only, not a full scene repaint).
        //
        // THE START MENU USED TO OPT OUT OF THAT ENTIRELY: its hover
        // highlight was derived from (mx, my) inside the draw, so every
        // move forced a full repaint for as long as the menu was open --
        // measured at 60 ms a move on a 1280x720 TCG guest, and 20 of 20
        // moves logged as slow frames against 0 of 20 with the menu
        // closed. It tracks its hovered row now and damages only its own
        // rect when that row changes, so a move within one row costs
        // nothing at all.
        // EVERY OVERLAY'S HOVER, from one table (wm_overlay.h). This
        // used to name three of the six popups here and two more forty
        // lines down, each with its own idea of when to damage -- and
        // whichever one was forgotten had an invisible hover rather
        // than a slow one, because a move alone takes the cursor-only
        // path below and never repaints the scene.
        // AND THE REPAINT IS ASKED FOR, not merely damaged. wm_damage_rect()
        // records a rectangle; it does not schedule a frame, and a plain
        // move takes the cursor-only path below -- so a hover change that
        // only damaged was invisible until something ELSE repainted, which
        // on an idle desktop is the tray clock, once a second. That is the
        // "laggy highlight" symptom exactly, and e960ad3 introduced it by
        // moving each overlay's hover into one table and dropping the
        // `redraw_pending = 1` the per-overlay code had carried -- while
        // fixing the same symptom on the volume flyout.
        if (mouse_moved && wm_overlay_hover(mx, my, buttons)) WM_REDRAW();

        // The hover delay.
        wm_tooltip_update();

        // Title-bar button hover/press feedback -- hover only matters
        // when the mouse actually moved (same cheap-path reasoning as
        // everything else in this loop); the press-commit check runs
        // every tick regardless, same as content_pressed below, since
        // it also needs to react to the button being released even if
        // the mouse hasn't moved since.
        if (mouse_moved) wm_update_title_hover(mx, my);
        // The tooltip and the peek the shell's strip asked for, shown while
        // the pointer is on it (wm_shellbar.h). EVERY FRAME, not on motion:
        // their delays run under a still pointer.
        wm_shellbar_hover(mx, my, buttons);
        // Resting on a Maximize button opens Snap layouts (wm_snaplayout.h).
        wm_snaplayout_poll(mx, my, buttons);
        wm_update_title_btn_press(mx, my, buttons);
        wm_title_tab_middle_update(mx, my, buttons);
        wm_tabdrag_tick(mx, buttons);

        // Modal overlays track their own press/hover the same way, and
        // for the same reason: their buttons arm on press and commit on
        // release, so they need the live cursor every tick, not just the
        // button-down edge wm_handle_left_click() sees. Both are no-ops
        // while their dialog is closed.
        // Live press tracking for whichever overlays have a draggable
        // control -- a slider, a button that arms on press. They need
        // the cursor every tick, not just the button-down edge
        // wm_handle_left_click() sees. The hover half of what used to
        // be here moved into wm_overlay_hover() above, which applies
        // the "nothing re-hovers under a held button" rule for all six
        // rather than for these two.
        wm_overlay_press(mx, my, buttons);

        // A cross-window drag resting on a button raises its window (wm_shellbar.h).
        wm_shellbar_dnd(mx, my, buttons);
        taskbar_resize_update(mx, my, buttons);   // a side strip's edge being dragged

        // Content hover, on the same only-when-the-mouse-moved cheap
        // path as the title-bar hover above. It also has to run once
        // after a button is RELEASED (the suppression inside it lifts
        // then, and the control under the cursor should light up again
        // without needing a further wiggle) -- hence the `|| !buttons`.
        if (mouse_moved || !(buttons & 0x1)) wm_update_content_hover(mx, my, buttons);

        wm_dnd_motion(mx, my, buttons);        // a drag between windows, before either owner
        wm_update_drag_resize(mx, my, buttons);

        taskbar_numbers_poll();

        static uint64_t last_second = (uint64_t)-1;
        uint64_t ticks = sys_ticks();
        uint64_t this_second = ticks / 100;
        if (this_second != last_second) {
            last_second = this_second;
            wm_locale_sync();     // the zone and the region, when a setting moved
            g_clock_ticks++;
            drives_poll();        // USB sticks: arrived, ejected, pulled
            if (!wm_greeter) battery_poll();   // the charge, and the low notice
            wm_lid_poll();        // the lid shut or opened: desktop.lid
            if (!wm_greeter) wm_thermal_poll();   // running hot, too hot
            // A CADENCE, not a generation compare, and network_popup.c
            // says why: there is no netdev generation in the ABI, and
            // the read is a memcpy out of a kernel table with no I/O.
            network_poll();       // the sign-in screen's network button
        }

        // Esc used to always exit the window manager here -- replaced by
        // the Start menu's "Exit to shell" (see wm_system_actions above),
        // which is discoverable instead of a hidden key. Esc itself is
        // deliberately unclaimed at the WM level now, free for a future
        // per-window or modal use (e.g. canceling a confirm dialog)
        // instead of double-booking it as "exit everything".
        int wheel = wm_rawin_take_wheel();
        if (wheel == 0) wheel = wm_debug_next_wheel(); // `gui wheel`, same
                                                        // second-place rule as
                                                        // the injected key below
        int wheel_seen = wheel != 0;   // for the idle clock, before anything takes it

        // The tray's volume-by-wheel is the shell's, over its item on the
        // strip (wm_wheel_target()).
        if (wm_overlay_modal_open()) wheel = 0;   // nothing under a modal scrolls
        // Any open overlay that scrolls, over its own rect
        // (wm_overlay.h). Before the windows, or a Start menu taller
        // than its pane would scroll whatever is behind it.
        if (wheel != 0 && wm_overlay_wheel(mx, my, wheel)) wheel = 0;
        if (wheel != 0) {
            wm_focus_sync();   // the target may be the focused window's popup
            int wt = wm_wheel_target(mx, my);
            // No damage here: a client that scrolls presents a frame of its own.
            if (wt >= 0) wm_client_send_wheel(windows[wt], wheel);
        }

        // EVERY QUEUED KEY, not one a frame: a burst (a paste, a held key
        // under a slow frame) otherwise outran the frame rate and the ring
        // dropped what it could not hold. Bounded, so a flood still lets
        // the frame finish.
        int any_key = 0;
        for (int keys_seen = 0; keys_seen < WM_KEYS_PER_FRAME; keys_seen++) {
            uint8_t key_mods = 0;
            int key_down = 1;
            int key = wm_rawin_take_key(&key_mods, &key_down);
            // A `gui key` from the debug console, if the real keyboard had
            // nothing -- deliberately second, so a human at the keyboard is
            // never pre-empted by a queued test keystroke. One a frame, and
            // only on the first pass: the drain below is the real keyboard's.
            if (key == -1 && keys_seen == 0) {
                int injected = wm_debug_next_key_full(&key_mods, &key_down);
                if (injected) key = injected;
                else key_down = 1;   // nothing injected: leave the default alone
            }

            if (key != -1) {
                // Before routing: a client must hear it is focused before
                // its first key, and the inhibitor must not outlive focus.
                wm_focus_sync();
                int f = wm_focus_index();
                int kt = wm_key_target(f); // a popup of f's client, or f
                // A drag from the shell's desktop has its own Esc: the press that
                // began it took no focus.
                if (key == 0x1B && wm_dnd_from_desk()) kt = wm_shelldesk_target();

                // Alt+F4 closes the focused window, and is handled HERE
                // rather than delivered to the app -- a window-manager
                // shortcut, exactly as it is in Windows (routed through
                // DefWindowProc to WM_SYSCOMMAND/SC_CLOSE) and in KDE
                // (a KWin global shortcut). The app still decides what
                // happens, because this asks through the same
                // wm_request_close() the X button uses and a client may
                // refuse it; what the app does NOT get is the chance to
                // silently swallow the keystroke, which is the whole
                // point of the shortcut existing.
                //
                // Matched on the modifier bit rather than a dedicated
                // KEY_ALT_F4 code: nothing is folded for a function key
                // the way Ctrl/Alt are folded into a letter, so mods are
                // usable here, and this generalises to any future
                // Alt+F<n> without a new code each time.
                // Super/Win TOGGLES the Start menu -- open if closed,
                // close if open, exactly as on Windows and KDE. A
                // window-manager shortcut like Alt+F4 below, consumed
                // here so it never reaches the focused window: a
                // full-screen app must not be able to swallow the Start
                // menu.
                //
                // Suppressed while a MODAL overlay owns input (the
                // confirm dialog, the file picker). Those take the
                // screen deliberately, and opening a menu behind one
                // would leave two things claiming the next click.
                // The context menu is not modal in that sense and is
                // simply replaced.
                // ANY OTHER KEY PRESSED WHILE SUPER IS HELD means this
                // Super was a MODIFIER, not the Start-menu gesture. Set
                // here rather than inside the shortcut branch, because it
                // is true whether or not the combination was bound: holding
                // Super and typing E must not open the menu on the way out
                // even when nothing is bound to Super+E.
                if (key_down && key != KEY_SUPER && (key_mods & KEY_MOD_SUPER))
                    g_super_used = 1;

                if (key == KEY_SUPER) {
                    // **BOTH EDGES, AND THE GESTURE IS ON THE RELEASE.**
                    // Super is a modifier now (api/keyboard.h), so pressing
                    // it ARMS and anything pressed while it is held disarms;
                    // only a release that was never used toggles the Start
                    // menu. Windows and KDE both behave exactly this way,
                    // and it is what lets Super+E exist at all -- opening
                    // the menu on the press would open it on the way into
                    // every Super shortcut.
                    taskbar_super_held(key_down);   // the numbers, after a rest
                    if (key_down) {
                        g_super_used = 0;
                    } else if (layout_switching()) {
                        // SUPER+SPACE ENDS ON SUPER'S RELEASE: the
                        // picked layout becomes the active one.
                        layout_switch_commit();
                        WM_REDRAW();
                    } else if (!g_super_used && !wm_overlay_modal_open() &&
                               !wm_shortcut_inhibited(f)) {
                        if (wm_shell_start_up()) wm_shell_start_close();
                        else wm_shell_start_open();
                        WM_REDRAW();
                    }
                } else if (key == KEY_ALT && !key_down && wm_switcher_active()) {
                    // ALT+TAB ENDS ON ALT'S RELEASE: the pick is raised
                    // and focused. The release still reaches the client
                    // that saw Alt go down -- one tracking held keys
                    // (DOOM strafes on Alt) must not think it still is.
                    wm_switcher_commit();
                    if (kt >= 0 && wm_client_is_client_window(windows[kt]))
                        wm_client_send_key_up(windows[kt], key, key_mods);
                    WM_REDRAW();
                } else if (key != -1 && !key_down) {
                    // A RELEASE GOES STRAIGHT TO THE FOCUSED CLIENT, and
                    // takes none of the shortcut branches below: Super
                    // and Alt+F4 act on the PRESS, exactly as
                    // docs/gui-guidelines.md's arm-then-commit rule says
                    // a control should, and firing them again on the way
                    // up would toggle the Start menu twice per keystroke.
                    //
                    // A client can therefore see a release whose press
                    // the WM consumed -- Super held over a window, say.
                    // It has to tolerate that, and every real system says
                    // the same: an X11 grab produces exactly this shape.
                    // Tracking held keys means ignoring an up you have no
                    // down for, which is the sane implementation anyway.
                    if (kt >= 0 && !wm_keys_private() &&
                        wm_client_is_client_window(windows[kt])) {
                        wm_client_send_key_up(windows[kt], key, key_mods);
                    }
                } else if (key == ' ' && (key_mods & KEY_MOD_SUPER) &&
                           !(key_mods & (KEY_MOD_CTRL | KEY_MOD_ALT)) &&
                           !wm_shortcut_inhibited(f) &&
                           layout_switch_step((key_mods & KEY_MOD_SHIFT) ? -1 : 1)) {
                    // SUPER+SPACE walks the keyboard layouts; Super's
                    // release takes the pick (layout_popup.h). Before the
                    // overlays, because the switcher IS one and its next
                    // Space must reach this branch, not its key handler.
                    WM_REDRAW();
                } else if ((key == '\t' || switcher_app_key(key)) &&
                           (key_mods & KEY_MOD_ALT) &&
                           !(key_mods & (KEY_MOD_CTRL | KEY_MOD_SUPER)) &&
                           !wm_overlay_modal_open() && !wm_shortcut_inhibited(f) &&
                           wm_switcher_step((key_mods & KEY_MOD_SHIFT) ? -1 : 1,
                                            key != '\t')) {
                    // ALT+TAB, and ALT+` over the focused app's windows
                    // (wm_switcher.h). Before the overlays, because the
                    // switcher IS one and its next Tab must reach this
                    // branch, not its key handler. INHIBITABLE, as
                    // Alt+Space is: DOOM's map is Tab and it strafes on Alt.
                    WM_REDRAW();
                } else if ((key == '.' || key == ';') && (key_mods & KEY_MOD_SUPER) &&
                           !(key_mods & (KEY_MOD_CTRL | KEY_MOD_ALT)) &&
                           !wm_overlay_modal_open() && !wm_shortcut_inhibited(f)) {
                    // SUPER+PERIOD (and Super+semicolon): the emoji picker at
                    // the caret, Windows' keys (emoji_picker.h). Before the
                    // overlays, so a second press closes the open picker.
                    emoji_picker_toggle();
                    WM_REDRAW();
                } else if ((key == 'v' || key == 'V') && (key_mods & KEY_MOD_SUPER) &&
                           !(key_mods & (KEY_MOD_CTRL | KEY_MOD_ALT)) &&
                           !wm_overlay_modal_open() && !wm_shortcut_inhibited(f) && !wm_keys_private()) {
                    // SUPER+V: clipboard history, the emoji panel's Clipboard
                    // tab -- Windows' key. Not over a password being typed.
                    emoji_picker_toggle_clipboard();
                    WM_REDRAW();
                } else if ((key == 'l' || key == 'L') && (key_mods & KEY_MOD_SUPER) &&
                           !(key_mods & (KEY_MOD_CTRL | KEY_MOD_ALT)) && !wm_greeter && !wm_login_open) {
                    // SUPER+L LOCKS (users D2c), Windows' and KDE's key: the
                    // lock screen over everything, the session's own password
                    // to come back. Not inhibitable -- a game must not keep
                    // the machine from being locked.
                    wm_login_show(WM_LOGIN_LOCK);
                } else if (wm_overlay_key(key, key_mods)) {
                    // AN OPEN OVERLAY OWNS THE KEYBOARD, which is what lets
                    // the Start menu be typed into -- xdg_popup's grab, and
                    // Windows' menu loop, both put the keyboard here. It
                    // consumes only what it acts on (see wm_overlay.h), so a
                    // shortcut is not shadowed by a popup being open.
                    WM_REDRAW();
                } else if (!wm_shortcut_inhibited(f) &&
                           wm_shortcut_fire(key, key_mods)) {
                    // A BOUND KEY NEVER REACHES A WINDOW. Checked before
                    // Alt+F4 and before routing, because a shortcut is the
                    // compositor's and an app cannot be allowed to shadow
                    // one (wm_shortcut.c).
                    WM_REDRAW();
                } else if ((key == 'd' || key == 'D' || (key >= '1' && key <= '9') ||
                            key == 'a' || key == 'A' || key == 'n' || key == 'N') &&
                           (key_mods & KEY_MOD_SUPER) &&
                           !(key_mods & (KEY_MOD_CTRL | KEY_MOD_ALT | KEY_MOD_SHIFT)) &&
                           !wm_greeter && !wm_login_open && !wm_overlay_modal_open() &&
                           !wm_shortcut_inhibited(f)) {
                    // SUPER+D SHOWS THE DESKTOP, and again brings the windows
                    // back -- Windows' key, KDE's Meta+D (wm_showdesk.h).
                    // SUPER+1..9 IS A CLICK ON THAT TASKBAR BUTTON, pins
                    // counted -- Windows' Win+1..9. SUPER+A and SUPER+N
                    // toggle Quick Settings and the notifications card,
                    // Windows 11's keys. After the bound keys, so a binding
                    // on any wins; and like a click, they close an open
                    // popup first -- read before that, so a second press
                    // closes its own card rather than reopening it.
                    int qs = wm_cards_asked() == WIN_CARD_QUICK, cal = wm_cards_asked() == WIN_CARD_CALENDAR;
                    wm_overlay_close_others(0);
                    if (key >= '1' && key <= '9') taskbar_activate_nth(key - '1');
                    else if (key == 'a' || key == 'A') { if (!qs && tray_quick_grouped()) wm_cards_open(WIN_CARD_QUICK, 0); }
                    else if (key == 'n' || key == 'N') { if (!cal) wm_cards_open(WIN_CARD_CALENDAR, 0); }
                    else wm_show_desktop_toggle();
                    WM_REDRAW();
                } else if ((key == 't' || key == 'T' || key == 0x14) && f >= 0 && !windows[f]->desklet &&
                           (key_mods & KEY_MOD_CTRL) && (key_mods & KEY_MOD_SUPER) &&
                           !(key_mods & KEY_MOD_ALT) && !wm_shortcut_inhibited(f)) {
                    // CTRL+SUPER+T: Always on Top for the focused window --
                    // PowerToys' Win+Ctrl+T. Every window, a self-framed one
                    // too: the state is the compositor's, not the frame's.
                    wm_set_above(f, !windows[f]->above);
                } else if ((key == KEY_ARROW_LEFT || key == KEY_ARROW_RIGHT ||
                            key == KEY_ARROW_UP || key == KEY_ARROW_DOWN) && f >= 0 && !windows[f]->desklet &&
                           (key_mods & KEY_MOD_SUPER) &&
                           !(key_mods & (KEY_MOD_CTRL | KEY_MOD_ALT | KEY_MOD_SHIFT)) &&
                           !wm_overlay_modal_open() && !wm_shortcut_inhibited(f) &&
                           wm_snap_key(f, key)) {
                    // SUPER+ARROWS snap the focused window -- Windows' keys
                    // (wm_snap.h). f may be renumbered after this.
                    WM_REDRAW();
                } else if ((key == 'z' || key == 'Z') && f >= 0 && !windows[f]->desklet && (key_mods & KEY_MOD_SUPER) &&
                           !(key_mods & (KEY_MOD_CTRL | KEY_MOD_ALT | KEY_MOD_SHIFT)) &&
                           !wm_overlay_modal_open() && !wm_shortcut_inhibited(f) &&
                           wm_snaplayout_open_for(f)) {
                    // SUPER+Z: Snap layouts for the focused window, by keyboard.
                    WM_REDRAW();
                } else if (key == ' ' && (key_mods & KEY_MOD_ALT) && f >= 0 &&
                           !wm_shortcut_inhibited(f) && !windows[f]->no_decor) {
                    // ALT+SPACE: the focused window's menu, at its corner --
                    // Windows' system-menu shortcut (KDE's is Alt+F3). The
                    // one way back from FULLSCREEN, which has no title bar
                    // and hides the taskbar, and whose content area's
                    // right-click belongs to the app. INHIBITABLE like any
                    // compositor shortcut (DOOM strafes + uses with it);
                    // Alt+F4 below is the break that is not. A window that
                    // draws its own frame (WIN_HINT_NO_DECOR) draws its own
                    // menu too, so Alt+Space is ITS key.
                    int mx0 = windows[f]->x + 8, my0 = windows[f]->y + 8;
                    if (mx0 < 8) mx0 = 8;
                    if (my0 < 8) my0 = 8;
                    wm_open_window_menu(f, mx0, my0);
                    WM_REDRAW();
                } else if ((key == KEY_F7 || key == KEY_F8) && (key_mods & KEY_MOD_ALT) && f >= 0 &&
                           !(key_mods & (KEY_MOD_CTRL | KEY_MOD_SUPER)) && !wm_shortcut_inhibited(f) &&
                           !windows[f]->no_decor && !windows[f]->phys_keys &&
                           wm_kbdmove_start(f, key == KEY_F8)) {
                    // ALT+F7 / ALT+F8 move or size the focused window from
                    // the keyboard, GNOME's keys (wm_kbdmove.h). NOT a
                    // window that owns its keys -- one drawing its own frame
                    // (its menu has Move, as Alt+Space is its), or reading
                    // them by position: DOS's Alt+F7 clears DOSKEY's history,
                    // Norton Commander's finds a file. A window that cannot
                    // be moved (maximized, fixed-size) hears the key too.
                    WM_REDRAW();
                } else if (key == KEY_F4 && (key_mods & KEY_MOD_ALT) && f >= 0) {
                    // A DESKLET IS REMOVED FROM ITS OWN MENU, never by Alt+F4: the
                    // key is swallowed, as it is on KDE's desktop.
                    if (!windows[f]->desklet)
                        wm_request_close(f); // may shift windows[] -- f is dead after this
                    WM_REDRAW();
                } else if (key == 0x1B && key_down && wm_desklets_editing() && !wm_shell_start_up() &&
                           (f < 0 || windows[f]->desklet)) {
                    // ESC ENDS EDIT MODE where the desktop or a desklet has
                    // the keys (wm_desklets.h) -- not where a window has them.
                    wm_desklets_set_edit(0);
                    WM_REDRAW();
                } else if (key != -1 && key_to_window(kt, key, key_mods)) {
                    WM_REDRAW();
                } else if (f < 0 && key != -1 && !wm_overlay_modal_open()) {
                    // No window has the focus: the DESKTOP is the focus,
                    // the shell's surface, which draws its own answer.
                    wm_shelldesk_key(key, key_mods);
                }
                // Typing is the single most common redraw
                // trigger this loop sees besides mouse movement -- worth
                // reporting precisely rather than falling back to a full
                // repaint for every keystroke.
                if (f >= 0) wm_damage_window_rect(windows[f]->x, windows[f]->y, windows[f]->w, windows[f]->h);
                WM_REDRAW();
            }

            if (key != -1) any_key = 1;
            if (key == -1 || !wm_rawin_has_key()) break;
        }

        // After every key: the switcher shows once its tap delay is up,
        // and drops a window that closed under it.
        wm_switcher_tick();

        // THE IDLE CLOCK, once every input source has been read. Any of
        // them resets it and stops a running saver; a quiet machine
        // starts one after the configured minutes (wm_idle.h).
        wm_idle_poll(mouse_moved || buttons != prev_buttons || any_key || wheel_seen ||
                     wm_vt_hidden);

        prev_mx = mx; prev_my = my; prev_buttons = buttons;

        // With double buffering there's no flicker to hide, so redraw as
        // soon as anything changes -- throttling here only added cursor lag.
        //
        // Two tiers: anything that actually changed the scene (a click,
        // a drag/resize in progress, a window opening/closing, a key or
        // wheel event delivered to an app, the once-a-second clock tick)
        // sets redraw_pending and gets a full repaint. Mouse movement
        // alone -- by far the most common event this loop sees -- takes
        // wm_render_cursor_move()'s cheap path instead: it doesn't touch
        // redraw_pending at all, so a plain full redraw still happens
        // exactly when it used to. See wm_render.c's dirty-rectangle
        // comments for why this split is worth having.
        // LAST, because the things that MOVE an overlay run late: the
        // once-a-second block above hides or shows a tray icon and
        // re-measures the clock, and a tray popup is anchored to its
        // tray item -- so its rect changes after every other poll has
        // run. Anything earlier cannot see it (measured: the check sat
        // with the other polls and never fired once).
        wm_overlay_poll_geometry();
        wm_focus_sync();   // a minimize, a restore or a new window this frame

        if (redraw_pending) wm_keep_sync();   // whatever moved asked for a frame
        wm_winview_frame();   // the shell's window list, when a row changed

        wmwd_phase("render");
        int rendered = 0;
        uint64_t frame_now = sys_monotonic_ns();
        int frame_due = frame_wait_ns(frame_now) == 0;
        int cursor_moved = mouse_moved || wm_cursor_shape_changed(mx, my);
        if (!(redraw_pending || overlay_close_frame() || g_cursor_owed)) g_owed_ns = 0;
        else if (!g_owed_ns) g_owed_ns = frame_now;
        if (wm_vt_hidden) {
            // Nothing reaches the screen: drop what is owed rather than
            // pace frames into a scratch page. wm_vt_shown() owes a full one.
            redraw_pending = 0;
            g_cursor_owed = 0;
        } else if ((redraw_pending || overlay_close_frame()) && frame_due) {
            redraw_pending = 0;
            g_cursor_owed = 0;   // the frame draws the cursor where it is
            g_last_frame_ns = frame_now;
            wm_render_frame(mx, my);
            vb_frame_shown(frame_now, sys_monotonic_ns());
            wm_client_update_suspended();   // what this frame covered or uncovered
            rendered = 1;
            wm_maximize_frame_done();
        } else if (cursor_moved || g_cursor_owed) {
            // The shape moves while the mouse does not: a client answers
            // a motion event frames later, by which time the pointer has
            // usually stopped. A hardware cursor is a register write and
            // goes at once; a software one is a present, paced as a frame.
            if (wm_hwcursor_active()) {
                wm_render_cursor_move(mx, my);
            } else if (frame_due && !redraw_pending && !overlay_close_frame()) {
                g_cursor_owed = 0;
                g_last_frame_ns = frame_now;
                wm_render_cursor_move(mx, my);
                vb_frame_shown(frame_now, sys_monotonic_ns());
            } else {
                g_cursor_owed = 1;
            }
        }
        if (!rendered && (redraw_pending || overlay_close_frame())) g_frames_paced++;
        // A job still on the worker (a refresh, a decode) is owed as well,
        // and the strip's slide. A BUTTON'S GLIDE IS THE SHELL'S: `gui sync`
        // waits for it only with the pointer on the strip (cmd_sync), so a
        // test that needs it over polls the taskbar report's `gliding`.
        wm_debug_sync_frame(redraw_pending || overlay_close_frame() || uworker_pending() || wm_spawn_pending() ||
                            taskbar_sliding());
        wm_debug_waits_frame();

        // THE DESKTOP IS USABLE AT ITS FIRST COMPOSITED FRAME, and that
        // is why the announcement is here and not at the compositor
        // claim four hundred lines up. Everything between the two can
        // still fail -- the framebuffer grant, the font, the cursor
        // theme, the desktop entries -- and a desktop that has claimed
        // the role but drawn nothing is exactly the state `After=` used
        // to be unable to tell from a working one.
        //
        // sys_notify_ready() is a no-op for anything init does not
        // supervise, so this is correct whether the desktop was started
        // as a service or by hand from the shell. See rt/sys.h.
        // Behind a text VT from the start, it is as ready as it can be.
        if ((rendered || wm_vt_hidden) && !announced_ready) {
            announced_ready = 1;
            sys_notify_ready();
            wm_iowatch_start();
            wm_icons_warm(0, uui_menubar_icon_px());   // the tray's icons are the shell's
        }

        wmwd_frame_end();
    }
}
