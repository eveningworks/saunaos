// See network_card.h: the network card, over net/unetview.h, which the
// tray's icon is drawn from too (tray.c). Its switch and Renew are netd's, asked over
// its channel (net/unetctl.h); Copy address is the clipboard's, Details...
// is Task Manager, the gear System Settings' Network pages.
#include "card_wm.h"
#include "network_card.h"
#include "flyout.h"
#include "base/uchan.h"
#include "base/uconf.h"
#include "media/uclip.h"
#include "net/udhcp.h"
#include "net/unetctl.h"
#include "net/unetview.h"
#include <stdlib.h>

int network_open = 0;

static struct unetview g_view;
static struct unetview_watch g_watch;
static int g_hover;
#define BUSY_PERIOD_MS 1400   // one sweep of the busy bar

#define HOVER_SWITCH  2
#define HOVER_COPY    3
#define HOVER_RENEW   4
#define HOVER_DETAILS 5
#define HOVER_GEAR    6

// What the card says beyond the device table: the lease netd keeps on disk
// and the DNS server it wrote. Read when the card opens and when the
// address changes -- small files, never once a second.
static char g_lease[48], g_dns[20];

// TRAFFIC, a sample a second, from the card's opening for at most a minute
// -- Plasma's applet's graph, which starts when it is shown: a shell that
// sampled while nobody looked would wake once a second for ever.
#define HIST 60
static unsigned long long g_rx_hist[HIST], g_tx_hist[HIST];
static unsigned long long g_last_rx, g_last_tx, g_last_ns;

// THE SWITCH ANSWERS AT ONCE. netd acts on its next pass, so for a few
// seconds the card shows what was asked rather than flicking back.
static int g_want_down = -1;
// The card the switch last acted on, kept while it is off -- or switching
// it off would hand the card to the next adapter, and it could not be
// switched back on from here.
static char g_pin[NET_ABI_NAME_MAX];
static unsigned long long g_want_until;
// A click made while a request is in flight: shown at once, sent when that
// request settles -- the last click wins, and it is never dropped.
static int g_queued_down = -1;
static void send_switch(int down);
static void drain_netd(void);

static int shown_down(void) {
    if (g_queued_down >= 0) return g_queued_down;
    if (g_want_down >= 0 && sys_monotonic_ns() < g_want_until) return g_want_down;
    return g_view.admin_down;
}

static void read_files(void) {
    g_lease[0] = 0;
    if (g_view.have_device) {
        char path[UDHCP_LEASE_PATH_MAX], secs[16], server[20];
        uint32_t s = 0;
        if (udhcp_lease_path(g_view.name, path, sizeof path) && uconf_get(path, "seconds", secs, sizeof secs) &&
            k_parse_u32(secs, &s) && s && uconf_get(path, "server", server, sizeof server)) {
            if (s % 3600 == 0) k_snprintf(g_lease, sizeof g_lease, "%u h, from %s", s / 3600, server);
            else k_snprintf(g_lease, sizeof g_lease, "%u s, from %s", s, server);
        }
    }
    if (!uconf_get("/etc/resolv.conf", "nameserver", g_dns, sizeof g_dns)) g_dns[0] = 0;
}

