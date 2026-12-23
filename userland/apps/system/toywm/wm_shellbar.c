// The strip's surface, the desktop shell's to draw, and what its buttons ask
// -- see wm_shellbar.h.
#include "wm_shellbar.h"

#include "wm_internal.h"
#include "wm_desklets.h"
#include "wm_shell.h"
#include "wm_glass.h"
#include "wm_log.h"
#include "wm_conf.h"   // wm_conf_writing(): the pins are told once written
#include "wm_taskbar.h"
#include "wm_tray.h"
#include "wm_peek.h"
#include "wm_tooltip.h"
#include "wm_recent.h"
#include "wm_dnd.h"
#include "wm_rawin.h"         // Shift at a press: a new window
#include "taskbar_jumplist.h"
#include "taskbar_menu.h"
#include "win_proto.h"
#include "base/ugrow.h"
#include "base/uappreg.h"
#include "base/ustartstore.h"
#include "ui/uui_primitives.h"
#include "kapi.h"
#include "rt/sys.h"
#include <stdio.h>

_Static_assert(TASKBAR_EDGE_BOTTOM == 0 && TASKBAR_EDGE_TOP == 1 && TASKBAR_EDGE_LEFT == 2 &&
               TASKBAR_EDGE_RIGHT == 3, "WIN_BAR_EDGE() is the strip's own edge");

// What the shell was last told (WIN_EV_SHELL_BAR, WIN_EV_SHELL_STRIP); `_ok` 0
// until a shell has heard it, so a new one always does.
static struct { int32_t a, b; uint32_t mods; } g_told, g_told_strip;
static int g_told_ok, g_strip_ok, g_pins_owed;

static int surface_idx(void) {
    int host = wm_shell_host_pid();
    for (int i = 0; host && i < window_count; i++)
        if (windows[i]->shell == WM_SHELL_BAR && windows[i]->client_pid == host) return i;
    return -1;
}

// The pointer's place ALONG the strip, which a button's x is measured in.
static int along(int mx, int my) { return taskbar_vertical() ? my : mx; }

int wm_shellbar_at(int mx, int my) { return taskbar_band_hit(mx, my) && !wm_top_covers_screen(); }

// ON THE BAND, wherever it is this instant: a slide moves it every frame.
static void place(struct window *w) {
    struct urect r;
    taskbar_band(&r);
    w->x = r.x;
    w->y = r.y;
}

int wm_shellbar_target(void) {
    int i = surface_idx();
    if (i < 0) return -1;
    struct window *w = windows[i];
    if (!w->client_gen[w->client_front]) return -1;   // nothing presented yet
    // A FRAME OF ANOTHER SIZE IS NOT SHOWN (wm_shellbar_draw()), so it takes
    // no input either: a press on the bare ground must not reach a button of
    // the old layout.
    struct urect r;
    taskbar_band(&r);
    if (w->client_w != r.w || w->client_h != r.h) return -1;
    place(w);
    return i;
}

static int g_press_shift;   // Shift was down at the last left press: a click opens a new window

void wm_shellbar_press(int mx, int my, unsigned bit) {
    int i = wm_shellbar_target();
    if (i < 0) return;   // the ground alone: it takes the press
    if (bit == 0x1) g_press_shift = (wm_rawin_pointer_mods() & KEY_MOD_SHIFT) != 0;
    wm_press_arm(i, bit, mx, my);
    wm_client_send_mouse(windows[i], WIN_EV_MOUSE_DOWN, mx, my, bit);
}

void wm_shellbar_adopt(int idx) {
    struct window *w = windows[idx];
    w->shell = WM_SHELL_BAR;
    w->popup = 1;
    w->popup_grab = 0;
    w->popup_parent = WIN_DIALOG_NO_OWNER;
    w->dialog = 0;
    w->modal = 0;
    w->w = w->client_w;   // no chrome
    w->h = w->client_h;
    // A NUMBER OF ITS OWN: a press on it is armed by it (struct wm_ref).
    if (!w->open_seq) w->open_seq = wm_open_seq_for(w->client_pid);
    wm_logf("wm: pid %d's window %u is the strip's\n", w->client_pid, w->client_win);
    wm_shell_hide(idx);
    g_told_ok = g_strip_ok = 0;
    wm_tray_forget();   // until it says where its items are
    g_pins_owed = 1;   // it read the store as it started; a change since is told
    wm_shellbar_poll();
}

