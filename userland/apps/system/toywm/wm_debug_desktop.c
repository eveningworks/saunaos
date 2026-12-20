// The `gui` reports on the DESKTOP'S OWN SURFACES: the Start menu, the
// right-click menu, the taskbar and its peek, the switcher, the dialogs,
// the login and Leave pages, the notifications, Quick Settings, the
// on-screen keyboard and the desktop's icons. See wm_debug.c for the
// layout.
#include "wm_debug_internal.h"
#include "desktop.h"   // desktop_icon_geometry -- `gui icons`
#include "wm_taskbar.h"
#include "media/icon_cache.h"
#include "wm_apps_worker.h"   // wm_icons_warmed()
#include "wm_tray.h"
#include "osk.h"
#include "start_menu.h"
#include "start_store.h"
#include "wm_tooltip.h"
#include "wm_peek.h"
#include "wm_switcher.h"
#include "wm_snap.h"
#include "wm_dnd.h"
#include "wm_snaplayout.h"
#include "wm_notify.h"
#include "wm_quick.h"
#include "context_menu.h"
#include "confirm_dialog.h"
#include "wm_login.h"
#include "leave_page.h"
#include "base/uappreg.h"
#include "wm_showdesk.h"

static const char *menu_kind_name(int kind) {
    switch (kind) {
    case START_ROW_CATEGORY: return "category";
    case START_ROW_ACTION:   return "action";
    case START_ROW_APP:      return "app";
    case START_ROW_DESC:     return "desc";
    case START_ROW_SETTINGS: return "settings";
    case START_ROW_HEADER:   return "header";
    case START_ROW_SETTING:  return "setting";
    case START_ROW_SUM:      return "sum";
    case START_ROW_MORE:     return "more";
    default:                 return "search";
    }
}

// Start menu rows, as the kernel computes them -- the numbers
// tools/lib/gui_flow.py used to hardcode.
// The Start menu's rows, as the WM itself computes them. Reports what
// the menu currently DRAWS -- the sidebar's folders and actions, the
// open folder's apps (or the search results), and the search field --
// plus an `apps` list of every entry with the folder it lives in, so a
// test can find which folder to click without knowing the layout.
void cmd_menu(struct dbg_out *o, int json) {
    int mx, my, mw, mh, item_h;
    start_menu_geometry(&mx, &my, &mw, &mh, &item_h);
    int total = start_menu_row_count();

    if (json) {
        int first = 0, listed = 0;
        start_menu_scroll_state(&first, &listed);
        dbg_out_printf(o, "{\"open\":%s,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                          "\"item_h\":%d,\"category\":\"%s\",\"query\":\"%s\","
                          "\"scroll\":%d,\"listed\":%d,\"description\":\"%s\",\"rows\":[",
                     start_menu_open ? "true" : "false", mx, my, mw, mh, item_h,
                     start_menu_category(), start_menu_query(),
                     first, listed, start_menu_description());
        int sbx, sby, sbw, sbh, sbty, sbth, sbwide;
        if (start_menu_scrollbar(&sbx, &sby, &sbw, &sbh, &sbty, &sbth, &sbwide))
            // cx/cy like every row: a tool walking the rows moves to each.
            dbg_out_printf(o, "{\"label\":\"\",\"kind\":\"scrollbar\",\"x\":%d,\"y\":%d,\"w\":%d,"
                              "\"h\":%d,\"cx\":%d,\"cy\":%d,\"thumb_y\":%d,\"thumb_h\":%d,"
                              "\"wide\":%s,\"grow\":%d}%s",
                           sbx, sby, sbw, sbh, sbx + sbw / 2, sby + sbh / 2, sbty, sbth,
                           sbwide ? "true" : "false",
                           start_menu_scrollbar_grow(),
                           total ? "," : "");
        for (int i = 0; i < total; i++) {
            const char *label; int kind, x, y, w, h, sel;
            if (!start_menu_row_info(i, &label, &kind, &x, &y, &w, &h, &sel)) break;
            dbg_out_printf(o, "%s{\"label\":\"%s\",\"kind\":\"%s\",\"x\":%d,\"y\":%d,"
                              "\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d,\"selected\":%s",
                         i ? "," : "", label, menu_kind_name(kind), x, y, w, h,
                         x + w / 2, y + h / 2, sel ? "true" : "false");
            // The icon box comes from the menu itself -- a test that
            // re-derived it from the row went on sampling the old
            // offsets when they moved, and reported a wrong icon.
            int ix, iy, isz;
            if (start_menu_row_icon(i, &ix, &iy, &isz))
                dbg_out_printf(o, ",\"icon\":{\"x\":%d,\"y\":%d,\"sz\":%d}", ix, iy, isz);
            dbg_out_write(o, "}");
        }
        dbg_out_write(o, "],\"apps\":[");
        int apps = gui_app_visible_count(GUI_SHOW_STARTMENU);
        for (int i = 0; i < apps; i++) {
            const struct gui_app *a = gui_app_visible_at(GUI_SHOW_STARTMENU, i);
            dbg_out_printf(o, "%s{\"label\":\"%s\",\"cat\":\"%s\",\"id\":\"%s\","
                              "\"pinned\":%s,\"runs\":%u}",
                         i ? "," : "", a->name, gui_app_cat_label_for(a->category),
                         a->app_id ? a->app_id : "",
                         start_store_is_pinned(a->app_id) ? "true" : "false",
                         start_store_launch_count(a->app_id));
        }
        dbg_out_write(o, "],\"recent_shown\":[");
        const char *rs;
        for (int i = 0; (rs = start_menu_recent_shown(i)); i++)
            dbg_out_printf(o, "%s\"%s\"", i ? "," : "", rs);
        dbg_out_write(o, "]}\r\n");
        return;
    }

    dbg_out_printf(o, "start menu: %s, x=%d y=%d w=%d h=%d item_h=%d rows=%d\r\n",
                 start_menu_open ? "open" : "closed", mx, my, mw, mh, item_h, total);
    {
        int first = 0, listed = 0;
        start_menu_scroll_state(&first, &listed);
        dbg_out_printf(o, "  folder: %s   query: \"%s\"   rows %d..%d of %d\r\n",
                     start_menu_category(), start_menu_query(),
                     first, first + (listed ? 1 : 0), listed);
        dbg_out_printf(o, "  says: %s\r\n", start_menu_description());
    }
    for (int i = 0; i < total; i++) {
        const char *label; int kind, x, y, w, h, sel;
        if (!start_menu_row_info(i, &label, &kind, &x, &y, &w, &h, &sel)) break;
        // centre=(x,y), the same shape `gui taskbar` prints -- the rows
        // are two columns now, so a centre that is only a Y is not a
        // point you can click.
        dbg_out_printf(o, "  row %2d centre=(%d,%d) %s %-8s %s\r\n",
                     i, x + w / 2, y + h / 2, sel ? "*" : " ",
                     menu_kind_name(kind), label);
    }
}