// The card's device and its traffic: at the opening and once a second while
// it is up; and for Quick Settings' tile.
void network_poll(void) {
    drain_netd();
    struct query_netdev d;
    char was_ip[sizeof g_view.ip];
    k_strlcpy(was_ip, g_view.ip, sizeof was_ip);
    struct unetview now;
    unetview_read(&g_watch, &now, &d, g_pin, sizeof g_pin);
    unsigned long long t = sys_monotonic_ns();
    if (g_last_ns && now.have_device && !k_strcmp(now.name, g_view.name) && d.rx_bytes >= g_last_rx &&
        d.tx_bytes >= g_last_tx && t > g_last_ns) {
        unsigned long long dt = t - g_last_ns;
        now.rx_rate = (d.rx_bytes - g_last_rx) * 1000000000ull / dt;
        now.tx_rate = (d.tx_bytes - g_last_tx) * 1000000000ull / dt;
        if (network_open) {
            for (int i = 0; i < HIST - 1; i++) {
                g_rx_hist[i] = g_rx_hist[i + 1];
                g_tx_hist[i] = g_tx_hist[i + 1];
            }
            g_rx_hist[HIST - 1] = now.rx_rate;
            g_tx_hist[HIST - 1] = now.tx_rate;
        }
    }
    g_last_rx = d.rx_bytes; g_last_tx = d.tx_bytes; g_last_ns = t;
    g_view = now;
    if (g_want_down >= 0 && (g_view.admin_down == g_want_down || t >= g_want_until)) g_want_down = -1;
    if (g_want_down < 0 && g_queued_down >= 0) {
        int q = g_queued_down;
        g_queued_down = -1;
        if (q != g_view.admin_down) send_switch(q);
    }
    if (network_open && k_strcmp(was_ip, g_view.ip)) read_files();
    if (network_open) network_damage();   // the graph moves every second
}

// The busy bar's frames while the card is open on a card that is connecting.
#define BUSY_FRAME_MS 33
int network_wait_ms(void) {
    if (!network_open || !g_view.connecting || shown_down() || !wm_anim_enabled()) return -1;
    return BUSY_FRAME_MS - (int)(sys_monotonic_ns() / 1000000ull % BUSY_FRAME_MS);
}

void network_card_init(void) { network_poll(); }

// --- geometry ---------------------------------------------------------

// The DETAILS rows. Built here rather than in draw() so that drawing,
// the panel's height and `gui network --json` cannot disagree about
// what is on it -- the one-geometry-function rule every flyout follows.
#define NET_ROWS 7

static int build_rows(char keys[NET_ROWS][16], char vals[NET_ROWS][48]) {
    int n = 0;
    k_strlcpy(keys[n], "IPv4 address", 16);
    if (g_view.ip[0] && k_strcmp(g_view.ip, "none"))
        k_snprintf(vals[n], 48, "%s/%d%s", g_view.ip, g_view.prefix,
                   g_view.link_local ? " (self-assigned)" :
                   g_view.cable_out ? " (not in use)" :
                   g_view.asking ? " (not confirmed)" : "");
    else k_strlcpy(vals[n], "none", 48);
    n++;
    if (g_view.asking) {
        unsigned long long s = g_view.asking_ms / 1000;
        k_strlcpy(keys[n], "Asking", 16);
        if (s < 60) k_snprintf(vals[n], 48, "for %llu s", s);
        else if (s < 3600) k_snprintf(vals[n], 48, "for %llu min %llu s", s / 60, s % 60);
        else k_snprintf(vals[n], 48, "for %llu h %llu min", s / 3600, s / 60 % 60);
        n++;
    }
    if (k_strcmp(g_view.gw, "none")) {
        k_strlcpy(keys[n], "Gateway", 16); k_strlcpy(vals[n], g_view.gw, 48); n++;
    }
    if (g_dns[0]) { k_strlcpy(keys[n], "DNS", 16); k_strlcpy(vals[n], g_dns, 48); n++; }
    // The lease FILE outlives the lease: while asking it describes one
    // this card no longer holds.
    if (g_lease[0] && !g_view.asking) { k_strlcpy(keys[n], "Lease", 16); k_strlcpy(vals[n], g_lease, 48); n++; }
    k_strlcpy(keys[n], "Adapter", 16);
    k_snprintf(vals[n], 48, "%s%s%s", g_view.driver, g_view.location[0] ? " at " : "",
               g_view.location);
    n++;
    k_strlcpy(keys[n], "MAC", 16); k_strlcpy(vals[n], g_view.mac, 48); n++;
    return n;
}

