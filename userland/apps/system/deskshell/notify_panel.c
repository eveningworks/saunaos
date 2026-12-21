// The clock card's notifications -- see notify_panel.h.
#include "notify_panel.h"
#include "card_wm.h"
#include "flyout.h"
#include "base/udate.h"
#include "base/unotifyview.h"
#include "ui/uapp.h"
#include "ui/uui_capsule.h"
#include "ui/uui_popup.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// The compositor's view, copied: a static, at a whole history's size.
static struct notify_view g_v;
static int g_hover = -1;           // see HOVER_* and row slots
static int g_hover_x, g_hover_y;   // where the pointer is, for the row's x
static int g_menu;                 // the durations menu is open
enum { HOVER_SWITCH = 1000, HOVER_SETTINGS, HOVER_CLEAR, HOVER_FOR_MENU, HOVER_FOR0 };   // + 0..2 for the three durations

static const char *const FOR_KEYS[3]   = { "1h", "4h", "off" };
static const char *const FOR_LABELS[3] = { "For 1 hour", "For 4 hours", "Until turned off" };

// The shell is the compositor's child (toywm's wm_shell.c starts it).
static void read_view(void) { notify_view_read((int)getppid(), &g_v); }

struct nf_geom {
    int x, y, w, h;
    int pad, head_h, row_h, rows_y, nshow;   // rows drawn: the newest that fit
    int clr_x, clr_y, clr_w, clr_h;
    int link_y, link_h;                       // the card's foot band
    struct uui_capsule dnd;                   // Do not disturb, above the band
    int menu_x, menu_y, menu_w, menu_row;     // the durations, open over the rows
};

int notify_panel_w(void) { return wm_flyout_column_w(); }

static void dnd_status(char *out, int cap) {
    if (!g_v.dnd) { k_strlcpy(out, "Off", (size_t)cap); return; }
    if (!g_v.dnd_until) { k_strlcpy(out, "Until turned off", (size_t)cap); return; }
    struct tm tm;
    time_t u = (time_t)g_v.dnd_until;
    localtime_r(&u, &tm);
    char t[16];
    udate_format_tm(t, sizeof t, &tm, UDATE_TIME);
    snprintf(out, (size_t)cap, "Until %s", t);
}

static char g_dnd_status[32];

static void geometry(struct nf_geom *g, int x, int y, int w, int h, int foot_h) {
    memset(g, 0, sizeof *g);
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    g->x = x; g->y = y; g->w = w; g->h = h;
    g->pad = m.pad;
    g->head_h = m.btn_h + m.vpad * 2;
    g->row_h = ugfx_char_h() * 2 + m.pad;
    g->link_h = foot_h;
    g->link_y = y + h - foot_h;
    g->clr_h = m.btn_h;
    g->clr_w = wm_flyout_button_w("Clear all", 0);
    g->clr_x = x + w - m.pad - g->clr_w;
    g->clr_y = y + m.vpad;

    dnd_status(g_dnd_status, sizeof g_dnd_status);
    uui_capsule_init(&g->dnd, "Do not disturb", "tray-bell-dnd");
    g->dnd.status = g_dnd_status;
    g->dnd.on = (int)g_v.dnd;
    g->dnd.chevron = 1;
    g->dnd.hovered = g_hover == HOVER_SWITCH ? UUI_CAPSULE_BODY : g_hover == HOVER_FOR_MENU ? UUI_CAPSULE_CHEVRON : 0;
    int cw, chh;
    uui_capsule_natural_size(&g->dnd, &cw, &chh);
    uui_capsule_set_geometry(&g->dnd, x + m.pad, g->link_y - m.vpad - chh, w - 2 * m.pad);

    g->rows_y = y + g->head_h;
    int room = g->dnd.y - m.vpad - g->rows_y;
    int fit = room > 0 ? room / g->row_h : 0;   // a short card shows none rather than overlap
    g->nshow = (int)g_v.count < fit ? (int)g_v.count : fit;

    g->menu_row = ugfx_char_h() + m.vpad * 2;
    int lw = 0;
    for (int k = 0; k < 3; k++) {
        int tw = ugfx_text_width(FOR_LABELS[k]);
        if (tw > lw) lw = tw;
    }
    g->menu_w = lw + 3 * m.pad + ugfx_char_h();
    g->menu_x = x + w - m.pad - g->menu_w;
    g->menu_y = g->dnd.y - 4 - (3 * g->menu_row + m.vpad);
}

static void damage(void) { wm_overlay_damage("calendar"); }

void notify_panel_opened(void) {
    g_hover = -1;
    g_menu = 0;
    read_view();
}

