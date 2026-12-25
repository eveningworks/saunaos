// THE DESKTOP SHELL: /bin/wm/system/deskshell, the Start menu, the tray's
// cards, the pop-ups in the corner, the taskbar's buttons (bar.c,
// taskbar*.c) and the desktop's icons (desk.c) in a process of their own
// (docs/design/deskshell-design.md). Run by toywm from sign-in
// (wm_shell.c), which says when Start opens and when it is over, and puts its
// window where it goes; start_menu.c lays the menu out and draws it, and what
// only the compositor may do -- run an app, its right-click menu, the Leave
// page -- is asked of it.
//
// ONE WINDOW, opened at start and hidden between openings: what an opening
// waits for is a frame, not a window, its buffers or an icon.
#include "deskshell_internal.h"
#include "start_menu.h"
#include "start_search.h"
#include "cards.h"
#include "toasts.h"
#include "winlist.h"
#include "bar.h"
#include "desk.h"
#include "base/uappreg.h"
#include "base/usetting.h"
#include "base/ustartstore.h"
#include "media/icon_cache.h"
#include "ui/uui_anim.h"
#include "rt/sys.h"
#include "win_proto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct uapp *g_app;
static struct uapp_window *g_win;
static uint32_t g_serial;               // the opening being shown, 0 for none
static struct ugfx_surface *g_surface;
static int g_mx = -1, g_my = -1;        // where the pointer is in the window
static unsigned g_held;

struct uapp *shell_app(void) { return g_app; }
struct uapp_window *shell_window(void) { return g_win; }
struct ugfx_surface *shell_surface(void) { return g_surface; }
void shell_redraw(void) { if (start_menu_open) uapp_window_redraw(g_win); }
void shell_close(void) { if (g_serial) uapp_shell_start_done(g_serial); }

void shell_tip(const struct gui_app *a, int name, int x, int y, int w, int h) {
    static uint32_t on;
    static int n, at_x, at_y;
    uint32_t app = a ? gui_app_hash(a->app_id) : 0;
    if (app == on && (!app || (name == n && x == at_x && y == at_y))) return;
    on = app; n = name; at_x = x; at_y = y;
    uapp_shell_row(app ? WIN_SHELL_TIP : WIN_SHELL_UNTIP, app, name, x, y, w, h);
}

// The window as big as the card is now, so an opening makes no buffer.
static void fit(void) {
    int w, h;
    start_menu_geometry(0, 0, &w, &h, 0);
    if (g_win && (w != uapp_window_width(g_win) || h != uapp_window_height(g_win))) uapp_window_resize(g_win, w, h);
}

static int g_clear;                     // this opening is over glass (on_draw())

static void ready(void) {
    struct win_shell_ground g;
    start_menu_ground(&g);
    g.argb = (uint32_t)g_clear;
    uapp_shell_start_ready(g_win, g_serial, &g);
}

void shell_refit(void) {
    if (!g_serial) return;
    fit();
    ready();
    shell_redraw();
}

static void prepare(void) {
    start_menu_find_room();
    start_menu_changed();
    start_menu_warm();
    fit();
}

// --- the applications, read again off the loop -------------------------------

static struct gui_apps_set g_set;       // read, and not in yet
static int g_set_ready, g_set_busy, g_set_again;

// NOT UNDER AN OPEN MENU: its rows are pointers into the registry, and they
// would move under the pointer between a press and its release.
static void install_apps(void) {
    if (!g_set_ready || start_menu_open) return;
    g_set_ready = 0;
    gui_apps_install(&g_set);
    start_store_load();                 // an app that just arrived has history to find
    prepare();
    bar_list_changed();                 // a pin's entry, a window's icon
    desk_apps_changed();
}

static int read_apps(void *arg) { return gui_apps_build(arg); }

static void apps_read(struct uapp *a, int rc, int err, void *arg);
static void reload_apps(void) {
    if (g_set_busy) { g_set_again = 1; return; }
    if (g_set_ready) { gui_apps_set_free(&g_set); g_set_ready = 0; }
    g_set_busy = uapp_run_then(g_app, read_apps, &g_set, apps_read) == 0;
}

static void apps_read(struct uapp *a, int rc, int err, void *arg) {
    (void)a; (void)err; (void)arg;
    g_set_busy = 0;
    g_set_ready = rc == 0;
    if (g_set_again) { g_set_again = 0; reload_apps(); return; }
    install_apps();
}