void network_geometry(struct network_geom *g) {
    k_memset(g, 0, sizeof *g);
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    int ch = ugfx_char_h();

    char keys[NET_ROWS][16], vals[NET_ROWS][48];
    int rows = g_view.have_device ? build_rows(keys, vals) : 0;
    // AT LEAST AS WIDE AS THE FOOTER'S BUTTONS, which at a small font
    // are wider than the details: a fixed width overlapped them.
    int w = wm_flyout_column_w();
    int foot_w = 2 * (m.pad - 6) + wm_flyout_button_w("Copy address", "tb-copy") + 6 +
                 wm_flyout_button_w("Renew", "tb-refresh") + 12 +
                 wm_flyout_button_w("Details...", 0) + 4 + m.btn_h;
    if (w < foot_w) w = foot_w;
    int key_w = ugfx_text_width("IPv4 address") + m.pad;
    int h = m.hero_h + 1;
    int graph = g_view.have_device && !shown_down();
    if (!g_view.have_device) h += m.vpad + 2 * (ch + 4) + m.vpad;
    if (graph) h += m.vpad + m.cap_h + ch * 3 + 4 + ch + 4 + m.vpad + 1;
    if (rows) h += m.vpad + m.cap_h + rows * m.row_h + m.vpad;
    h += m.foot_h;

    int tx = 0, ty = 0, tw = 0, th = 0;   // a card needs no rect of its tray item (card_wm.h)
    int x, y;
    wm_flyout_dock(w, h, &x, &y);

    g->x = x; g->y = y; g->w = w; g->h = h;
    g->tray_x = tx; g->tray_y = ty; g->tray_w = tw; g->tray_h = th;
    g->pad = m.pad; g->row_h = m.row_h;
    g->hero_h = m.hero_h;
    if (g_view.have_device) {
        g->sw_w = m.sw_w; g->sw_h = m.sw_h;
        g->sw_x = x + w - m.pad - m.sw_w;
        g->sw_y = y + (m.hero_h - m.sw_h) / 2;
    }

    int cy = y + m.hero_h + 1;
    if (!g_view.have_device) { g->note_y = cy + m.vpad; cy += m.vpad + 2 * (ch + 4) + m.vpad; }
    if (graph) {
        g->cap1_y = cy + m.vpad;
        g->graph_x = x + m.pad;
        g->graph_y = g->cap1_y + m.cap_h;
        g->graph_w = w - 2 * m.pad;
        g->graph_h = ch * 3;
        g->legend_y = g->graph_y + g->graph_h + 4;
        cy = g->legend_y + ch + 4 + m.vpad;
        g->rule2_y = cy;
        cy += 1;
    }
    if (rows) {
        g->cap2_y = cy + m.vpad;
        g->kv_y = g->cap2_y + m.cap_h;
        g->kv_rows = rows;
        g->kv_key_w = key_w;
    }

    g->foot_h = m.foot_h;
    g->foot_y = y + h - m.foot_h;
    g->btn_h = m.btn_h;
    g->btn_y = g->foot_y + (m.foot_h - m.btn_h) / 2;
    int bx = x + m.pad - 6;
    if (g_view.have_device) {
        g->copy_x = bx; g->copy_w = wm_flyout_button_w("Copy address", "tb-copy");
        bx += g->copy_w + 6;
        g->renew_x = bx; g->renew_w = wm_flyout_button_w("Renew", "tb-refresh");
    }
    g->gear_w = m.btn_h;
    g->gear_x = x + w - (m.pad - 6) - g->gear_w;
    if (g_view.have_device) {
        g->details_w = wm_flyout_button_w("Details...", 0);
        g->details_x = g->gear_x - 4 - g->details_w;
    }
}

// --- state ------------------------------------------------------------

int network_rect(int *x, int *y, int *w, int *h) {
    struct network_geom g;
    network_geometry(&g);
    *x = g.x; *y = g.y; *w = g.w; *h = g.h;
    return 1;
}

void network_damage(void) { wm_overlay_damage("network"); }