void notify_panel_closed(void) { g_hover = -1; g_menu = 0; }

void notify_panel_counts(int open, int *unread, int *dnd) {
    if (!open) read_view();   // an open card's copy was read at the news
    int n = 0;
    for (uint32_t k = 0; k < g_v.count; k++) n += g_v.r[k].unread != 0;
    *unread = n;
    *dnd = (int)g_v.dnd;
}

void notify_panel_changed(void) {
    read_view();
    damage();
}

static int row_at(const struct nf_geom *g, int mx, int my) {
    if (mx < g->x || mx >= g->x + g->w || my < g->rows_y) return -1;
    int k = (my - g->rows_y) / g->row_h;
    return k < g->nshow ? k : -1;
}

static void close_box(const struct nf_geom *g, int k, int *x, int *y, int *s) {
    *s = ugfx_char_h() + 4;
    *x = g->x + g->w - g->pad - *s;
    *y = g->rows_y + k * g->row_h + (g->row_h - *s) / 2;
}

static int menu_row_at(const struct nf_geom *g, int mx, int my) {
    if (!g_menu) return -1;
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    if (!uui_hit(g->menu_x, g->menu_y + m.vpad / 2, g->menu_w, 3 * g->menu_row, mx, my)) return -1;
    return (my - g->menu_y - m.vpad / 2) / g->menu_row;
}

static int link_hit(const struct nf_geom *g, int mx, int my) {
    return uui_hit(g->x + 1, g->link_y, g->w - 1, g->link_h, mx, my);
}

int notify_panel_click(int x, int y, int w, int h, int foot_h, int mx, int my) {
    struct nf_geom g;
    geometry(&g, x, y, w, h, foot_h);
    // THE MENU IS A LIGHT-DISMISS POPUP over the rows: a pick turns Do not
    // disturb on for that long (KDE's and macOS's menus do), anywhere
    // else in the card only closes it.
    if (g_menu) {
        int k = menu_row_at(&g, mx, my);
        g_menu = 0;
        if (k >= 0 && k < 3) uapp_shell_notify(WIN_SHELL_NOTE_DND_FOR, (uint32_t)k);
        damage();
        return 1;   // a dismissing click only dismisses: never the calendar's too
    }
    if (!uui_hit(x, y, w, h, mx, my)) return 0;
    int part = uui_capsule_hit(&g.dnd, mx, my);
    if (part == UUI_CAPSULE_CHEVRON) { g_menu = 1; damage(); return 1; }
    if (part == UUI_CAPSULE_BODY) { uapp_shell_notify(WIN_SHELL_NOTE_DND, !g_v.dnd); return 1; }
    if (uui_hit(g.clr_x, g.clr_y, g.clr_w, g.clr_h, mx, my)) {
        if (g_v.count) uapp_shell_notify(WIN_SHELL_NOTE_CLEAR, 0);
        return 1;
    }
    if (link_hit(&g, mx, my)) {
        wm_spawn("/bin/wm/system/settings", "desktop.notifications.dnd", 0, 0);
        return 1;
    }
    int k = row_at(&g, mx, my);
    if (k >= 0) {
        int bx, by, bs;
        close_box(&g, k, &bx, &by, &bs);
        uapp_shell_notify(uui_hit(bx, by, bs, bs, mx, my) ? WIN_SHELL_NOTE_FORGET : WIN_SHELL_NOTE_OPEN, g_v.r[k].id);
    }
    return 1;   // inert, but ours
}

int notify_panel_hover(int x, int y, int w, int h, int foot_h, int mx, int my) {
    struct nf_geom g;
    geometry(&g, x, y, w, h, foot_h);
    int hv = -1;
    int mk = menu_row_at(&g, mx, my);
    if (mk >= 0) hv = HOVER_FOR0 + mk;
    else if (uui_hit(x, y, w, h, mx, my) && !g_menu) {
        int part = uui_capsule_hit(&g.dnd, mx, my);
        if (part == UUI_CAPSULE_BODY) hv = HOVER_SWITCH;
        else if (part == UUI_CAPSULE_CHEVRON) hv = HOVER_FOR_MENU;
        else if (uui_hit(g.clr_x, g.clr_y, g.clr_w, g.clr_h, mx, my)) hv = HOVER_CLEAR;
        else if (link_hit(&g, mx, my)) hv = HOVER_SETTINGS;
        else hv = row_at(&g, mx, my);
    }
    g_hover_x = mx;
    g_hover_y = my;
    if (hv != g_hover) { g_hover = hv; damage(); }
    int bx = 0, by = 0, bs = 0;
    if (hv >= 0 && hv < 1000) close_box(&g, hv, &bx, &by, &bs);
    int on_x = hv >= 0 && hv < 1000 && uui_hit(bx, by, bs, bs, mx, my);
    return hv < 0 ? 0 : hv * 2 + 1 + on_x;
}

