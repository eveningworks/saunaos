// Quick Settings -- see wm_quick.h.
#include "wm_quick.h"
#include "wm_internal.h"
#include "wm_taskbar.h"   // taskbar_band_hit()
#include "wm_spawn.h"   // starts programs off the frame
#include "wm_overlay.h"
#include "wm_flyout.h"
#include "wm_tray.h"
#include "network_popup.h"
#include "volume_popup.h"
#include "brightness_popup.h"
#include "layout_popup.h"
#include "remote_popup.h"
#include "battery_popup.h"
#include "tray_slider_popup.h"
#include "osk.h"
#include "leave_page.h"
#include "wm_login.h"
#include "ui/uui_capsule.h"
#include "base/utween.h"
#include "wm_anim.h"     // wm_anim_ms(): the rows' slide follows desktop.animations
#include "wm_shadow.h"
#include "media/icon_cache.h"
#include "base/usetting.h"
#include "wm_conf.h"   // wm_setting_generation()
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "kapi.h"
#include "rt/sys.h"

#define SET_GLASS "desktop.transparency"
#define SET_QUICK "desktop.tray.quick"   // off: the members are their own icons again
// The person's order, a leading `-` for a hidden one: "network,layout,-osk".
// Empty (the default) is TILE_NAMES' order, all shown.
#define SET_TILES "desktop.tray.quick.tiles"

// The pages: today's flyouts, shown over the group with Back.
enum { PAGE_NONE, PAGE_NETWORK, PAGE_VOLUME, PAGE_BRIGHTNESS, PAGE_LAYOUT, PAGE_REMOTE, PAGE_BATTERY };
static const struct {
    const char *name;
    void (*open)(void);
    void (*close)(void);
    int *is_open;
    int (*rect)(int *, int *, int *, int *);
} PAGES[] = {
    { 0, 0, 0, 0, 0 },
    { "network",    network_open_page,    network_close,    &network_open,    network_rect },
    { "volume",     volume_open_now,      volume_close,     &volume_open,     volume_rect },
    { "brightness", brightness_open_now,  brightness_close, &brightness_open, brightness_rect },
    { "layout",     layout_open_page,     layout_close,     &layout_open,     layout_rect },
    { "remote",     remote_open_page,     remote_close,     &remote_open,     remote_rect },
    { "battery",    battery_open_page,    battery_close,    &battery_open,    battery_rect },
};

enum { T_NETWORK, T_LAYOUT, T_REMOTE, T_OSK, T_GLASS };
static const char *const TILE_NAMES[WM_QUICK_TILES] = {
    "network", "layout", "remote", "osk", "transparency",
};
// The header's round buttons, left to right, the last at the card's edge.
enum { B_EDIT, B_SHOT, B_SETTINGS, B_LOCK, B_POWER, B_COUNT };
static const char *const BUTTON_ICONS[B_COUNT] = { "tb-pencil", "tb-camera", "tb-gear", "tb-lock", "tb-power" };

// THE PERSON'S ORDER: every tile once, in the order shown, and which are
// hidden. Read from SET_TILES on each settings generation (not during a
// drag, which owns it until the release writes it back).
static int g_order[WM_QUICK_TILES];
static int g_hidden[WM_QUICK_TILES];   // by tile
// THE EDIT PAGE (picked from mockups 2026-12-15, E2): in the card's place,
// every tile a row -- a grip to drag it into order, a switch to show it.
static int g_edit;
static int g_sel = -1;                  // its selected row, for the keyboard
static int g_row_drag = -1;             // the row a held press is moving
static int g_row_moved;
// THE ROWS MOVE, THEY DO NOT JUMP: the held one follows the pointer, the
// others slide out of its way and a dropped one glides into its slot --
// Windows 11's tile editing and Android's list drag. Each row's drawn top,
// from the first row's, is a tween by TILE toward its slot; the held one
// is drawn at g_hold_y instead. EDIT_SLIDE_MS goes through wm_anim_ms(),
// so animations off (or Instant) makes the rows snap; the held row still
// follows the pointer, which is direct manipulation, not an effect.
#define EDIT_SLIDE_MS 120
static struct utween g_row_tw[WM_QUICK_TILES];
static int g_hold_y = -1, g_hold_off;
// Writes of the order still on the worker: a settings generation meanwhile
// is OUR earlier write landing, and re-reading it would undo the later ones.
static int g_order_writes;

static int g_tray = -1;
static int g_main;              // the card is up
static int g_page;              // a page is up in its place
static int g_switching;         // opening a page: its close_others() must not end us
static int g_hover;             // HOVER_*; tiles 1..WM_QUICK_TILES main, 11.. chevron
static int g_drag;              // 1 volume, 2 brightness: a slider is held
enum { HOVER_BACK = 100, HOVER_BATTERY, HOVER_EBACK, HOVER_ERESET, HOVER_BTN0 = 120, HOVER_SL0 = 200, HOVER_SLC0 = 210,
       HOVER_EROW0 = 300, HOVER_ESW0 = 320 };

// Every row not held starts (or redirects) its slide to its slot, from
// wherever it is drawn now; with animations off it is simply there.
static void slide_rows(int row_h) {
    unsigned ms = wm_anim_ms(EDIT_SLIDE_MS);
    unsigned long long now = wm_frame_ns();
    for (int i = 0; i < WM_QUICK_TILES; i++) {
        int t = g_order[i], to = i * row_h;
        if (i == g_row_drag && g_hold_y >= 0) continue;
        if (g_row_tw[t].to == to && (g_row_tw[t].active || !ms)) continue;
        if (!g_row_tw[t].active && g_row_tw[t].to == to) continue;   // at rest there already
        if (!ms) { g_row_tw[t] = (struct utween){ .from = to, .to = to }; continue; }
        utween_retarget(&g_row_tw[t], to, ms, now);
    }
}

// Every row at rest in its slot, as the page opens.
static void rest_rows(int row_h) {
    for (int i = 0; i < WM_QUICK_TILES; i++)
        g_row_tw[g_order[i]] = (struct utween){ .from = i * row_h, .to = i * row_h };
}

// Where row i is drawn now, from the first row's top. Only the DRAW may
// advance a tween (utween_value() ends it the first time it answers the
// end, and that answer must reach the screen); `gui quick` peeks at a copy.
static int row_drawn_at(int i, int peek) {
    if (i == g_row_drag && g_hold_y >= 0) return g_hold_y;
    struct utween *tw = &g_row_tw[g_order[i]], copy = *tw;
    if (!tw->active) return tw->to;
    return utween_value(peek ? &copy : tw, wm_frame_ns());
}
static int row_drawn(int i) { return row_drawn_at(i, 0); }