static void network_open_now(void) {
    wm_overlay_close_others("network");
    k_memset(g_rx_hist, 0, sizeof g_rx_hist);
    k_memset(g_tx_hist, 0, sizeof g_tx_hist);
    network_poll();          // never show a stale address on opening
    read_files();
    network_open = 1;
    g_hover = 0;
    network_damage();
}

void network_close(void) {
    if (!network_open) return;
    network_open = 0;
    g_hover = 0;
}

void network_open_page(void) { network_open_now(); }

// --- input ------------------------------------------------------------

static int hit(int x, int w, const struct network_geom *g, int mx, int my) {
    return w > 0 && uui_hit(x, g->btn_y, w, g->btn_h, mx, my);
}

// netd, asked over a channel KEPT OPEN: it answers "accepted" at once and
// acts on its next pass, so nothing here waits for it, and the answers are
// drained by the poll (a channel closed at once could take the request with
// it). The once-a-second poll shows the outcome.
static struct uchan_client g_ctl;
static int g_ctl_up;

static void drain_netd(void) {
    struct netctl_msg r;
    while (g_ctl_up && uchan_client_recv(&g_ctl, &r, sizeof r))
        if (r.result != NETCTL_OK) ulogf("deskshell: network: netd answered %u\n", r.result);
}

static void ask_netd(uint32_t verb) {
    if (g_ctl_up && !uchan_client_server_alive(&g_ctl)) { uchan_client_close(&g_ctl); g_ctl_up = 0; }
    if (!g_ctl_up) g_ctl_up = uchan_client_open(&g_ctl, NETCTL_SERVICE) == 0;
    if (!g_ctl_up) {
        ulogf("deskshell: network: netd is not running\n");
        return;
    }
    struct netctl_msg m;
    k_memset(&m, 0, sizeof m);
    m.verb = verb;
    k_strlcpy(m.dev, g_view.name, sizeof m.dev);
    if (uchan_send(&g_ctl, &m, sizeof m) != 0) ulogf("deskshell: network: netd did not take the request\n");
}

static void send_switch(int down) {
    if (down) k_strlcpy(g_pin, g_view.name, sizeof g_pin);
    ask_netd(down ? NETCTL_DOWN : NETCTL_UP);
    g_want_down = down;
    g_want_until = sys_monotonic_ns() + 8000000000ull;
    network_damage();
}

int  network_tile_on(void) { return g_view.have_device && !shown_down(); }

// The switch's and the Quick Settings tile's one path. ONE REQUEST IN FLIGHT:
// netd takes its rings in no particular order, so a second request sent at
// once could be applied first -- it waits in g_queued_down instead.
void network_toggle(void) {
    if (!g_view.have_device) return;
    int down = !shown_down();
    if (g_want_down >= 0 && sys_monotonic_ns() < g_want_until) {
        g_queued_down = down == g_want_down ? -1 : down;
        network_damage();
        return;
    }
    send_switch(down);
}

void network_summary(char *out, unsigned cap) { unetview_summary(&g_view, shown_down(), out, cap); }

const char *network_icon(void) {
    return g_view.connecting ? "tray-network-connecting" : unetview_icon(&g_view);
}

int network_handle_click(int mx, int my) {
    struct network_geom g;
    network_geometry(&g);
    if (!network_open || !uui_hit(g.x, g.y, g.w, g.h, mx, my)) return 0;
    if (g.sw_w && uui_hit(g.sw_x - 4, g.sw_y - 4, g.sw_w + 8, g.sw_h + 8, mx, my)) {
        network_toggle();
    } else if (hit(g.copy_x, g.copy_w, &g, mx, my) && g_view.connected && !shown_down()) {
        uclip_set_text(g_view.ip, (int)k_strlen(g_view.ip));
    } else if (hit(g.renew_x, g.renew_w, &g, mx, my) && !shown_down()) {
        ask_netd(NETCTL_RENEW);
    } else if (hit(g.details_x, g.details_w, &g, mx, my)) {
        wm_spawn("/bin/wm/system/taskmgr", "", 0, 0);
    } else if (hit(g.gear_x, g.gear_w, &g, mx, my)) {
        wm_spawn("/bin/wm/system/settings", "system.net.recover", 0, 0);
    }
    return 1;   // anything else inside the card is swallowed
}