// The open right-click menu's rows, in the same shape cmd_menu(o, ) reports
// the Start menu's. Without this a test cannot reach a context-menu row
// at all except by re-deriving its position, which this project's own
// rules forbid -- and the one thing that most needed testing there was
// the Close row, which used to skip a client's close handshake.
void cmd_ctxmenu(struct dbg_out *o, int json) {
    int x = 0, y = 0, w = 0, ih = 0;
    int rows = context_menu_geometry(&x, &y, &w, &ih);

    if (json) {
        // Row tops come from the menu itself: a separator is half a row,
        // so `y + i * item_h` stopped being true when they arrived.
        dbg_out_printf(o, "{\"open\":%s,\"x\":%d,\"y\":%d,\"w\":%d,\"item_h\":%d,\"rows\":[",
                     rows ? "true" : "false", x, y, w, ih);
        for (int i = 0; i < rows; i++) {
            int rx = x, ry = context_menu_row_top(i), rw = w, rh = ih;
            // A menu taller than the screen scrolls: a row out of view
            // has no rect, and says so rather than lending a stale one.
            int shown = context_menu_row_rect(0, i, &rx, &ry, &rw, &rh);
            // The label escaped: a jump list's row is a file's name.
            dbg_out_write(o, i ? ",{\"label\":\"" : "{\"label\":\"");
            dbg_out_jstr(o, context_menu_row_label(i));
            dbg_out_printf(o, "\",\"x\":%d,\"y\":%d,\"w\":%d,\"cx\":%d,\"cy\":%d,\"disabled\":%s,\"checked\":%s,\"header\":%s,\"shown\":%s",
                         rx, ry, rw, rx + rw / 2,
                         ry + rh / 2, context_menu_row_disabled(0, i) ? "true" : "false",
                         context_menu_row_checked(0, i) ? "true" : "false",
                         context_menu_row_header(0, i) ? "true" : "false", shown ? "true" : "false");
            // Its row button (a jump list's pin), where a click on it lands.
            int bx, by, bw, bh;
            if (context_menu_row_button(0, i, &bx, &by, &bw, &bh)) {
                dbg_out_printf(o, ",\"button\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d}",
                               bx, by, bw, bh, bx + bw / 2, by + bh / 2);
            }
            dbg_out_write(o, "}");
        }
        dbg_out_write(o, "]");
        // The open SUBMENU, if any, in the same shape.
        int sx = 0, sy = 0, sw = 0, sih = 0;
        int srows = context_menu_sub_geometry(&sx, &sy, &sw, &sih);
        if (srows) {
            dbg_out_printf(o, ",\"sub\":{\"x\":%d,\"y\":%d,\"w\":%d,\"item_h\":%d,\"rows\":[",
                           sx, sy, sw, sih);
            for (int i = 0; i < srows; i++) {
                int ry = context_menu_sub_row_top(i), qx, qy, qw, qh;
                int shown = context_menu_row_rect(1, i, &qx, &qy, &qw, &qh);
                dbg_out_write(o, i ? ",{\"label\":\"" : "{\"label\":\"");
                dbg_out_jstr(o, context_menu_sub_row_label(i));
                dbg_out_printf(o, "\",\"y\":%d,\"cy\":%d,\"disabled\":%s,\"checked\":%s,\"header\":%s,\"shown\":%s}",
                               ry, ry + (shown ? qh : sih) / 2,
                               context_menu_row_disabled(1, i) ? "true" : "false",
                               context_menu_row_checked(1, i) ? "true" : "false",
                               context_menu_row_header(1, i) ? "true" : "false", shown ? "true" : "false");
            }
            dbg_out_write(o, "]}");
        }
        // The level below that (Open > Category > the apps), same shape.
        int tx = 0, ty = 0, tw = 0;
        int trows = context_menu_level_rows(2, &tx, &ty, &tw);
        if (trows) {
            dbg_out_printf(o, ",\"sub2\":{\"x\":%d,\"y\":%d,\"w\":%d,\"rows\":[", tx, ty, tw);
            for (int i = 0; i < trows; i++) {
                int rx = 0, ry = 0, rw = 0, rh = 0;
                int shown = context_menu_row_rect(2, i, &rx, &ry, &rw, &rh);
                dbg_out_printf(o, "%s{\"label\":\"%s\",\"y\":%d,\"cy\":%d,\"shown\":%s}",
                               i ? "," : "", context_menu_level_label(2, i), ry, ry + rh / 2,
                               shown ? "true" : "false");
            }
            dbg_out_write(o, "]}");
        }
        dbg_out_write(o, "}\r\n");
        return;
    }

    if (!rows) { dbg_out_write(o, "context menu: closed\r\n"); return; }
    dbg_out_printf(o, "context menu: open, x=%d y=%d w=%d item_h=%d rows=%d\r\n",
                 x, y, w, ih, rows);
    for (int i = 0; i < rows; i++) {
        dbg_out_write(o, "  row "); col_int(o, i, 3);
        int rx, ry, rw, rh;
        if (context_menu_row_rect(0, i, &rx, &ry, &rw, &rh)) {
            dbg_out_write(o, "centre="); col_int(o, ry + rh / 2, 6);
        } else {
            dbg_out_write(o, "(scrolled out) ");   // no rect to click
        }
        dbg_out_write(o, context_menu_row_label(i));
        dbg_out_write(o, "\r\n");
    }
}