static int rows_moving(void) {
    for (int t = 0; t < WM_QUICK_TILES; t++) if (g_row_tw[t].active) return 1;
    return 0;
}

// The held row let go: it glides from where it was dropped into its slot.
static void drop_row(int row_h) {
    if (g_row_drag < 0) return;
    int t = g_order[g_row_drag], to = g_row_drag * row_h;
    unsigned ms = wm_anim_ms(EDIT_SLIDE_MS);
    if (g_hold_y >= 0 && ms && g_hold_y != to)
        utween_start(&g_row_tw[t], g_hold_y, to, ms, wm_frame_ns());
    else
        g_row_tw[t] = (struct utween){ .from = to, .to = to };
    g_hold_y = -1;
    g_row_drag = -1;
}

// --- the tiles' and sliders' state -----------------------------------------

// A tile's setting has taken (on the worker, wm_conf.h): drawn from it now.
static void quick_written(int rc, void *ctx) { (void)rc; (void)ctx; wm_quick_damage(); }

static int glass_on(void) {
    char v[16];
    return usetting_get(SET_GLASS, v, sizeof v) && !k_strcmp(v, "on");
}

static struct tray_slider_popup *slider(int k) { return k == 0 ? volume_slider() : brightness_slider(); }

static int slider_shown(int k) {
    struct tray_slider_popup *p = slider(k);
    if (k == 1 && (brightness_tray_hidden() || p->unavailable[0])) return 0;
    return p->max > p->min;
}

static int tile_on(int t) {
    switch (t) {   // dispatch-ok: the five tiles the card has
    case T_NETWORK: return network_tile_on();
    case T_REMOTE:  return remote_desktop_live();
    case T_OSK:     return osk_open;
    case T_GLASS:   return glass_on();
    default:        return 0;
    }
}

static int tile_page(int t) {
    return t == T_NETWORK ? PAGE_NETWORK : t == T_LAYOUT ? PAGE_LAYOUT
         : t == T_REMOTE && remote_session_count() > 0 ? PAGE_REMOTE : PAGE_NONE;
}

static int tile_disabled(int t) {
    if (t == T_LAYOUT) return layout_count() < 2;   // nothing to switch to; its list still opens
    if (t == T_NETWORK) { char s[48]; network_summary(s, sizeof s); return !k_strcmp(s, "No network"); }
    return 0;
}

// A tile's two lines: what it is, and its state in words.
static void tile_text(int t, char *title, unsigned tcap, char *status, unsigned scap) {
    switch (t) {   // dispatch-ok: the five tiles the card has
    case T_NETWORK: {
        // network_summary()'s "Wired · 10.0.2.15": the kind, then the state.
        char sum[64];
        network_summary(sum, sizeof sum);
        char *dot = k_strstr(sum, " \xC2\xB7 ");
        if (!dot) { k_strlcpy(title, "Network", tcap); k_strlcpy(status, sum, scap); return; }
        *dot = 0;
        k_strlcpy(title, sum, tcap);
        k_strlcpy(status, dot + 4, scap);
        if (status[0] >= 'a' && status[0] <= 'z') status[0] = (char)(status[0] - 32);
        return;
    }
    case T_LAYOUT:
        k_strlcpy(title, "Keyboard", tcap);
        k_strlcpy(status, layout_name(layout_active()), scap);
        return;
    case T_REMOTE:
        k_strlcpy(title, "Remote desktop", tcap);
        k_strlcpy(status, remote_desktop_live() ? "In use" : "Not in use", scap);
        return;
    case T_OSK:
        k_strlcpy(title, "Screen keyboard", tcap);
        k_strlcpy(status, osk_open ? "On" : "Off", scap);
        return;
    default:
        k_strlcpy(title, "Transparency", tcap);
        k_strlcpy(status, glass_on() ? "On" : "Off", scap);
        return;
    }
}

// --- the person's order ------------------------------------------------------

static int tile_by_name(const char *n, int len) {
    for (int t = 0; t < WM_QUICK_TILES; t++)
        if ((int)k_strlen(TILE_NAMES[t]) == len && !k_strncmp(TILE_NAMES[t], n, (size_t)len)) return t;
    return -1;
}

// A name not known is skipped, one known but missing is appended, shown --
// so a tile added in a later version appears rather than staying hidden.
static void read_order(void) {
    char v[160];
    int n = 0, placed[WM_QUICK_TILES] = { 0 };
    if (!usetting_get(SET_TILES, v, sizeof v)) v[0] = 0;
    for (const char *p = v; *p;) {
        while (*p == ',' || *p == ' ') p++;
        if (!*p) break;
        int hide = *p == '-';
        if (hide) p++;
        const char *q = p;
        while (*q && *q != ',') q++;
        int t = tile_by_name(p, (int)(q - p));
        if (t >= 0 && !placed[t]) { placed[t] = 1; g_order[n++] = t; g_hidden[t] = hide; }
        p = q;
    }
    for (int t = 0; t < WM_QUICK_TILES; t++)
        if (!placed[t]) { g_order[n++] = t; g_hidden[t] = 0; }
}

static void order_written(int rc, void *ctx) {
    (void)rc; (void)ctx;
    if (g_order_writes > 0) g_order_writes--;
    wm_quick_damage();
}

static void write_order(void) {
    char v[160];
    int len = 0, deflt = 1;
    v[0] = 0;
    for (int i = 0; i < WM_QUICK_TILES; i++) {
        int t = g_order[i];
        if (t != i || g_hidden[t]) deflt = 0;
        len += k_snprintf(v + len, sizeof v - (size_t)len, "%s%s%s", i ? "," : "", g_hidden[t] ? "-" : "",
                          TILE_NAMES[t]);
    }
    g_order_writes++;
    wm_setting_set(SET_TILES, deflt ? "" : v, order_written, 0);
}

// The shown tiles in order; their count.
static int visible(int *out) {
    int n = 0;
    for (int i = 0; i < WM_QUICK_TILES; i++)
        if (!g_hidden[g_order[i]]) out[n++] = g_order[i];
    return n;
}

static int slot_of(int t) {
    int vis[WM_QUICK_TILES], n = visible(vis);
    for (int i = 0; i < n; i++) if (vis[i] == t) return i;
    return -1;
}

// --- geometry ----------------------------------------------------------------

struct qs_geom {
    int x, y, w, h, pad, gap;
    int head_y, head_h, btn_d;  // the header row and its round buttons' diameter
    int tile_w, tile_h, tiles_y, rows;
    int sl_y, row_h, nsl;
    int bat_x, bat_y, bat_w, bat_h;   // the header's charge, a button to the Battery page; 0 wide: none
    char bat_label[64];
    int gx, gy, gw, gh;
};