int wm_shellbar_presented(int idx, int cw, int ch) {
    struct window *w = windows[idx];
    place(w);
    if (cw != w->w || ch != w->h) taskbar_damage();
    w->w = cw;
    w->h = ch;
    return idx;
}

static int clamp_inset(int v) { return v < 0 ? 0 : v > 0x7F ? 0x7F : v; }

static int push(int type, int32_t a, int32_t b, uint32_t mods) {
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = (uint32_t)type;
    ev.a = a;
    ev.b = b;
    ev.mods = mods;
    return wm_client_push_event(wm_shell_host_pid(), &ev);
}

static void tell_band(void) {
    struct urect r;
    taskbar_band(&r);
    struct taskbar_geom g;
    taskbar_geom(&g);
    int32_t a = (int32_t)((uint32_t)(r.w & 0xFFFF) | ((uint32_t)(r.h & 0xFFFF) << 16));
    int32_t b = (int32_t)((uint32_t)(uint16_t)(int16_t)r.x | ((uint32_t)(uint16_t)(int16_t)r.y << 16));
    uint32_t mods = (uint32_t)taskbar_edge() | (taskbar_slide() == 0 ? WIN_BAR_OUT : 0) | WIN_BAR_DRAWN |
                    WIN_BAR_INSETS(clamp_inset(g.px - r.x), clamp_inset(g.py - r.y),
                                   clamp_inset(r.x + r.w - g.px - g.pw), clamp_inset(r.y + r.h - g.py - g.ph));
    // A SLIDE MOVES THE BAND EVERY FRAME, and the shell draws the same pixels
    // wherever it is: its place is said when the slide is over, not per frame.
    if (g_told_ok && a == g_told.a && mods == g_told.mods && (b == g_told.b || taskbar_sliding())) return;
    // OWED, NOT DROPPED: a full inbox is asked again next frame.
    if (!push(WIN_EV_SHELL_BAR, a, b, mods)) return;
    g_told.a = a;
    g_told.b = b;
    g_told.mods = mods;
    g_told_ok = 1;
}

static void tell_strip(void) {
    struct urect r;
    taskbar_band(&r);
    int32_t a = (int32_t)((uint32_t)(taskbar_bar_h() & 0xFFFF) | ((uint32_t)(taskbar_col_w() & 0xFFFF) << 16));
    int32_t b = 0;
    uint32_t mods = (taskbar_float_on() ? WIN_STRIP_FLOAT : 0) | (wm_glass_on(WM_GLASS_TASKBAR) ? WIN_STRIP_GLASS : 0) |
                    (taskbar_numbers() ? WIN_STRIP_NUMBERS : 0) |
                    (taskbar_overflow_menu_open() ? WIN_STRIP_OVERFLOW : 0) |
                    (taskbar_wide_column() ? WIN_STRIP_WIDE : 0);
    if (g_strip_ok && a == g_told_strip.a && b == g_told_strip.b && mods == g_told_strip.mods) return;
    if (!push(WIN_EV_SHELL_STRIP, a, b, mods)) return;
    g_told_strip.a = a;
    g_told_strip.b = b;
    g_told_strip.mods = mods;
    g_strip_ok = 1;
}

void wm_shellbar_poll(void) {
    if (surface_idx() < 0) return;
    tell_band();
    tell_strip();
    // WHEN THE FILE HAS IT: the shell reads the store, and the write is
    // behind (wm_conf.h).
    if (g_pins_owed && !wm_conf_writing(START_STORE_FILE) && push(WIN_EV_SHELL_NEWS, WIN_SHELL_NEWS_TBPINS, 0, 0))
        g_pins_owed = 0;
}

