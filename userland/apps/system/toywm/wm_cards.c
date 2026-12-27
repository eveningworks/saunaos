// The tray's cards, the desktop shell's to draw -- see wm_cards.h.
#include "wm_cards.h"

#include "wm_internal.h"
#include "wm_shell.h"
#include "wm_flyout.h"   // wm_flyout_dock(): where every tray card goes
#include "wm_log.h"
#include "wm_login.h"
#include "wm_overlay.h"
#include "wm_shadow.h"   // wm_damage_window_rect()
#include "wm_taskbar.h"  // taskbar_band_hit()
#include "wm_tray.h"
#include "wm_shellbar.h"
#include "wm_notify.h"   // the clock's card: its rows seen as it opens
#include "osk.h"
#include "ui/uui_primitives.h"
#include "rt/sys.h"
#include "kapi.h"
#include <stdio.h>

static const char *const NAMES[WIN_CARD_COUNT] = {
    "", "quick", "network", "volume", "brightness", "battery", "layout", "remote", "drives", "calendar",
};

const char *wm_cards_name(int card) { return card > 0 && card < WIN_CARD_COUNT ? NAMES[card] : ""; }

int wm_cards_by_name(const char *name) {
    for (int c = 1; c < WIN_CARD_COUNT; c++) if (!k_strcmp(NAMES[c], name)) return c;
    return 0;
}

// An opening is ASKED FOR (OPENING), then answered with READY and a frame,
// which shows it (UP) -- Start's shape (wm_shell.c). `g_serial` names it.
static enum { DOWN, OPENING, UP } g_state;
static uint32_t g_serial;
static int g_asked, g_shows;      // the card asked for; the one shown now
static unsigned g_flags;
static int g_told, g_ready, g_close_owed;
static int g_osk = -1, g_osk_told = -1;
static uint64_t g_deadline;       // wm_shell.h's two

int wm_cards_up(void) { return g_state != DOWN; }
int wm_cards_asked(void) { return g_state != DOWN ? g_asked : 0; }
int wm_cards_shows(void) { return g_state == UP ? g_shows : 0; }

static int surface_idx(void) {
    int host = wm_shell_host_pid();
    for (int i = 0; host && i < window_count; i++)
        if (windows[i]->shell == WM_SHELL_CARDS && windows[i]->client_pid == host) return i;
    return -1;
}

static int push(int card) {
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_SHELL_CARD;
    ev.a = card;
    ev.b = (int32_t)g_serial;
    ev.mods = g_flags;
    int pid = wm_shell_host_pid();
    return pid && wm_client_push_event(pid, &ev);
}

static void news_osk(void) {
    if (g_osk < 0 || g_osk == g_osk_told || surface_idx() < 0) return;
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_SHELL_NEWS;
    ev.a = WIN_SHELL_NEWS_OSK;
    ev.b = g_osk;
    int pid = wm_shell_host_pid();
    if (pid && wm_client_push_event(pid, &ev)) g_osk_told = g_osk;
}

// What the shell has not heard, in order: a close before the next opening.
static void tell(void) {
    news_osk();
    if (g_close_owed && push(0)) g_close_owed = 0;
    if (g_close_owed || g_state != OPENING || g_told || surface_idx() < 0) return;
    if (g_asked == WIN_CARD_CALENDAR) wm_notify_shell_ready();   // granted before it reads
    if ((g_told = push(g_asked))) g_deadline = sys_ticks() + WM_SHELL_ANSWER_TICKS;
}

static void place(int w, int h, int *x, int *y) { wm_flyout_dock(w, h, x, y); }

// THE CORNER A CARD IS DOCKED AT, and which way it grows: where a card of
// any size goes is worked out from it (the shell's reports, a card shut
// included). Sent when it changes -- the taskbar moved, the screen did.
static int g_corner[3] = { -1, -1, -1 };
static void tell_corner(void) {
    int pid = wm_shell_host_pid(), x, y;
    if (!pid || surface_idx() < 0) return;
    place(0, 0, &x, &y);
    enum taskbar_edge e = taskbar_edge();
    int grow = (e == TASKBAR_EDGE_LEFT ? WIN_CARD_GROWS_RIGHT : 0) | (e == TASKBAR_EDGE_TOP ? WIN_CARD_GROWS_DOWN : 0);
    if (x == g_corner[0] && y == g_corner[1] && grow == g_corner[2]) return;
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_SHELL_PLACED;
    ev.a = x;
    ev.b = y;
    ev.mods = (uint32_t)grow;
    if (wm_client_push_event(pid, &ev)) { g_corner[0] = x; g_corner[1] = y; g_corner[2] = grow; }
}
static void tell_placed(const struct window *w) { (void)w; tell_corner(); }