// The Leave page: its phase, the focused action, every control by name,
// and the apps it asked to close. `gui leave dry on|off` makes its final
// action a log line, so a test can go all the way without powering off.
static void cmd_leave(struct dbg_out *o, int json) {
    const char *name; int x, y, w, h;
    if (json) {
        dbg_out_printf(o, "{\"phase\":\"%s\",\"focus\":%d,\"controls\":[",
                       leave_page_phase(), leave_page_focus());
        int first = 1;
        for (int i = 0; i < 16; i++) {
            if (!leave_page_control(i, &name, &x, &y, &w, &h)) continue;
            dbg_out_printf(o, "%s{\"name\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                           "\"cx\":%d,\"cy\":%d}", first ? "" : ",", name, x, y, w, h,
                           x + w / 2, y + h / 2);
            first = 0;
        }
        dbg_out_write(o, "],\"apps\":[");
        const char *t; int gone;
        for (int i = 0; leave_page_app(i, &t, &gone); i++)
            dbg_out_printf(o, "%s{\"title\":\"%s\",\"gone\":%s}", i ? "," : "", t,
                           gone ? "true" : "false");
        dbg_out_write(o, "]}\r\n");
        return;
    }
    dbg_out_printf(o, "leave: %s, focus %d\r\n", leave_page_phase(), leave_page_focus());
    for (int i = 0; i < 16; i++)
        if (leave_page_control(i, &name, &x, &y, &w, &h))
            dbg_out_printf(o, "  %s centre=%d,%d\r\n", name, x + w / 2, y + h / 2);
    const char *t; int gone;
    for (int i = 0; leave_page_app(i, &t, &gone); i++)
        dbg_out_printf(o, "  app \"%s\" %s\r\n", t, gone ? "closed" : "open");
}

int run_leave(struct dbg_out *o, char *p) {
    char *arg = next_tok(&p);
    // `gui leave show restart|shutdown|exit|signout`: open the page
    // with that one focused, as Start's power rows do.
    if (arg && k_strcmp(arg, "show") == 0) {
        char *v = next_tok(&p);
        static const char *const A[LEAVE_ACTIONS] = { "restart", "shutdown", "exit", "signout" };
        int a = -1;
        for (int i = 0; v && i < LEAVE_ACTIONS; i++) if (k_strcmp(v, A[i]) == 0) a = i;
        if (a < 0) { dbg_out_write(o, "usage: gui leave show restart|shutdown|exit|signout\r\n"); return 1; }
        leave_page_show((enum leave_action)a);
        dbg_out_printf(o, "leave: shown, %s focused\r\n", A[a]);
        return 1;
    }
    // `gui leave run desktop`: Restart desktop, as Software asks for it.
    if (arg && k_strcmp(arg, "run") == 0) {
        char *v = next_tok(&p);
        if (!v || k_strcmp(v, "desktop") != 0) { dbg_out_write(o, "usage: gui leave run desktop\r\n"); return 1; }
        dbg_out_printf(o, "leave: %s\r\n", leave_page_run(LEAVE_DESKTOP) < 0 ? "refused" : "restarting the desktop");
        return 1;
    }
    if (arg && k_strcmp(arg, "dry") == 0) {
        char *v = next_tok(&p);
        leave_page_set_dry_run(v && k_strcmp(v, "on") == 0);
        dbg_out_printf(o, "leave: dry run %s\r\n", v && k_strcmp(v, "on") == 0 ? "on" : "off");
        return 1;
    }
    cmd_leave(o, arg && k_strcmp(arg, "--json") == 0);
    return 1;
}

// The open confirm dialog's message and buttons.
void cmd_dialog(struct dbg_out *o, int json) {
    const char *msg = confirm_dialog_message();
    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"message\":\"%s\",\"buttons\":[",
                     msg ? "true" : "false", msg ? msg : "");
        for (int i = 0; i < 2; i++) {
            int x, y, w, h; const char *label = 0;
            if (!confirm_dialog_button_rect(i, &x, &y, &w, &h, &label)) break;
            dbg_out_printf(o, "%s{\"label\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                         "\"cx\":%d,\"cy\":%d}",
                         i ? "," : "", label ? label : "", x, y, w, h,
                         x + w / 2, y + h / 2);
        }
        dbg_out_write(o, "],\"body\":\"");
        dbg_out_jstr(o, msg ? confirm_dialog_body() : "");   // privd's words: quoted names in it
        dbg_out_write(o, "\"");
        dbg_out_write(o, ",\"rows\":[");
        const char *rk, *rv;
        for (int i = 0; msg && confirm_dialog_row(i, &rk, &rv); i++) {
            dbg_out_write(o, i ? ",[\"" : "[\"");
            dbg_out_jstr(o, rk);
            dbg_out_write(o, "\",\"");
            dbg_out_jstr(o, rv);
            dbg_out_write(o, "\"]");
        }
        dbg_out_write(o, "]");
        const char *pl, *pe; int busy, typed, px, py, pw, ph;
        if (confirm_dialog_password_state(&pl, &pe, &busy, &typed, &px, &py, &pw, &ph)) {
            dbg_out_write(o, ",\"password\":{\"label\":\"");
            dbg_out_jstr(o, pl);   // the account's real name: anything may be in it
            dbg_out_write(o, "\",\"error\":\"");
            dbg_out_jstr(o, pe);
            dbg_out_printf(o, "\",\"busy\":%s,\"typed\":%d,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}",
                           busy ? "true" : "false", typed, px, py, pw, ph);
        }
        int ss, sn, so, sx, sy, sw, sh, rx, ry, rh;
        if (confirm_dialog_signer_state(&ss, &sn, &so, &sx, &sy, &sw, &sh, &rx, &ry, &rh))
            dbg_out_printf(o, ",\"signer\":{\"selected\":%d,\"count\":%d,\"open\":%s,\"x\":%d,\"y\":%d,"
                           "\"w\":%d,\"h\":%d,\"row_x\":%d,\"row_y\":%d,\"row_h\":%d}",
                           ss, sn, so ? "true" : "false", sx, sy, sw, sh, rx, ry, rh);
        dbg_out_write(o, "}\r\n");
        return;
    }
    if (!msg) { dbg_out_write(o, "dialog: closed\r\n"); return; }
    dbg_out_printf(o, "dialog: open -- \"%s\"\r\n", msg);
    for (int i = 0; i < 2; i++) {
        int x, y, w, h; const char *label = 0;
        if (!confirm_dialog_button_rect(i, &x, &y, &w, &h, &label)) break;
        dbg_out_printf(o, "  button %d centre=%d,%d  %s\r\n", i, x + w / 2, y + h / 2,
                     label ? label : "");
    }
}