void wm_shellbar_pins_changed(void) {
    g_pins_owed = 1;
    taskbar_damage();   // a frame, which tells it
}

void wm_shellbar_nth(int n) {
    g_press_shift = 0;   // what it asks for is no pointer's click
    // Not owed: a key pressed while the shell is down has nothing to act on.
    if (surface_idx() >= 0) push(WIN_EV_SHELL_NTH, 0, n, 0);
}

// A FRAME OF ANOTHER SIZE IS NOT SHOWN: the band just changed, and one laid
// out for the old one would hang over the windows. The ground is, until the
// shell's answer comes.
void wm_shellbar_draw(void) {
    int i = wm_shellbar_target();   // -1 for a frame of another size
    if (i >= 0) wm_glass_draw_over(windows[i]);
}

// --- the buttons' rects ----------------------------------------------------------

// In the STRIP'S ORDER, as sent; band coordinates, so a slide moves them too.
static struct rect_entry { uint32_t seq; int hidden; struct win_shell_rect r; } *g_rects;
static int g_nrects, g_rects_cap;
static struct win_shell_rect g_start;
static int g_start_ok;

static void keep_rect(uint32_t seq, int c, const struct win_shell_rect *r) {
    if (c & WIN_RECT_FIRST) { g_nrects = 0; g_start_ok = 0; }
    if (c & WIN_RECT_START) { g_start = *r; g_start_ok = 1; return; }
    if (!UGROW(g_rects, g_rects_cap, g_nrects + 1)) {
        wm_logf("wm: out of memory for a taskbar button's rect\n");
        return;
    }
    g_rects[g_nrects].seq = seq;
    g_rects[g_nrects].hidden = (c & WIN_RECT_HIDDEN) != 0;
    g_rects[g_nrects++].r = *r;
}

static void to_screen(const struct win_shell_rect *r, int *x, int *y, int *w, int *h) {
    struct urect b;
    taskbar_band(&b);
    *x = b.x + r->x;
    *y = b.y + r->y;
    *w = r->w;
    *h = r->h;
}

int wm_shellbar_start_box(int *x, int *y, int *w, int *h) {
    if (!g_start_ok || surface_idx() < 0) return 0;
    to_screen(&g_start, x, y, w, h);
    return 1;
}

int wm_shellbar_button_rect(int idx, int *x, int *y, int *w, int *h) {
    if (idx < 0 || idx >= window_count || surface_idx() < 0) return 0;
    uint32_t seq = windows[idx]->open_seq;
    const struct rect_entry *e = 0;
    for (int k = 0; k < g_nrects && !e; k++)
        if (g_rects[k].seq == seq) e = &g_rects[k];
    // A DIALOG HAS NO BUTTON: its app's does (a group's, or its owner's).
    for (int k = 0; k < g_nrects && !e; k++) {
        int j = wm_window_by_seq(g_rects[k].seq);
        if (j >= 0 && !taskbar_lists_window(idx) && taskbar_same_app(j, idx)) e = &g_rects[k];
    }
    if (!e) return 0;
    to_screen(&e->r, x, y, w, h);
    return 1;
}

int wm_shellbar_rects_describe(char *out, int cap) {
    int n = 0;
    if (g_start_ok)
        n += snprintf(out, (size_t)cap, "[0,%d,%d,%d,%d]", g_start.x, g_start.y, g_start.w, g_start.h);
    for (int k = 0; k < g_nrects && n < cap; k++)
        n += snprintf(out + n, (size_t)(cap - n), "%s[%u,%d,%d,%d,%d]", n ? "," : "", g_rects[k].seq,
                      g_rects[k].r.x, g_rects[k].r.y, g_rects[k].r.w, g_rects[k].r.h);
    return n < cap ? n : cap - 1;
}

// --- the tooltip and the peek ------------------------------------------------------

static struct { int kind, count; uint32_t b; struct win_shell_rect r; } g_tip;
static struct { uint32_t seq; int group; struct win_shell_rect r; } g_peek;
static int g_tip_ours;   // the panel tooltip shows OUR text, so ours to cancel

