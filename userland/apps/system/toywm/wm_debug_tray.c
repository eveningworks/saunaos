// The `gui` reports on the TRAY'S ITEMS and their cards: the clock's
// calendar, volume, brightness, network, keyboard layout, battery and lid,
// the hot notices, remote sessions and USB drives. See wm_debug.c for the
// layout.
#include "wm_debug_internal.h"
#include "wm_tray.h"
#include "calendar_popup.h"
#include "volume_popup.h"
#include "brightness_popup.h"
#include "network_popup.h"
#include "remote_popup.h"
#include "battery_popup.h"
#include "wm_lid.h"
#include "wm_thermal.h"
#include "drives_popup.h"
#include "wm_cards.h"
#include "layout_popup.h"

// The tray clock's calendar popup: the panel's rect, its `<`/`>`
// centres, and the grid -- from the SAME calendar_geometry() the
// drawing and the hit-testing use, so a test clicking a reported centre
// clicks what was drawn there (the rule cmd_taskbar() in wm_debug_desktop.c was
// rewritten for).
//
// `today` is reported beside the viewed month because the highlighted
// cell is a function of both, and a test that carried its own clock
// would be asserting against the HOST's date rather than the guest's --
// which differ whenever the guest's RTC or `timezone` says so.
void cmd_calendar(struct dbg_out *o, int json) {
    struct calendar_geom g;
    calendar_geometry(&g);
    int ty, tm, td;
    calendar_today(&ty, &tm, &td);
    int cx = 0, cy = 0, cw = 0, ch = 0;
    int have_clock = tray_clock_rect(&cx, &cy, &cw, &ch);

    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,",
                     calendar_open ? "true" : "false", g.x, g.y, g.w, g.h);
        dbg_out_printf(o, "\"header_h\":%d,\"cell_w\":%d,\"cell_h\":%d,"
                     "\"grid_x\":%d,\"grid_y\":%d,",
                     g.header_h, g.cell_w, g.cell_h, g.grid_x, g.grid_y);
        dbg_out_printf(o, "\"prev\":{\"cx\":%d,\"cy\":%d},\"next\":{\"cx\":%d,\"cy\":%d},"
                     "\"title\":{\"cx\":%d,\"cy\":%d,\"text\":\"%s %d\"},",
                     g.prev_x + g.prev_w / 2, g.prev_y + g.prev_h / 2,
                     g.next_x + g.next_w / 2, g.next_y + g.next_h / 2,
                     g.title_x + g.title_w / 2, g.title_y + g.title_h / 2,
                     calendar_month_name(g.view_month), g.view_year);
        dbg_out_printf(o, "\"view\":{\"year\":%d,\"month\":%d,\"days\":%d,\"first_col\":%d},",
                     g.view_year, g.view_month, g.days, g.first_col);
        dbg_out_printf(o, "\"today\":{\"year\":%d,\"month\":%d,\"day\":%d,"
                     "\"col\":%d,\"row\":%d},",
                     ty, tm, td, g.today_col, g.today_row);
        dbg_out_printf(o, "\"week_numbers\":%s,\"week_x\":%d,\"week_w\":%d,",
                     g.week_numbers ? "true" : "false", g.week_x, g.week_w);
        dbg_out_printf(o, "\"card\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d},"
                     "\"link\":{\"cx\":%d,\"cy\":%d},",
                     g.card_x, g.card_y, g.card_w, g.card_h,
                     g.link_x + g.link_w / 2, g.link_y + g.link_h / 2);
        dbg_out_printf(o, "\"week_start\":\"%s\",\"clock\":",
                     calendar_week_day_name(g.week_first));
        if (have_clock)
            dbg_out_printf(o, "{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d}}\r\n",
                         cx, cy, cw, ch, cx + cw / 2, cy + ch / 2);
        else
            dbg_out_write(o, "null}\r\n");
        return;
    }

    dbg_out_printf(o, "calendar: %s  %s %d  x=%d y=%d w=%d h=%d\r\n",
                 calendar_open ? "open" : "closed",
                 calendar_month_name(g.view_month), g.view_year,
                 g.x, g.y, g.w, g.h);
    dbg_out_printf(o, "  grid  x=%d y=%d cell=%dx%d first_col=%d days=%d week_start=%s\r\n",
                 g.grid_x, g.grid_y, g.cell_w, g.cell_h, g.first_col, g.days,
                 calendar_week_day_name(g.week_first));
    dbg_out_printf(o, "  today %d-%d-%d  cell col=%d row=%d\r\n",
                 ty, tm, td, g.today_col, g.today_row);
    dbg_out_printf(o, "  card x=%d y=%d w=%d h=%d  week_numbers=%d  link=(%d,%d)\r\n",
                 g.card_x, g.card_y, g.card_w, g.card_h, g.week_numbers,
                 g.link_x + g.link_w / 2, g.link_y + g.link_h / 2);
    dbg_out_printf(o, "  prev=(%d,%d) next=(%d,%d) title=(%d,%d)\r\n",
                 g.prev_x + g.prev_w / 2, g.prev_y + g.prev_h / 2,
                 g.next_x + g.next_w / 2, g.next_y + g.next_h / 2,
                 g.title_x + g.title_w / 2, g.title_y + g.title_h / 2);
    if (have_clock)
        dbg_out_printf(o, "  clock x=%d y=%d w=%d h=%d centre=(%d,%d)\r\n",
                     cx, cy, cw, ch, cx + cw / 2, cy + ch / 2);
}