// The login or lock screen (wm_login.h): open, its mode, the account, the
// line under the field, BUSY, how much is typed, and each control's rect
// and whether the pointer lights it.
static void cmd_login(struct dbg_out *o) {
    int mode = 0, busy = 0, typed = 0;
    const char *acct = "", *err = "";
    int open = wm_login_state(&mode, &acct, &err, &busy, &typed);
    dbg_out_printf(o, "{\"open\":%s,\"greeter\":%s,\"mode\":\"%s\",\"account\":\"", open ? "true" : "false",
                   wm_greeter ? "true" : "false", mode == WM_LOGIN_LOCK ? "lock" : "login");
    dbg_out_jstr(o, acct);
    dbg_out_write(o, "\",\"message\":\"");
    dbg_out_jstr(o, err);
    const char *bd_open; unsigned bd_made; int bd_busy;
    wm_login_backdrop(&bd_open, &bd_made, &bd_busy);
    dbg_out_printf(o, "\",\"busy\":%s,\"typed\":%d,\"backdrop\":{\"at_open\":\"%s\",\"made\":%u,"
                   "\"making\":%s},\"controls\":[", busy ? "true" : "false", typed, bd_open, bd_made,
                   bd_busy ? "true" : "false");
    const char *name; int x, y, w, h, hot = wm_login_hot();
    for (int i = 0; wm_login_control(i, &name, &x, &y, &w, &h); i++)
        dbg_out_printf(o, "%s{\"name\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d,\"hot\":%s}",
                       i ? "," : "", name, x, y, w, h, x + w / 2, y + h / 2, i == hot ? "true" : "false");
    dbg_out_write(o, "]}\r\n");
}

int run_login(struct dbg_out *o, char *p) {
    (void)p;
    cmd_login(o);
    return 1;
}

// The tooltip: what it says and where, or that nothing is showing. Its
// own command rather than a field on `gui menu`, because it is the
// panel's and not the menu's -- the taskbar and the tray are the next
// things to use it.
void cmd_tooltip(struct dbg_out *o, int json) {
    const char *text = "";
    int x = 0, y = 0, w = 0, h = 0;
    int up = wm_tooltip_state(&text, &x, &y, &w, &h);
    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"text\":\"%s\",\"x\":%d,\"y\":%d,"
                          "\"w\":%d,\"h\":%d}\r\n",
                     up ? "true" : "false", up ? text : "", x, y, w, h);
        return;
    }
    if (!up) { dbg_out_write(o, "tooltip: none\r\n"); return; }
    dbg_out_printf(o, "tooltip: \"%s\" at %d,%d %dx%d\r\n", text, x, y, w, h);
}

// The taskbar peek card: where it is and each entry's thumbnail and
// close rects, from the same functions that draw and hit-test them.
void cmd_peek(struct dbg_out *o, int json) {
    static const char *const modes[] = { "off", "preview", "highlight" };
    struct wm_peek_entry_info e[8];
    int x = 0, y = 0, w = 0, h = 0;
    int n = wm_peek_state(&x, &y, &w, &h, e, 8);
    int hl = wm_peek_highlight_index();
    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"mode\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                          "\"highlight\":\"%s\",\"entries\":[",
                       wm_peek_open ? "true" : "false", modes[wm_peek_mode()], x, y, w, h,
                       hl >= 0 ? windows[hl]->title : "");
        for (int i = 0; i < n; i++)
            dbg_out_printf(o, "%s{\"title\":\"%s\",\"thumb\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d},"
                              "\"close\":{\"x\":%d,\"y\":%d,\"s\":%d}}",
                           i ? "," : "", e[i].title, e[i].thumb_x, e[i].thumb_y,
                           e[i].thumb_w, e[i].thumb_h, e[i].close_x, e[i].close_y, e[i].close_s);
        dbg_out_write(o, "]}\r\n");
        return;
    }
    if (!n) { dbg_out_printf(o, "peek: closed (%s)\r\n", modes[wm_peek_mode()]); return; }
    dbg_out_printf(o, "peek: %d entr%s at %d,%d %dx%d%s%s\r\n", n, n == 1 ? "y" : "ies",
                   x, y, w, h, hl >= 0 ? ", highlighting " : "", hl >= 0 ? windows[hl]->title : "");
    for (int i = 0; i < n; i++)
        dbg_out_printf(o, "  \"%s\" thumb %dx%d at %d,%d\r\n", e[i].title,
                       e[i].thumb_w, e[i].thumb_h, e[i].thumb_x, e[i].thumb_y);
}

// The Alt+Tab switcher: whether it is picking, whether its card is drawn
// yet (the tap delay), the pick, and each entry's cell and thumbnail.
void cmd_switcher(struct dbg_out *o, int json) {
    static struct wm_switcher_entry_info e[32];   // static: off the dispatcher's frame
    int shown = 0, pick = -1, x = 0, y = 0, w = 0, h = 0;
    int n = wm_switcher_state(&shown, &pick, &x, &y, &w, &h, e, 32);
    if (json) {
        int last_ms, last_drawn;
        wm_switcher_last(&last_ms, &last_drawn);
        char az[24];
        wm_snap_name(wm_switcher_assist_zone(), az, sizeof az);
        dbg_out_printf(o, "{\"active\":%s,\"shown\":%s,\"pick\":%d,\"x\":%d,\"y\":%d,"
                          "\"w\":%d,\"h\":%d,\"last_ms\":%d,\"last_drawn\":%s,\"assist\":\"%s\",\"entries\":[",
                       wm_switcher_active() ? "true" : "false", shown ? "true" : "false",
                       pick, x, y, w, h, last_ms, last_drawn ? "true" : "false", az);
        for (int i = 0; i < n; i++)
            dbg_out_printf(o, "%s{\"title\":\"%s\",\"minimized\":%s,\"x\":%d,\"y\":%d,"
                              "\"w\":%d,\"h\":%d,\"thumb\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}}",
                           i ? "," : "", e[i].title, e[i].minimized ? "true" : "false",
                           e[i].x, e[i].y, e[i].w, e[i].h,
                           e[i].thumb_x, e[i].thumb_y, e[i].thumb_w, e[i].thumb_h);
        dbg_out_write(o, "]}\r\n");
        return;
    }
    if (!wm_switcher_is_open()) { dbg_out_write(o, "switcher: closed\r\n"); return; }
    dbg_out_printf(o, "switcher: %d window%s, pick %d, card %s\r\n", n, n == 1 ? "" : "s",
                   pick, shown ? "drawn" : "not drawn yet");
    for (int i = 0; i < n; i++)
        dbg_out_printf(o, "  %c \"%s\"%s\r\n", i == pick ? '>' : ' ', e[i].title,
                       e[i].minimized ? " (minimized)" : "");
}

