// `diag start cards NAME` (cards.c): each card's report as toywm's `gui NAME
// --json` gave it while the card was drawn there, in SCREEN coordinates --
// cards_report() has every geometry worked out from the window's place.
// What the compositor still knows (whether the card is up, where its tray
// icon is, the facts it reads itself) is its own `gui NAME`, and
// DebugConsole.json() puts the two together. What an icon SHOWS is the
// tray's (tray.c): the battery's glyph and ink, the clock's mark.
#include "cards.h"
#include "card_wm.h"
#include "tray.h"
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
#include "ui/uui_drive.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// toywm's debug console's writer, over a buffer.
struct dbg_out { char *buf; int len, cap; };

static void dbg_out_printf(struct dbg_out *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void dbg_out_printf(struct dbg_out *o, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(o->buf + o->len, (size_t)(o->cap - o->len), fmt, ap);
    va_end(ap);
    o->len = n < 0 ? o->len : n >= o->cap - o->len ? o->cap - 1 : o->len + n;
}
static void dbg_out_write(struct dbg_out *o, const char *s) { dbg_out_printf(o, "%s", s); }
static void dbg_out_jstr(struct dbg_out *o, const char *s) {
    for (; *s && o->len < o->cap - 3; s++) {
        if (*s == '"' || *s == '\\') o->buf[o->len++] = '\\';
        o->buf[o->len++] = (*s >= 0 && *s < 0x20) ? ' ' : *s;
    }
    o->buf[o->len] = 0;
}

static void cmd_quick(struct dbg_out *o) {
    static struct wm_quick_info q;   // static: off the dispatcher's frame
    wm_quick_state(&q);
    dbg_out_printf(o, "{\"open\":%s,\"page\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                      "\"button\":[%d,%d,%d,%d],\"back\":[%d,%d,%d],\"battery\":[%d,%d,%d,%d],",
                   q.open ? "true" : "false", q.page_name, q.x, q.y, q.w, q.h, q.bx, q.by, q.bw, q.bh,
                   q.back_x, q.back_y, q.back_s, q.bat_x, q.bat_y, q.bat_w, q.bat_h);
    // The header's round buttons, by name: [x, y, w, h].
    static const char *const BTN[WM_QUICK_BUTTONS] = { "edit", "screenshot", "settings", "lock", "power" };
    for (int b = 0; b < WM_QUICK_BUTTONS; b++)
        dbg_out_printf(o, "\"%s\":[%d,%d,%d,%d],", BTN[b], q.btn[b].x, q.btn[b].y, q.btn[b].s, q.btn[b].s);
    dbg_out_write(o, "\"tiles\":[");
    for (int t = 0; t < WM_QUICK_TILES; t++) {
        const struct wm_quick_tile_info *ti = &q.tile[t];
        dbg_out_printf(o, "%s{\"name\":\"%s\",\"status\":\"", t ? "," : "", ti->name);
        dbg_out_jstr(o, ti->status);
        dbg_out_printf(o, "\",\"on\":%s,\"disabled\":%s,\"hidden\":%s,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                          "\"cx\":%d,\"cw\":%d}", ti->on ? "true" : "false",
                       ti->disabled ? "true" : "false", ti->hidden ? "true" : "false",
                       ti->x, ti->y, ti->w, ti->h, ti->cx, ti->cw);
    }
    // The person's order, and the edit page's rows in it.
    dbg_out_printf(o, "],\"editing\":%s,\"order\":[", q.editing ? "true" : "false");
    for (int i = 0; i < WM_QUICK_TILES; i++)
        dbg_out_printf(o, "%s\"%s%s\"", i ? "," : "", q.order_hidden[i] ? "-" : "", q.order[i]);
    dbg_out_printf(o, "],\"editor\":{\"back\":[%d,%d,%d],\"reset\":[%d,%d,%d,%d],\"sel\":%d,\"held\":%d,"
                      "\"slide_ms\":%d,\"rows\":[",
                   q.eback[0], q.eback[1], q.eback[2], q.ereset[0], q.ereset[1], q.ereset[2], q.ereset[3], q.esel,
                   q.eheld, q.eslide_ms);
    for (int i = 0; i < WM_QUICK_TILES; i++)
        dbg_out_printf(o, "%s{\"row\":[%d,%d,%d,%d],\"switch\":[%d,%d,%d,%d],\"drawn\":%d}", i ? "," : "",
                       q.erow[i][0], q.erow[i][1], q.erow[i][2], q.erow[i][3],
                       q.esw[i][0], q.esw[i][1], q.esw[i][2], q.esw[i][3], q.edrawn[i]);
    dbg_out_write(o, "]},\"sliders\":[");
    for (int k = 0; k < 2; k++) {
        const struct wm_quick_slider_info *si = &q.slider[k];
        dbg_out_printf(o, "%s{\"name\":\"%s\",\"shown\":%s,\"level\":%d,\"min\":%d,\"max\":%d,"
                          "\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"chevron\":[%d,%d,%d]}",
                       k ? "," : "", si->name, si->shown ? "true" : "false", si->level, si->min, si->max,
                       si->x, si->y, si->w, si->h, si->cx, si->cy, si->cs);
    }
    dbg_out_write(o, "]}\r\n");
}

static void cmd_volume(struct dbg_out *o) {
    struct volume_geom g;
    volume_geometry(&g);

    dbg_out_printf(o, "{\"open\":%s,\"level\":%d,\"muted\":%s,",
                 volume_open ? "true" : "false", g.level,
                 g.muted ? "true" : "false");
    dbg_out_printf(o, "\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,", g.x, g.y, g.w, g.h);
    dbg_out_printf(o, "\"tray\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d},",
                 g.tray_x, g.tray_y, g.tray_w, g.tray_h,
                 g.tray_x + g.tray_w / 2, g.tray_y + g.tray_h / 2);
    dbg_out_printf(o, "\"mute\":{\"cx\":%d,\"cy\":%d},",
                 g.mute_x + g.mute_w / 2, g.mute_y + g.mute_h / 2);
    dbg_out_printf(o, "\"slider\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cy\":%d},",
                 g.slider_x, g.slider_y, g.slider_w, g.slider_h,
                 g.slider_y + g.slider_h / 2);
    // The apps BEFORE the devices, in the order they are drawn, and
    // each with the centre of its own track -- what a test clicks
    // to set one, rather than deriving it from the panel's width.
    dbg_out_write(o, "\"apps\":[");
    for (int i = 0; i < g.apps; i++) {
        char app[24];
        int gain = 0;
        if (!volume_app_row(i, app, sizeof app, &gain)) break;
        dbg_out_printf(o, "%s{\"app\":\"%s\",\"gain\":%d,"
                     "\"x\":%d,\"w\":%d,\"cy\":%d}", i ? "," : "", app, gain,
                     g.app_slider_x, g.app_slider_w,
                     g.app_y + i * g.app_row_h + g.app_row_h / 2);
    }
    dbg_out_write(o, "],");
    dbg_out_printf(o, "\"selected\":%d,\"devices\":[", g.selected_row);
    for (int i = 0; i < g.rows; i++) {
        char value[32], label[48];
        if (!volume_row(i, value, sizeof value, label, sizeof label)) break;
        dbg_out_printf(o, "%s{\"value\":\"%s\",\"label\":\"%s\","
                     "\"cx\":%d,\"cy\":%d}", i ? "," : "", value, label,
                     g.x + g.w / 2, g.list_y + i * g.row_h + g.row_h / 2);
    }
    dbg_out_write(o, "]}\r\n");
}

static void cmd_brightness(struct dbg_out *o) {
    struct brightness_geom g;
    brightness_geometry(&g);
    const char *why = brightness_unavailable_text();

    dbg_out_printf(o, "{\"open\":%s,\"level\":%d,\"available\":%s,\"unavailable\":\"%s\",",
                 brightness_open ? "true" : "false", g.level,
                 g.available ? "true" : "false", why);
    dbg_out_printf(o, "\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,", g.x, g.y, g.w, g.h);
    dbg_out_printf(o, "\"tray\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d},",
                 g.tray_x, g.tray_y, g.tray_w, g.tray_h,
                 g.tray_x + g.tray_w / 2, g.tray_y + g.tray_h / 2);
    dbg_out_printf(o, "\"slider\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cy\":%d}}\r\n",
                 g.slider_x, g.slider_y, g.slider_w, g.slider_h,
                 g.slider_y + g.slider_h / 2);
}

static void cmd_network(struct dbg_out *o) {
    struct network_geom g;
    struct unetview v;
    network_geometry(&g);
    network_view(&v);

    dbg_out_printf(o, "{\"open\":%s,\"devices\":%d,", network_open ? "true" : "false", v.device_count);
    dbg_out_printf(o, "\"have_device\":%s,\"connected\":%s,\"link_local\":%s,",
                 v.have_device ? "true" : "false",
                 v.connected ? "true" : "false",
                 v.link_local ? "true" : "false");
    dbg_out_printf(o, "\"link_known\":%s,\"link_up\":%s,\"link_bps\":%llu,",
                 v.link_known ? "true" : "false", v.link_up ? "true" : "false",
                 v.link_bps);
    dbg_out_printf(o, "\"name\":\"%s\",\"driver\":\"%s\",\"location\":\"%s\",",
                 v.name, v.driver, v.location);
    dbg_out_printf(o, "\"ip\":\"%s\",\"netmask\":\"%s\",\"gateway\":\"%s\",",
                 v.ip, v.mask, v.gw);
    dbg_out_printf(o, "\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,", g.x, g.y, g.w, g.h);
    dbg_out_printf(o, "\"admin_down\":%s,\"rx_rate\":%llu,\"tx_rate\":%llu,",
                 v.admin_down ? "true" : "false", v.rx_rate, v.tx_rate);
    // netd's side (net/unetctl.h): asking for a lease with no
    // address, and whether the tray is still moving for it.
    dbg_out_printf(o, "\"asking\":%s,\"connecting\":%s,\"asking_ms\":%llu,",
                 v.asking ? "true" : "false", v.connecting ? "true" : "false", v.asking_ms);
    dbg_out_printf(o, "\"cable_out\":%s,\"negotiating\":%s,",
                 v.cable_out ? "true" : "false", v.negotiating ? "true" : "false");
    // Each control's centre, from the same geometry the click tests.
    dbg_out_printf(o, "\"switch\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d},",
                 g.sw_x, g.sw_y, g.sw_w, g.sw_h, g.sw_x + g.sw_w / 2, g.sw_y + g.sw_h / 2);
    dbg_out_printf(o, "\"copy\":{\"cx\":%d,\"cy\":%d},\"renew\":{\"cx\":%d,\"cy\":%d},",
                 g.copy_x + g.copy_w / 2, g.btn_y + g.btn_h / 2,
                 g.renew_x + g.renew_w / 2, g.btn_y + g.btn_h / 2);
    dbg_out_printf(o, "\"details\":{\"cx\":%d,\"cy\":%d},\"gear\":{\"cx\":%d,\"cy\":%d},",
                 g.details_x + g.details_w / 2, g.btn_y + g.btn_h / 2,
                 g.gear_x + g.gear_w / 2, g.btn_y + g.btn_h / 2);
    dbg_out_printf(o, "\"graph\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d},",
                 g.graph_x, g.graph_y, g.graph_w, g.graph_h);
    dbg_out_printf(o, "\"tray\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d}}\r\n",
                 g.tray_x, g.tray_y, g.tray_w, g.tray_h,
                 g.tray_x + g.tray_w / 2, g.tray_y + g.tray_h / 2);
}

static void cmd_layout(struct dbg_out *o) {
    int n = layout_count(), bx = 0, by = 0;
    layout_button_center(&bx, &by);
    dbg_out_printf(o, "{\"open\":%s,\"active\":%d,\"rows\":[", layout_open ? "true" : "false", layout_active());
    for (int i = 0; i < n; i++) {
        int x = 0, y = 0;
        layout_row_center(i, &x, &y);
        dbg_out_printf(o, "%s{\"cx\":%d,\"cy\":%d,\"top\":%d}", i ? "," : "", x, y, layout_row_top(i));
    }
    dbg_out_printf(o, "],\"settings\":{\"cx\":%d,\"cy\":%d}}\r\n", bx, by);
}

static void cmd_battery(struct dbg_out *o) {
    struct battery_geom g;
    battery_geometry(&g);
    dbg_out_printf(o, "{\"open\":%s,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"bar\":[%d,%d,%d,%d],"
                      "\"settings\":[%d,%d,%d,%d],\"icon\":\"%s\",\"ink\":%u}\r\n",
                   battery_open ? "true" : "false", g.x, g.y, g.w, g.h, g.bar_x, g.bar_y, g.bar_w, g.bar_h,
                   g.set_x, g.btn_y, g.set_w, g.btn_h, tray_battery_icon(), (unsigned)tray_battery_ink());
}

static void cmd_remote(struct dbg_out *o) {
    struct remote_geom g;
    remote_geometry(&g);
    char peer[20];
    remote_peer(peer, sizeof peer);
    int rows = remote_row_count();

    dbg_out_printf(o, "{\"open\":%s,\"sessions\":%d,",
                 remote_open ? "true" : "false", remote_session_count());
    dbg_out_printf(o, "\"peer\":\"%s\",\"rows\":[", peer);
    for (int i = 0; i < rows; i++) {
        char buf[160];
        remote_row_text(i, buf, sizeof buf);
        dbg_out_printf(o, "%s\"%s\"", i ? "," : "", buf);
    }
    // The live sessions' buttons, centres included, so a test
    // presses Disconnect by asking where it is.
    dbg_out_printf(o, "],\"live\":[");
    for (int i = 0; i < remote_live_count(); i++) {
        dbg_out_printf(o, "%s{", i ? "," : "");
        int n = 0;
        for (int b = 0; b < 2; b++) {
            int r[4];
            if (!remote_live_button(i, b, r)) continue;
            dbg_out_printf(o, "%s\"%s\":{\"cx\":%d,\"cy\":%d}", n++ ? "," : "",
                           b ? "disconnect" : "view", r[0] + r[2] / 2, r[1] + r[3] / 2);
        }
        dbg_out_printf(o, "}");
    }
    dbg_out_printf(o, "],\"accent\":%s", remote_desktop_live() ? "true" : "false");
    dbg_out_printf(o, ",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"list_y\":%d,", g.x, g.y, g.w, g.h, g.list_y);
    dbg_out_printf(o, "\"tray\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d}}\r\n",
                 g.tray_x, g.tray_y, g.tray_w, g.tray_h,
                 g.tray_x + g.tray_w / 2, g.tray_y + g.tray_h / 2);
}

static void cmd_drives(struct dbg_out *o) {
    struct drives_geom g;
    drives_geometry(&g);
    int n = drives_count();
    dbg_out_printf(o, "{\"open\":%s,\"itself\":%s,\"disks\":%d,\"rows\":[",
                   drives_open ? "true" : "false", drives_opened_itself() ? "true" : "false",
                   drives_disk_count());
    // Each row's text and its buttons' centres, so a test presses
    // Eject by asking where it is.
    for (int i = 0; i < n; i++) {
        dbg_out_printf(o, "%s{\"title\":\"%s\",\"sub\":\"%s\",\"point\":\"%s\",\"busy\":%s,"
                          "\"indent\":%s,\"image\":%s",
                       i ? "," : "", drives_row_title(i), drives_row_sub(i), drives_row_point(i),
                       drives_row_busy(i) ? "true" : "false", drives_row_indent(i) ? "true" : "false",
                       drives_row_image(i) ? "true" : "false");
        for (int b = 0; b < UUI_DRIVE_BTNS; b++) {
            int r[4];
            if (!drives_button(i, b, r)) continue;
            dbg_out_printf(o, ",\"%s\":{\"cx\":%d,\"cy\":%d}", b == UUI_DRIVE_OPEN ? "open" : "eject",
                           r[0] + r[2] / 2, r[1] + r[3] / 2);
        }
        dbg_out_printf(o, "}");
    }
    dbg_out_printf(o, "],\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,", g.x, g.y, g.w, g.h);
    dbg_out_printf(o, "\"all\":{\"cx\":%d,\"cy\":%d},\"gear\":{\"cx\":%d,\"cy\":%d},",
                   g.all_x + g.all_w / 2, g.btn_y + g.btn_h / 2, g.gear_x + g.gear_w / 2,
                   g.btn_y + g.btn_h / 2);
    dbg_out_printf(o, "\"tray\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d}}\r\n",
                   g.tray_x, g.tray_y, g.tray_w, g.tray_h,
                   g.tray_x + g.tray_w / 2, g.tray_y + g.tray_h / 2);
}

// The clock's card: the calendar's rect, its `<`/`>` centres and the grid,
// from the SAME calendar_geometry() the drawing and the hit-testing use.
// `today` beside the viewed month: the highlighted cell is a function of both,
// and a test carrying its own clock would assert the HOST's date. Where the
// clock is, is the compositor's half.
static void cmd_calendar(struct dbg_out *o) {
    struct calendar_geom g;
    calendar_geometry(&g);
    int ty, tm, td;
    calendar_today(&ty, &tm, &td);
    dbg_out_printf(o, "{\"open\":%s,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,",
                   calendar_open ? "true" : "false", g.x, g.y, g.w, g.h);
    dbg_out_printf(o, "\"header_h\":%d,\"cell_w\":%d,\"cell_h\":%d,\"grid_x\":%d,\"grid_y\":%d,",
                   g.header_h, g.cell_w, g.cell_h, g.grid_x, g.grid_y);
    dbg_out_printf(o, "\"prev\":{\"cx\":%d,\"cy\":%d},\"next\":{\"cx\":%d,\"cy\":%d},"
                      "\"title\":{\"cx\":%d,\"cy\":%d,\"text\":\"%s %d\"},",
                   g.prev_x + g.prev_w / 2, g.prev_y + g.prev_h / 2, g.next_x + g.next_w / 2,
                   g.next_y + g.next_h / 2, g.title_x + g.title_w / 2, g.title_y + g.title_h / 2,
                   calendar_month_name(g.view_month), g.view_year);
    dbg_out_printf(o, "\"view\":{\"year\":%d,\"month\":%d,\"days\":%d,\"first_col\":%d},",
                   g.view_year, g.view_month, g.days, g.first_col);
    dbg_out_printf(o, "\"today\":{\"year\":%d,\"month\":%d,\"day\":%d,\"col\":%d,\"row\":%d},",
                   ty, tm, td, g.today_col, g.today_row);
    dbg_out_printf(o, "\"week_numbers\":%s,\"week_x\":%d,\"week_w\":%d,",
                   g.week_numbers ? "true" : "false", g.week_x, g.week_w);
    dbg_out_printf(o, "\"card\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d},\"link\":{\"cx\":%d,\"cy\":%d},",
                   g.card_x, g.card_y, g.card_w, g.card_h, g.link_x + g.link_w / 2, g.link_y + g.link_h / 2);
    dbg_out_printf(o, "\"week_start\":\"%s\"}\r\n", calendar_week_day_name(g.week_first));
}

// The clock card's notifications: the column while the card is up, Do not
// disturb's body and chevron, Clear all, the durations menu, and the history
// newest first, each row where it is drawn. Unread, Do not disturb and the
// clock are the compositor's half.
static void cmd_notify(struct dbg_out *o) {
    static struct notify_panel_row_info r[64];   // static: off the dispatcher's frame
    struct notify_panel_info p;
    struct calendar_geom g;
    calendar_geometry(&g);
    int n = notify_panel_state(g.nf_x, g.nf_y, g.nf_w, g.nf_h, g.link_h, calendar_open, &p, r, 64);
    int open = calendar_open;
    dbg_out_printf(o, "{\"open\":%s,\"mark\":%d,\"dnd\":%s,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                      "\"switch\":[%d,%d,%d,%d],\"chevron\":[%d,%d,%d,%d],\"clear\":[%d,%d,%d,%d],"
                      "\"menu\":[%d,%d,%d,%d],\"rows\":[",
                   open ? "true" : "false", tray_mark(), p.dnd ? "true" : "false", open ? g.nf_x : 0, open ? g.nf_y : 0,
                   open ? g.nf_w : 0, open ? g.nf_h : 0, p.sw[0], p.sw[1], p.sw[2], p.sw[3], p.chev[0], p.chev[1],
                   p.chev[2], p.chev[3], p.clear[0], p.clear[1], p.clear[2], p.clear[3], p.menu[0], p.menu[1],
                   p.menu[2], p.menu[3]);
    for (int i = 0; i < n; i++) {
        dbg_out_printf(o, "%s{\"id\":%u,\"app\":\"", i ? "," : "", r[i].id);
        dbg_out_jstr(o, r[i].app);
        dbg_out_write(o, "\",\"title\":\"");
        dbg_out_jstr(o, r[i].title);
        dbg_out_printf(o, "\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"close\":[%d,%d,%d]}",
                       r[i].x, r[i].y, r[i].w, r[i].h, r[i].cx, r[i].cy, r[i].cs);
    }
    dbg_out_write(o, "]}\r\n");
}

int report_card(const char *name, char *out, int cap) {
    static const struct { const char *name; void (*fn)(struct dbg_out *); } R[] = {
        { "quick", cmd_quick }, { "volume", cmd_volume }, { "brightness", cmd_brightness },
        { "network", cmd_network }, { "layout", cmd_layout }, { "battery", cmd_battery },
        { "remote", cmd_remote }, { "drives", cmd_drives }, { "calendar", cmd_calendar },
        { "notify", cmd_notify },
    };
    struct dbg_out o = { out, 0, cap };
    out[0] = 0;
    for (unsigned i = 0; i < sizeof R / sizeof R[0]; i++)
        if (!strcmp(R[i].name, name)) {
            if (!strcmp(name, "drives")) drives_poll();   // the list as it is now
            R[i].fn(&o);
            return o.len;
        }
    return -1;
}
