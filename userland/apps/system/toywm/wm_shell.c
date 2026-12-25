// The desktop shell's life, and the Start menu it draws -- see wm_shell.h.
#include "wm_shell.h"

#include "wm_internal.h"
#include "wm_helper.h"
#include "wm_keep.h"
#include "wm_log.h"
#include "wm_login.h"
#include "wm_glass.h"
#include "wm_spawn.h"
#include "wm_tooltip.h"
#include "wm_cards.h"
#include "osk.h"
#include "leave_page.h"
#include "wm_overlay.h"
#include "wm_shadow.h"    // wm_damage_window_rect()
#include "wm_taskbar.h"
#include "wm_winview.h"
#include "wm_shellbar.h"
#include "wm_shelldesk.h"
#include "base/uappreg.h"
#include "base/ugrow.h"
#include "base/ustartstore.h"
#include "ui/uui_primitives.h"
#include "rt/sys.h"
#include "kapi.h"
#include <stdio.h>

static void gave_up(void) { wm_shell_start_close(); }

static struct wm_helper g_host = {
    .path = WM_SHELL_HOST, .what = "desktop shell", .until = "Start is opened", .gave_up = gave_up,
};

// An opening is ASKED FOR (OPENING), then answered with READY and a frame,
// which shows it (UP). `g_serial` names the opening, so an answer to one the
// person has already closed shows nothing.
static enum { DOWN, OPENING, UP } g_start;
static uint32_t g_serial;
static int g_told;                // this opening has been sent
static int g_ready;               // ...and answered: the next frame is its
static int g_close_owed;          // a close the shell's inbox had no room for
static uint64_t g_deadline;       // ticks

// Long enough for a shell that has to be started again first. The person ends
// it sooner: Super, Esc (wm_shell_key()) or a press (wm_shell_press()).
#define OPEN_TICKS 500            // 5 s

int wm_shell_is_host(int pid) { return wm_helper_is(&g_host, pid); }
int wm_shell_host_pid(void) { return g_host.pid; }
void wm_shell_want(void) { wm_helper_ask_again(&g_host); }
int wm_shell_start_up(void) { return g_start != DOWN; }

static int surface_idx(void) {
    for (int i = 0; i < window_count; i++)
        if (windows[i]->shell == WM_SHELL_START && windows[i]->client_pid == g_host.pid) return i;
    return -1;
}

// HIDDEN IS AT THE BOTTOM of windows[], as a desklet is: the last entry is
// taken all over for the window in front (bring_to_front()).
void wm_shell_hide(int idx) {
    struct window *w = windows[idx];
    w->state = WIN_MINIMIZED;
    w->popup_grab = 0;
    for (int i = idx; i > 0; i--) windows[i] = windows[i - 1];
    windows[0] = w;
}

static void damage_button(void) {
    int x, y, w, h;
    taskbar_start_hit_rect(&x, &y, &w, &h);
    wm_damage_rect(x, y, w, h);
    WM_REDRAW();
}

static struct win_shell_ground g_ground;

static int tell_news(int what, int32_t b, uint32_t app) {
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_SHELL_NEWS;
    ev.a = what;
    ev.b = b;
    ev.mods = app;
    return g_host.pid && wm_client_push_event(g_host.pid, &ev);
}

static int push(int open) {
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_SHELL_START;
    ev.a = open;
    ev.b = (int32_t)g_serial;
    return g_host.pid && wm_client_push_event(g_host.pid, &ev);
}

// What the shell has not heard, in order: a close before the next opening.
static struct { int key; uint8_t mods; } g_early[32];   // typed before there was a surface
static int g_nearly;

static int g_apps_owed;

static void tell(void) {
    if (g_apps_owed && surface_idx() >= 0 && tell_news(WIN_SHELL_NEWS_APPS, 0, 0)) g_apps_owed = 0;
    if (g_close_owed && push(0)) g_close_owed = 0;
    if (g_close_owed || g_start != OPENING || g_told || surface_idx() < 0) return;
    g_told = push(1);
    if (!g_told) return;
    for (int i = 0; i < g_nearly; i++) wm_client_send_key(windows[surface_idx()], g_early[i].key, g_early[i].mods);
    g_nearly = 0;
}

