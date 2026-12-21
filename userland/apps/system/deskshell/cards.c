// THE TRAY'S CARDS, the shell's second window (docs/design/deskshell-design.md,
// stage 3): Quick Settings, the network, volume, brightness, battery, keyboard
// layout, remote desktop and drives cards, and the clock's -- the calendar
// with the notifications, whose history toywm keeps. Their icons are the
// tray's (tray.c); toywm says which card to show and when it is over
// (wm_cards.c); this runs them, and answers what they asked of the compositor
// when they were drawn there (card_wm.h).
//
// THE CARDS ARE A SMALL TABLE, as they were rows of toywm's overlay table:
// Quick Settings FIRST, so its Back is clicked before the page under it and
// drawn over it; one card's opening closes the others but Quick Settings,
// whose page it may be. The window is as big as the card on top, and the
// compositor docks it again whenever that changes.
#include "cards.h"
#include "card_wm.h"
#include "deskshell_internal.h"
#include "tray.h"
#include "bar.h"
#include "quick.h"
#include "network_card.h"
#include "volume_card.h"
#include "brightness_card.h"
#include "battery_card.h"
#include "layout_card.h"
#include "remote_card.h"
#include "drives_card.h"
#include "calendar_card.h"
#include "notify_panel.h"
#include "slider_card.h"
#include "flyout.h"
#include "ui/uui_popup.h"
#include "base/upriv.h"
#include "base/usetting.h"
#include "ui/unotify.h"
#include "query_abi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct card {
    const char *name;
    int id;                              // WIN_CARD_*
    int (*is_open)(void);
    void (*open)(void);
    void (*close)(void);
    void (*draw)(int mx, int my);
    int  (*click)(int mx, int my);
    int  (*hover)(int mx, int my);
    int  (*rect)(int *x, int *y, int *w, int *h);
    void (*update_press)(int mx, int my, uint8_t buttons);
    int  (*key)(int key, uint8_t mods);
    int  (*wheel)(int mx, int my, int notches);
};

static int quick_open(void)      { return wm_quick_is_open(); }
static void quick_show(void)     { wm_quick_open(); }
static int network_up(void)      { return network_open; }
static int volume_up(void)       { return volume_open; }
static int brightness_up(void)   { return brightness_open; }
static int battery_up(void)      { return battery_open; }
static int layout_up(void)       { return layout_open; }
static int remote_up(void)       { return remote_open; }
static int drives_up(void)       { return drives_open; }
static int calendar_up(void)     { return calendar_open; }

static const struct card CARDS[] = {
    { "quick", WIN_CARD_QUICK, quick_open, quick_show, wm_quick_close, wm_quick_draw, wm_quick_click,
      wm_quick_hover_at, wm_quick_rect, wm_quick_update_press, wm_quick_key, 0 },
    { "volume", WIN_CARD_VOLUME, volume_up, volume_open_now, volume_close, volume_draw, volume_handle_click,
      volume_hover_at, volume_rect, volume_update_press, 0, volume_handle_wheel },
    { "brightness", WIN_CARD_BRIGHTNESS, brightness_up, brightness_open_now, brightness_close, brightness_draw,
      brightness_handle_click, brightness_hover_at, brightness_rect, brightness_update_press, 0,
      brightness_handle_wheel },
    { "network", WIN_CARD_NETWORK, network_up, network_open_page, network_close, network_draw,
      network_handle_click, network_hover_at, network_rect, 0, 0, 0 },
    { "remote", WIN_CARD_REMOTE, remote_up, remote_open_page, remote_close, remote_draw, remote_handle_click,
      remote_hover_at, remote_rect, 0, 0, 0 },
    { "drives", WIN_CARD_DRIVES, drives_up, drives_open_card, drives_close, drives_draw, drives_handle_click,
      drives_hover_at, drives_rect, 0, 0, 0 },
    { "battery", WIN_CARD_BATTERY, battery_up, battery_open_page, battery_close, battery_draw,
      battery_handle_click, battery_hover_at, battery_rect, 0, 0, 0 },
    { "layout", WIN_CARD_LAYOUT, layout_up, layout_open_page, layout_close, layout_draw, layout_handle_click,
      layout_hover_at, layout_rect, 0, layout_key, 0 },
    { "calendar", WIN_CARD_CALENDAR, calendar_up, calendar_open_now, calendar_close, calendar_draw,
      calendar_handle_click, calendar_hover_at, calendar_rect, 0, calendar_key, 0 },
};
#define NCARDS ((int)(sizeof CARDS / sizeof CARDS[0]))