// THE CARDS ARE THE DESKTOP SHELL'S (wm_cards.h): these answer what the
// compositor still knows -- whether the card is up, where its icon is, the
// facts behind the icon. The card's own geometry is `diag cards NAME`,
// answered by the shell in screen coordinates, and DebugConsole.json()
// puts the two together, so a test asks one question.
static void tray_json(struct dbg_out *o, int tray_id) {
    int x = 0, y = 0, w = 0, h = 0;
    if (tray_id >= 0 && !tray_is_hidden(tray_id)) tray_item_rect(tray_id, &x, &y, &w, &h);
    dbg_out_printf(o, "\"tray\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d}", x, y, w, h,
                   x + w / 2, y + h / 2);
}

static const char *jbool(int v) { return v ? "true" : "false"; }

void cmd_volume(struct dbg_out *o, int json) {
    int open = wm_cards_open_as(WIN_CARD_VOLUME);
    if (!json) {
        dbg_out_printf(o, "volume: %s  level=%d\r\n", open ? "open" : "closed", volume_level());
        return;
    }
    dbg_out_printf(o, "{\"open\":%s,\"level\":%d,\"muted\":%s,", jbool(open), volume_level(),
                   jbool(volume_level() == 0));
    tray_json(o, volume_tray_id());
    dbg_out_write(o, "}\r\n");
}

void cmd_brightness(struct dbg_out *o, int json) {
    int open = wm_cards_open_as(WIN_CARD_BRIGHTNESS);
    const char *why = brightness_unavailable_text();
    if (!json) {
        dbg_out_printf(o, "brightness: %s  level=%d  %s  %s\r\n", open ? "open" : "closed", brightness_level(),
                       why[0] ? why : "available", brightness_tray_hidden() ? "tray hidden" : "tray shown");
        return;
    }
    dbg_out_printf(o, "{\"open\":%s,\"level\":%d,\"available\":%s,\"unavailable\":\"%s\",\"tray_hidden\":%s,",
                   jbool(open), brightness_level(), jbool(!why[0]), why, jbool(brightness_tray_hidden()));
    tray_json(o, brightness_tray_id());
    dbg_out_write(o, "}\r\n");
}