// The held drag's image: what it carries and what its chip says.
void cmd_dnd(struct dbg_out *o, int json) {
    int count, pid, box[4];
    const char *chip, *icon;
    int active = wm_dnd_state(&count, &pid, &chip, &icon, box);
    if (json) {
        dbg_out_printf(o, "{\"active\":%s,\"count\":%d,\"icon\":\"%s\",\"chip\":\"%s\","
                          "\"chip_rect\":[%d,%d,%d,%d],\"answer_from\":%d}\r\n",
                       active ? "true" : "false", count, icon, chip,
                       box[0], box[1], box[2], box[3], pid);
        return;
    }
    if (!active) { dbg_out_write(o, "dnd: no drag held\r\n"); return; }
    dbg_out_printf(o, "dnd: %d item(s), icon %s, chip \"%s\" (answer from pid %d)\r\n",
                   count, icon, chip, pid);
}

// Notifications: the history newest first, the badge, Do Not Disturb, and
// the bell's flyout -- its rect, the switch, Clear all, each drawn row.
void cmd_notify(struct dbg_out *o, int json) {
    static struct wm_notify_row_info r[64];   // static: off the dispatcher's frame
    int unread, dnd, open, x, y, w, h, sw[4], chev[4], clr[4], btn[4], menu[4];
    int n = wm_notify_state(&unread, &dnd, &open, &x, &y, &w, &h, sw, chev, clr, btn, menu, r, 64);
    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"unread\":%d,\"dnd\":%s,\"mark\":%d,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                          "\"switch\":[%d,%d,%d,%d],\"chevron\":[%d,%d,%d,%d],\"clear\":[%d,%d,%d,%d],"
                          "\"button\":[%d,%d,%d,%d],\"menu\":[%d,%d,%d,%d],\"rows\":[",
                       open ? "true" : "false", unread, dnd ? "true" : "false", tray_clock_mark(), x, y, w, h,
                       sw[0], sw[1], sw[2], sw[3], chev[0], chev[1], chev[2], chev[3],
                       clr[0], clr[1], clr[2], clr[3], btn[0], btn[1], btn[2], btn[3],
                       menu[0], menu[1], menu[2], menu[3]);
        for (int i = 0; i < n; i++)
            dbg_out_printf(o, "%s{\"id\":%u,\"app\":\"%s\",\"title\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                              "\"close\":[%d,%d,%d]}",
                           i ? "," : "", r[i].id, r[i].app, r[i].title, r[i].x, r[i].y, r[i].w, r[i].h,
                           r[i].cx, r[i].cy, r[i].cs);
        dbg_out_write(o, "]}\r\n");
        return;
    }
    dbg_out_printf(o, "notify: %d kept, %d unread, do not disturb %s, flyout %s\r\n", n, unread,
                   dnd ? "on" : "off", open ? "open" : "closed");
    for (int i = 0; i < n; i++)
        dbg_out_printf(o, "  %u %s: %s\r\n", r[i].id, r[i].app, r[i].title);
}

// Quick Settings: the card or the page in its place, the group button,
// Back, and each tile and slider where it is drawn.
void cmd_quick(struct dbg_out *o, int json) {
    static struct wm_quick_info q;   // static: off the dispatcher's frame
    wm_quick_state(&q);
    if (!json) {
        dbg_out_printf(o, "quick: %s%s%s\r\n", q.open ? "open" : "closed",
                       q.page ? ", page " : "", q.page ? q.page_name : "");
        return;
    }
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

// Snap layouts: the card, which zone is lit, and each zone's rect on it.
void cmd_snaplayout(struct dbg_out *o, int json) {
    static struct wm_snaplayout_zone_info z[24];   // static: off the dispatcher's frame
    int x = 0, y = 0, w = 0, h = 0, hot = -1;
    int n = wm_snaplayout_state(&x, &y, &w, &h, &hot, z, 24);
    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"hot\":%d,\"zones\":[",
                       wm_snaplayout_is_open() ? "true" : "false", x, y, w, h, hot);
        for (int i = 0; i < n; i++) {
            char nm[24];
            wm_snap_name(z[i].zone, nm, sizeof nm);
            dbg_out_printf(o, "%s{\"layout\":%d,\"zone\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}",
                           i ? "," : "", z[i].layout, nm, z[i].x, z[i].y, z[i].w, z[i].h);
        }
        dbg_out_write(o, "]}\r\n");
        return;
    }
    if (!n) { dbg_out_write(o, "snaplayout: closed\r\n"); return; }
    dbg_out_printf(o, "snaplayout: open at %d,%d %dx%d, %d zones, hot %d\r\n", x, y, w, h, n, hot);
}

// Taskbar: the Start button and one button per open window, with the
// rects wm_render.c actually draws and wm_input.c actually hit-tests.
// The strip's live layout, from the SAME taskbar_layout() that draws it
// and hit-tests it (wm_taskbar.h).
//
// This used to be a fourth, independent walk of the windows -- and it
// was already wrong: it placed button 0 at `sw + 4` where the real one
// sat at `4 + sw + 8`, so every centre this reported, and every test
// click aimed at one, was 8 pixels left of the button. A report a test
// trusts has to come from the code under test, not from a copy of it.
//
// `count` is how many windows a button stands for (>1 = a collapsed
// group) and `hidden` is how many windows did not fit on the strip at
// all -- which is the number a test asserts is zero.
// WIN_PROGRESS_*'s names, as `gui taskbar` reports them.
static const char *progress_name(int st) {
    static const char *const names[] = { "none", "normal", "paused", "error", "busy" };
    return st >= 0 && st < (int)(sizeof names / sizeof names[0]) ? names[st] : "?";
}