int wm_shell_key(int key, uint8_t mods) {
    if (g_start != OPENING) return 0;
    if (key == 0x1B) { wm_shell_start_close(); return 1; }
    if (g_told) return 0;   // the surface is there, and the key goes to it
    if (g_nearly < (int)(sizeof g_early / sizeof g_early[0])) {
        g_early[g_nearly].key = key;
        g_early[g_nearly++].mods = mods;
    }
    return 1;
}

int wm_shell_press(void) {
    if (g_start != OPENING) return 0;
    wm_shell_start_close();
    return 1;
}

// Over the Start button, wherever the style put it, a gap off the strip -- none
// for a menu (`flush`) -- and inside the dock area: a centred button's menu cannot hang off an edge.
static void place(int w, int h, int *x, int *y) {
    int sx, sy, sw, sh, gap = g_ground.flush ? 0 : ugfx_char_h() / 2 + 2;
    taskbar_start_rect(&sx, &sy, &sw, &sh);
    struct urect a;
    wm_dock_area(&a);
    enum taskbar_edge e = taskbar_edge();
    if (taskbar_vertical()) {
        *y = taskbar_start_centered() ? a.y + (a.h - h) / 2 : sy;
        if (*y + h > a.y + a.h - gap) *y = a.y + a.h - gap - h;
        if (*y < a.y + gap) *y = a.y + gap;
        *x = e == TASKBAR_EDGE_LEFT ? a.x + gap : a.x + a.w - gap - w;
    } else {
        *x = taskbar_start_centered() ? a.x + a.w / 2 - w / 2 : sx;
        if (*x + w > a.x + a.w - gap) *x = a.x + a.w - gap - w;
        if (*x < a.x + gap) *x = a.x + gap;
        *y = e == TASKBAR_EDGE_TOP ? a.y + gap : a.y + a.h - h - gap;
    }
}

void wm_shell_start_open(void) {
    if (g_start != DOWN || wm_greeter || wm_login_open || wm_overlay_modal_open()) return;
    wm_overlay_close_others("start");
    start_store_recent_on();   // off: the file forgets too, and only this process writes it
    g_start = OPENING;
    if (++g_serial == 0) g_serial = 1;
    g_told = g_ready = g_nearly = 0;
    g_deadline = sys_ticks() + OPEN_TICKS;
    wm_helper_ask_again(&g_host);
    tell();
    damage_button();
}

void wm_shell_start_close(void) {
    if (g_start == DOWN) return;
    int was_up = g_start == UP;
    g_start = DOWN;   // first: dismissing its menu below comes back here
    if (was_up) {
        wm_tooltip_cancel();
        int i = surface_idx();
        if (i >= 0) {
            struct window *w = windows[i];
            wm_damage_window_rect(w->x, w->y, w->w, w->h);
            wm_shell_hide(i);
        }
        wm_client_popups_dismiss(g_host.pid);
    }
    if (g_told) g_close_owed = 1;
    g_told = g_ready = 0;
    tell();
    damage_button();
}

// One of its menus: a popup of the shell's own that takes the pointer.
static int is_menu(const struct window *w) {
    return w->client_pid == g_host.pid && w->popup && w->popup_grab && !w->shell && w->state != WIN_MINIMIZED;
}

int wm_shell_key_target(void) {
    if (g_start == DOWN) return -1;
    for (int i = window_count - 1; i >= 0; i--)
        if (is_menu(windows[i])) return i;
    return surface_idx();
}

void wm_shell_adopt(int idx) {
    struct window *w = windows[idx];
    w->shell = WM_SHELL_START;
    w->popup = 1;
    w->popup_parent = WIN_DIALOG_NO_OWNER;
    w->dialog = 0;
    w->modal = 0;
    w->w = w->client_w;   // no chrome
    w->h = w->client_h;
    wm_keep_never(w->client_pid);   // the next desktop starts a shell of its own
    wm_logf("wm: pid %d's window %u is the Start menu's\n", w->client_pid, w->client_win);
    wm_shell_hide(idx);
    tell();
}

void wm_shell_request(int what, uint32_t serial, const struct win_shell_ground *g) {
    if (serial != g_serial || g_start == DOWN) return;   // of an opening already over
    if (what == WIN_SHELL_READY) { g_ready = g_start == OPENING; g_ground = *g; }
    else if (what == WIN_SHELL_DONE) wm_shell_start_close();
}