// The facts behind the icon -- the states a screenshot cannot tell apart
// (no device, an address, a self-assigned one, a link the driver cannot
// answer for) -- are the compositor's too, so a test can ask with the card shut.
void cmd_network(struct dbg_out *o, int json) {
    struct unetview v;
    network_view(&v);
    int open = wm_cards_open_as(WIN_CARD_NETWORK);
    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"tray_hidden\":%s,\"devices\":%d,", jbool(open),
                       jbool(network_tray_hidden()), v.device_count);
        dbg_out_printf(o, "\"have_device\":%s,\"connected\":%s,\"link_local\":%s,", jbool(v.have_device),
                       jbool(v.connected), jbool(v.link_local));
        dbg_out_printf(o, "\"link_known\":%s,\"link_up\":%s,\"link_bps\":%llu,", jbool(v.link_known),
                       jbool(v.link_up), v.link_bps);
        dbg_out_printf(o, "\"name\":\"%s\",\"driver\":\"%s\",\"location\":\"%s\",", v.name, v.driver, v.location);
        dbg_out_printf(o, "\"ip\":\"%s\",\"netmask\":\"%s\",\"gateway\":\"%s\",", v.ip, v.mask, v.gw);
        dbg_out_printf(o, "\"admin_down\":%s,", jbool(v.admin_down));
        // netd's side (net/unetctl.h): asking for a lease with no address.
        dbg_out_printf(o, "\"asking\":%s,\"connecting\":%s,\"asking_ms\":%llu,", jbool(v.asking),
                       jbool(v.connecting), v.asking_ms);
        dbg_out_printf(o, "\"cable_out\":%s,\"negotiating\":%s,", jbool(v.cable_out), jbool(v.negotiating));
        tray_json(o, network_tray_id());
        dbg_out_write(o, "}\r\n");
        return;
    }
    dbg_out_printf(o, "network: %s  %s  %d device(s)  %s\r\n", open ? "open" : "closed",
                   network_tray_hidden() ? "tray hidden" : "tray shown", v.device_count,
                   !v.have_device ? "no device" : v.connected ? "connected" :
                   v.link_local ? "self-assigned address" : "no address");
    if (v.have_device)
        dbg_out_printf(o, "  %s (%s) at %s  inet %s  mask %s  gw %s\r\n", v.name, v.driver,
                       v.location[0] ? v.location : "?", v.ip, v.mask, v.gw);
}

// `gui layout [--json]`: the keyboard-layout item -- the list, which is
// active, and the Super+Space switcher (or the sign-in screen's list) when
// it is up, with where to click. The card a click opens is the shell's.
void cmd_layout(struct dbg_out *o, int json) {
    int n = layout_count(), tx = 0, ty = 0, bx = 0, by = 0;
    layout_tray_center(&tx, &ty);
    layout_button_center(&bx, &by);
    int card = wm_cards_open_as(WIN_CARD_LAYOUT);
    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"switching\":%s,\"tray_hidden\":%s,\"active\":%d,\"pick\":%d,\"codes\":[",
                       jbool(layout_open || card), jbool(layout_switching()), jbool(layout_tray_hidden()),
                       layout_active(), layout_pick());
        for (int i = 0; i < n; i++) dbg_out_printf(o, "%s\"%s\"", i ? "," : "", layout_code(i));
        dbg_out_printf(o, "],\"tray\":{\"cx\":%d,\"cy\":%d}", tx, ty);
        if (!card) {   // the switcher's or the sign-in list's rows
            dbg_out_write(o, ",\"rows\":[");
            for (int i = 0; i < n; i++) {
                int x = 0, y = 0;
                layout_row_center(i, &x, &y);
                dbg_out_printf(o, "%s{\"cx\":%d,\"cy\":%d,\"top\":%d}", i ? "," : "", x, y, layout_row_top(i));
            }
            dbg_out_printf(o, "],\"settings\":{\"cx\":%d,\"cy\":%d}", bx, by);
        }
        dbg_out_write(o, "}\r\n");
        return;
    }
    dbg_out_printf(o, "layout: %s%s  %s  active %s\r\n", layout_open || card ? "open" : "closed",
                   layout_switching() ? " (switching)" : "",
                   layout_tray_hidden() ? "tray hidden" : "tray shown", layout_code(layout_active()));
    for (int i = 0; i < n; i++)
        dbg_out_printf(o, "  %s%s%s\r\n", layout_code(i), i == layout_active() ? "  active" : "",
                       i == layout_pick() ? "  picked" : "");
}