static void geometry(struct qs_geom *g) {
    k_memset(g, 0, sizeof *g);
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    g->pad = m.pad;
    g->gap = m.pad * 2 / 3;
    g->w = wm_flyout_column_w();
    g->btn_d = ugfx_char_h() * 2;
    g->head_h = g->btn_d;
    g->tile_w = (g->w - 2 * g->pad - g->gap) / 2;
    struct uui_capsule probe;
    uui_capsule_init(&probe, "", 0);
    int nw;
    uui_capsule_natural_size(&probe, &nw, &g->tile_h);
    int vis[WM_QUICK_TILES];
    g->rows = (visible(vis) + 1) / 2;
    g->row_h = m.row_h;
    g->nsl = slider_shown(0) + slider_shown(1);
    int tiles_h = g->rows ? g->rows * g->tile_h + (g->rows - 1) * g->gap + m.vpad : 0;
    g->h = m.vpad + g->head_h + m.vpad + tiles_h + g->nsl * g->row_h + m.vpad;
    if (!tray_item_rect(g_tray, &g->gx, &g->gy, &g->gw, &g->gh)) {
        tray_fallback_rect(&g->gx, &g->gy, &g->gw, &g->gh);
    }
    wm_flyout_dock(g->w, g->h, &g->x, &g->y);
    g->head_y = g->y + m.vpad;
    g->tiles_y = g->head_y + g->head_h + m.vpad;
    g->sl_y = g->tiles_y + tiles_h;
    if (battery_present()) {
        // GNOME's corner: the charge at the header's left, opening its
        // page. The whole line, or the charge alone where it would reach
        // the buttons -- a narrow font scale, a long "to full".
        int room = g->w - 2 * g->pad - B_COUNT * (g->btn_d + g->gap / 2);
        g->bat_x = g->x + g->pad - 6;
        g->bat_h = m.btn_h;
        g->bat_y = g->head_y + (g->head_h - m.btn_h) / 2;
        battery_summary(g->bat_label, sizeof g->bat_label);
        g->bat_w = wm_flyout_button_w(g->bat_label, battery_icon());
        if (g->bat_w > room) {
            char *dot = k_strstr(g->bat_label, " \xC2\xB7");
            if (dot) *dot = 0;
            g->bat_w = wm_flyout_button_w(g->bat_label, battery_icon());
        }
        if (g->bat_w > room) g->bat_w = 0;
    }
}

// Header button b's top-left; the power button is the card's right end.
static void button_pos(const struct qs_geom *g, int b, int *x, int *y) {
    *x = g->x + g->w - g->pad - (B_COUNT - b) * g->btn_d - (B_COUNT - 1 - b) * (g->gap / 2);
    *y = g->head_y;
}

// Where tile t is drawn, by its place among the SHOWN; 0 for a hidden one.
static int tile_rect(const struct qs_geom *g, int t, int *x, int *y, int *w) {
    int k = slot_of(t);
    if (k < 0) { *x = *y = *w = 0; return 0; }
    *x = g->x + g->pad + (k % 2) * (g->tile_w + g->gap);
    *y = g->tiles_y + (k / 2) * (g->tile_h + g->gap);
    *w = g->tile_w;
    return 1;
}

static int tile_has_chevron(int t) { return tile_page(t) || t == T_LAYOUT || t == T_REMOTE; }

// The capsule tile t is drawn as, from today's state.
static void tile_capsule(const struct qs_geom *g, int t, struct uui_capsule *p, char *title, unsigned tcap,
                      char *status, unsigned scap, char *code, unsigned ccap) {
    tile_text(t, title, tcap, status, scap);
    static const char *const ICONS[] = { 0, 0, "tray-remote", "tray-keyboard", 0 };
    uui_capsule_init(p, title, t == T_NETWORK ? tray_icon_now(network_tray_id()) : ICONS[t]);
    p->status = status;
    p->on = tile_on(t);
    p->disabled = tile_disabled(t);   // the body only: a chevron still opens its page
    p->chevron = tile_has_chevron(t);
    p->hovered = g_hover == 1 + t ? UUI_CAPSULE_BODY : g_hover == 11 + t ? UUI_CAPSULE_CHEVRON : 0;
    if (t == T_LAYOUT) {
        const char *c = layout_code(layout_active());
        unsigned k = 0;
        for (; c && c[k] && k + 1 < ccap; k++) code[k] = (char)(c[k] >= 'a' && c[k] <= 'z' ? c[k] - 32 : c[k]);
        code[k] = 0;
        p->glyph = code;
    }
    int x, y, w;
    tile_rect(g, t, &x, &y, &w);
    uui_capsule_set_geometry(p, x, y, w);
    if (!w) p->w = p->h = 0;   // hidden: no rect, nothing hit
}

// Slider k's row: the icon cell, the track, the number, the chevron.
static int slider_rect(const struct qs_geom *g, int k, int *ix, int *tx, int *tw, int *ry,
                       int *cx, int *cs) {
    if (!slider_shown(k)) return 0;
    int row = k == 1 && !slider_shown(0) ? 0 : k;
    *ry = g->sl_y + row * g->row_h;
    *ix = g->x + g->pad;
    *cs = g->row_h - 2;   // a button the row's height, as a tile's chevron is the tile's
    *cx = g->x + g->w - g->pad - *cs;
    int num_w = ugfx_text_width("100") + 6;
    *tx = *ix + g->row_h + 4;
    *tw = *cx - num_w - 6 - *tx - ugfx_char_h() / 2 - 2;   // room for the knob at the end
    return 1;
}

// The edit page: Back and a title in a header, a row per tile, Reset at the foot.
struct qe_geom {
    int x, y, w, h, pad, head_h, rows_y, row_h, foot_y, foot_h;
    int back_x, back_y, back_s;
};

static void edit_geometry(struct qe_geom *g) {
    k_memset(g, 0, sizeof *g);
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    g->pad = m.pad;
    g->w = wm_flyout_column_w();
    g->head_h = m.hero_h;
    g->row_h = utheme_control_h() + m.vpad;
    g->foot_h = ugfx_char_h() + 2 * m.vpad;
    g->h = g->head_h + 1 + m.vpad / 2 + WM_QUICK_TILES * g->row_h + m.vpad / 2 + 1 + g->foot_h;
    wm_flyout_dock(g->w, g->h, &g->x, &g->y);
    g->rows_y = g->y + g->head_h + 1 + m.vpad / 2;
    g->foot_y = g->y + g->h - g->foot_h;
    g->back_s = m.badge;
    g->back_x = g->x + m.pad;
    g->back_y = g->y + (g->head_h - m.badge) / 2;
}