static void tip_text(char *buf, int cap) {
    buf[0] = 0;
    int i = wm_window_by_seq(g_tip.b);
    switch (g_tip.kind) {
    case WIN_BAR_TIP_TITLE:
        if (taskbar_lists_window(i)) k_strlcpy(buf, windows[i]->title, (size_t)cap);
        break;
    case WIN_BAR_TIP_GROUP:
        // Named as its button is: the registry's name, else the bare app id.
        if (taskbar_lists_window(i)) {
            const char *app = wm_window_app_name_of(windows[i]);
            k_snprintf(buf, cap, "%s, %d windows", app ? app : windows[i]->app_id, g_tip.count);
        }
        break;
    case WIN_BAR_TIP_PIN: {
        const struct gui_app *a = gui_app_by_hash(g_tip.b);
        if (a && a->name) k_strlcpy(buf, a->name, (size_t)cap);
        break;
    }
    case WIN_BAR_TIP_OVERFLOW:
        k_snprintf(buf, cap, "%u more window%s", g_tip.b, g_tip.b == 1 ? "" : "s");
        break;
    default:
        break;
    }
}

void wm_shellbar_hover(int mx, int my, uint8_t buttons) {
    // A held button keeps what it had -- the rule wm_overlay_hover() applies
    // to every overlay.
    if (buttons & 0x1) return;
    int on = wm_shellbar_at(mx, my) && wm_shellbar_target() >= 0;
    // THE PEEK CARD, where it can show every window the button stands for --
    // in the strip's order.
    int wins[8], n = 0;
    int first = on && g_peek.seq ? wm_window_by_seq(g_peek.seq) : -1;
    if (taskbar_lists_window(first) && wm_peek_mode() != WM_PEEK_OFF) {
        uint32_t r = 0;
        for (int i; n < 8 && (i = taskbar_next_in_order(&r)) >= 0; )
            if (taskbar_lists_window(i) && (i == first || (g_peek.group && taskbar_same_app(i, first))))
                wins[n++] = i;
        for (int j = 0; j < n; j++)
            if (!wm_peek_can_show(wins[j])) n = 0;
    }
    int x, y, w, h;
    to_screen(&g_peek.r, &x, &y, &w, &h);
    wm_peek_hover(wins, n, along(x, y), taskbar_vertical() ? h : w, mx, my);
    // Otherwise the tooltip, the title's and the group's only where the peek
    // does not show the windows themselves.
    static char text[WIN_TEXT_MAX + 32];
    text[0] = 0;
    if (on && g_tip.kind && !(n && (g_tip.kind == WIN_BAR_TIP_TITLE || g_tip.kind == WIN_BAR_TIP_GROUP)))
        tip_text(text, (int)sizeof text);
    if (text[0] && !wm_shell_start_up()) {
        to_screen(&g_tip.r, &x, &y, &w, &h);
        wm_tooltip_track(text, x, y, w, h);
        g_tip_ours = 1;
    } else if (g_tip_ours) {
        wm_tooltip_cancel();
        g_tip_ours = 0;
    }
}

// --- a cross-window drag resting on a button ------------------------------------

#define TB_DND_RAISE_MS 600   // a drag resting this long on a button raises its window

// As Windows and KDE do, so the drop can land in it. Once per rest. The
// button's window in front: a group's member highest in windows[].
void wm_shellbar_dnd(int mx, int my, uint8_t buttons) {
    static uint32_t dnd_key;
    static uint64_t dnd_since;
    if (!(wm_dnd_active() && (buttons & 0x1) && wm_shellbar_at(mx, my) && surface_idx() >= 0)) {
        dnd_key = 0;
        return;
    }
    uint32_t key = 0;
    int front = -1;
    for (int k = 0; k < g_nrects; k++) {
        if (g_rects[k].hidden) continue;
        int x, y, w, h;
        to_screen(&g_rects[k].r, &x, &y, &w, &h);
        int pos = along(x, y), len = taskbar_vertical() ? h : w;
        if (along(mx, my) < pos || along(mx, my) >= pos + len) continue;
        if (!key) key = g_rects[k].seq;
        int i = wm_window_by_seq(g_rects[k].seq);
        if (i > front) front = i;
    }
    uint64_t now = sys_monotonic_ns();
    if (key != dnd_key) { dnd_key = key; dnd_since = key ? now | 1 : 0; }
    else if (key && dnd_since && front >= 0 && now - dnd_since >= (uint64_t)TB_DND_RAISE_MS * 1000000ull) {
        // Raised without a click's toggle: the drop wants it IN FRONT.
        wm_bring_forward(front);
        dnd_since = 0;
    }
}