// --- what the menu waits for by itself ----------------------------------------

#define NO_TICK_MS 3600000

static uint64_t g_due;     // when the tick asked for comes, ms; 0 once it has
static int g_ticking;

// A TICK ALREADY DUE SOONER STAYS: this runs on every motion, and a deadline
// counted anew from each would never come while the pointer moves.
static void rearm(void) {
    int ms = start_menu_next_ms(), cm = cards_next_ms(), tm = toasts_next_ms(), bm = bar_next_ms(), dm = desk_next_ms();
    if (cm >= 0 && (ms < 0 || cm < ms)) ms = cm;
    if (tm >= 0 && (ms < 0 || tm < ms)) ms = tm;
    if (bm >= 0 && (ms < 0 || bm < ms)) ms = bm;
    if (dm >= 0 && (ms < 0 || dm < ms)) ms = dm;
    // DUE NOW IS 1 ms: uapp_set_tick() ignores a 0, and a deadline recorded as
    // armed with no tick behind it would stop every later one.
    if (ms == 0) ms = 1;
    if (ms < 0) {
        if (g_ticking) uapp_set_tick(g_app, NO_TICK_MS);
        g_ticking = 0;
        g_due = 0;
        return;
    }
    uint64_t now = sys_monotonic_ns() / 1000000ull, at = now + (uint64_t)ms;
    if (g_ticking && g_due && g_due <= at) return;
    g_due = at;
    g_ticking = 1;
    uapp_set_tick(g_app, (unsigned)ms);
}

static int on_tick(struct uapp *a) {
    (void)a;
    g_due = 0;
    if (g_held) start_menu_update_press(g_mx, g_my, (uint8_t)g_held);
    start_menu_update();
    cards_tick();
    toasts_tick();
    bar_tick();
    desk_tick();
    rearm();
    return 0;
}

void shell_rearm(void) { rearm(); }

// --- the window ---------------------------------------------------------------

// OVER GLASS it is drawn twice, onto black and onto white, for its alpha
// (ugfx_unmix()); the two are kept, so an opening makes nothing.
static uint32_t *g_on[2];
static size_t g_on_n;

static int room(size_t n) {
    for (int k = 0; k < 2 && n > g_on_n; k++) {
        uint32_t *p = realloc(g_on[k], n * 4);
        if (!p) return 0;
        g_on[k] = p;
    }
    if (n > g_on_n) g_on_n = n;
    return 1;
}

static void on_draw(struct uapp_window *w, struct uapp_draw *d) {
    (void)w;
    struct ugfx_surface *to = d->surface;
    size_t n = (size_t)to->w * (size_t)to->h;
    if (g_clear && room(n)) {
        struct ugfx_surface s;
        // ONE INSTANT for both: a caret or a bar drawn further along in the
        // second would come out as neither.
        uui_anim_frame_begin(sys_monotonic_ns());
        for (int k = 0; k < 2; k++) {
            s = ugfx_surface_for_pixels(g_on[k], to->w, to->h);
            g_surface = &s;
            start_menu_draw(1, k ? 0xFFFFFF : 0);
        }
        uui_anim_frame_end();
        ugfx_unmix(to->pixels, g_on[0], g_on[1], n);
        ugfx_mark_dirty_rect(to, 0, 0, to->w, to->h);
    } else {
        g_surface = to;
        start_menu_draw(0, 0);
    }
    start_menu_draw_submenus(to);
    g_surface = 0;
}

static void on_key(struct uapp_window *w, int key, unsigned mods) {
    (void)w;
    start_menu_key(key, (uint8_t)mods);
    rearm();
}

static void moved(struct uapp_window *w, int x, int y, unsigned buttons) {
    g_mx = x;
    g_my = y;
    static int token;
    if (buttons & 0x1) {
        start_menu_update_press(x, y, (uint8_t)buttons);
    } else {
        int now = start_menu_hover_at(x, y);
        if (now != token) { token = now; shell_redraw(); }
    }
    uapp_window_set_cursor(w, start_menu_text_at(x, y) ? WIN_CURSOR_TEXT : WIN_CURSOR_DEFAULT);
    rearm();
}

static void on_leave(struct uapp_window *w) { moved(w, -1, -1, 0); }

static void on_press(struct uapp_window *w, int x, int y, unsigned buttons) {
    moved(w, x, y, 0);
    g_held = buttons & 0x1;
    start_menu_handle_click(x, y);
    rearm();
}

