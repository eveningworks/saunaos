// See battery_card.h: the battery card, read from base/upower.h as the
// tray's item is (tray.c).
#include "card_wm.h"
#include "battery_card.h"
#include "flyout.h"
#include "base/upower.h"
#include "query_abi.h"

int battery_open = 0;

static int g_hover;                 // 1 the tray item, 2 Power settings
static struct upower g_p;
static uint64_t g_seen_power;       // QUERY_POWER's generation last read
static char g_icon[32] = "tray-battery-100";
static uint32_t g_ink;              // the icon's own ink; 0 the panel's

// --- the facts ------------------------------------------------------------

// The tray's icon in tenths, and amber or red when it runs down: the card
// says it as the icon does (tray.c, which inks it for the strip's theme).
static void choose_icon(void) {
    if (g_p.percent < 0) { g_ink = 0; return; }
    int pct = g_p.percent;
    int tenths = (pct + 5) / 10;
    if (pct > 0 && !tenths) tenths = 1;
    k_snprintf(g_icon, sizeof g_icon, g_p.charging ? "tray-battery-charging-%d" : "tray-battery-%d", tenths * 10);
    uint32_t ink = 0;
    if (!g_p.charging && g_p.percent >= 0 && !g_p.plugged) {
        if (g_p.percent < UPOWER_CRITICAL_PCT) ink = ugfx_rgb(196, 43, 28);
        else if (g_p.percent < UPOWER_LOW_PCT) ink = ugfx_rgb(176, 88, 0);
    }
    g_ink = ink;
}

static void open_power_settings(void) {
    wm_spawn("/bin/wm/system/settings", "desktop.lid", 0, 0);
}

static void build_rows(void);

static void refresh(void) {
    if (upower_read(&g_p) != 0) {
        k_memset(&g_p, 0, sizeof g_p);
        g_p.percent = -1;
        g_p.seconds = -1;
    }
    g_seen_power = g_p.generation;
    build_rows();
    choose_icon();
    if (battery_open) battery_damage();
}

// The time left moves with no generation change (nothing in the kernel
// moved), so an open card re-reads every poll; a closed one on a change.
void battery_poll(void) {
    if (upower_generation() != g_seen_power || battery_open) refresh();
}

void battery_card_init(void) { refresh(); }

// A battery with no charge to show (the ASUS's, whose EC reads nothing) is
// not shown: a full glyph and "?" would be a claim nobody made.
int battery_present(void) { return g_p.batteries > 0 && g_p.percent >= 0 && tray_want_shown("battery", 1); }
void battery_summary(char *out, unsigned cap) { upower_summary(&g_p, out, cap); }
const char *battery_icon(void) { return g_icon; }
const struct upower *battery_power(void) { return &g_p; }

// --- geometry ---------------------------------------------------------

#define BAT_ROWS 4

// The DETAILS rows, built here so drawing, the card's height and `gui
// battery --json` cannot disagree (the one-geometry rule).
static char g_keys[BAT_ROWS][16], g_vals[BAT_ROWS][48];
static int g_rows;

// Built at each reading, never on a hover: the pack's name is a query.
static void build_rows(void) {
    char (*keys)[16] = g_keys, (*vals)[48] = g_vals;
    int n = 0;
    if (g_p.rate_mw) {
        k_strlcpy(keys[n], g_p.charging ? "Charging at" : "Power draw", 16);
        k_snprintf(vals[n], 48, "%llu.%llu W", (unsigned long long)(g_p.rate_mw / 1000),
                   (unsigned long long)(g_p.rate_mw % 1000 / 100));
        n++;
    }
    if (g_p.full_mwh) {
        k_strlcpy(keys[n], "Energy", 16);
        k_snprintf(vals[n], 48, "%llu.%llu of %llu.%llu Wh", (unsigned long long)(g_p.now_mwh / 1000),
                   (unsigned long long)(g_p.now_mwh % 1000 / 100), (unsigned long long)(g_p.full_mwh / 1000),
                   (unsigned long long)(g_p.full_mwh % 1000 / 100));
        n++;
    }
    if (g_p.design_mwh && g_p.full_mwh) {
        // Linux's and Windows' "health": what it holds now of what it was made to.
        k_strlcpy(keys[n], "Health", 16);
        k_snprintf(vals[n], 48, "%llu%% of its %llu Wh design",
                   (unsigned long long)((g_p.full_mwh * 100 + g_p.design_mwh / 2) / g_p.design_mwh),
                   (unsigned long long)((g_p.design_mwh + 500) / 1000));
        n++;
    }
    struct query_power_supply s;
    QUERY_FOREACH(QUERY_POWER_SUPPLY, s, i) {
        if (s.type != QUERY_SUPPLY_BATTERY || !(s.flags & QUERY_SUPPLY_PRESENT)) continue;
        s.maker[sizeof s.maker - 1] = s.model[sizeof s.model - 1] = 0;
        k_strlcpy(keys[n], "Battery", 16);
        k_snprintf(vals[n], 48, "%s%s%s", s.maker, s.maker[0] && s.model[0] ? " " : "", s.model);
        if (vals[n][0]) n++;
        break;
    }
    g_rows = n;
}

static void headline(char *title, unsigned tcap, char *sub, unsigned scap) {
    if (g_p.percent >= 0) k_snprintf(title, tcap, "%d%%", g_p.percent);
    else k_strlcpy(title, "Battery", tcap);
    char t[32];
    upower_duration(g_p.seconds, t, sizeof t);
    const char *state = upower_state(&g_p);
    if (t[0] && g_p.charging) k_snprintf(sub, scap, "%s \xC2\xB7 %s to full", state, t);
    else if (t[0] && g_p.discharging) k_snprintf(sub, scap, "%s \xC2\xB7 %s left", state, t);
    else k_strlcpy(sub, state, scap);
}