// --- the asks ------------------------------------------------------------------------

// A NEW WINDOW of the app window `i` was started from -- 0 for a window no
// entry started (a program run from a Terminal).
static int new_window_of(int i) {
    const struct gui_app *app = wm_window_entry(i);
    if (!app || !app->exec_path) return 0;
    open_app(app);
    return 1;
}

static void pin_order(uint32_t hash, int c) {
    static const char **ids;
    static int n, cap;
    if (c & WIN_ORDER_FIRST) n = 0;
    const struct gui_app *a = gui_app_by_hash(hash);
    if (a && a->app_id && UGROW(ids, cap, n + 1)) ids[n++] = a->app_id;
    if (!(c & WIN_ORDER_LAST)) return;
    start_store_tb_reorder(ids, n);
    n = 0;
    wm_shellbar_pins_changed();
}

static void menu(int kind, uint32_t b, const struct win_shell_rect *r) {
    int x, y, w, h;
    to_screen(r, &x, &y, &w, &h);
    int pos = along(x, y), ax, ay;
    taskbar_menu_anchor(pos, &ax, &ay);
    int i = wm_window_by_seq(b);
    switch (kind) {
    case WIN_BAR_MENU_LIST:
        if (!taskbar_lists_window(i)) return;
        if (g_press_shift && new_window_of(i)) { g_press_shift = 0; return; }
        taskbar_open_group_menu(i, pos);
        return;
    case WIN_BAR_MENU_WINDOW:
        // The app's jump list, the window's own menu under More -- KDE's
        // task menu.
        if (taskbar_lists_window(i)) wm_open_taskbar_window_menu(i, x, y);
        return;
    case WIN_BAR_MENU_GROUP: {
        // A group of an app with an entry: its jump list, the windows left to
        // the left click's list.
        if (!taskbar_lists_window(i)) return;
        const struct gui_app *app = wm_window_entry(i);
        if (app && app->app_id) taskbar_jumplist_open_group(app, i, ax, ay);
        else taskbar_open_group_menu(i, pos);
        return;
    }
    case WIN_BAR_MENU_PIN: {
        // A PIN WITH NO WINDOW: its jump list, which starts it or takes the
        // pin away in place of a window's rows.
        const struct gui_app *app = gui_app_by_hash(b);
        if (app) taskbar_jumplist_open(app, -1, ax, ay);
        return;
    }
    case WIN_BAR_MENU_OVERFLOW: {
        static uint32_t *seqs;
        static int cap;
        int n = 0;
        if (!UGROW(seqs, cap, g_nrects + 1)) return;
        for (int k = 0; k < g_nrects; k++)
            if (g_rects[k].hidden) seqs[n++] = g_rects[k].seq;
        taskbar_open_overflow_menu(seqs, n, pos);
        return;
    }
    case WIN_BAR_MENU_START: taskbar_menu_open_start(x, y); return;
    case WIN_BAR_MENU_STRIP: taskbar_menu_open_strip(x, y); return;
    default: return;
    }
}