static void edit_switch_rect(const struct qe_geom *g, int i, int *x, int *y, int *w, int *h) {
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    *w = m.sw_w; *h = m.sw_h;
    *x = g->x + g->w - g->pad - m.sw_w;
    *y = g->rows_y + i * g->row_h + (g->row_h - m.sw_h) / 2;
}

static int edit_hit(const struct qe_geom *g, int mx, int my) {
    if (uui_hit(g->back_x, g->back_y, g->back_s, g->back_s, mx, my)) return HOVER_EBACK;
    if (uui_hit(g->x, g->foot_y, g->w, g->foot_h, mx, my)) return HOVER_ERESET;
    for (int i = 0; i < WM_QUICK_TILES; i++) {
        int sx, sy, sw, sh;
        edit_switch_rect(g, i, &sx, &sy, &sw, &sh);
        // Where the row is DRAWN: a click on a row gliding home takes it.
        int ry = g->rows_y + row_drawn_at(i, 1);
        if (!uui_hit(g->x, ry, g->w, g->row_h, mx, my)) continue;
        sy += ry - (g->rows_y + i * g->row_h);
        // The switch's target a little larger than it, inside its own row.
        if (uui_hit(sx - 4, ry, sw + 8, g->row_h, mx, my) && my >= sy - 4 && my < sy + sh + 4)
            return HOVER_ESW0 + i;
        return HOVER_EROW0 + i;
    }
    return 0;
}

int wm_quick_is_open(void) {
    if (g_page && !*PAGES[g_page].is_open) g_page = 0;   // the page closed itself
    return g_main || g_page;
}

static void back_rect(int *x, int *y, int *s) {
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    int px = 0, py = 0, pw = 0, ph = 0;
    if (g_page) PAGES[g_page].rect(&px, &py, &pw, &ph);
    *s = m.badge;
    *x = px + m.pad;
    *y = py + (m.hero_h - m.badge) / 2;
}

int wm_quick_rect(int *x, int *y, int *w, int *h) {
    if (!wm_quick_is_open()) return 0;
    if (g_page) {   // the page is its owner's to damage; ours is Back
        int s;
        back_rect(x, y, &s);
        *w = *h = s;
        return 1;
    }
    if (g_edit) {
        struct qe_geom e;
        edit_geometry(&e);
        *x = e.x; *y = e.y; *w = e.w; *h = e.h;
        return 1;
    }
    struct qs_geom g;
    geometry(&g);
    *x = g.x; *y = g.y; *w = g.w; *h = g.h;
    return 1;
}

void wm_quick_damage(void) { wm_overlay_damage("quick"); }

// --- open, page, close ---------------------------------------------------------

static void open_main(void) {
    wm_overlay_close_others("quick");
    g_main = 1;
    g_page = 0;
    g_edit = 0;
    g_hover = 0;
    wm_quick_damage();
}

// A drag the page closed under is kept, as its release would have kept it.
static void end_row_drag(void) {
    if (g_row_drag >= 0 && g_row_moved) write_order();
    g_row_drag = -1;
    g_hold_y = -1;
}

static void set_edit(int on) {
    end_row_drag();
    wm_quick_damage();       // where the card was
    g_edit = on;
    g_sel = on ? 0 : -1;
    g_hover = 0;
    if (on) {
        struct qe_geom e;
        edit_geometry(&e);
        rest_rows(e.row_h);
    }
    wm_quick_damage();
}

static void open_page(int p) {
    if (p <= PAGE_NONE) return;
    g_switching = 1;
    wm_quick_damage();       // where the card was
    g_main = 0;
    PAGES[p].open();         // its close_others() reaches our close: ignored
    g_switching = 0;
    g_page = *PAGES[p].is_open ? p : 0;
}

void wm_quick_close(void) {
    if (g_switching) return;
    if (g_page && *PAGES[g_page].is_open) PAGES[g_page].close();
    g_page = 0;
    g_main = 0;
    g_edit = 0;
    end_row_drag();
    g_drag = 0;
    g_hover = 0;
}

static uint32_t g_seen_gen;
static int g_grouped = 1;

int wm_quick_open(void) {
    if (!g_grouped || g_tray < 0) return 0;
    open_main();
    return 1;
}

static int want_grouped(void) {
    char v[16];
    return !(usetting_get(SET_QUICK, v, sizeof v) && !k_strcmp(v, "off"));
}

void wm_quick_poll(void) {
    // A frame while rows slide: each damage asks for the next one.
    if (g_edit && rows_moving()) wm_quick_damage();
    uint32_t gen = wm_setting_generation();
    if (gen == g_seen_gen) return;
    g_seen_gen = gen;
    if (g_row_drag < 0 && !g_order_writes) {
        int open = wm_quick_is_open();
        if (open) wm_quick_damage();   // where it was: hiding a tile shortens the card
        read_order();
        if (g_edit) {
            struct qe_geom e;
            edit_geometry(&e);
            slide_rows(e.row_h);   // changed elsewhere: the rows slide there too
        }
        if (open) wm_quick_damage();
    }
    int want = want_grouped();
    if (want == g_grouped) return;
    g_grouped = want;
    if (!want && wm_quick_is_open()) wm_quick_close();
    tray_group_set(g_tray, want);
}

void wm_quick_init(void) {
    int shown[4], n = 0, silent[2], ns = 0;
    shown[n++] = network_tray_id();
    shown[n++] = volume_slider()->tray_id;
    shown[n++] = brightness_slider()->tray_id;
    shown[n++] = battery_tray_id();   // last, as Windows 11's cluster ends on it
    silent[ns++] = layout_tray_id();
    silent[ns++] = osk_tray_id();
    g_tray = tray_register_group(shown, n, silent, ns);
    g_seen_gen = wm_setting_generation();
    read_order();
    g_grouped = want_grouped();
    if (!g_grouped) tray_group_set(g_tray, 0);
}

// --- input ---------------------------------------------------------------------

static void set_slider(int k, int mx, int commit) {
    struct qs_geom g;
    geometry(&g);
    int ix, tx, tw, ry, cx, cs;
    if (!slider_rect(&g, k, &ix, &tx, &tw, &ry, &cx, &cs) || tw <= 0) return;
    struct tray_slider_popup *p = slider(k);
    int f = mx - tx;
    if (f < 0) f = 0;
    if (f > tw) f = tw;
    tray_slider_set_level(p, p->min + (p->max - p->min) * f / tw, commit);
    wm_quick_damage();
}

