// The `gui` reports on the TRAY'S ITEMS and their cards, toywm's half: the
// clock's card, volume, brightness, network, keyboard layout, battery and lid,
// the hot notices, remote sessions and USB drives. See wm_debug.c for the layout.
#include "wm_debug_internal.h"
#include "wm_tray.h"
#include "network_popup.h"
#include "battery_popup.h"
#include "wm_lid.h"
#include "wm_thermal.h"
#include "drives_popup.h"
#include "wm_cards.h"
#include "layout_popup.h"

// The clock's card, the compositor's half: whether it is up and where the
// clock is. The calendar is the desktop shell's to lay out (`diag start cards
// calendar`, with today and the viewed month), and DebugConsole.json() puts
// the two together.
void cmd_calendar(struct dbg_out *o, int json) {
    int open = wm_cards_open_as(WIN_CARD_CALENDAR);
    int cx = 0, cy = 0, cw = 0, ch = 0;
    int have_clock = tray_clock_rect(&cx, &cy, &cw, &ch);
    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"clock\":", open ? "true" : "false");
        if (have_clock)
            dbg_out_printf(o, "{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d}}\r\n",
                           cx, cy, cw, ch, cx + cw / 2, cy + ch / 2);
        else
            dbg_out_write(o, "null}\r\n");
        return;
    }
    dbg_out_printf(o, "calendar: %s\r\n", open ? "open" : "closed");
    if (have_clock)
        dbg_out_printf(o, "  clock x=%d y=%d w=%d h=%d centre=(%d,%d)\r\n", cx, cy, cw, ch, cx + cw / 2, cy + ch / 2);
}

// THE CARDS AND THE TRAY ARE THE DESKTOP SHELL'S (wm_cards.h, wm_tray.h):
// these answer what the compositor still knows -- whether the card is up,
// where its item is as the shell sent it (`tray`; `tray_hidden` when it drew
// none), the facts toywm reads itself. The card's own geometry and what the
// shell reads are `diag start cards NAME`, in screen coordinates, and
// DebugConsole.json() puts the two together, so a test asks one question.
static void tray_json(struct dbg_out *o, int key) {
    int x = 0, y = 0, w = 0, h = 0;
    int shown = tray_key_rect(key, &x, &y, &w, &h);
    dbg_out_printf(o, "\"tray_hidden\":%s,\"tray\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d}",
                   shown ? "false" : "true", x, y, w, h, x + w / 2, y + h / 2);
}

static int tray_shown(int key) {
    int x, y, w, h;
    return tray_key_rect(key, &x, &y, &w, &h);
}

static const char *jbool(int v) { return v ? "true" : "false"; }

// The level and the mute are the shell's (`diag start cards volume`).
void cmd_volume(struct dbg_out *o, int json) {
    int open = wm_cards_open_as(WIN_CARD_VOLUME);
    if (!json) {
        dbg_out_printf(o, "volume: %s  %s\r\n", open ? "open" : "closed",
                       tray_shown(WIN_CARD_VOLUME) ? "tray shown" : "tray hidden");
        return;
    }
    dbg_out_printf(o, "{\"open\":%s,", jbool(open));
    tray_json(o, WIN_CARD_VOLUME);
    dbg_out_write(o, "}\r\n");
}

// The level and whether it can be set are the shell's (`diag start cards brightness`).
void cmd_brightness(struct dbg_out *o, int json) {
    int open = wm_cards_open_as(WIN_CARD_BRIGHTNESS);
    if (!json) {
        dbg_out_printf(o, "brightness: %s  %s\r\n", open ? "open" : "closed",
                       tray_shown(WIN_CARD_BRIGHTNESS) ? "tray shown" : "tray hidden");
        return;
    }
    dbg_out_printf(o, "{\"open\":%s,", jbool(open));
    tray_json(o, WIN_CARD_BRIGHTNESS);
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
        dbg_out_printf(o, "{\"open\":%s,\"devices\":%d,", jbool(open), v.device_count);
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
        tray_json(o, WIN_CARD_NETWORK);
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
    // The icon and its ink are the shell's (`diag start cards battery`).
    dbg_out_printf(o, "{\"open\":%s,\"batteries\":%d,\"percent\":%d,"
                      "\"charging\":%s,\"discharging\":%s,\"plugged\":%s,\"seconds\":%lld,"
                      "\"warned\":%s,\"summary\":\"%s\",",
                   jbool(open), d.batteries, d.percent, jbool(d.charging),
                   jbool(d.discharging), jbool(d.plugged), d.seconds, jbool(d.warned), sum);
    dbg_out_printf(o, "\"lid\":{\"present\":%s,\"open\":%s,\"acted\":%d,\"last\":\"%s\"},", jbool(lid_present),
                   jbool(lid_open), lid_acted, lid_last);
    tray_json(o, WIN_CARD_BATTERY);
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

// The sessions, the records and the accent are the shell's (`diag start cards remote`).
void cmd_remote(struct dbg_out *o, int json) {
    int open = wm_cards_open_as(WIN_CARD_REMOTE);
    if (json) {
        dbg_out_printf(o, "{\"open\":%s,", jbool(open));
        tray_json(o, WIN_CARD_REMOTE);
        dbg_out_write(o, "}\r\n");
        return;
    }
    dbg_out_printf(o, "remote: %s  %s\r\n", open ? "open" : "closed",
                   tray_shown(WIN_CARD_REMOTE) ? "tray shown" : "tray hidden");
}

void cmd_drives(struct dbg_out *o, int json) {
    int open = wm_cards_open_as(WIN_CARD_DRIVES);
    if (json) {
        // The rows and their count are the card's (`diag start cards drives`):
        // this list is read on its own clock and may be a poll behind.
        // "mounted" is THIS list's: what a stick's notices are worded from.
        dbg_out_printf(o, "{\"open\":%s,\"self_opens\":%u,\"mounted\":%d,", jbool(open), drives_self_opens(),
                       drives_mounted_count());
        tray_json(o, WIN_CARD_DRIVES);
        dbg_out_write(o, "}\r\n");
        return;
    }
    dbg_out_printf(o, "drives: %s  %s  %d disk(s)\r\n", open ? "open" : "closed",
                   drives_tray_hidden() ? "tray hidden" : "tray shown", drives_disk_count());
}