void wm_shellbar_request(int what, uint32_t b, int c, const struct win_shell_rect *r) {
    int i = wm_window_by_seq(b);
    switch (what) {
    case WIN_SHELL_WIN_RECTS:
        keep_rect(b, c, r);
        return;
    case WIN_SHELL_WIN_CLICK:
        // ONLY A WINDOW THE STRIP LISTS: the shell cannot reach a menu, a
        // desklet or another of its own surfaces by guessing a number.
        if (!taskbar_lists_window(i)) return;
        if (g_press_shift) { g_press_shift = 0; if (new_window_of(i)) return; }
        taskbar_activate(i);
        return;
    case WIN_SHELL_WIN_LAUNCH:
        if (c == 1) {
            if (taskbar_lists_window(i)) new_window_of(i);
        } else {
            const struct gui_app *a = gui_app_by_hash(b);
            if (a) open_app(a);
        }
        g_press_shift = 0;
        return;
    case WIN_SHELL_WIN_WIDGET:
        wm_desklets_add(b, r->x, r->y);
        return;
    case WIN_SHELL_WIN_WIDGET_EDIT:
        wm_desklets_set_edit(b != 0);
        return;
    case WIN_SHELL_WIN_ORDER:
        taskbar_order_button(b, (c & WIN_ORDER_GROUP) != 0, (c & WIN_ORDER_FIRST) != 0, (c & WIN_ORDER_LAST) != 0);
        return;
    case WIN_SHELL_WIN_PIN_ORDER:
        pin_order(b, c);
        return;
    case WIN_SHELL_WIN_MENU:
        wm_tooltip_cancel();
        g_tip_ours = 0;
        menu(c, b, r);
        return;
    case WIN_SHELL_WIN_TIP:
        g_tip.kind = c & 0xFF;
        g_tip.count = (int)((unsigned)c >> 8);
        g_tip.b = b;
        g_tip.r = *r;
        return;
    case WIN_SHELL_WIN_UNTIP:
        g_tip.kind = 0;
        return;
    case WIN_SHELL_WIN_PEEK:
        // ITS JUMP LIST'S FILES, checked as the pointer comes onto a window.
        if (b && !g_peek.seq) wm_recent_refresh();
        g_peek.seq = b;
        g_peek.group = (c & WIN_PEEK_GROUP) != 0;
        g_peek.r = *r;
        if (c & WIN_PEEK_CLOSE) {
            wm_peek_close();
            if (g_tip_ours) { wm_tooltip_cancel(); g_tip_ours = 0; }
        }
        return;
    case WIN_SHELL_WIN_START:
        if (wm_shell_start_up()) wm_shell_start_close();
        else wm_shell_start_open();   // closes the other popups itself
        WM_REDRAW();
        return;
    case WIN_SHELL_WIN_TRAY:
        wm_tray_press(b);
        return;
    case WIN_SHELL_WIN_TRAY_RECTS:
        wm_tray_rect(b, c, r);
        return;
    default:
        return;
    }
}

void wm_shellbar_client_gone(int pid) {
    if (!pid || pid != wm_shell_host_pid()) return;
    g_told_ok = g_strip_ok = 0;
    g_nrects = 0;
    g_start_ok = 0;
    g_tip.kind = 0;
    g_peek.seq = 0;
    wm_tray_forget();
    taskbar_damage();   // the ground alone, now
}

int wm_shellbar_describe(char *out, int cap) {
    int i = surface_idx();
    int t = wm_shellbar_target();
    struct window *w = i >= 0 ? windows[i] : 0;
    if (w) place(w);   // where a press would find it now
    struct urect r;
    taskbar_band(&r);
    int n = snprintf(out, (size_t)cap,
                     "\"bar\":{\"surface\":%d,\"shown\":%s,\"rect\":[%d,%d,%d,%d],"
                     "\"band\":[%d,%d,%d,%d],\"told\":%s,\"tray\":%d,\"tray_rects\":[",
                     w ? (int)w->client_win : -1,
                     t >= 0 && wm_taskbar_drawn() ? "true" : "false", w ? w->x : 0, w ? w->y : 0,
                     w ? w->client_w : 0, w ? w->client_h : 0, r.x, r.y, r.w, r.h,
                     g_told_ok ? "true" : "false", tray_left());
    if (n < cap) n += wm_tray_describe(out + n, cap - n);
    if (n < cap) n += snprintf(out + n, (size_t)(cap - n), "]}");
    return n < cap ? n : cap - 1;
}