static struct uapp_window *g_win;
static struct ugfx_surface *g_surface;   // during a draw
static uint32_t g_serial;                // the opening shown, 0 for none
static unsigned g_flags;
static int g_shows;                      // the card on top, as the compositor was told
static int g_asked;                      // the card the opening was for
static int g_cx, g_cy, g_grow;           // the corner cards dock at (WIN_EV_SHELL_PLACED)
static int g_report;                     // a report is being answered: geometry on the screen
static uint32_t g_gen = 1;               // moves with every setting changed
int osk_open;

// --- what the cards asked of the compositor ----------------------------------

struct ugfx_surface *wm_surface(void) { return g_surface; }
uint32_t wm_setting_generation(void) { return g_gen; }
uint64_t wm_frame_ns(void) { return sys_monotonic_ns(); }
// The display's width, read again when a setting moves (a mode is one).
int cards_screen_w(void) {
    static int w;
    static uint32_t gen;
    if (!w || gen != g_gen) {
        struct query_display d;
        gen = g_gen;
        w = sys_query_record(QUERY_DISPLAY, 0, &d, sizeof d) >= (int)sizeof d && d.width > 0 ? (int)d.width : 1024;
    }
    return w;
}
int cards_itself(void) { return (g_flags & WIN_CARD_F_ITSELF) != 0; }
int cards_shows(void) { return g_serial ? g_shows : 0; }
int cards_asked(void) { return g_serial ? g_asked : 0; }
void cards_report_origin(int w, int h, int *x, int *y) {
    *x = *y = 0;
    if (!g_report) return;
    *x = g_grow & WIN_CARD_GROWS_RIGHT ? g_cx : g_cx - w;
    *y = g_grow & WIN_CARD_GROWS_DOWN ? g_cy : g_cy - h;
}

static int dirty;
void wm_overlay_damage(const char *name) {
    (void)name;
    dirty = 1;
    if (g_win && g_serial) uapp_window_redraw(g_win);
}

void wm_overlay_close_others(const char *keep) {
    for (int i = 0; i < NCARDS; i++) {
        if (keep && !strcmp(CARDS[i].name, keep)) continue;
        if (CARDS[i].id == WIN_CARD_QUICK && keep) continue;   // its page is opening
        if (CARDS[i].is_open()) CARDS[i].close();
    }
}

void wm_spawn(const char *path, const char *args, int a, int b) {
    (void)a; (void)b;
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (!strcmp(base, "settings")) uapp_shell_settings(WIN_SHELL_SETTING, args ? args : "");
    else if (!strcmp(base, "files") && args) uapp_shell_settings(WIN_SHELL_FILES, args);
    else if (!strcmp(base, "screenshot")) uapp_shell_act(WIN_SHELL_SCREENSHOT);
    else if (!strcmp(base, "taskmgr")) uapp_shell_act(WIN_SHELL_TASKMGR);
    else if (!strcmp(base, "disks")) uapp_shell_act(WIN_SHELL_DISKS);
    else ulogf("deskshell: a card asked to run %s -- the compositor has no such ask\n", path);
}

void cards_lock(void) { uapp_shell_act(WIN_SHELL_LOCK); }
void cards_shutdown(void) { uapp_shell_act(WIN_SHELL_SHUTDOWN); }
void cards_osk_toggle(void) { uapp_shell_act(WIN_SHELL_OSK); }

int wm_priv_seat_action(const char *action, const char *const *args) {
    return upriv_action(action, args, 0);
}

void cards_notice(const char *title, const char *sub, const char *icon) {
    struct unotify n;
    memset(&n, 0, sizeof n);
    n.app = "Drives";
    n.icon = icon;
    n.title = title;
    n.body = sub;
    n.urgency = WIN_NOTIFY_URGENCY_NORMAL;
    unotify_send(&n);
}

