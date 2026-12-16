// See layout_popup.h. The tray's keyboard-layout item and its switcher.
#include "wm_internal.h"
#include "wm_spawn.h"   // starts programs off the frame
#include "layout_popup.h"
#include "wm_flyout.h"
#include "wm_tray.h"
#include "wm_overlay.h"
#include "wm_log.h"
#include "wm_login.h"
#include "ui/uui.h"
#include "ui/uui_primitives.h"
#include "media/icon_cache.h"
#include "ui/utheme.h"
#include "kapi.h"
#include "rt/sys.h"
#include "base/usetting.h"
#include "base/usetting_decl.h"   // the layouts' display names
#include "wm_conf.h"   // wm_setting_generation()

#define SET_LIST   "system.keyboard.layouts"
#define SET_ACTIVE "system.keyboard.layout"
// The layouts' display names: the setting's own Choice.<code> lines.
#define NAMES_STEM    "system"
#define NAMES_SECTION "keyboard.layout"
#define FOOT_LABEL "Keyboard settings..."

int layout_open = 0;

static int g_tray_id = -1;
static void open_now(int switching);
static void switch_to(int i);
static uint32_t g_seen_generation;
// The list is ONE setting value, so the ABI bounds it: a code and its
// comma take at least two bytes (set_keyboard.c refuses an add that
// would not fit).
#define LAYOUT_MAX (SETTING_ABI_VALUE_MAX / 2)

static char g_codes[LAYOUT_MAX][16];
static char g_names[LAYOUT_MAX][SETTING_ABI_VALUE_MAX];
static int g_n;
static int g_active = -1;
static char g_tray_text[16];

// The flyout's two modes: a click opened it (rows act on a click), or
// Super+Space did (the pick follows Space, Super's release commits).
static int g_switching;
static int g_pick = -1;
static int g_hover = -1;          // a row, LAYOUT_MAX for the footer button
static int g_dismissed;           // a login-screen click outside closed it (layout_take_dismissed)

// --- reading ------------------------------------------------------------

static void read_state(void) {
    char list[SETTING_ABI_VALUE_MAX], cur[SETTING_ABI_VALUE_MAX];
    if (!usetting_get(SET_LIST, list, sizeof list)) list[0] = 0;
    if (!usetting_get(SET_ACTIVE, cur, sizeof cur)) cur[0] = 0;
    g_n = 0;
    g_active = -1;
    for (const char *p = list; *p && g_n < LAYOUT_MAX; ) {
        const char *e = p;
        while (*e && *e != ',') e++;
        unsigned n = (unsigned)(e - p);
        if (n && n < sizeof g_codes[0]) {
            k_memcpy(g_codes[g_n], p, n);
            g_codes[g_n][n] = 0;
            char key[32];
            k_snprintf(key, sizeof key, "Choice.%s", g_codes[g_n]);
            if (!usetting_decl_get1(NAMES_STEM, NAMES_SECTION, key, g_names[g_n], sizeof g_names[g_n]))
                k_strlcpy(g_names[g_n], g_codes[g_n], sizeof g_names[g_n]);
            if (!k_strcmp(g_codes[g_n], cur)) g_active = g_n;
            g_n++;
        }
        p = *e ? e + 1 : e;
    }
    // The tray says the ACTIVE one, upper-case as a keycap would.
    const char *code = g_active >= 0 ? g_codes[g_active] : cur;
    unsigned i = 0;
    for (; code[i] && i + 1 < sizeof g_tray_text; i++)
        g_tray_text[i] = (char)(code[i] >= 'a' && code[i] <= 'z' ? code[i] - 32 : code[i]);
    g_tray_text[i] = 0;
}

static void apply_visibility(void) {
    tray_set_text(g_tray_id, g_tray_text);
    tray_set_hidden(g_tray_id, !tray_want_shown("layout", g_n > 1));
}

void layout_tray_init(void) {
    read_state();
    g_tray_id = tray_register(g_tray_text);
    g_seen_generation = wm_setting_generation();
    apply_visibility();
}

// A switch from anywhere -- this flyout, Settings, `config set` -- moves
// the registry generation, which is the one signal there is.
void layout_poll(void) {
    uint32_t gen = wm_setting_generation();
    if (gen == g_seen_generation) return;
    g_seen_generation = gen;
    int was = g_n;
    read_state();
    apply_visibility();
    // Closed when the layouts DROP to one -- its tray item has just gone --
    // not on every change while there is one: Quick Settings' Keyboard
    // chevron opens this list on purpose then, and an unrelated setting
    // landing must not shut it.
    if (((was >= 2 && g_n < 2) || g_n == 0) && layout_open) layout_close();
    if (layout_open) layout_damage();
}