// The battery item and the lid (battery_popup.h, wm_lid.h); the card is the shell's.
void cmd_battery(struct dbg_out *o, int json) {
    struct battery_debug d;
    battery_debug(&d);
    char sum[64];
    battery_summary(sum, sizeof sum);
    int lid_present, lid_open, lid_acted;
    const char *lid_last;
    wm_lid_state(&lid_present, &lid_open, &lid_acted, &lid_last);
    int open = wm_cards_open_as(WIN_CARD_BATTERY);
    if (!json) {
        dbg_out_printf(o, "battery: %s  %s  %s\r\n", open ? "open" : "closed",
                       battery_tray_hidden() ? "hidden" : "shown", sum[0] ? sum : "no battery");
        if (lid_present)
            dbg_out_printf(o, "lid: %s, %d close(s) acted on, last %s\r\n", lid_open ? "open" : "closed",
                           lid_acted, lid_last[0] ? lid_last : "none");
        return;
    }
    dbg_out_printf(o, "{\"open\":%s,\"tray_hidden\":%s,\"batteries\":%d,\"percent\":%d,"
                      "\"charging\":%s,\"discharging\":%s,\"plugged\":%s,\"seconds\":%lld,"
                      "\"warned\":%s,\"ink\":%u,\"icon\":\"%s\",\"summary\":\"%s\",",
                   jbool(open), jbool(battery_tray_hidden()), d.batteries, d.percent, jbool(d.charging),
                   jbool(d.discharging), jbool(d.plugged), d.seconds, jbool(d.warned), d.ink, battery_icon(), sum);
    dbg_out_printf(o, "\"lid\":{\"present\":%s,\"open\":%s,\"acted\":%d,\"last\":\"%s\"},", jbool(lid_present),
                   jbool(lid_open), lid_acted, lid_last);
    tray_json(o, battery_tray_id());
    dbg_out_write(o, "}\r\n");
}

// The hot notices (wm_thermal.h): the zone nearest its critical trip.
void cmd_thermal(struct dbg_out *o, int json) {
    struct wm_thermal_debug d;
    wm_thermal_debug(&d);
    if (!json) {
        if (!d.zones) dbg_out_printf(o, "thermal: no zone\r\n");
        else dbg_out_printf(o, "thermal: %lld mC, passive %lld, critical %lld%s%s%s\r\n", d.temp_mc, d.passive_mc,
                            d.critical_mc, d.slowing ? "  slowing" : "", d.hot_notice ? "  running-hot up" : "",
                            d.too_hot_notice ? "  too-hot up" : "");
        return;
    }
    dbg_out_printf(o, "{\"zones\":%d,\"temp_mc\":%lld,\"passive_mc\":%lld,\"critical_mc\":%lld,"
                      "\"slowing\":%s,\"near_critical\":%s,\"hot_notice\":%s,\"too_hot_notice\":%s,"
                      "\"enabled\":%s}\r\n",
                   d.zones, d.temp_mc, d.passive_mc, d.critical_mc, d.slowing ? "true" : "false",
                   d.near_critical ? "true" : "false", d.hot_notice ? "true" : "false",
                   d.too_hot_notice ? "true" : "false", d.enabled ? "true" : "false");
}

void cmd_remote(struct dbg_out *o, int json) {
    char peer[20];
    remote_peer(peer, sizeof peer);
    int rows = remote_row_count(), open = wm_cards_open_as(WIN_CARD_REMOTE);
    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"tray_hidden\":%s,\"sessions\":%d,\"peer\":\"%s\",\"rows\":[",
                       jbool(open), jbool(remote_tray_hidden()), remote_session_count(), peer);
        for (int i = 0; i < rows; i++) {
            char buf[160];
            remote_row_text(i, buf, sizeof buf);
            dbg_out_printf(o, "%s\"", i ? "," : "");
            dbg_out_jstr(o, buf);
            dbg_out_write(o, "\"");
        }
        dbg_out_printf(o, "],\"accent\":%s,", jbool(remote_desktop_live()));
        tray_json(o, remote_tray_id());
        dbg_out_write(o, "}\r\n");
        return;
    }
    dbg_out_printf(o, "remote: %s  %s  %d session(s) from %s\r\n", open ? "open" : "closed",
                   remote_tray_hidden() ? "tray hidden" : "tray shown", remote_session_count(), peer);
    for (int i = 0; i < rows; i++) {
        char buf[160];
        remote_row_text(i, buf, sizeof buf);
        dbg_out_printf(o, "  %s\r\n", buf);
    }
}

void cmd_drives(struct dbg_out *o, int json) {
    int open = wm_cards_open_as(WIN_CARD_DRIVES);
    if (json) {
        // The rows and their count are the card's (`diag start cards drives`):
        // this list is read on its own clock and may be a poll behind.
        dbg_out_printf(o, "{\"open\":%s,\"self_opens\":%u,\"tray_hidden\":%s,", jbool(open),
                       drives_self_opens(), jbool(drives_tray_hidden()));
        tray_json(o, drives_tray_id());
        dbg_out_write(o, "}\r\n");
        return;
    }
    dbg_out_printf(o, "drives: %s  %s  %d disk(s)\r\n", open ? "open" : "closed",
                   drives_tray_hidden() ? "tray hidden" : "tray shown", drives_disk_count());
}