void cmd_taskbar(struct dbg_out *o, int json) {
    // A thing's centre is the middle of its slice of the band, whichever
    // edge the strip is on: what a test clicks.
    struct urect band;
    taskbar_band(&band);
    int bar_y = band.y;
    static const char *const edge_names[] = { "bottom", "top", "left", "right" };
    static const char *const vis_names[] = { "show", "autohide", "dodge" };
#define CX(pos, len) (taskbar_vertical() ? band.x + band.w / 2 : (pos) + (len) / 2)
#define CY(pos, len) (taskbar_vertical() ? (pos) + (len) / 2 : band.y + band.h / 2)
    int ssx, ssy, ssw, ssh;
    taskbar_start_hit_rect(&ssx, &ssy, &ssw, &ssh);
    struct taskbar_geom g;
    taskbar_geom(&g);
    const struct taskbar_palette *pal = taskbar_palette();
    static const char *const button_names[] = { "labelled", "icons" };
    char start_mark_buf[48];
    static struct taskbar_button *btns;
    static int btns_cap;
    int nb = taskbar_layout_grown(&btns, &btns_cap);

    if (json) {
        // The MARK's own rect goes in beside the button's, from the same
        // start_icon() draw_taskbar() blits with -- null in `text` mode
        // and when the artwork is missing, which is exactly when the
        // button falls back to the word. A test reads this rather than
        // re-deriving a centred position and drifting from it.
        {
            int mx, my, msz;
            if (start_icon(&mx, &my, &msz)) {
                k_snprintf(start_mark_buf, sizeof start_mark_buf,
                           "{\"x\":%d,\"y\":%d,\"size\":%d}", mx, my, msz);
            } else {
                k_strlcpy(start_mark_buf, "null", sizeof start_mark_buf);
            }
        }
        // `start` is the HIT rect (the band's height, and from x=0 when
        // Start is leftmost); `panel` is where the strip is drawn, and
        // `edge`/`bar` are its colours as 0xRRGGBB for a pixel check.
        dbg_out_printf(o, "{\"y\":%d,\"h\":%d,\"buttons_kind\":\"%s\",\"align_center\":%s,"
                     "\"theme\":\"%s\",\"float\":%s,\"start_center\":%s,\"floating\":%s,"
                     "\"position\":\"%s\",\"visibility\":\"%s\",\"vertical\":%s,"
                     "\"band\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d},\"reserved\":%d,",
                     bar_y, taskbar_thick, button_names[taskbar_buttons()],
                     taskbar_align_centered() ? "true" : "false",
                     taskbar_dark() ? "dark" : "light",
                     taskbar_float_on() ? "true" : "false",
                     taskbar_start_centered() ? "true" : "false",
                     taskbar_floating() ? "true" : "false",
                     edge_names[taskbar_edge()], vis_names[taskbar_visibility()],
                     taskbar_vertical() ? "true" : "false",
                     band.x, band.y, band.w, band.h, taskbar_reserved());
        // A side strip's width, whether it is wide (packed tray, seconds)
        // and whether its buttons are labelled rows.
        dbg_out_printf(o, "\"col_w\":%d,\"bar_h\":%d,\"wide_min\":%d,\"wide\":%s,\"rows\":%s,"
                       "\"resizing\":%s,\"locked\":%s,",
                       taskbar_col_w(), taskbar_bar_h(), taskbar_wide_min(), taskbar_wide_column() ? "true" : "false",
                       taskbar_rows() ? "true" : "false", taskbar_resizing() ? "true" : "false",
                       taskbar_locked() ? "true" : "false");
        dbg_out_printf(o, "\"panel\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"r\":%d},"
                     "\"btn_x\":%d,\"btn_w\":%d,\"btn_y\":%d,\"btn_h\":%d,\"bar\":%u,\"edge\":%u,\"ink\":%u,\"hover\":%d,",
                     g.px, g.py, g.pw, g.ph, g.radius, g.btn_x, g.btn_w, g.btn_y, g.btn_h,
                     (unsigned)pal->bar_rgb, (unsigned)pal->edge_rgb,
                     (unsigned)pal->text_rgb,
                     // a window's number, or Start's or a pin's own value
                     taskbar_hover() < window_count ? wm_debug_nth(taskbar_hover()) : taskbar_hover());
        {
            int armed = 0, dragging = 0;
            taskbar_drag_state(&armed, &dragging);
            dbg_out_printf(o, "\"armed\":%s,\"dragging\":%s,\"gliding\":%s,\"glide_frames\":%u,",
                           armed ? "true" : "false", dragging ? "true" : "false",
                           taskbar_gliding() ? "true" : "false",
                           (unsigned)taskbar_glide_frames());
        }
        {
            // The overflow button, or null while nothing is hidden.
            static const char *const combine_names[] = { "full", "always", "never" };
            int ox, ow, oc = taskbar_overflow(&ox, &ow);
            if (oc)
                dbg_out_printf(o, "\"combine\":\"%s\",\"overflow\":{\"x\":%d,\"w\":%d,\"cx\":%d,"
                               "\"cy\":%d,\"count\":%d,\"open\":%s},",
                               combine_names[taskbar_combine()], ox, ow, CX(ox, ow),
                               CY(ox, ow), oc,
                               taskbar_overflow_menu_open() ? "true" : "false");
            else
                dbg_out_printf(o, "\"combine\":\"%s\",\"overflow\":null,",
                               combine_names[taskbar_combine()]);
        }
        {
            // The show-desktop strip, and the numbers Super shows on the
            // buttons (strip order, pins counted), each where it is drawn.
            int dx, dy, dw, dh;
            tray_showdesk_rect(&dx, &dy, &dw, &dh);
            dbg_out_printf(o, "\"show_desktop\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                              "\"cx\":%d,\"cy\":%d,\"hover\":%s,\"active\":%s},\"numbers\":[",
                           dx, dy, dw, dh, dx + dw / 2, dy + dh / 2,
                           tray_showdesk_hovered() ? "true" : "false",
                           wm_show_desktop_active() ? "true" : "false");
            int shown = 0;
            for (int i = 0; i < nb; i++) {
                int bx, by, bw, bh;
                if (!taskbar_number_rect(&btns[i], i, taskbar_draw_x(&btns[i]), &bx, &by, &bw, &bh))
                    continue;
                dbg_out_printf(o, "%s{\"n\":%d,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}",
                               shown++ ? "," : "", i + 1, bx, by, bw, bh);
            }
            dbg_out_write(o, "],");
        }
        dbg_out_printf(o, "\"start\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                     "\"cx\":%d,\"cy\":%d,\"mark\":%s},\"tray_x\":%d,"
                     "\"tray_pressed\":%d,\"hidden\":%d,\"buttons\":[",
                     ssx, ssy, ssw, ssh,
                     ssx + ssw / 2, ssy + ssh / 2, start_mark_buf,
                     tray_left(), tray_pressed_item(), taskbar_hidden());
        dbg_out_reserve(o, 48); // room for the ending -- see cmd_windows()
        int listed = 0;
        for (int i = 0; i < nb; i++) {
            if (o->overflow) break;
            if (btns[i].first < 0) continue;   // a pin with no window: in `pins` below
            int mark = dbg_out_mark(o);
            // The group count's badge where the button is DRAWN, or null.
            char badge[96], num[4];
            int bx, by, bw, bh;
            int bk = taskbar_badge_rect(&btns[i], taskbar_draw_x(&btns[i]), &bx, &by, &bw, &bh,
                                        num, sizeof num);
            if (bk)
                k_snprintf(badge, sizeof badge,
                           "{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"text\":\"%s\",\"app\":%s}",
                           bx, by, bw, bh, num, bk == 2 ? "true" : "false");
            else
                k_strlcpy(badge, "null", sizeof badge);
            // The app's progress bar where it is drawn, or null.
            char prog[112];
            int qx, qy, qw, qh;
            if (taskbar_progress_rect(&btns[i], taskbar_draw_x(&btns[i]), &qx, &qy, &qw, &qh))
                k_snprintf(prog, sizeof prog,
                           "{\"state\":\"%s\",\"permille\":%d,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}",
                           progress_name(btns[i].progress), btns[i].permille, qx, qy, qw, qh);
            else
                k_strlcpy(prog, "null", sizeof prog);
            // Always on Top's pin where it is drawn, or null.
            char pin[64];
            int px, py, psz;
            if (taskbar_pin_rect(&btns[i], taskbar_draw_x(&btns[i]), &px, &py, &psz))
                k_snprintf(pin, sizeof pin, "{\"x\":%d,\"y\":%d,\"size\":%d}", px, py, psz);
            else
                k_strlcpy(pin, "null", sizeof pin);
            dbg_out_printf(o, "%s{\"index\":%d,\"title\":\"%s\",\"app_id\":\"%s\",\"pinned\":%s,"
                         "\"label\":\"%s\",\"elided\":%s,\"key\":%u,\"dragging\":%s,"
                         "\"x\":%d,\"w\":%d,\"count\":%d,\"cx\":%d,\"cy\":%d,",
                         listed ? "," : "", wm_debug_nth(btns[i].first), windows[btns[i].first]->title,
                         windows[btns[i].first]->app_id, btns[i].pinned ? "true" : "false",
                         btns[i].label,
                         btns[i].elided ? "true" : "false", (unsigned)btns[i].key,
                         btns[i].dragging ? "true" : "false",
                         btns[i].x, btns[i].w, btns[i].count,
                         CX(btns[i].x, btns[i].w), CY(btns[i].x, btns[i].w));
            dbg_out_printf(o, "\"pin\":%s,", pin);
            dbg_out_printf(o, "\"progress\":%s,", prog);
            // Attention: asked, and drawn lit at this instant (it flashes).
            dbg_out_printf(o, "\"attention\":%s,\"lit\":%s,", btns[i].attention ? "true" : "false",
                           btns[i].attention && wm_attention_lit(btns[i].attention_ns, sys_monotonic_ns())
                               ? "true" : "false");
            dbg_out_printf(o, "\"badge\":%s}", badge);
            if (o->overflow) { dbg_out_rollback(o, mark); break; }
            listed++;
        }
        int cut = o->overflow;
        o->overflow = 0;
        dbg_out_reserve(o, 0);
        // THE PINS, in their order: where each one's button is -- its own
        // while the app has no window, its first window's while it runs.
        dbg_out_printf(o, "],\"listed\":%d,\"truncated\":%s,\"pins\":[",
                     listed, cut ? "true" : "false");
        for (int k = 0; k < start_store_tb_count(); k++) {
            const char *id = start_store_tb_at(k);
            int at = -1;
            for (int i = 0; at < 0 && i < nb; i++) {
                const struct gui_app *a = btns[i].pin_app ? btns[i].pin_app
                                                          : (btns[i].pinned ? wm_window_entry(btns[i].first) : 0);
                if (a && a->app_id && !k_strcmp(a->app_id, id)) at = i;
            }
            if (at < 0)
                dbg_out_printf(o, "%s{\"app_id\":\"%s\",\"shown\":false}", k ? "," : "", id);
            else
                dbg_out_printf(o, "%s{\"app_id\":\"%s\",\"shown\":true,\"running\":%s,\"label\":\"%s\","
                               "\"key\":%u,\"x\":%d,\"w\":%d,\"cx\":%d,\"cy\":%d}",
                               k ? "," : "", id, btns[at].first >= 0 ? "true" : "false", btns[at].label,
                               (unsigned)btns[at].key, btns[at].x, btns[at].w,
                               CX(btns[at].x, btns[at].w), CY(btns[at].x, btns[at].w));
        }
        dbg_out_printf(o, "]}\r\n");
        return;
    }

    dbg_out_printf(o, "taskbar: %s %s y=%d thick=%d tray_x=%d tray_pressed=%d hidden=%d\r\n",
                 edge_names[taskbar_edge()], vis_names[taskbar_visibility()],
                 bar_y, taskbar_thick, tray_left(), tray_pressed_item(), taskbar_hidden());
    dbg_out_printf(o, "  buttons=%s align=%s start=%s theme=%s floating=%d panel=(%d,%d %dx%d)\r\n",
                   button_names[taskbar_buttons()],
                   taskbar_align_centered() ? "center" : "left",
                   taskbar_start_centered() ? "center" : "left",
                   taskbar_dark() ? "dark" : "light",
                   taskbar_floating(), g.px, g.py, g.pw, g.ph);
    dbg_out_write(o, "  start   x="); col_int(o, ssx, 6);
    dbg_out_write(o, "w="); col_int(o, ssw, 6);
    dbg_out_printf(o, "centre=(%d,%d)\r\n", ssx + ssw / 2, ssy + ssh / 2);
    for (int i = 0; i < nb; i++) {
        if (btns[i].first < 0) dbg_out_write(o, "  pin     ");
        else { dbg_out_write(o, "  win "); col_int(o, btns[i].first, 4); }
        dbg_out_write(o, "x="); col_int(o, btns[i].x, 6);
        dbg_out_write(o, "w="); col_int(o, btns[i].w, 6);
        dbg_out_write(o, "n="); col_int(o, btns[i].count, 4);
        dbg_out_printf(o, "centre=(%d,%d)  %s",
                     CX(btns[i].x, btns[i].w), CY(btns[i].x, btns[i].w), btns[i].label);
        if (btns[i].progress)
            dbg_out_printf(o, "  [%s %d]", progress_name(btns[i].progress), btns[i].permille);
        if (btns[i].app_badge) dbg_out_printf(o, "  [badge %d]", btns[i].app_badge);
        if (btns[i].attention) dbg_out_write(o, "  [attention]");
        dbg_out_write(o, "\r\n");
    }
#undef CX
#undef CY
}

