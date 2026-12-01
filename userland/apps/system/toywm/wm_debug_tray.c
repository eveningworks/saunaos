// The `gui` reports on the TRAY'S ITEMS and their flyouts: the clock's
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
#include "ui/uui_drive.h"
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

// The tray's volume flyout: the panel, its controls' centres and the
// device rows -- from the SAME volume_geometry() the drawing and the
// hit-testing use, so a test clicking a reported centre clicks what was
// drawn there.
//
// The device LABELS are reported because they are what a person reads
// and what the kernel's `audio_device` choice list computed; a test
// asserting on them is asserting the whole path from the registered
// driver to the row.
void cmd_volume(struct dbg_out *o, int json) {
    struct volume_geom g;
    volume_geometry(&g);

    if (json) {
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
        return;
    }

    dbg_out_printf(o, "volume: %s  level=%d%s  x=%d y=%d w=%d h=%d\r\n",
                 volume_open ? "open" : "closed", g.level,
                 g.muted ? " muted" : "", g.x, g.y, g.w, g.h);
    dbg_out_printf(o, "  tray x=%d y=%d w=%d h=%d centre=(%d,%d)\r\n",
                 g.tray_x, g.tray_y, g.tray_w, g.tray_h,
                 g.tray_x + g.tray_w / 2, g.tray_y + g.tray_h / 2);
    dbg_out_printf(o, "  mute=(%d,%d) slider x=%d y=%d w=%d\r\n",
                 g.mute_x + g.mute_w / 2, g.mute_y + g.mute_h / 2,
                 g.slider_x, g.slider_y, g.slider_w);
    for (int i = 0; i < g.apps; i++) {
        char app[24];
        int gain = 0;
        if (!volume_app_row(i, app, sizeof app, &gain)) break;
        dbg_out_printf(o, "  app %-12s %3d%%  track x=%d w=%d cy=%d\r\n",
                     app, gain, g.app_slider_x, g.app_slider_w,
                     g.app_y + i * g.app_row_h + g.app_row_h / 2);
    }
    for (int i = 0; i < g.rows; i++) {
        char value[32], label[48];
        if (!volume_row(i, value, sizeof value, label, sizeof label)) break;
        dbg_out_printf(o, "  %s %-12s \"%s\" centre=(%d,%d)\r\n",
                     i == g.selected_row ? "*" : " ", value, label,
                     g.x + g.w / 2, g.list_y + i * g.row_h + g.row_h / 2);
    }
}

// The brightness flyout: the same shape as cmd_volume(), plus whether
// the setting is available and the sentence shown when it is not --
// which is the whole panel on a machine with no backlight (QEMU).
void cmd_brightness(struct dbg_out *o, int json) {
    struct brightness_geom g;
    brightness_geometry(&g);
    const char *why = brightness_unavailable_text();

    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"level\":%d,\"available\":%s,\"unavailable\":\"%s\",",
                     brightness_open ? "true" : "false", g.level,
                     g.available ? "true" : "false", why);
        dbg_out_printf(o, "\"tray_hidden\":%s,",
                     brightness_tray_hidden() ? "true" : "false");
        dbg_out_printf(o, "\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,", g.x, g.y, g.w, g.h);
        dbg_out_printf(o, "\"tray\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d},",
                     g.tray_x, g.tray_y, g.tray_w, g.tray_h,
                     g.tray_x + g.tray_w / 2, g.tray_y + g.tray_h / 2);
        dbg_out_printf(o, "\"slider\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cy\":%d}}\r\n",
                     g.slider_x, g.slider_y, g.slider_w, g.slider_h,
                     g.slider_y + g.slider_h / 2);
        return;
    }
    dbg_out_printf(o, "brightness: %s  level=%d  %s  %s  x=%d y=%d w=%d h=%d\r\n",
                 brightness_open ? "open" : "closed", g.level,
                 g.available ? "available" : why,
                 brightness_tray_hidden() ? "tray hidden" : "tray shown",
                 g.x, g.y, g.w, g.h);
    dbg_out_printf(o, "  tray x=%d y=%d w=%d h=%d centre=(%d,%d)  slider x=%d y=%d w=%d\r\n",
                 g.tray_x, g.tray_y, g.tray_w, g.tray_h,
                 g.tray_x + g.tray_w / 2, g.tray_y + g.tray_h / 2,
                 g.slider_x, g.slider_y, g.slider_w);
}