// Start is up, or has the keys already: a name typed at once, and Enter, are
// all heard before the first frame.
static int asked(void) { return g_start == UP || (g_start == OPENING && g_told); }
// ...or a card is up: its buttons ask for the same things.
static int may_ask(void) { return asked() || wm_cards_up(); }

void wm_shell_row(int what, const struct win_shell_row *row, int name) {
    if (what == WIN_SHELL_UNTIP) { wm_tooltip_cancel(); return; }
    struct gui_app *app = asked() ? gui_app_by_hash(row->app) : 0;
    int i = surface_idx();
    if (!app || i < 0) return;
    const struct window *w = windows[i];
    if (what == WIN_SHELL_OPEN) open_app(app);
    else if (g_start != UP) return;   // the others are about a row on the screen
    else if (what == WIN_SHELL_MENU) wm_start_row_menu(app, wm_ptr_x, wm_ptr_y);
    else if (what == WIN_SHELL_TIP)
        wm_tooltip_track(name ? app->name : app->comment, w->x + row->x, w->y + row->y, row->w, row->h);
}

// EACH CLOSES WHAT ASKED FIRST: a screenshot must not hold the card, nor the
// lock screen or the Leave page cover it. The keyboard's tile does not.
void wm_shell_act(int what) {
    if (!may_ask()) return;
    if (what == WIN_SHELL_OSK) { osk_toggle(); return; }   // a tile: the card stays
    wm_cards_close();
    if (what == WIN_SHELL_LOCK) { if (!wm_greeter && !wm_login_open) wm_login_show(WM_LOGIN_LOCK); }
    else if (what == WIN_SHELL_EXIT) leave_page_show(LEAVE_EXIT);
    else if (what == WIN_SHELL_RESTART) leave_page_show(LEAVE_RESTART);
    else if (what == WIN_SHELL_SHUTDOWN) leave_page_show(LEAVE_SHUTDOWN);
    else if (what == WIN_SHELL_SCREENSHOT) wm_spawn("/bin/wm/apps/screenshot", "", 0, 0);
    else if (what == WIN_SHELL_TASKMGR) wm_spawn("/bin/wm/system/taskmgr", "", 0, 0);
    else if (what == WIN_SHELL_DISKS) wm_spawn("/bin/wm/apps/disks", 0, 0, 0);
}

#define SETTINGS_APP "/bin/wm/system/settings"

void wm_shell_settings(int what, const char *piece, int last) {
    static char *text;
    static int len, cap;
    int n = (int)k_strlen(piece);
    if (!UGROW(text, cap, len + n + 1)) { len = 0; return; }
    k_memcpy(text + len, piece, (size_t)n + 1);
    len += n;
    if (!last) return;
    len = 0;
    if (!may_ask()) return;
    wm_cards_close();
    if (what == WIN_SHELL_SETTING) wm_spawn(SETTINGS_APP, text, 0, 0);
    if (what == WIN_SHELL_FILES && text[0] == '/') wm_spawn("/bin/wm/apps/files", text, 0, 0);
    if (what == WIN_SHELL_FIND) {
        char *argv[] = { (char *)SETTINGS_APP, (char *)"--find", text, 0 };
        wm_spawn_argv(argv, 0, 0, 0);
    }
}

void wm_shell_apps_changed(void) { g_apps_owed = 1; tell(); }

// Not owed: one the shell's inbox had no room for is in the file it reads at
// the next opening.
void wm_shell_pin_changed(const char *app_id, int pinned) {
    tell_news(WIN_SHELL_NEWS_PIN, pinned, gui_app_hash(app_id));
}

int wm_shell_start_rect(int *x, int *y, int *w, int *h) {
    int i = g_start == UP ? surface_idx() : -1;
    if (i < 0) return 0;
    *x = windows[i]->x; *y = windows[i]->y; *w = windows[i]->w; *h = windows[i]->h;
    return 1;
}