void wm_cards_open(int card, unsigned flags) {
    if (card <= 0 || card >= WIN_CARD_COUNT || wm_greeter || wm_login_open || wm_overlay_modal_open()) return;
    if (g_state != DOWN) wm_cards_close();
    wm_overlay_close_others("cards");
    g_state = OPENING;
    g_asked = g_shows = card;
    g_flags = flags;
    if (++g_serial == 0) g_serial = 1;
    g_told = g_ready = 0;
    g_deadline = sys_ticks() + WM_SHELL_THERE_TICKS;
    if (card == WIN_CARD_CALENDAR) wm_notify_panel_opened();
    wm_shell_want();
    tell();
}

void wm_cards_close(void) {
    if (g_state == DOWN) return;
    int was_up = g_state == UP;
    g_state = DOWN;
    if (was_up) {
        int i = surface_idx();
        if (i >= 0) {
            struct window *w = windows[i];
            wm_damage_window_rect(w->x, w->y, w->w, w->h);
            wm_shell_hide(i);
        }
    }
    if (g_told) g_close_owed = 1;
    g_told = g_ready = 0;
    g_asked = g_shows = 0;
    tell();
    WM_REDRAW();
}

void wm_cards_toggle(int card) {
    int was = wm_cards_asked();
    wm_overlay_close_others(0);
    if (was != card) wm_cards_open(card, 0);
}

int wm_cards_rect(int *x, int *y, int *w, int *h) {
    int i = g_state == UP ? surface_idx() : -1;
    if (i < 0) return 0;
    *x = windows[i]->x; *y = windows[i]->y; *w = windows[i]->w; *h = windows[i]->h;
    return 1;
}

int wm_cards_over(int mx, int my) {
    int x, y, w, h;
    return wm_cards_rect(&x, &y, &w, &h) && uui_hit(x, y, w, h, mx, my);
}

// A PRESS ON A CARD'S ITEM IS THE STRIP'S, whatever is up: the shell hits it
// and asks (wm_cards_tray()). Handed to the strip's surface here, before a
// popup's grab or this card's press-outside could take it -- closed here, the
// shell's ask would open it again; a client's menu up would swallow it.
static int to_strip(int mx, int my) {
    if (!tray_card_at(mx, my) || !wm_shellbar_at(mx, my) || wm_shellbar_target() < 0) return 0;
    int owner = wm_client_popup_owner();
    if (owner && owner != wm_shell_host_pid()) wm_client_popups_dismiss(owner);
    wm_shellbar_press(mx, my, 0x1);
    return 1;
}

int wm_cards_click(int mx, int my) {
    if (wm_login_open || wm_greeter) return 0;
    if (g_state != DOWN && wm_cards_over(mx, my)) return 0;   // the window's own
    if (to_strip(mx, my)) return 1;
    if (g_state == DOWN) return 0;
    // A card that OPENED ITSELF never takes the click that closes it; a click
    // on the TASKBAR is still the taskbar's.
    int itself = (g_flags & WIN_CARD_F_ITSELF) != 0;
    wm_cards_close();
    return !itself && !taskbar_band_hit(mx, my);
}

// A SECOND PRESS ON ITS ITEM CLOSES IT, the item of the page it turned to as
// well as the one that opened it; another card's item opens that one.
void wm_cards_tray(int card) {
    if (wm_login_open || wm_greeter) return;
    if (g_state != DOWN && (card == g_asked || card == g_shows)) wm_cards_close();
    else wm_cards_open(card, 0);
}

void wm_cards_adopt(int idx) {
    struct window *w = windows[idx];
    w->shell = WM_SHELL_CARDS;
    w->popup = 1;
    w->popup_glass = 1;   // the menus' glass: its ground is marked (ui/uui_popup.h)
    w->popup_parent = WIN_DIALOG_NO_OWNER;
    w->dialog = 0;
    w->modal = 0;
    w->w = w->client_w;
    w->h = w->client_h;
    wm_logf("wm: pid %d's window %u is the tray cards'\n", w->client_pid, w->client_win);
    wm_shell_hide(idx);
    tell();
}