// The tray's network item and its panel. Reported because a GUI tool
// reaches an overlay only through this channel -- and because the
// interesting states here (no device, an address, a self-assigned one,
// a link the driver cannot answer for) are ones a screenshot cannot
// tell apart.
void cmd_network(struct dbg_out *o, int json) {
    struct network_geom g;
    struct network_view v;
    network_geometry(&g);
    network_view(&v);

    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"tray_hidden\":%s,\"devices\":%d,",
                     network_open ? "true" : "false",
                     network_tray_hidden() ? "true" : "false", v.device_count);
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
        return;
    }
    dbg_out_printf(o, "network: %s  %s  %d device(s)  %s\r\n",
                 network_open ? "open" : "closed",
                 network_tray_hidden() ? "tray hidden" : "tray shown",
                 v.device_count,
                 !v.have_device ? "no device" :
                 v.connected ? "connected" :
                 v.link_local ? "self-assigned address" : "no address");
    if (v.have_device)
        dbg_out_printf(o, "  %s (%s) at %s  inet %s  mask %s  gw %s\r\n",
                     v.name, v.driver, v.location[0] ? v.location : "?",
                     v.ip, v.mask, v.gw);
    dbg_out_printf(o, "  panel x=%d y=%d w=%d h=%d  tray x=%d y=%d w=%d h=%d\r\n",
                 g.x, g.y, g.w, g.h, g.tray_x, g.tray_y, g.tray_w, g.tray_h);
}

// `gui layout [--json]`: the keyboard-layout item -- the list, which is
// active, the switcher's pick, and where to click.
void cmd_layout(struct dbg_out *o, int json) {
    int n = layout_count(), tx = 0, ty = 0, bx = 0, by = 0;
    layout_tray_center(&tx, &ty);
    layout_button_center(&bx, &by);
    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"switching\":%s,\"tray_hidden\":%s,\"active\":%d,\"pick\":%d,\"codes\":[",
                     layout_open ? "true" : "false", layout_switching() ? "true" : "false",
                     layout_tray_hidden() ? "true" : "false", layout_active(), layout_pick());
        for (int i = 0; i < n; i++) dbg_out_printf(o, "%s\"%s\"", i ? "," : "", layout_code(i));
        dbg_out_printf(o, "],\"rows\":[");
        for (int i = 0; i < n; i++) {
            int x = 0, y = 0;
            layout_row_center(i, &x, &y);
            dbg_out_printf(o, "%s{\"cx\":%d,\"cy\":%d,\"top\":%d}", i ? "," : "", x, y, layout_row_top(i));
        }
        dbg_out_printf(o, "],\"tray\":{\"cx\":%d,\"cy\":%d},\"settings\":{\"cx\":%d,\"cy\":%d}}\r\n",
                     tx, ty, bx, by);
        return;
    }
    dbg_out_printf(o, "layout: %s%s  %s  active %s\r\n", layout_open ? "open" : "closed",
                 layout_switching() ? " (switching)" : "",
                 layout_tray_hidden() ? "tray hidden" : "tray shown", layout_code(layout_active()));
    for (int i = 0; i < n; i++)
        dbg_out_printf(o, "  %s%s%s\r\n", layout_code(i), i == layout_active() ? "  active" : "",
                     i == layout_pick() ? "  picked" : "");
}