static void on_release(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)buttons;
    g_held = 0;
    start_menu_update_press(x, y, 0);
    start_menu_release(x, y);
    moved(w, x, y, 0);
}

// A right press: the row's own menu, with Start left up under it; on nothing,
// it ends Start as a left one does.
static void on_button(struct uapp_window *w, int x, int y, unsigned buttons, int up) {
    (void)w;
    if (up || !(buttons & 0x2)) return;
    const struct gui_app *a = start_menu_app_at(x, y);
    shell_tip(0, 0, 0, 0, 0, 0);
    if (a) uapp_shell_row(WIN_SHELL_MENU, gui_app_hash(a->app_id), 0, 0, 0, 0, 0);
    else shell_close();
}

static void on_wheel(struct uapp_window *w, int notches) {
    (void)w;
    start_menu_wheel(g_mx, g_my, notches);
    rearm();
}

// --- what the compositor says -------------------------------------------------

static void opened(uint32_t serial) {
    g_serial = serial;
    g_held = 0;
    if (start_store_stale()) start_store_load();   // pinned or launched elsewhere
    start_menu_find_room();
    start_menu_opened();
    bar_start_lit(1);
    fit();
    char v[8];
    g_clear = usetting_get("desktop.transparency", v, sizeof v) && !strcmp(v, "on") &&
              room((size_t)uapp_window_width(g_win) * (size_t)uapp_window_height(g_win));
    ready();
}

static int on_event(struct uapp *a, const struct win_event *ev) {
    if (!g_win) return 0;
    if (winlist_event(ev)) bar_list_changed();
    else if (cards_event(ev) || toasts_event(ev) || bar_event(ev) || desk_event(a, ev)) {
        rearm();
        return 0;
    }
    if (ev->type == WIN_EV_SHELL_START && ev->a) {
        opened((uint32_t)ev->b);
    } else if (ev->type == WIN_EV_SHELL_START) {
        g_serial = 0;
        g_held = 0;
        start_menu_closed();
        bar_start_lit(0);
        install_apps();
    } else if (ev->type == WIN_EV_SHELL_NEWS && ev->a == WIN_SHELL_NEWS_APPS) {
        reload_apps();
    } else if (ev->type == WIN_EV_SHELL_NEWS && ev->a == WIN_SHELL_NEWS_PIN) {
        const struct gui_app *app = gui_app_by_hash(ev->mods);
        if (app) start_menu_set_pin(app->app_id, ev->b != 0);
    }
    rearm();
    return 0;
}

static void on_setting(struct uapp *a) {
    (void)a;
    cards_setting_changed();
    toasts_setting_changed();
    bar_setting_changed();
    // The list's style, the scale, the font. An open menu keeps its style, and
    // is another size at another scale.
    if (start_menu_open) { start_menu_find_room(); shell_refit(); }
    else prepare();
}

// The desktop hears of a setting as WIN_DESK_CONF, once the compositor has
// read it; of the font and the scale here.
static void on_font(struct uapp *a) { on_setting(a); desk_setting_changed(); }

static void on_notify(struct uapp *a, uint32_t id, int action) { (void)a; desk_notified(id, action); }

static void on_start(struct uapp *a) {
    g_app = a;
    start_store_load();
    start_menu_find_room();
    start_menu_warm();
    int w, h;
    start_menu_geometry(0, 0, &w, &h, 0);
    g_win = uapp_window_open(a, &(struct uapp_window_desc){
        .title = "Start", .w = w, .h = h, .shell = 1,
        .on_draw = on_draw, .on_key = on_key, .on_press = on_press, .on_release = on_release,
        .on_motion = moved, .on_leave = on_leave, .on_button = on_button, .on_wheel = on_wheel,
    });
    if (!g_win) { fprintf(stderr, "deskshell: no window for Start\n"); uapp_quit(a, 1); return; }
    start_search_warm();
    cards_start(a);
    toasts_start(a);
    bar_start(a);
    desk_start();
    uapp_serve_diag("start", report_answer);
}

int main(void) {
    gui_apps_log_as("deskshell");
    gui_apps_load();
    return uapp_run(&(struct uapp_desc){
        .title = "Desktop shell",
        .flags = UAPP_NO_TOPLEVEL,
        .tick_ms = NO_TICK_MS,
        .on_start = on_start,
        .on_tick = on_tick,
        .on_event = on_event,
        .on_setting = on_setting,
        .on_font = on_font,
        .on_notify = on_notify,
    });
}