int layout_tray_hidden(void) { return tray_is_hidden(g_tray_id); }
int layout_tray_id(void) { return g_tray_id; }
// Quick Settings: the list as its page, and the tile's next layout.
void layout_open_page(void) { open_now(0); }
void layout_next(void) { if (g_n > 1) { int a = g_active < 0 ? 0 : g_active; switch_to((a + 1) % g_n); } }
int layout_count(void) { return g_n; }
int layout_take_dismissed(void) { int d = g_dismissed; g_dismissed = 0; return d; }
int layout_active(void) { return g_active; }
int layout_pick(void) { return g_switching ? g_pick : -1; }
const char *layout_code(int i) { return i >= 0 && i < g_n ? g_codes[i] : ""; }
const char *layout_name(int i) { return i >= 0 && i < g_n ? g_names[i] : ""; }

// --- geometry -------------------------------------------------------------

struct layout_geom {
    int x, y, w, h;
    int tray_x, tray_y, tray_w, tray_h;
    int hero_h, rows_y, row_h, foot_h;
    int btn_x, btn_y, btn_w, btn_h;
};

static void geometry(struct layout_geom *g) {
    k_memset(g, 0, sizeof *g);
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    int text_w = 0;
    for (int i = 0; i < g_n; i++) {
        int tw = ugfx_text_width(g_names[i]) + ugfx_text_width("WWW");
        if (tw > text_w) text_w = tw;
    }
    int w = m.pad * 2 + m.row_h + text_w + m.pad;
    int min_w = wm_flyout_button_w(FOOT_LABEL, 0) + m.pad * 2;
    if (w < min_w) w = min_w;
    if (w < wm_flyout_column_w()) w = wm_flyout_column_w();
    g->row_h = m.row_h;
    // The header every flyout has (and the one Quick Settings puts Back
    // over, on the badge), then the list.
    g->hero_h = m.hero_h;
    // ON THE LOGIN SCREEN the list opens above its Keyboard button and has
    // no "Keyboard settings..." footer: no Settings behind a login or lock.
    // It is the LOGIN SCREEN'S OWN MENU there, dark glass with no header
    // (mockup D1, Windows 11's sign-in input list): login_draw() below.
    int kx, ky, kw, kh;
    if (wm_login_keyboard_rect(&kx, &ky, &kw, &kh)) {
        int pad = ugfx_px(6), code_w = 0, name_w = 0;
        for (int i = 0; i < g_n; i++) {
            int nw = ugfx_text_width(g_names[i]), cw = ugfx_text_width(g_codes[i]);
            if (nw > name_w) name_w = nw;
            if (cw > code_w) code_w = cw;
        }
        int lw = pad * 2 + m.row_h + name_w + ugfx_char_w() * 4 + code_w + pad;
        if (lw < kw) lw = kw;
        int lh = pad * 2 + g_n * m.row_h;
        int x, y;
        wm_popup_place(kx, ky - ugfx_px(8) - lh, lw, lh, &x, &y);
        g->x = x; g->y = y; g->w = lw; g->h = lh;
        g->hero_h = 0;
        g->tray_x = kx; g->tray_y = ky; g->tray_w = kw; g->tray_h = kh;
        g->rows_y = y + pad;
        return;   // no footer: foot_h and btn_* stay 0, which nothing hits
    }
    g->foot_h = m.foot_h;
    int h = m.hero_h + 1 + m.vpad + g_n * m.row_h + m.vpad + m.foot_h;

    int tx = 0, ty = 0, tw = 0, th = 0;
    if (!tray_item_rect(g_tray_id, &tx, &ty, &tw, &th)) {
        tx = screen_w - ugfx_px(32); ty = screen_h - taskbar_h; tw = ugfx_px(16); th = taskbar_h;
    }
    int x, y;
    wm_flyout_dock(w, h, &x, &y);
    g->x = x; g->y = y; g->w = w; g->h = h;
    g->tray_x = tx; g->tray_y = ty; g->tray_w = tw; g->tray_h = th;
    g->rows_y = y + m.hero_h + 1 + m.vpad;
    g->btn_h = m.btn_h;
    g->btn_w = wm_flyout_button_w(FOOT_LABEL, 0);
    g->btn_x = x + w - m.pad - g->btn_w;
    g->btn_y = y + h - m.foot_h + (m.foot_h - m.btn_h) / 2;
}

int layout_rect(int *x, int *y, int *w, int *h) {
    struct layout_geom g;
    geometry(&g);
    *x = g.x; *y = g.y; *w = g.w; *h = g.h;
    return 1;
}

void layout_damage(void) { wm_overlay_damage(wm_login_open ? "loginlayout" : "layout"); }

int layout_tray_center(int *x, int *y) {
    struct layout_geom g;
    geometry(&g);
    *x = g.tray_x + g.tray_w / 2; *y = g.tray_y + g.tray_h / 2;
    return !tray_is_hidden(g_tray_id);
}