static int hit_at(const struct qs_geom *g, int mx, int my) {
    for (int t = 0; t < WM_QUICK_TILES; t++) {
        if (g_hidden[t]) continue;
        struct uui_capsule p;
        char tt[32], st[64], code[8];
        tile_capsule(g, t, &p, tt, sizeof tt, st, sizeof st, code, sizeof code);
        int part = uui_capsule_hit(&p, mx, my);
        if (part == UUI_CAPSULE_CHEVRON) return 11 + t;
        if (part == UUI_CAPSULE_BODY) return 1 + t;
    }
    for (int k = 0; k < 2; k++) {
        int ix, tx, tw, ry, cx, cs;
        if (!slider_rect(g, k, &ix, &tx, &tw, &ry, &cx, &cs)) continue;
        if (uui_hit(cx, ry + (g->row_h - cs) / 2, cs, cs, mx, my)) return HOVER_SLC0 + k;
        if (uui_hit(tx - 6, ry, tw + 12, g->row_h, mx, my)) return HOVER_SL0 + k;
    }
    for (int b = 0; b < B_COUNT; b++) {
        int bx, by;
        button_pos(g, b, &bx, &by);
        if (uui_hit(bx, by, g->btn_d, g->btn_d, mx, my)) return HOVER_BTN0 + b;
    }
    if (g->bat_w > 0 && uui_hit(g->bat_x, g->bat_y, g->bat_w, g->bat_h, mx, my)) return HOVER_BATTERY;
    return 0;
}

static void tile_click(int t) {
    switch (t) {   // dispatch-ok: the five tiles the card has
    case T_NETWORK: network_toggle(); break;
    case T_LAYOUT:  layout_next(); break;
    case T_REMOTE:
        if (remote_session_count() > 0) { open_page(PAGE_REMOTE); return; }
        wm_quick_close();
        { wm_spawn("/bin/wm/system/settings", "remotedesktop", 0, 0); }
        return;
    case T_OSK:     osk_toggle(); break;
    case T_GLASS:   wm_setting_set(SET_GLASS, glass_on() ? "off" : "on", quick_written, 0); break;
    default: break;
    }
    wm_quick_damage();
}

int wm_quick_click(int mx, int my) {
    struct qs_geom g;
    geometry(&g);
    // The group's REAL rect: hidden (`desktop.tray.quick` off) it has none,
    // and geometry()'s fallback would sit over the icons it gave back.
    int bx, by, bw, bh;
    int on_group = g_tray >= 0 && tray_item_rect(g_tray, &bx, &by, &bw, &bh) &&
                   uui_hit(bx, by, bw, bh, mx, my);
    if (!wm_quick_is_open()) {
        if (on_group) { open_main(); return 1; }
        return 0;
    }
    if (on_group) { wm_quick_close(); return 1; }   // a second click closes it
    if (g_page) {
        int bx, by, bs;
        back_rect(&bx, &by, &bs);
        if (uui_hit(bx, by, bs, bs, mx, my)) {
            g_switching = 1;
            PAGES[g_page].close();
            g_switching = 0;
            open_main();
            return 1;
        }
        return 0;   // the page's own
    }
    if (g_edit) {
        struct qe_geom e;
        edit_geometry(&e);
        if (!uui_hit(e.x, e.y, e.w, e.h, mx, my)) {
            wm_quick_close();
            return !taskbar_band_hit(mx, my);
        }
        int h = edit_hit(&e, mx, my);
        if (h == HOVER_EBACK) { set_edit(0); return 1; }
        if (h == HOVER_ERESET) {
            for (int i = 0; i < WM_QUICK_TILES; i++) { g_order[i] = i; g_hidden[i] = 0; }
            slide_rows(e.row_h);
            write_order();
            wm_quick_damage();
            return 1;
        }
        if (h >= HOVER_ESW0 && h < HOVER_ESW0 + WM_QUICK_TILES) {
            int t = g_order[h - HOVER_ESW0];
            g_sel = h - HOVER_ESW0;
            g_hidden[t] = !g_hidden[t];
            write_order();
            wm_quick_damage();
            return 1;
        }
        if (h >= HOVER_EROW0 && h < HOVER_EROW0 + WM_QUICK_TILES) {
            // A press on a row selects it and picks it up: moving while held
            // carries it (wm_quick_update_press()), the release writes.
            g_sel = g_row_drag = h - HOVER_EROW0;
            g_row_moved = 0;
            // Picked up where it is drawn (perhaps still gliding home), its
            // slide ended there: the pointer carries it from here.
            g_hold_y = row_drawn_at(g_row_drag, 1);
            g_hold_off = my - (e.rows_y + g_hold_y);
            int t = g_order[g_row_drag];
            g_row_tw[t] = (struct utween){ .from = g_hold_y, .to = g_hold_y };
            wm_quick_damage();
        }
        return 1;
    }
    if (!uui_hit(g.x, g.y, g.w, g.h, mx, my)) {
        wm_quick_close();
        return !taskbar_band_hit(mx, my);   // a click on the taskbar is still the taskbar's
    }
    int h = hit_at(&g, mx, my);
    if (h >= 11 && h < 11 + WM_QUICK_TILES) {
        int t = h - 11;
        if (t == T_REMOTE) tile_click(t);
        else open_page(tile_page(t) ? tile_page(t) : PAGE_LAYOUT);
        return 1;
    }
    if (h >= 1 && h <= WM_QUICK_TILES) {
        if (!tile_disabled(h - 1)) tile_click(h - 1);
        return 1;
    }
    if (h == HOVER_SL0 || h == HOVER_SL0 + 1) {
        g_drag = h - HOVER_SL0 + 1;
        set_slider(g_drag - 1, mx, 0);
        return 1;
    }
    if (h == HOVER_SLC0 || h == HOVER_SLC0 + 1) {
        open_page(h == HOVER_SLC0 ? PAGE_VOLUME : PAGE_BRIGHTNESS);
        return 1;
    }
    if (h == HOVER_BATTERY) {
        open_page(PAGE_BATTERY);
        return 1;
    }
    if (h == HOVER_BTN0 + B_EDIT) { set_edit(1); return 1; }
    if (h >= HOVER_BTN0 && h < HOVER_BTN0 + B_COUNT) {
        // Each closes the card first: the screenshot must not hold it,
        // nor the lock screen or the Leave page cover it.
        wm_quick_close();
        switch (h - HOVER_BTN0) {   // dispatch-ok: the header's buttons past Edit
        case B_SHOT:     wm_spawn("/bin/wm/apps/screenshot", "", 0, 0); break;
        case B_SETTINGS: wm_spawn("/bin/wm/system/settings", "", 0, 0); break;
        case B_LOCK:     if (!wm_greeter && !wm_login_open) wm_login_show(WM_LOGIN_LOCK); break;
        default:         leave_page_show(LEAVE_SHUTDOWN); break;
        }
        return 1;
    }
    return 1;   // inert, but ours
}