// ASKED ON EVERY HOVER (Quick Settings' geometry) and by the tray each second,
// so the setting is read once per settings generation: a read is the
// registry's, and may be a file's.
#define SHOWN_KEYS 8
int tray_want_shown(const char *key, int hardware_present) {
    static struct { char key[16]; int answer; uint32_t gen; } seen[SHOWN_KEYS];
    int k = 0;
    while (k < SHOWN_KEYS && seen[k].key[0] && strcmp(seen[k].key, key)) k++;
    if (k == SHOWN_KEYS) k = 0;   // more keys than the tray asks for: the first slot is reused
    if (strcmp(seen[k].key, key) || seen[k].gen != g_gen) {
        char name[SETTING_ABI_QUALIFIED_MAX], value[SETTING_ABI_VALUE_MAX];
        snprintf(name, sizeof name, "desktop.tray.%s", key);
        snprintf(seen[k].key, sizeof seen[k].key, "%s", key);
        seen[k].gen = g_gen;
        seen[k].answer = -1;   // auto: the hardware decides
        if (usetting_get(name, value, sizeof value) && value[0]) {
            if (!strcmp(value, "always")) seen[k].answer = 1;
            if (!strcmp(value, "never")) seen[k].answer = 0;
        }
    }
    return seen[k].answer < 0 ? hardware_present : seen[k].answer;
}

// desktop.animations and its speed, read again when a setting moves.
static int g_anim_on = 1, g_anim_pct = 100;
static uint32_t g_anim_gen;
static void anim_read(void) {
    if (g_anim_gen == g_gen) return;
    g_anim_gen = g_gen;
    char v[16];
    g_anim_on = !(usetting_get("desktop.animations", v, sizeof v) && !strcmp(v, "off"));
    g_anim_pct = 100;
    if (usetting_get("desktop.animation_speed", v, sizeof v)) {
        if (!strcmp(v, "instant")) g_anim_pct = 0;
        else if (!strcmp(v, "fast")) g_anim_pct = 50;
        else if (!strcmp(v, "slow")) g_anim_pct = 200;
        else if (!strcmp(v, "very-slow")) g_anim_pct = 400;
    }
}
int wm_anim_enabled(void) { anim_read(); return g_anim_on; }
unsigned wm_anim_ms(unsigned base) {
    anim_read();
    return g_anim_on ? base * (unsigned)g_anim_pct / 100 : 0;
}

// --- settings written off the loop -------------------------------------------

// ONE AT A TIME, IN ORDER: a later write of a key must land after an earlier.
struct write { char *name, *value; void (*done)(int, void *); void *ctx; int rc; struct write *next; };
static struct write *g_writes, **g_writes_tail = &g_writes;
static int g_writing;

static int run_write(void *arg) {
    struct write *w = arg;
    w->rc = usetting_set(w->name, w->value);
    return 0;
}

static void start_write(void);
static void write_done(struct uapp *a, int rc, int err, void *arg) {
    (void)a; (void)rc; (void)err;
    struct write *w = arg;
    g_writing = 0;
    if (w->rc <= 0) ulogf("deskshell: %s = %s refused (%d)\n", w->name, w->value, w->rc);
    if (w->done) w->done(w->rc, w->ctx);
    free(w->name);
    free(w->value);
    free(w);
    start_write();
}

static void start_write(void) {
    if (g_writing || !g_writes) return;
    struct write *w = g_writes;
    g_writes = w->next;
    if (!g_writes) g_writes_tail = &g_writes;
    g_writing = uapp_run_then(shell_app(), run_write, w, write_done) == 0;
    if (!g_writing) { w->rc = -1; write_done(shell_app(), 0, 0, w); }
}

int wm_setting_set(const char *name, const char *value, void (*done)(int rc, void *ctx), void *ctx) {
    struct write *w = calloc(1, sizeof *w);
    if (!w || !(w->name = strdup(name)) || !(w->value = strdup(value))) {
        if (w) { free(w->name); free(w); }
        return 0;
    }
    w->done = done;
    w->ctx = ctx;
    *g_writes_tail = w;
    g_writes_tail = &w->next;
    start_write();
    return 1;
}

// --- the window ---------------------------------------------------------------