int run_pins(struct dbg_out *o, char *p) {
    // `gui pins set [id...]`: the taskbar's pins, exactly these, in order.
    char *arg = next_tok(&p);
    if (!arg || k_strcmp(arg, "set") != 0) { dbg_out_write(o, "usage: gui pins set [app-id...]\r\n"); return 1; }
    const char *ids[16];
    int n = 0;
    for (char *t; n < 16 && (t = next_tok(&p)); ) ids[n++] = t;
    taskbar_pins_set(ids, n);
    dbg_out_printf(o, "pins: %d\r\n", start_store_tb_count());
    return 1;
}

// The on-screen keyboard: the panel, the tray item that toggles it, the
// armed modifiers, and a keycap's box BY LABEL. `gui osk key <cap>` is
// the one a test uses -- deriving a cap's centre from the panel rect
// would be a second copy of uui_keymap's walk.
static void cmd_osk(struct dbg_out *o, const char *arg, int json) {
    struct osk_report r;
    osk_report(&r);

    int kx, ky, kw, kh;
    if (arg && *arg && osk_key_box(arg, &kx, &ky, &kw, &kh)) {
        if (json)
            dbg_out_printf(o, "{\"cap\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,"
                         "\"cx\":%d,\"cy\":%d}\r\n", arg, kx, ky, kw, kh,
                         kx + kw / 2, ky + kh / 2);
        else
            dbg_out_printf(o, "osk key \"%s\": x=%d y=%d w=%d h=%d centre=(%d,%d)\r\n",
                         arg, kx, ky, kw, kh, kx + kw / 2, ky + kh / 2);
        return;
    }
    if (arg && *arg) {
        dbg_out_printf(o, "osk: no key labelled \"%s\"\r\n", arg);
        return;
    }

    if (json) {
        dbg_out_printf(o, "{\"open\":%s,\"mods\":%u,\"layout\":\"%s\",\"pending\":%d,",
                     osk_open ? "true" : "false", r.mods, r.layout, r.pending_kc);
        dbg_out_printf(o, "\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,", r.x, r.y, r.w, r.h);
        dbg_out_printf(o, "\"docked\":%s,\"bar_h\":%d,\"dock\":{\"cx\":%d,\"cy\":%d},"
                     "\"close\":{\"cx\":%d,\"cy\":%d},", r.docked ? "true" : "false", r.bar_h,
                     r.dock_cx, r.dock_cy, r.close_cx, r.close_cy);
        dbg_out_printf(o, "\"tray\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d}}\r\n",
                     r.tray_x, r.tray_y, r.tray_w, r.tray_h,
                     r.tray_x + r.tray_w / 2, r.tray_y + r.tray_h / 2);
        return;
    }
    dbg_out_printf(o, "osk: %s  mods=0x%x  x=%d y=%d w=%d h=%d\r\n",
                 osk_open ? "open" : "closed", r.mods, r.x, r.y, r.w, r.h);
    dbg_out_printf(o, "  tray x=%d y=%d w=%d h=%d centre=(%d,%d)\r\n",
                 r.tray_x, r.tray_y, r.tray_w, r.tray_h,
                 r.tray_x + r.tray_w / 2, r.tray_y + r.tray_h / 2);
}