int layout_row_center(int i, int *x, int *y) {
    if (i < 0 || i >= g_n) return 0;
    struct layout_geom g;
    geometry(&g);
    *x = g.x + g.w / 2; *y = g.rows_y + i * g.row_h + g.row_h / 2;
    return 1;
}

int layout_row_top(int i) {
    struct layout_geom g;
    geometry(&g);
    return g.rows_y + i * g.row_h;
}

int layout_button_center(int *x, int *y) {
    struct layout_geom g;
    geometry(&g);
    *x = g.btn_x + g.btn_w / 2; *y = g.btn_y + g.btn_h / 2;
    return 1;
}

static void open_now(int switching) {
    wm_overlay_close_others("layout");
    read_state();
    layout_open = 1;
    g_switching = switching;
    g_hover = -1;
    layout_damage();
}

void layout_close(void) {
    if (!layout_open) return;
    layout_open = 0;   // where it was drawn is damaged by the core (wm_overlay.h)
    g_switching = 0;
    g_pick = -1;
    g_hover = -1;
}

static void layout_written(int rc, void *ctx) {
    (void)rc; (void)ctx;
    read_state();
    apply_visibility();
}

static void switch_to(int i) {
    if (i < 0 || i >= g_n || i == g_active) return;
    // Shown now; the registry read back once the write (on the worker,
    // wm_conf.h) has taken -- the tray never shows the old code meanwhile.
    g_active = i;
    wm_setting_set(SET_ACTIVE, g_codes[i], layout_written, 0);
    wm_logf("layout: switched to %s\n", g_codes[i]);
    apply_visibility();
}

// --- the switcher ---------------------------------------------------------

int layout_switch_step(int dir) {
    if (g_n < 2) return 0;
    if (!layout_open || !g_switching) {
        open_now(1);
        g_pick = g_active;
    }
    int from = g_pick >= 0 ? g_pick : 0;
    g_pick = ((from + (dir < 0 ? -1 : 1)) % g_n + g_n) % g_n;
    layout_damage();
    return 1;
}

int layout_switching(void) { return layout_open && g_switching; }

void layout_switch_commit(void) {
    int pick = g_pick;
    layout_close();
    switch_to(pick);
}

// --- input ------------------------------------------------------------------

static int row_at(const struct layout_geom *g, int mx, int my) {
    if (mx < g->x || mx >= g->x + g->w || my < g->rows_y) return -1;
    int r = (my - g->rows_y) / g->row_h;
    return r < g_n ? r : -1;
}

int layout_handle_click(int mx, int my) {
    struct layout_geom g;
    geometry(&g);
    // The login screen's: its Keyboard button is the login screen's own
    // control (it toggles the list at release), and a click elsewhere only
    // closes the list -- wm_login.c drops that press's release.
    if (wm_login_open) {
        if (!layout_open || uui_hit(g.tray_x, g.tray_y, g.tray_w, g.tray_h, mx, my)) return 0;
        int r = row_at(&g, mx, my);
        if (!uui_hit(g.x, g.y, g.w, g.h, mx, my)) { layout_close(); g_dismissed = 1; return 1; }
        if (r >= 0) { layout_close(); switch_to(r); }
        return 1;
    }
    if (!layout_open) {
        if (tray_is_hidden(g_tray_id)) return 0;
        if (uui_hit(g.tray_x, g.tray_y, g.tray_w, g.tray_h, mx, my)) {
            open_now(0);
            return 1;
        }
        return 0;
    }
    if (uui_hit(g.tray_x, g.tray_y, g.tray_w, g.tray_h, mx, my)) {
        layout_close();      // a second click on the item closes it
        return 1;
    }
    if (uui_hit(g.btn_x, g.btn_y, g.btn_w, g.btn_h, mx, my)) {
        layout_close();
        wm_spawn("/bin/wm/system/settings", SET_LIST, 0, 0);   // reaped by the poll
        return 1;
    }
    int r = row_at(&g, mx, my);
    if (r >= 0) {
        layout_close();
        switch_to(r);
        return 1;
    }
    if (uui_hit(g.x, g.y, g.w, g.h, mx, my)) return 1;   // inert, but ours
    layout_close();
    // A click on the TASKBAR is still the taskbar's.
    return my < screen_h - taskbar_h;
}

int layout_hover_at(int mx, int my) {
    if (!layout_open) return 0;
    struct layout_geom g;
    geometry(&g);
    int h = row_at(&g, mx, my);
    if (h < 0 && g.btn_w && uui_hit(g.btn_x, g.btn_y, g.btn_w, g.btn_h, mx, my)) h = LAYOUT_MAX;
    if (h != g_hover) { g_hover = h; layout_damage(); }
    return uui_hit(g.x, g.y, g.w, g.h, mx, my);
}