// Row i moved to place `to`, the rows between shifting: one array rotate.
static void move_row(int i, int to) {
    if (to < 0 || to >= WM_QUICK_TILES || to == i) return;
    int t = g_order[i];
    if (to > i) for (int k = i; k < to; k++) g_order[k] = g_order[k + 1];
    else        for (int k = i; k > to; k--) g_order[k] = g_order[k - 1];
    g_order[to] = t;
}

void wm_quick_update_press(int mx, int my, uint8_t buttons) {
    if (g_edit && g_row_drag >= 0) {
        // THE HELD ROW FOLLOWS THE POINTER, kept within the list; it takes
        // a new slot once its middle crosses into one, and the rows it
        // passes slide (slide_rows(): work only on a slot change). -1 is
        // no position at all (the press is another overlay's): ignored.
        struct qe_geom e;
        edit_geometry(&e);
        if (buttons & 1) {
            if (my < 0) return;
            int y = my - e.rows_y - g_hold_off, max = (WM_QUICK_TILES - 1) * e.row_h;
            if (y < 0) y = 0;
            if (y > max) y = max;
            if (y == g_hold_y) return;
            g_hold_y = y;
            int to = (y + e.row_h / 2) / e.row_h;
            if (to != g_row_drag) {
                move_row(g_row_drag, to);
                g_sel = g_row_drag = to;
                g_row_moved = 1;
                slide_rows(e.row_h);
            }
            wm_quick_damage();
            return;
        }
        if (g_row_moved) write_order();
        drop_row(e.row_h);
        wm_quick_damage();
        return;
    }
    (void)my;
    if (!g_drag) return;
    if (buttons & 1) { set_slider(g_drag - 1, mx, 0); return; }
    set_slider(g_drag - 1, mx, 1);   // the release writes at once
    g_drag = 0;
}

int wm_quick_hover_at(int mx, int my) {
    if (!wm_quick_is_open()) return 0;
    int h = 0;
    if (g_edit) {
        struct qe_geom e;
        edit_geometry(&e);
        h = g_hold_y >= 0 ? 0 : edit_hit(&e, mx, my);   // a drag lights nothing it passes
    } else if (g_page) {
        int bx, by, bs;
        back_rect(&bx, &by, &bs);
        h = uui_hit(bx, by, bs, bs, mx, my) ? HOVER_BACK : 0;
    } else {
        struct qs_geom g;
        geometry(&g);
        h = hit_at(&g, mx, my);
    }
    g_hover = h;
    return h;
}

int wm_quick_key(int key, uint8_t mods) {
    if (!g_main) return 0;   // a page's keys are its own
    if (g_edit) {
        // Up and Down pick a row, Space shows or hides it, Alt+Up and
        // Alt+Down move it (KDE's and Windows' list-reorder keys); Esc is Back.
        int move = mods & KEY_MOD_ALT;
        if (key == 0x1B) { set_edit(0); return 1; }
        if (g_sel < 0) g_sel = 0;
        if (g_hold_y >= 0) return 1;   // a row is in the pointer's hand: the keys wait
        if (key == KEY_ARROW_UP || key == KEY_ARROW_DOWN) {
            int to = g_sel + (key == KEY_ARROW_UP ? -1 : 1);
            if (to < 0 || to >= WM_QUICK_TILES) return 1;
            if (move) {
                struct qe_geom e;
                edit_geometry(&e);
                move_row(g_sel, to);
                slide_rows(e.row_h);
                write_order();
            }
            g_sel = to;
            wm_quick_damage();
            return 1;
        }
        if (key == ' ') {
            g_hidden[g_order[g_sel]] = !g_hidden[g_order[g_sel]];
            write_order();
            wm_quick_damage();
            return 1;
        }
        return 0;
    }
    if (key == 0x1B) { wm_quick_close(); return 1; }
    return 0;
}

// --- drawing -------------------------------------------------------------------

// `size` sets the arm (a sixth of it), so every chevron on the card can
// share the tiles' size whatever box it is centred in.
static void chevron(struct ugfx_surface *s, int x, int y, int w, int h, int size, uint32_t ink, int left) {
    int cx = x + w / 2, cy = y + h / 2, a = size / 6 > 2 ? size / 6 : 2;
    int d = left ? -1 : 1;
    ugfx_draw_line(s, cx - d * a / 2, cy - a, cx + d * a / 2, cy, ink, GEOM_AA);
    ugfx_draw_line(s, cx + d * a / 2, cy, cx - d * a / 2, cy + a, ink, GEOM_AA);
}

// Transparency's art: two panes, the front one see-through -- no icon file says it.
static void glass_icon(struct ugfx_surface *s, int x, int y, int size, uint32_t ink, void *ctx) {
    (void)ctx;
    int a = size * 2 / 3;
    uui_stroke_round_rect(s, x, y, a, a, 3, ink);
    uui_stroke_round_rect(s, x + size - a, y + size - a, a, a, 3, ink);
}

static void draw_tile(struct ugfx_surface *s, const struct qs_geom *g, int t) {
    struct uui_capsule p;
    char title[32], status[64], code[8];
    tile_capsule(g, t, &p, title, sizeof title, status, sizeof status, code, sizeof code);
    if (t == T_GLASS) p.draw_icon = glass_icon;
    uui_capsule_draw(s, &p);
}

static void draw_header(struct ugfx_surface *s, const struct qs_geom *g) {
    if (g->bat_w > 0) {
        wm_flyout_button(g->bat_x, g->bat_y, g->bat_label, battery_icon(), 0, g_hover == HOVER_BATTERY, 0);
    } else {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
        int bx, by;
        button_pos(g, 0, &bx, &by);
        ugfx_draw_string_clipped(s, g->x + g->pad, g->head_y + (g->head_h - ugfx_char_h()) / 2,
                                 bx - g->x - 2 * g->pad, "Quick settings", UTHEME_TEXT, wm_flyout_ink());
        ugfx_set_font(was);
    }
    for (int b = 0; b < B_COUNT; b++) {
        int bx, by;
        button_pos(g, b, &bx, &by);
        int r = g->btn_d / 2;
        uint32_t face = g_hover == HOVER_BTN0 + b ? uui_state_bg(UTHEME_BUTTON_BG, UUI_STATE_HOVER)
                                                   : UTHEME_BUTTON_BG;
        ugfx_fill_circle(s, bx + r, by + r, r, face);
        const struct uimg *ico = icon_get(BUTTON_ICONS[b], ugfx_char_h());
        if (ico) ugfx_blit_tinted(s, bx + (g->btn_d - ico->w) / 2, by + (g->btn_d - ico->h) / 2,
                                  ico->w, ico->h, ico->px, ico->w, UTHEME_TEXT);
    }
}