int run_osk(struct dbg_out *o, char *p) {
    // `gui osk key <cap>`. The positional word is taken BEFORE
    // wants_json() consumes the rest, per wm_debug_internal.h.
    char *arg = next_tok(&p);
    // The first token was already taken, so a bare `gui osk --json`
    // has its flag HERE and nowhere in the tail wants_json() reads.
    int json = 0;
    if (arg && k_strcmp(arg, "key") == 0) arg = next_tok(&p);
    else if (arg && arg[0] == '-') { json = k_strcmp(arg, "--json") == 0; arg = 0; }
    cmd_osk(o, arg, json || wants_json(p));
    return 1;
}

// The icon cache: what has been decoded, and at which size.
//
// It exists so a test can assert the cache IS a cache. "The icon is
// drawn" says nothing about whether the file was decoded once or on
// every frame, and the difference between those is milliseconds per
// repaint -- exactly the kind of thing that is invisible until the
// machine feels slow and nobody knows why.
void cmd_icons(struct dbg_out *o, int json) {
    int n = icon_cache_count();
    if (json) {
        // ...and the desktop's icons themselves: rect and label line
        // count per visible entry, from the same function the hit test
        // uses, so a test clicks what the desktop says is there.
        dbg_out_printf(o, "{\"cached\":%d,\"deferred\":%lu,\"warmed\":%d,"
                       "\"size\":%d,\"size_word\":\"%s\",\"icons\":[",
                       n, icon_cache_deferred_misses(), wm_icons_warmed(),
                       desktop_icon_px(), desktop_icon_size_word());
        int first = 1;
        for (int i = 0; i < desktop_icon_count(); i++) {
            const char *name, *kind; int x, y, w, h, lines, peeks = 0;
            if (!desktop_icon_geometry(i, &name, &x, &y, &w, &h, &lines, &kind)) continue;
            int thumb = desktop_icon_preview(i, &peeks);   // before the printf reads `peeks`
            dbg_out_printf(o, "%s{\"name\":\"", first ? "" : ",");
            dbg_out_jstr(o, name);
            dbg_out_printf(o, "\",\"kind\":\"%s\",\"art\":\"%s\",\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"lines\":%d,\"selected\":%s,\"hovered\":%s,\"renaming\":%s,\"target\":%s,\"thumb\":%s,\"peeks\":%d}",
                           kind, desktop_icon_art(i), x, y, w, h, lines,
                           desktop_icon_selected(i) ? "true" : "false",
                           desktop_hovered_icon() == i ? "true" : "false",
                           desktop_renaming() == i ? "true" : "false",
                           desktop_drop_target() == i ? "true" : "false",
                           thumb ? "true" : "false", peeks);
            first = 0;
        }
        // What a release would do where a drag rests now, "" for nothing.
        const char *drop = desktop_drop_label();
        dbg_out_printf(o, "],\"drop\":\"%s\"}\r\n", drop ? drop : "");
        return;
    }
    dbg_out_printf(o, "icons: %d cached (name,size pairs decoded and scaled), "
                   "%lu drawn as a placeholder first\r\n", n, icon_cache_deferred_misses());
}