int notify_panel_menu_open(void) { return g_menu; }

int notify_panel_key(int key) {
    if (key == 0x1B && g_menu) { g_menu = 0; damage(); return 1; }
    return 0;
}

// "now", "5 min", or the time of day once it is an hour old.
static void when_text(time_t t, char *out, int cap) {
    long d = (long)(time(0) - t);
    if (d < 60) { k_strlcpy(out, "now", (size_t)cap); return; }
    if (d < 3600) { snprintf(out, (size_t)cap, "%ld min", d / 60); return; }
    struct tm tm;
    localtime_r(&t, &tm);
    udate_format_tm(out, (unsigned long)cap, &tm, UDATE_TIME);
}

void notify_panel_draw(int x, int y, int w, int h, int foot_h) {
    struct nf_geom g;
    geometry(&g, x, y, w, h, foot_h);
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    struct ugfx_surface *s = wm_surface();

    // The header: the title, and Clear all.
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    ugfx_draw_string_clipped(s, x + g.pad, g.clr_y + (g.clr_h - ugfx_char_h()) / 2,
                             g.clr_x - x - 2 * g.pad, "Notifications", UTHEME_TEXT, UGFX_TRANSPARENT);
    ugfx_set_font(was);
    wm_flyout_button(g.clr_x, g.clr_y, "Clear all", 0, 1, g_hover == HOVER_CLEAR, g_v.count == 0);

    // Dimmed against the panel it sits on (the calendar's ground), as the
    // calendar's own dim text is -- not the flyouts' popup ground.
    uint32_t dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    if (!g_v.count) {
        const char *none = "No notifications";
        int nw = ugfx_text_width(none), nx = x + (w - nw) / 2;
        ugfx_draw_string_clipped(s, nx > x ? nx : x, g.rows_y + (g.dnd.y - g.rows_y - ugfx_char_h()) / 2, w, none,
                                 dim, UGFX_TRANSPARENT);
    }
    int isz = ugfx_char_h() + ugfx_char_h() / 2;
    for (int k = 0; k < g.nshow; k++) {
        const struct notify_view_row *r = &g_v.r[k];
        int ry = g.rows_y + k * g.row_h;
        if (g_hover == k)
            uui_fill_round_rect(s, x + g.pad / 2, ry, w - g.pad, g.row_h, 6,
                                uui_state_bg(UTHEME_PANEL_BG, UUI_STATE_HOVER));
        const struct uimg *ico = icon_get(r->icon, isz);
        if (ico) ugfx_blit_alpha(s, x + g.pad, ry + (g.row_h - ico->h) / 2, ico->w, ico->h, ico->px, ico->w);
        int tx = x + g.pad + isz + g.pad;
        int bx, by, bs;
        close_box(&g, k, &bx, &by, &bs);
        int tw = (g_hover == k ? bx : x + w - g.pad) - tx - 4;
        char when[24], line[WIN_NOTIFY_BODY_MAX + 64];
        when_text((time_t)r->when, when, sizeof when);
        int ty = ry + (g.row_h - 2 * ugfx_char_h()) / 2;
        was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
        ugfx_draw_string_elided(s, tx, ty, tw, r->title, UTHEME_TEXT, UGFX_TRANSPARENT);
        ugfx_set_font(was);
        if (r->body[0]) snprintf(line, sizeof line, "%s \xc2\xb7 %s \xc2\xb7 %s", r->body, r->app, when);
        else snprintf(line, sizeof line, "%s \xc2\xb7 %s", r->app, when);
        ugfx_draw_string_elided(s, tx, ty + ugfx_char_h(), tw, line, dim, UGFX_TRANSPARENT);
        if (g_hover == k) {
            int on = uui_hit(bx, by, bs, bs, g_hover_x, g_hover_y);
            if (on) uui_fill_round_rect(s, bx, by, bs, bs, 4, uui_state_bg(UTHEME_PANEL_BG, UUI_STATE_PRESSED));
            int c = bs / 2, a = bs / 5;
            ugfx_draw_line(s, bx + c - a, by + c - a, bx + c + a, by + c + a, UTHEME_TEXT, GEOM_AA);
            ugfx_draw_line(s, bx + c + a, by + c - a, bx + c - a, by + c + a, UTHEME_TEXT, GEOM_AA);
        }
    }

    uui_capsule_draw(s, &g.dnd);

    // The link, in the card's foot band (calendar_card.c draws the band).
    uint32_t nav = utheme_action(UTHEME_ACT_NAV);
    if (g_hover == HOVER_SETTINGS) {
        int r = ugfx_char_h() / 2 - 1;
        uint32_t c = uui_state_bg(UTHEME_CHROME, UUI_STATE_HOVER);
        uui_fill_round_rect(s, x + 1, g.link_y, w - 1, g.link_h - 1, r, c);
        ugfx_fill_rect(s, x + 1, g.link_y, w - 1, r, c);              // square top corners
        ugfx_fill_rect(s, x + w - r, g.link_y, r, g.link_h - 1, c);   // and the inner edge
    }
    ugfx_draw_string_clipped(s, x + g.pad, g.link_y + (g.link_h - ugfx_char_h()) / 2, w - 2 * g.pad,
                             "Notification settings...", nav, UGFX_TRANSPARENT);

    // The durations, last: a small menu over the rows -- inside the card, so
    // it has its hairline and no shadow of the compositor's.
    if (g_menu) {
        int mh = 3 * g.menu_row + m.vpad;
        int r = ugfx_char_h() / 2;
        uui_fill_round_rect(s, g.menu_x, g.menu_y, g.menu_w, mh, r, uui_popup_border());
        uui_fill_round_rect(s, g.menu_x + 1, g.menu_y + 1, g.menu_w - 2, mh - 2, r - 1, uui_popup_bg());
        for (int k = 0; k < 3; k++) {
            int ry = g.menu_y + m.vpad / 2 + k * g.menu_row;
            int cur = g_v.dnd && !strcmp(g_v.dnd_for, FOR_KEYS[k]);
            if (g_hover == HOVER_FOR0 + k)
                uui_fill_round_rect(s, g.menu_x + 4, ry, g.menu_w - 8, g.menu_row, 5,
                                    uui_state_bg(uui_popup_bg(), UUI_STATE_HOVER));
            ugfx_draw_string_clipped(s, g.menu_x + g.pad, ry + (g.menu_row - ugfx_char_h()) / 2,
                                     g.menu_w - 2 * g.pad - ugfx_char_h(), FOR_LABELS[k], UTHEME_TEXT,
                                     UGFX_TRANSPARENT);
            if (cur) {   // the one in force: a check, as a menu's radio item
                int cx = g.menu_x + g.menu_w - g.pad - ugfx_char_h() / 2, cy = ry + g.menu_row / 2;
                int a = ugfx_char_h() / 4;
                ugfx_draw_line(s, cx - a, cy, cx - a / 3, cy + a * 2 / 3, UTHEME_ACCENT, GEOM_AA);
                ugfx_draw_line(s, cx - a / 3, cy + a * 2 / 3, cx + a, cy - a * 2 / 3, UTHEME_ACCENT, GEOM_AA);
            }
        }
    }
}