void wm_cards_request(int what, uint32_t serial, int card) {
    if (serial != g_serial || g_state == DOWN) return;   // of an opening already over
    if (card > 0 && card < WIN_CARD_COUNT) g_shows = card;
    if (what == WIN_SHELL_READY) g_ready = g_state == OPENING;
    else if (what == WIN_SHELL_DONE) wm_cards_close();
}

// THE FIRST FRAME SHOWS IT; A FRAME OF ANOTHER SIZE IS DOCKED AGAIN -- a page
// of Quick Settings is another card, anchored at the same corner.
int wm_cards_presented(int idx, int cw, int ch) {
    struct window *w = windows[idx];
    if (g_state == UP) {
        int x, y;
        place(cw, ch, &x, &y);
        if (x != w->x || y != w->y || cw != w->w || ch != w->h) {
            wm_damage_window_rect(w->x, w->y, w->w, w->h);
            w->x = x; w->y = y; w->w = cw; w->h = ch;
            wm_damage_window_rect(x, y, cw, ch);
            tell_placed(w);
            WM_REDRAW();
        }
        return idx;
    }
    if (g_state != OPENING || !g_ready) return idx;
    if (!w->open_seq) w->open_seq = wm_open_seq_for(w->client_pid);
    for (int i = idx; i < window_count - 1; i++) windows[i] = windows[i + 1];
    windows[window_count - 1] = w;   // over every window, as a popup just opened is
    place(cw, ch, &w->x, &w->y);
    w->w = cw;
    w->h = ch;
    w->state = WIN_NORMAL;
    w->popup_grab = 1;
    w->client_damage_all = 1;
    g_state = UP;
    tell_placed(w);
    wm_damage_window_rect(w->x, w->y, cw, ch);
    WM_REDRAW();
    return window_count - 1;
}

// NOT A CARD THAT OPENED ITSELF: nobody asked for it, and what they type goes
// on to the window they were typing in, as it did when the compositor drew it.
int wm_cards_key_target(void) {
    return g_state == UP && !(g_flags & WIN_CARD_F_ITSELF) ? surface_idx() : -1;
}

void wm_cards_client_gone(int pid) {
    if (!pid || pid != wm_shell_host_pid()) return;
    g_corner[0] = g_corner[1] = g_corner[2] = -1;
    // ITS CARD GOES WITH IT; an opening it had not shown is owed to the next.
    if (g_state == UP) { g_state = DOWN; g_asked = g_shows = 0; }
    g_deadline = sys_ticks() + WM_SHELL_THERE_TICKS;
    g_told = g_ready = g_close_owed = 0;
    g_osk_told = -1;
}

void wm_cards_poll(void) {
    if (wm_greeter) return;
    if (wm_login_open) wm_cards_close();
    if (osk_open != g_osk) wm_cards_osk_changed(osk_open);
    tell_corner();
    if (g_state == OPENING && sys_ticks() >= g_deadline) {
        wm_logf("wm: the desktop shell did not open the %s card (pid %d)\n", wm_cards_name(g_asked),
                wm_shell_host_pid());
        wm_cards_close();
    }
    tell();
}

void wm_cards_osk_changed(int on) {
    g_osk = on;
    tell();
}

int wm_cards_open_as(int card) {
    if (g_state != UP) return 0;
    return card == g_shows || (card == WIN_CARD_QUICK && g_asked == WIN_CARD_QUICK);
}

int wm_cards_describe(char *out, int cap) {
    static const char *const STATE[] = { "down", "opening", "up" };
    int i = surface_idx();
    const struct window *w = i >= 0 ? windows[i] : 0;
    int n = snprintf(out, (size_t)cap, "\"cards\":\"%s\",\"card\":\"%s\",\"shows\":\"%s\",\"card_rect\":[%d,%d,%d,%d]",
                     STATE[g_state], wm_cards_name(g_asked), wm_cards_name(g_shows),
                     w && g_state == UP ? w->x : 0, w && g_state == UP ? w->y : 0, w ? w->w : 0, w ? w->h : 0);
    return n < cap ? n : cap - 1;
}