// While open the keyboard is the flyout's: Esc closes it (and cancels a
// switch), Up/Down move, Enter takes the highlighted row.
int layout_key(int key, uint8_t mods) {
    (void)mods;
    if (!layout_open) return 0;
    if (key == 0x1B) { layout_close(); return 1; }
    int cur = g_switching ? g_pick : (g_hover >= 0 && g_hover < g_n ? g_hover : g_active);
    if (key == KEY_ARROW_UP || key == KEY_ARROW_DOWN) {
        int next = ((cur < 0 ? 0 : cur) + (key == KEY_ARROW_UP ? -1 : 1) + g_n) % g_n;
        if (g_switching) g_pick = next; else g_hover = next;
        layout_damage();
        return 1;
    }
    if ((key == '\n' || key == '\r') && cur >= 0) {
        layout_close();
        switch_to(cur);
        return 1;
    }
    return 0;
}

// --- drawing ----------------------------------------------------------------

// The login screen's menu: dark glass, the active layout checked in the
// accent, the hovered one lit -- the login screen's own white-on-dark.
static void login_draw(const struct layout_geom *g) {
    struct ugfx_surface *s = wm_surface();
    int pad = ugfx_px(6), r = ugfx_px(8), ch = ugfx_char_h();
    uui_glass_round_rect(s, g->x, g->y, g->w, g->h, r, ugfx_rgb(30, 34, 46), 235, 0);
    uui_glass_round_rect(s, g->x, g->y, g->w, g->h, r, ugfx_rgb(255, 255, 255), 0, 46);
    for (int i = 0; i < g_n; i++) {
        int sel = g_switching ? i == g_pick : i == g_active;
        int hot = !g_switching && i == g_hover;
        int rx = g->x + pad, ry = g->rows_y + i * g->row_h, rw = g->w - 2 * pad, rh = g->row_h;
        if (sel) uui_glass_round_rect(s, rx, ry, rw, rh, ugfx_px(5), UTHEME_ACCENT, 150, 0);
        else if (hot) uui_glass_round_rect(s, rx, ry, rw, rh, ugfx_px(5), ugfx_rgb(255, 255, 255), 26, 0);
        int ty = ry + (rh - ch) / 2;
        if (sel) {
            const struct uimg *ok = icon_get("tb-check", ch);
            if (ok) ugfx_blit_tinted(s, rx + (rh - ok->w) / 2, ry + (rh - ok->h) / 2, ok->w, ok->h, ok->px, ok->w,
                                     ugfx_rgb(255, 255, 255));
        }
        char code[16];
        unsigned k = 0;
        for (; g_codes[i][k] && k + 1 < sizeof code; k++)
            code[k] = (char)(g_codes[i][k] >= 'a' && g_codes[i][k] <= 'z' ? g_codes[i][k] - 32 : g_codes[i][k]);
        code[k] = 0;
        int cw = ugfx_text_width(code);
        ugfx_draw_string_clipped(s, rx + rh, ty, rw - rh - cw - pad * 2, g_names[i], ugfx_rgb(255, 255, 255),
                                 UGFX_TRANSPARENT);
        ugfx_draw_string_clipped(s, rx + rw - pad - cw, ty, cw, code, ugfx_rgb(200, 210, 222), UGFX_TRANSPARENT);
    }
}

void layout_draw(int mx, int my) {
    (void)mx; (void)my;
    struct layout_geom g;
    geometry(&g);
    if (wm_login_open) { login_draw(&g); return; }
    wm_flyout_card(g.x, g.y, g.w, g.h, g.foot_h);
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    wm_flyout_hero(g.x, g.y, g.w - m.pad, UTHEME_ACCENT, "tray-keyboard", "Keyboard layout",
                   g_active >= 0 && g_active < g_n ? g_names[g_active] : "");
    wm_flyout_rule(g.x, g.y + g.hero_h, g.w);
    for (int i = 0; i < g_n; i++) {
        // The radio and the accent mark the ACTIVE layout -- or, while
        // Super+Space walks, the PICK: where Super's release will land is
        // what has to read, and a hover wash was too faint for it.
        int sel = g_switching ? i == g_pick : i == g_active;
        int hot = !g_switching && i == g_hover;
        char code[16];
        unsigned k = 0;
        for (; g_codes[i][k] && k + 1 < sizeof code; k++)
            code[k] = (char)(g_codes[i][k] >= 'a' && g_codes[i][k] <= 'z' ? g_codes[i][k] - 32 : g_codes[i][k]);
        code[k] = 0;
        wm_flyout_radio_row(g.x + m.pad / 2, g.rows_y + i * g.row_h, g.w - m.pad, g.row_h,
                            sel, hot, g_names[i], code);
    }
    if (g.btn_w) wm_flyout_button(g.btn_x, g.btn_y, FOOT_LABEL, 0, 0, g_hover == LAYOUT_MAX, 0);
}