static void draw_slider(struct ugfx_surface *s, const struct qs_geom *g, int k) {
    int ix, tx, tw, ry, cx, cs;
    if (!slider_rect(g, k, &ix, &tx, &tw, &ry, &cx, &cs)) return;
    struct tray_slider_popup *p = slider(k);
    int isz = g->tile_h * 5 / 9;   // the tiles' icon size: one size across the card
    if (isz > g->row_h - 2) isz = g->row_h - 2;
    const char *icon = tray_icon_now(p->tray_id);
    const struct uimg *ico = icon ? icon_get(icon, isz) : 0;
    if (ico) ugfx_blit_tinted(s, ix + (g->row_h - ico->w) / 2, ry + (g->row_h - ico->h) / 2,
                              ico->w, ico->h, ico->px, ico->w, UTHEME_TEXT);
    int range = p->max - p->min > 0 ? p->max - p->min : 1;
    int fill = (p->level - p->min) * tw / range;
    int ty = ry + g->row_h / 2 - 2;
    uui_fill_round_rect(s, tx, ty, tw, 4, 2, UTHEME_SEPARATOR);
    if (fill > 0) uui_fill_round_rect(s, tx, ty, fill, 4, 2, UTHEME_ACCENT);
    int kn = ugfx_char_h();
    int hot = g_hover == HOVER_SL0 + k || g_drag == k + 1;
    uui_fill_round_rect(s, tx + fill - kn / 2, ry + (g->row_h - kn) / 2, kn, kn, kn / 2,
                        hot ? UTHEME_ACCENT : UTHEME_OUTLINE);
    uui_fill_round_rect(s, tx + fill - kn / 2 + 2, ry + (g->row_h - kn) / 2 + 2, kn - 4, kn - 4,
                        kn / 2 - 2, UTHEME_WHITE);
    char num[8];
    k_snprintf(num, sizeof num, "%d", (p->level - p->min) * 100 / range);
    ugfx_draw_string(s, cx - 6 - ugfx_text_width(num), ry + (g->row_h - ugfx_char_h()) / 2, num,
                     UTHEME_TEXT, UGFX_TRANSPARENT);
    int cy = ry + (g->row_h - cs) / 2;
    if (g_hover == HOVER_SLC0 + k)
        uui_fill_round_rect(s, cx, cy, cs, cs, 4, uui_state_bg(wm_flyout_ground(), UUI_STATE_HOVER));
    chevron(s, cx, cy, cs, cs, g->tile_h, UTHEME_TEXT, 0);
}

static void draw_edit(struct ugfx_surface *s);

void wm_quick_draw(int mx, int my) {
    (void)mx; (void)my;
    if (!wm_quick_is_open()) return;
    struct ugfx_surface *s = wm_surface();
    if (g_page) {
        // BACK, over the page's badge: the way to the tiles again.
        int bx, by, bs;
        back_rect(&bx, &by, &bs);
        // A ROUND button, anti-aliased, on a disc of the card's ground a
        // pixel wider -- or the badge it covers fringes out round it.
        int cx = bx + bs / 2, cy = by + bs / 2;
        ugfx_fill_circle(s, cx, cy, bs / 2 + 1, wm_flyout_ground());
        ugfx_fill_circle(s, cx, cy, bs / 2 - 1,
                         g_hover == HOVER_BACK ? uui_state_bg(UTHEME_BUTTON_BG, UUI_STATE_HOVER) : UTHEME_BUTTON_BG);
        chevron(s, bx, by, bs, bs, bs, UTHEME_TEXT, 1);
        return;
    }
    if (g_edit) { draw_edit(s); return; }
    struct qs_geom g;
    geometry(&g);
    wm_flyout_card(g.x, g.y, g.w, g.h, 0);
    draw_header(s, &g);
    for (int t = 0; t < WM_QUICK_TILES; t++) if (!g_hidden[t]) draw_tile(s, &g, t);
    for (int k = 0; k < 2; k++) draw_slider(s, &g, k);
}

// Six dots, two columns: the handle a row is dragged by.
static void grip(struct ugfx_surface *s, int x, int y, uint32_t ink) {
    int d = ugfx_char_h() / 6 > 2 ? ugfx_char_h() / 6 : 2;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 2; c++)
            uui_fill_round_rect(s, x + c * d * 2, y + r * d * 2, d, d, UUI_CAPSULE, ink);
}

// Row i where it is drawn now; `held` lifts it: the card's ground under a
// shadow, so the rows it passes stay underneath.
static void draw_edit_row(struct ugfx_surface *s, const struct qe_geom *e, const struct qs_geom *g,
                          int i, int held) {
    int t = g_order[i];
    int ry = e->rows_y + row_drawn(i);
    int bx = e->x + e->pad / 2, bw = e->w - e->pad;
    if (held) {
        wm_shadow_draw(bx, ry, bw, e->row_h, 6, WM_SHADOW_POPUP);
        uui_fill_round_rect(s, bx, ry, bw, e->row_h, 6, wm_flyout_ground());
    }
    int hover = g_hold_y < 0 && g_hover == HOVER_EROW0 + i;   // nothing hovers under a drag
    if (held || i == g_sel || hover)
        uui_fill_round_rect(s, bx, ry, bw, e->row_h, 6,
                            held || i == g_sel ? UTHEME_SELECTION : uui_state_bg(wm_flyout_ground(), UUI_STATE_HOVER));
    int gx = e->x + e->pad;
    grip(s, gx, ry + (e->row_h - ugfx_char_h()) / 2 + 1, held ? UTHEME_ACCENT : wm_flyout_dim());
    // The tile's own picture, as its capsule draws it.
    struct uui_capsule p;
    char title[32], status[64], code[8];
    tile_capsule(g, t, &p, title, sizeof title, status, sizeof status, code, sizeof code);
    int isz = ugfx_char_h() * 5 / 4;
    int ix = gx + ugfx_char_h() + e->pad / 2, iy = ry + (e->row_h - isz) / 2;
    uint32_t ink = g_hidden[t] ? wm_flyout_dim() : UTHEME_TEXT;
    if (t == T_GLASS) {
        glass_icon(s, ix, iy, isz, ink, 0);
    } else if (p.glyph) {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
        ugfx_draw_string(s, ix, ry + (e->row_h - ugfx_char_h()) / 2, p.glyph, ink, UGFX_TRANSPARENT);
        ugfx_set_font(was);
    } else if (p.icon) {
        const struct uimg *ico = icon_get(p.icon, isz);
        if (ico) ugfx_blit_tinted(s, ix, iy, ico->w, ico->h, ico->px, ico->w, ink);
    }
    int sx, sy, sw, sh;
    edit_switch_rect(e, i, &sx, &sy, &sw, &sh);
    sy += ry - (e->rows_y + i * e->row_h);   // with the row, wherever it is drawn
    int nx = ix + isz + e->pad;
    ugfx_draw_string_clipped(s, nx, ry + (e->row_h - ugfx_char_h()) / 2, sx - nx - e->pad, title, ink,
                             UGFX_TRANSPARENT);
    wm_flyout_switch(sx, sy, !g_hidden[t], g_hold_y < 0 && g_hover == HOVER_ESW0 + i);
}