void battery_geometry(struct battery_geom *g) {
    k_memset(g, 0, sizeof *g);
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    int rows = g_rows;
    int key_w = ugfx_text_width("Charging at") + m.pad;
    int w = wm_flyout_column_w();
    int val_w = 0;
    for (int i = 0; i < rows; i++) {
        int vw = ugfx_text_width(g_vals[i]);
        if (vw > val_w) val_w = vw;
    }
    if (w < 2 * m.pad + key_w + val_w) w = 2 * m.pad + key_w + val_w;
    int foot_w = 2 * m.pad + wm_flyout_button_w("Power settings...", 0);
    if (w < foot_w) w = foot_w;
    int bar_h = ugfx_px(8);
    int h = m.hero_h + bar_h + m.vpad + 1;
    if (rows) h += m.vpad + m.cap_h + rows * m.row_h + m.vpad;
    h += m.foot_h;

    int tx = 0, ty = 0, tw = 0, th = 0;   // a card needs no rect of its tray item (card_wm.h)
    int x, y;
    wm_flyout_dock(w, h, &x, &y);
    g->x = x; g->y = y; g->w = w; g->h = h;
    g->tray_x = tx; g->tray_y = ty; g->tray_w = tw; g->tray_h = th;
    g->pad = m.pad; g->hero_h = m.hero_h; g->row_h = m.row_h;
    g->bar_x = x + m.pad; g->bar_y = y + m.hero_h; g->bar_w = w - 2 * m.pad; g->bar_h = bar_h;
    g->rule_y = g->bar_y + bar_h + m.vpad;
    int cy = g->rule_y + 1;
    if (rows) {
        g->cap_y = cy + m.vpad;
        g->kv_y = g->cap_y + m.cap_h;
        g->kv_rows = rows;
        g->kv_key_w = key_w;
    }
    g->foot_h = m.foot_h;
    g->foot_y = y + h - m.foot_h;
    g->btn_h = m.btn_h;
    g->btn_y = g->foot_y + (m.foot_h - m.btn_h) / 2;
    g->set_w = wm_flyout_button_w("Power settings...", 0);
    g->set_x = x + w - (m.pad - 6) - g->set_w;
}

int battery_rect(int *x, int *y, int *w, int *h) {
    struct battery_geom g;
    battery_geometry(&g);
    *x = g.x; *y = g.y; *w = g.w; *h = g.h;
    return 1;
}

void battery_damage(void) { wm_overlay_damage("battery"); }

static void battery_open_now(void) {
    wm_overlay_close_others("battery");
    refresh();
    battery_open = 1;
    g_hover = 0;
    battery_damage();
}

void battery_open_page(void) { battery_open_now(); }

void battery_close(void) {
    if (!battery_open) return;
    battery_open = 0;   // where it was drawn is damaged by the core (wm_overlay.h)
    g_hover = 0;
}

// --- input ------------------------------------------------------------

int battery_handle_click(int mx, int my) {
    struct battery_geom g;
    battery_geometry(&g);
    if (!battery_open || !uui_hit(g.x, g.y, g.w, g.h, mx, my)) return 0;
    if (uui_hit(g.set_x, g.btn_y, g.set_w, g.btn_h, mx, my)) open_power_settings();
    return 1;   // the rest is ours, and inert
}

int battery_hover_at(int mx, int my) {
    struct battery_geom g;
    battery_geometry(&g);
    int h = battery_open && uui_hit(g.set_x, g.btn_y, g.set_w, g.btn_h, mx, my) ? 2 : 0;
    if (h != g_hover && battery_open) battery_damage();
    g_hover = h;
    return h;
}

// --- drawing ----------------------------------------------------------

void battery_draw(int mx, int my) {
    (void)mx; (void)my;
    struct battery_geom g;
    battery_geometry(&g);
    wm_flyout_card(g.x, g.y, g.w, g.h, g.foot_h);
    char title[16], sub[64];
    headline(title, sizeof title, sub, sizeof sub);
    wm_flyout_hero(g.x, g.y, g.w - g.pad, UTHEME_ACCENT, g_icon, title, sub);
    // THE CHARGE BAR: the accent, or the icon's own amber/red when low.
    struct ugfx_surface *s = wm_surface();
    uui_fill_round_rect(s, g.bar_x, g.bar_y, g.bar_w, g.bar_h, g.bar_h / 2, UTHEME_SEPARATOR);
    int fill = g_p.percent > 0 ? g.bar_w * g_p.percent / 100 : 0;
    if (fill < g.bar_h && fill > 0) fill = g.bar_h;
    if (fill > 0) uui_fill_round_rect(s, g.bar_x, g.bar_y, fill, g.bar_h, g.bar_h / 2, g_ink ? g_ink : UTHEME_ACCENT);
    wm_flyout_rule(g.x, g.rule_y, g.w);
    if (g.kv_rows) {
        int rows = g_rows;
        wm_flyout_caption(g.x + g.pad, g.cap_y, g.w - 2 * g.pad, "DETAILS");
        for (int i = 0; i < rows && i < g.kv_rows; i++)
            wm_flyout_kv(g.x + g.pad, g.kv_y + i * g.row_h + (g.row_h - ugfx_char_h()) / 2, g.w - 2 * g.pad,
                         g.kv_key_w, g_keys[i], g_vals[i]);
    }
    wm_flyout_button(g.set_x, g.btn_y, "Power settings...", 0, 1, g_hover == 2, 0);
}