// THE CARD ON TOP: a card or a page over Quick Settings, else Quick Settings.
static const struct card *top(void) {
    for (int i = 1; i < NCARDS; i++) if (CARDS[i].is_open()) return &CARDS[i];
    return CARDS[0].is_open() ? &CARDS[0] : 0;
}

static int any_open(void) { return top() != 0; }

// The window as big as the card on top, and the compositor told which it is.
static void sync(void) {
    if (!g_win || !g_serial) return;
    const struct card *c = top();
    if (!c) { shell_cards_done(); return; }
    int x, y, w, h;
    if (c->id == WIN_CARD_QUICK || !c->rect(&x, &y, &w, &h)) wm_quick_rect(&x, &y, &w, &h);
    if (w > 0 && h > 0 && (w != uapp_window_width(g_win) || h != uapp_window_height(g_win))) {
        uapp_window_resize(g_win, w, h);
        dirty = 1;
    }
    if (c->id != g_shows) {
        g_shows = c->id;
        uapp_shell_card(WIN_SHELL_SHOWS, g_serial, g_shows);
    }
    if (dirty) uapp_window_redraw(g_win);
}

void shell_cards_done(void) {
    if (g_serial) uapp_shell_card(WIN_SHELL_DONE, g_serial, 0);
}

static void close_all(void) {
    for (int i = NCARDS - 1; i >= 0; i--) if (CARDS[i].is_open()) CARDS[i].close();
    // A level dragged and let go is written now, not when the debounce ends.
    struct tray_slider_popup *s[2] = { volume_slider(), brightness_slider() };
    for (int k = 0; k < 2; k++) if (s[k]->pending) s[k]->pending_at = 0;
}

static void draw(struct uapp_window *w, struct uapp_draw *d) {
    (void)w;
    g_surface = d->surface;
    // Under every card, the glass mark: a frame between a resize and the
    // card drawing over it shows the ground, never last frame's pixels.
    ugfx_fill_rect(g_surface, 0, 0, g_surface->w, g_surface->h, uui_popup_bg() | UUI_POPUP_GLASS_PX);
    for (int i = NCARDS - 1; i >= 0; i--)
        if (CARDS[i].is_open()) CARDS[i].draw(-1, -1);
    ugfx_mark_dirty_rect(g_surface, 0, 0, g_surface->w, g_surface->h);
    g_surface = 0;
    dirty = 0;
}

static int g_mx = -1, g_my = -1;

// THE HOVERED TOKEN PER CARD, compared here and the card drawn again when it
// moves -- as toywm's overlay table did for them, so most cards only answer
// what is under the pointer and never ask for their own redraw.
static int g_hover[NCARDS];
static void hover(int x, int y) {
    for (int i = 0; i < NCARDS; i++) {
        int want = CARDS[i].is_open() && CARDS[i].hover ? CARDS[i].hover(x, y) : 0;
        if (want == g_hover[i]) continue;
        g_hover[i] = want;
        wm_overlay_damage(CARDS[i].name);
    }
}

static void press_track(int x, int y, uint8_t buttons) {
    for (int i = 0; i < NCARDS; i++)
        if (CARDS[i].update_press) CARDS[i].update_press(x, y, buttons);
}

static void on_motion(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    g_mx = x; g_my = y;
    if (buttons & 1) press_track(x, y, (uint8_t)buttons);
    else hover(x, y);
    sync();
}

static void on_leave(struct uapp_window *w) { (void)w; g_mx = g_my = -1; hover(-1, -1); sync(); }

static void on_press(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w; (void)buttons;
    hover(x, y);
    for (int i = 0; i < NCARDS; i++)
        if (CARDS[i].is_open() && CARDS[i].click(x, y)) break;
    sync();
}

static void on_release(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w; (void)buttons;
    press_track(x, y, 0);
    hover(x, y);
    sync();
}

static void on_key(struct uapp_window *w, int key, unsigned mods) {
    (void)w;
    int taken = 0;
    for (int i = 0; i < NCARDS && !taken; i++)
        if (CARDS[i].is_open() && CARDS[i].key) taken = CARDS[i].key(key, (uint8_t)mods);
    if (!taken && key == 0x1B) shell_cards_done();
    sync();
}