static void draw_edit(struct ugfx_surface *s) {
    struct qe_geom e;
    edit_geometry(&e);
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    wm_flyout_card(e.x, e.y, e.w, e.h, e.foot_h);
    // The header: Back in a round button, the title and what to do.
    int cx = e.back_x + e.back_s / 2, cy = e.back_y + e.back_s / 2;
    ugfx_fill_circle(s, cx, cy, e.back_s / 2,
                     g_hover == HOVER_EBACK ? uui_state_bg(UTHEME_BUTTON_BG, UUI_STATE_HOVER) : UTHEME_BUTTON_BG);
    chevron(s, e.back_x, e.back_y, e.back_s, e.back_s, e.back_s, UTHEME_TEXT, 1);
    int tx = e.back_x + e.back_s + e.pad, tw = e.x + e.w - e.pad - tx;
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int ty = e.y + (e.head_h - 2 * ugfx_char_h()) / 2;
    ugfx_draw_string_clipped(s, tx, ty, tw, "Edit quick settings", UTHEME_TEXT, UGFX_TRANSPARENT);
    ugfx_set_font(was);
    ugfx_draw_string_clipped(s, tx, ty + ugfx_char_h(), tw, "Drag to reorder; switch off to hide",
                             wm_flyout_dim(), UGFX_TRANSPARENT);
    wm_flyout_rule(e.x, e.y + e.head_h, e.w);

    struct qs_geom g;   // once: each row borrows its tile's title and picture
    geometry(&g);
    // The rows at rest or sliding first, the held one last, over them.
    for (int i = 0; i < WM_QUICK_TILES; i++)
        if (!(i == g_row_drag && g_hold_y >= 0)) draw_edit_row(s, &e, &g, i, 0);
    if (g_row_drag >= 0 && g_hold_y >= 0) draw_edit_row(s, &e, &g, g_row_drag, 1);
    // The foot: Reset to default, a link in the band.
    if (g_hover == HOVER_ERESET)
        uui_fill_round_rect(s, e.x + 1, e.foot_y, e.w - 2, e.foot_h - 1, ugfx_char_h() / 2 - 1,
                            uui_state_bg(wm_flyout_ground(), UUI_STATE_HOVER));
    ugfx_draw_string_clipped(s, e.x + e.pad, e.foot_y + (e.foot_h - ugfx_char_h()) / 2, e.w - 2 * e.pad,
                             "Reset to default", utheme_action(UTHEME_ACT_NAV), UGFX_TRANSPARENT);
}

void wm_quick_state(struct wm_quick_info *o) {
    k_memset(o, 0, sizeof *o);
    struct qs_geom g;
    geometry(&g);
    o->open = wm_quick_is_open();
    o->page = g_page;
    o->page_name = g_page ? PAGES[g_page].name : "";
    if (g_main) { o->x = g.x; o->y = g.y; o->w = g.w; o->h = g.h; }
    o->editing = g_edit;
    for (int i = 0; i < WM_QUICK_TILES; i++) {
        o->order[i] = TILE_NAMES[g_order[i]];
        o->order_hidden[i] = g_hidden[g_order[i]];
    }
    o->eheld = -1;
    if (g_edit) {
        struct qe_geom e;
        edit_geometry(&e);
        o->x = e.x; o->y = e.y; o->w = e.w; o->h = e.h;
        o->eback[0] = e.back_x; o->eback[1] = e.back_y; o->eback[2] = e.back_s;
        o->ereset[0] = e.x; o->ereset[1] = e.foot_y; o->ereset[2] = e.w; o->ereset[3] = e.foot_h;
        o->esel = g_sel;
        o->eheld = g_hold_y >= 0 ? g_row_drag : -1;
        o->eslide_ms = (int)wm_anim_ms(EDIT_SLIDE_MS);
        for (int i = 0; i < WM_QUICK_TILES; i++) {
            o->erow[i][0] = e.x; o->erow[i][1] = e.rows_y + i * e.row_h; o->erow[i][2] = e.w; o->erow[i][3] = e.row_h;
            edit_switch_rect(&e, i, &o->esw[i][0], &o->esw[i][1], &o->esw[i][2], &o->esw[i][3]);
            o->edrawn[i] = e.rows_y + row_drawn_at(i, 1);
        }
    }
    o->bx = g.gx; o->by = g.gy; o->bw = g.gw; o->bh = g.gh;
    if (g_page) back_rect(&o->back_x, &o->back_y, &o->back_s);
    for (int t = 0; t < WM_QUICK_TILES; t++) {
        struct wm_quick_tile_info *ti = &o->tile[t];
        ti->name = TILE_NAMES[t];
        ti->on = tile_on(t);
        ti->disabled = tile_disabled(t);
        ti->hidden = g_hidden[t];
        struct uui_capsule p;
        char tt[32], st[64], code[8];
        tile_capsule(&g, t, &p, tt, sizeof tt, st, sizeof st, code, sizeof code);
        k_strlcpy(ti->status, st, sizeof ti->status);
        int cx, cw;
        uui_capsule_chevron_rect(&p, &cx, &cw);
        if (g_main && !g_edit && !g_hidden[t]) { ti->x = p.x; ti->y = p.y; ti->w = p.w - cw; ti->h = p.h; ti->cx = cx; ti->cw = cw; }
    }
    for (int k = 0; k < 2; k++) {
        struct wm_quick_slider_info *si = &o->slider[k];
        struct tray_slider_popup *p = slider(k);
        si->name = k ? "brightness" : "volume";
        si->level = p->level; si->min = p->min; si->max = p->max;
        int ix, tx, tw, ry, cx, cs;
        si->shown = slider_rect(&g, k, &ix, &tx, &tw, &ry, &cx, &cs);
        if (si->shown && g_main) {
            si->x = tx; si->y = ry; si->w = tw; si->h = g.row_h;
            si->cx = cx; si->cy = ry + (g.row_h - cs) / 2; si->cs = cs;
        }
    }
    for (int b = 0; b < B_COUNT && g_main && !g_edit; b++) {
        button_pos(&g, b, &o->btn[b].x, &o->btn[b].y);
        o->btn[b].s = g.btn_d;
    }
    if (g_main && g.bat_w > 0) { o->bat_x = g.bat_x; o->bat_y = g.bat_y; o->bat_w = g.bat_w; o->bat_h = g.bat_h; }
}