int wm_shell_over(int px, int py) {
    int x, y, w, h;
    if (!wm_shell_start_rect(&x, &y, &w, &h)) return 0;
    if (uui_hit(x, y, w, h, px, py)) return 1;
    for (int i = 0; i < window_count; i++) {
        const struct window *m = windows[i];
        if (is_menu(m) && uui_hit(m->x, m->y, m->w, m->h, px, py)) return 1;
    }
    return 0;
}

void wm_shell_draw(const struct window *w) { wm_glass_draw_shell(w, &g_ground); }

int wm_shell_presented(int idx, int cw, int ch) {
    static int shown_w, shown_h;
    struct window *w = windows[idx];
    if (g_start == UP && (cw != shown_w || ch != shown_h)) {   // its search is another size
        wm_damage_window_rect(w->x, w->y, shown_w, shown_h);
        place(shown_w = cw, shown_h = ch, &w->x, &w->y);
        w->client_damage_all = 1;
        wm_damage_window_rect(w->x, w->y, cw, ch);
        WM_REDRAW();
    }
    if (g_start != OPENING || !g_ready) return idx;
    shown_w = cw;
    shown_h = ch;
    if (!w->open_seq) w->open_seq = wm_open_seq_for(w->client_pid);
    for (int i = idx; i < window_count - 1; i++) windows[i] = windows[i + 1];
    windows[window_count - 1] = w;   // over every window, as a popup just opened is
    place(cw, ch, &w->x, &w->y);
    w->state = WIN_NORMAL;
    w->popup_grab = 1;
    w->client_damage_all = 1;
    g_start = UP;
    wm_damage_window_rect(w->x, w->y, cw, ch);
    WM_REDRAW();
    return window_count - 1;
}

void wm_shell_client_gone(int pid) {
    if (!pid || pid != g_host.pid) return;
    // ITS MENU GOES WITH IT, but an opening it had not shown is owed to the
    // next one: the person pressed Start and has seen nothing yet.
    if (g_start == UP) { g_start = DOWN; damage_button(); }
    g_told = g_ready = g_close_owed = g_apps_owed = 0;   // the next one reads the entries as it starts
    wm_cards_client_gone(pid);
    wm_shellbar_client_gone(pid);
    wm_shelldesk_client_gone(pid);
    wm_helper_gone(&g_host, pid);
}

void wm_shell_poll(void) {
    if (wm_greeter) return;   // the sign-in screen has no Start
    if (wm_login_open) wm_shell_start_close();
    if (wm_helper_may_start(&g_host)) wm_helper_start(&g_host);
    if (g_start == OPENING && sys_ticks() >= g_deadline) {
        wm_logf("wm: the desktop shell did not open Start (pid %d)\n", g_host.pid);
        wm_shell_start_close();
    }
    tell();
    wm_cards_poll();
    wm_shellbar_poll();
    wm_shelldesk_poll();
}

int wm_shell_describe(char *out, int cap) {
    static const char *const NAME[] = { "down", "opening", "up" };
    int i = surface_idx();
    const struct window *w = i >= 0 ? windows[i] : 0;
    // Hidden, the rect is where the next opening would be, as big as it is now.
    int x = 0, y = 0;
    if (w && g_start == UP) x = w->x, y = w->y;
    else if (w) place(w->client_w, w->client_h, &x, &y);
    int n = snprintf(out, (size_t)cap,
                     "{\"host\":%d,\"failures\":%d,\"start\":\"%s\",\"serial\":%u,\"surface\":%d,"
                     "\"rect\":[%d,%d,%d,%d],",
                     g_host.pid, g_host.failures, NAME[g_start], g_serial, w ? (int)w->client_win : -1,
                     x, y, w ? w->client_w : 0, w ? w->client_h : 0);
    if (n >= cap - 2) return cap - 1;
    n += wm_cards_describe(out + n, cap - n - 1);
    if (n < cap - 2) {
        out[n++] = ',';
        n += wm_winview_describe(out + n, cap - n - 1);
    }
    if (n < cap - 2) {
        out[n++] = ',';
        n += wm_shellbar_describe(out + n, cap - n - 1);
    }
    if (n < cap - 2) {
        out[n++] = ',';
        n += wm_shelldesk_describe(out + n, cap - n - 1);
    }
    if (n < cap - 1) { out[n++] = '}'; out[n] = 0; }
    return n;
}