// The battery item and its card, and the lid (battery_popup.h, wm_lid.h).
void cmd_battery(struct dbg_out *o, int json) {
    struct battery_debug d;
    battery_debug(&d);
    struct battery_geom g;
    battery_geometry(&g);
    char sum[64];
    battery_summary(sum, sizeof sum);
    int lid_present, lid_open, lid_acted;
    const char *lid_last;
    wm_lid_state(&lid_present, &lid_open, &lid_acted, &lid_last);
    if (!json) {
        dbg_out_printf(o, "battery: %s  %s  %s\r\n", battery_open ? "open" : "closed",
                       battery_tray_hidden() ? "hidden" : "shown", sum[0] ? sum : "no battery");
        if (lid_present)
            dbg_out_printf(o, "lid: %s, %d close(s) acted on, last %s\r\n", lid_open ? "open" : "closed",
                           lid_acted, lid_last[0] ? lid_last : "none");
        return;
    }
    dbg_out_printf(o, "{\"open\":%s,\"tray_hidden\":%s,\"batteries\":%d,\"percent\":%d,"
                      "\"charging\":%s,\"discharging\":%s,\"plugged\":%s,\"seconds\":%lld,"
                      "\"warned\":%s,\"ink\":%u,\"icon\":\"%s\",\"summary\":\"%s\",",
                   battery_open ? "true" : "false", battery_tray_hidden() ? "true" : "false", d.batteries,
                   d.percent, d.charging ? "true" : "false", d.discharging ? "true" : "false",
                   d.plugged ? "true" : "false", d.seconds, d.warned ? "true" : "false", d.ink,
                   battery_icon(), sum);
    dbg_out_printf(o, "\"lid\":{\"present\":%s,\"open\":%s,\"acted\":%d,\"last\":\"%s\"},",
                   lid_present ? "true" : "false", lid_open ? "true" : "false", lid_acted, lid_last);
    dbg_out_printf(o, "\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"bar\":[%d,%d,%d,%d],"
                      "\"settings\":[%d,%d,%d,%d],",
                   g.x, g.y, g.w, g.h, g.bar_x, g.bar_y, g.bar_w, g.bar_h, g.set_x, g.btn_y, g.set_w, g.btn_h);
    dbg_out_printf(o, "\"tray\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d}}\r\n",
                   g.tray_x, g.tray_y, g.tray_w, g.tray_h, g.tray_x + g.tray_w / 2, g.tray_y + g.tray_h / 2);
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
    struct remote_geom g;
    remote_geometry(&g);
    char peer[20];
    remote_peer(peer, sizeof peer);
    int rows = remote_row_count();

    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"tray_hidden\":%s,\"sessions\":%d,",
                     remote_open ? "true" : "false",
                     remote_tray_hidden() ? "true" : "false",
                     remote_session_count());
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
        return;
    }
    dbg_out_printf(o, "remote: %s  %s  %d session(s) from %s\r\n",
                 remote_open ? "open" : "closed",
                 remote_tray_hidden() ? "tray hidden" : "tray shown",
                 remote_session_count(), peer);
    for (int i = 0; i < rows; i++) {
        char buf[160];
        remote_row_text(i, buf, sizeof buf);
        dbg_out_printf(o, "  %s\r\n", buf);
    }
}

void cmd_drives(struct dbg_out *o, int json) {
    struct drives_geom g;
    drives_geometry(&g);
    int n = drives_count();
    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"itself\":%s,\"self_opens\":%u,\"tray_hidden\":%s,"
                          "\"disks\":%d,\"rows\":[",
                       drives_open ? "true" : "false", drives_opened_itself() ? "true" : "false",
                       drives_self_opens(), drives_tray_hidden() ? "true" : "false", drives_disk_count());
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
        return;
    }
    dbg_out_printf(o, "drives: %s%s  %s  %d volume(s)\r\n", drives_open ? "open" : "closed",
                   drives_opened_itself() ? " (by itself)" : "",
                   drives_tray_hidden() ? "tray hidden" : "tray shown", n);
    for (int i = 0; i < n; i++)
        dbg_out_printf(o, "%s%s  %s%s%s\r\n", drives_row_indent(i) ? "    " : "  ",
                       drives_row_title(i), drives_row_sub(i),
                       drives_row_point(i)[0] ? "  at " : "", drives_row_point(i));
}