int network_hover_at(int mx, int my) {
    struct network_geom g;
    network_geometry(&g);
    g_hover = 0;
    if (!network_open) g_hover = 0;
    else if (g.sw_w && uui_hit(g.sw_x - 4, g.sw_y - 4, g.sw_w + 8, g.sw_h + 8, mx, my)) g_hover = HOVER_SWITCH;
    else if (hit(g.copy_x, g.copy_w, &g, mx, my)) g_hover = HOVER_COPY;
    else if (hit(g.renew_x, g.renew_w, &g, mx, my)) g_hover = HOVER_RENEW;
    else if (hit(g.details_x, g.details_w, &g, mx, my)) g_hover = HOVER_DETAILS;
    else if (hit(g.gear_x, g.gear_w, &g, mx, my)) g_hover = HOVER_GEAR;
    return g_hover;
}

void network_view(struct unetview *v) { *v = g_view; }

// --- drawing ----------------------------------------------------------

static void fmt_rate(char *out, unsigned cap, unsigned long long bps) { unetview_fmt_rate(out, cap, bps); }

static void draw_graph(const struct network_geom *g) {
    struct ugfx_surface *s = wm_surface();
    uui_fill_round_rect(s, g->graph_x, g->graph_y, g->graph_w, g->graph_h, 4, UTHEME_OUTLINE);
    uui_fill_round_rect(s, g->graph_x + 1, g->graph_y + 1, g->graph_w - 2, g->graph_h - 2, 3,
                        UTHEME_WHITE);
    unsigned long long top = 1000;   // a quiet card still has a scale: 1 KB/s
    for (int i = 0; i < HIST; i++) {
        if (g_rx_hist[i] > top) top = g_rx_hist[i];
        if (g_tx_hist[i] > top) top = g_tx_hist[i];
    }
    int xs[HIST], ys_rx[HIST], ys_tx[HIST];
    int ih = g->graph_h - 6;
    for (int i = 0; i < HIST; i++) {
        xs[i] = g->graph_x + 2 + i * (g->graph_w - 5) / (HIST - 1);
        ys_rx[i] = g->graph_y + 3 + ih - (int)(g_rx_hist[i] * (unsigned long long)ih / top);
        ys_tx[i] = g->graph_y + 3 + ih - (int)(g_tx_hist[i] * (unsigned long long)ih / top);
    }
    ugfx_draw_polyline(s, xs, ys_tx, HIST, 0, utheme_action(UTHEME_ACT_ARRANGE), GEOM_AA);
    ugfx_draw_polyline(s, xs, ys_rx, HIST, 0, UTHEME_ACCENT, GEOM_AA);

    // The legend: a swatch and the last second's rate for each.
    char rate[24], line[48];
    int ch = ugfx_char_h(), half = g->graph_w / 2;
    fmt_rate(rate, sizeof rate, g_view.rx_rate);
    k_snprintf(line, sizeof line, "Receiving %s", rate);
    uui_fill_round_rect(s, g->graph_x, g->legend_y + ch / 2 - 3, 10, 6, 2, UTHEME_ACCENT);
    ugfx_draw_string_clipped(s, g->graph_x + 14, g->legend_y, half - 16, line,
                             wm_flyout_dim(), wm_flyout_ink());
    fmt_rate(rate, sizeof rate, g_view.tx_rate);
    k_snprintf(line, sizeof line, "Sending %s", rate);
    uui_fill_round_rect(s, g->graph_x + half, g->legend_y + ch / 2 - 3, 10, 6, 2,
                        utheme_action(UTHEME_ACT_ARRANGE));
    ugfx_draw_string_clipped(s, g->graph_x + half + 14, g->legend_y, half - 16, line,
                             wm_flyout_dim(), wm_flyout_ink());
}