int notify_panel_state(int x, int y, int w, int h, int foot_h, int open, struct notify_panel_info *out,
                       struct notify_panel_row_info *rows, int max) {
    if (!open) read_view();   // a closed card's copy is as old as its last opening
    struct nf_geom g;
    geometry(&g, x, y, w, h, foot_h);
    memset(out, 0, sizeof *out);
    out->dnd = (int)g_v.dnd;
    out->count = (int)g_v.count;
    int cx, cw;
    uui_capsule_chevron_rect(&g.dnd, &cx, &cw);
    out->sw[0] = g.dnd.x; out->sw[1] = g.dnd.y; out->sw[2] = g.dnd.w - cw; out->sw[3] = g.dnd.h;
    out->chev[0] = cx; out->chev[1] = g.dnd.y; out->chev[2] = cw; out->chev[3] = g.dnd.h;
    out->clear[0] = g.clr_x; out->clear[1] = g.clr_y; out->clear[2] = g.clr_w; out->clear[3] = g.clr_h;
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    if (g_menu && open) {
        out->menu[0] = g.menu_x;
        out->menu[1] = g.menu_y + m.vpad / 2;
        out->menu[2] = g.menu_w;
        out->menu[3] = g.menu_row;   // one row's height; three rows from menu[1]
    }
    int n = 0;
    for (int k = 0; k < (int)g_v.count && n < max; k++, n++) {
        const struct notify_view_row *r = &g_v.r[k];
        struct notify_panel_row_info *o = &rows[n];
        memset(o, 0, sizeof *o);
        o->id = r->id;
        o->app = r->app;
        o->title = r->title;
        o->body = r->body;
        if (open && k < g.nshow) {
            o->x = g.x; o->y = g.rows_y + k * g.row_h; o->w = g.w; o->h = g.row_h;
            close_box(&g, k, &o->cx, &o->cy, &o->cs);
        }
    }
    return n;
}