// ONLY OVER THE CARD: its grab brings the wheel here wherever the pointer is.
static void on_wheel(struct uapp_window *w, int notches) {
    if (g_mx < 0 || g_my < 0 || g_mx >= uapp_window_width(w) || g_my >= uapp_window_height(w)) return;
    for (int i = 0; i < NCARDS; i++)
        if (CARDS[i].is_open() && CARDS[i].wheel && CARDS[i].wheel(g_mx, g_my, notches)) break;
    sync();
}

// --- what the compositor says -------------------------------------------------

static void open_card(int id, uint32_t serial, unsigned flags) {
    close_all();
    g_serial = serial;
    g_flags = flags;
    g_shows = id;
    g_asked = id;
    for (int i = 0; i < NCARDS; i++)
        if (CARDS[i].id == id) CARDS[i].open();
    if (!any_open()) { shell_cards_done(); return; }
    dirty = 1;
    sync();
    uapp_shell_card_ready(g_win, serial, g_shows);
}

int cards_event(const struct win_event *ev) {
    if (ev->type == WIN_EV_SHELL_CARD) {
        if (ev->a > 0) open_card(ev->a, (uint32_t)ev->b, ev->mods);
        else {
            close_all();
            g_serial = 0;
            g_shows = 0;
        }
        return 1;
    }
    if (ev->type == WIN_EV_SHELL_PLACED) { g_cx = ev->a; g_cy = ev->b; g_grow = (int)ev->mods; return 1; }
    if (ev->type == WIN_EV_SHELL_NEWS && ev->a == WIN_SHELL_NEWS_NOTIFY) {
        if (calendar_open) notify_panel_changed();
        if (tray_notify_changed()) bar_tray_changed();   // the clock's mark
        sync();
        return 1;
    }
    if (ev->type == WIN_EV_SHELL_NEWS && ev->a == WIN_SHELL_NEWS_OSK) {
        osk_open = ev->b;
        if (g_serial) wm_quick_damage();
        sync();
        return 1;
    }
    return 0;
}

void cards_setting_changed(void) {
    g_gen++;
    calendar_poll_config();
}

// WHAT THE CARDS WAIT FOR BY THEMSELVES, while one is up: a slider's
// debounced write (also just after it closed), the rows of Quick Settings'
// editor sliding, the network's busy bar. Once a second the facts are read
// again by the tray (tray_tick()), which the cards draw from too.
int cards_next_ms(void) {
    struct tray_slider_popup *s[2] = { volume_slider(), brightness_slider() };
    int pending = s[0]->pending || s[1]->pending || s[0]->writing || s[1]->writing;
    if (!g_serial) return pending ? 50 : drives_waiting() ? 500 : -1;
    if (wm_quick_animating()) return 16;
    int nw = network_wait_ms();
    int ms = 100;
    if (nw >= 0 && nw < ms) ms = nw;
    return ms;
}

void cards_tick(void) {
    volume_poll_config();
    brightness_poll_config();
    if (drives_waiting()) drives_replies();
    if (!g_serial) return;
    wm_quick_poll();
    layout_poll();
    if (calendar_open) calendar_clock_tick();   // drawn again when the second turns
    sync();
}

void cards_start(struct uapp *a) {
    (void)a;
    volume_card_init();
    brightness_card_init();
    battery_card_init();
    layout_card_init();
    remote_card_init();
    drives_card_init();
    network_card_init();
    wm_quick_init();
    // Hidden until an opening, which sizes it to its card.
    g_win = uapp_window_open(a, &(struct uapp_window_desc){
        .title = "Quick settings", .w = wm_flyout_column_w(), .h = ugfx_char_h() * 16, .shell = 2,
        .on_draw = draw, .on_key = on_key, .on_press = on_press, .on_release = on_release,
        .on_motion = on_motion, .on_leave = on_leave, .on_wheel = on_wheel,
    });
    if (!g_win) ulogf("deskshell: no window for the tray's cards\n");
}

// `diag start cards NAME`: the card's report, in screen coordinates -- every
// geometry is worked out from wm_flyout_dock(), which answers the window's
// place on the screen while a report is answered (report_cards.c).
int cards_report(const char *name, char *out, int cap) {
    g_report = 1;
    int n = report_card(name, out, cap);
    g_report = 0;
    return n;
}