static void headline(char *title, unsigned tcap, char *sub, unsigned scap, uint32_t *badge) {
    int k = unetview_headline(&g_view, shown_down(), title, tcap, sub, scap);
    *badge = k == UNETVIEW_OK ? UTHEME_ACCENT
           : k == UNETVIEW_WARN ? utheme_severity(UTHEME_SEV_WARNING)
                                : ugfx_blend(utheme_current()->text_muted, UTHEME_WHITE, 80);
}

void network_draw(int mx, int my) {
    (void)mx; (void)my;
    if (!network_open) return;
    struct network_geom g;
    network_geometry(&g);
    struct ugfx_surface *s = wm_surface();
    int ch = ugfx_char_h();
    int down = shown_down();

    wm_flyout_card(g.x, g.y, g.w, g.h, g.foot_h);

    char title[32], sub[64];
    uint32_t badge;
    headline(title, sizeof title, sub, sizeof sub, &badge);
    wm_flyout_hero(g.x, g.y, g.w - (g.sw_w ? g.sw_w + g.pad + 8 : g.pad), badge,
                   network_icon(), title, sub);
    if (g.sw_w) wm_flyout_switch(g.sw_x, g.sw_y, !down, g_hover == HOVER_SWITCH);
    wm_flyout_rule(g.x, g.y + g.hero_h, g.w);
    if (g_view.connecting && !down && wm_anim_enabled()) {
        // THE BUSY BAR, on the rule: a block sweeping the card's width,
        // placed from the clock rather than counted, so a late frame
        // lands where it should have been.
        int bw = g.w / 4;
        int pos = (int)(wm_frame_ns() / 1000000ull % BUSY_PERIOD_MS) * (g.w + bw) /
                  BUSY_PERIOD_MS - bw;
        int x0 = pos < 0 ? 0 : pos, x1 = pos + bw > g.w ? g.w : pos + bw;
        if (x1 > x0) ugfx_fill_rect(s, g.x + x0, g.y + g.hero_h - 1, x1 - x0, 2, UTHEME_ACCENT);
    }

    if (!g_view.have_device) {
        ugfx_draw_string_clipped(s, g.x + g.pad, g.note_y, g.w - 2 * g.pad,
                                 "No wired adapter was found. A USB Ethernet",
                                 wm_flyout_dim(), wm_flyout_ink());
        ugfx_draw_string_clipped(s, g.x + g.pad, g.note_y + ch + 4, g.w - 2 * g.pad,
                                 "adapter works when plugged in.", wm_flyout_dim(), wm_flyout_ink());
    }
    if (g.graph_h) {
        wm_flyout_caption(g.graph_x, g.cap1_y, g.graph_w, "TRAFFIC");
        draw_graph(&g);
        wm_flyout_rule(g.x, g.rule2_y, g.w);
    }
    if (g.kv_rows) {
        char keys[NET_ROWS][16], vals[NET_ROWS][48];
        build_rows(keys, vals);
        wm_flyout_caption(g.x + g.pad, g.cap2_y, g.w - 2 * g.pad, "DETAILS");
        for (int i = 0; i < g.kv_rows; i++)
            wm_flyout_kv(g.x + g.pad, g.kv_y + i * g.row_h, g.w - 2 * g.pad, g.kv_key_w,
                         keys[i], vals[i]);
    }

    if (g.copy_w) wm_flyout_button(g.copy_x, g.btn_y, "Copy address", "tb-copy", 1,
                                   g_hover == HOVER_COPY, !g_view.connected || down);
    if (g.renew_w) wm_flyout_button(g.renew_x, g.btn_y, "Renew", "tb-refresh", 1,
                                    g_hover == HOVER_RENEW, down);
    if (g.details_w) wm_flyout_button(g.details_x, g.btn_y, "Details...", 0, 0,
                                      g_hover == HOVER_DETAILS, 0);
    wm_flyout_icon_button(g.gear_x, g.btn_y, g.gear_w, "tb-gear", g_hover == HOVER_GEAR);
}
