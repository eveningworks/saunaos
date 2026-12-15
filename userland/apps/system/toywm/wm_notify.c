// Notifications: history, Do Not Disturb, per-app settings, the server half
// of WIN_REQ_NOTIFY, and the bell's flyout -- see wm_notify.h.
#include "wm_notify.h"
#include "wm_internal.h"
#include "wm_spawn.h"   // starts programs off the frame
#include "wm_overlay.h"
#include "wm_flyout.h"
#include "wm_tray.h"
#include "wm_log.h"
#include "base/ulog.h"
#include "wm_conf.h"
#include "crash_notice.h"
#include "media/icon_cache.h"
#include "base/ugrow.h"
#include "base/udate.h"
#include "base/uopen.h"
#include "base/usetting.h"
#include "ui/uui.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "calendar_popup.h"   // the card this is the left column of
#include "wm_shadow.h"
#include "ui/uui_capsule.h"
#include "ui/uui_popup.h"
#include "kapi.h"
#include "rt/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define NOTIFY_CONF "notify.conf"
#define SET_DND     "desktop.notifications.dnd"
#define SET_FOR     "desktop.notifications.dnd_for"
// A POLICY CAP, logged when it bites: the oldest row goes. Windows keeps
// a notification center's worth, KDE a few hundred.
#define HISTORY_MAX 200

struct nf_row {
    uint32_t id;
    char app[WIN_NOTIFY_APP_MAX];
    char icon[WIN_NOTIFY_ICON_MAX];
    char title[WIN_NOTIFY_TITLE_MAX];
    char body[WIN_NOTIFY_BODY_MAX];
    time_t when;
    enum nf_target kind;
    char *target;          // owned; NULL for none
    int pid;
    uint32_t cid;
    int unread;
};

static struct nf_row *g_rows;   // oldest first; grown on demand (base/ugrow.h)
static int g_nrows, g_cap;
static uint32_t g_next_id = 1;

static int g_dnd;
static long g_until;               // seconds since 1970, 0: until turned off
static char g_for[8] = "1h";
static uint32_t g_seen_gen;
static void set_dnd(int on);
static void damage(void);
static void badge(void);
static int g_hover = -1;           // see HOVER_* and row indices
static int g_hover_x, g_hover_y;   // where the pointer is, for the row's x
enum { HOVER_SWITCH = 1000, HOVER_SETTINGS, HOVER_CLEAR, HOVER_FOR_MENU, HOVER_FOR0 };   // + 0..2 for the three durations

static const char *const FOR_KEYS[3]   = { "1h", "4h", "off" };
static const char *const FOR_LABELS[3] = { "For 1 hour", "For 4 hours", "Until turned off" };

// --- settings ------------------------------------------------------------

static void read_settings(void) {
    char v[16];
    g_dnd = usetting_get(SET_DND, v, sizeof v) && k_strcmp(v, "on") == 0;
    char u[24];
    g_until = wm_conf_get(NOTIFY_CONF, "dnd_until", u, sizeof u) ? strtol(u, 0, 10) : 0;
    if (!usetting_get(SET_FOR, g_for, sizeof g_for)) k_strlcpy(g_for, "1h", sizeof g_for);
}

int wm_notify_dnd(void) { return g_dnd; }

// When it lifts, from now and `dnd_for` -- written whenever it is
// switched on, from here, Settings or `config`, so it is never stale.
static void write_until(int on) {
    long until = 0;
    if (on) {
        long now = (long)time(0);
        if (!k_strcmp(g_for, "1h")) until = now + 3600;
        else if (!k_strcmp(g_for, "4h")) until = now + 4 * 3600;
    }
    char u[24];
    snprintf(u, sizeof u, "%ld", until);
    wm_conf_set(NOTIFY_CONF, "dnd_until", u);
    g_until = until;
}


// The write lands on the worker (wm_conf.h): the switch shows what was asked
// now, and the registry is read back once the write has taken.
static void dnd_written(int rc, void *ctx) {
    (void)rc; (void)ctx;
    read_settings();
    badge();
    if (calendar_open) damage();
}

static void set_dnd(int on) {
    write_until(on);
    g_dnd = on;
    wm_setting_set(SET_DND, on ? "on" : "off", dnd_written, 0);
    wm_logf("notify: do not disturb %s%s\n", on ? "on" : "off", on && g_until ? " for a while" : "");
}

// The app's own setting, keyed by its name made fit for a key (a person's
// name has spaces). An app is written down the first time it notifies, so
// System Settings can list every one.
static void app_key(const char *app, char *out, int cap) {
    int n = 0;
    for (const char *p = "app."; *p && n < cap - 1; p++) out[n++] = *p;
    for (const char *p = app; *p && n < cap - 1; p++) {
        char c = *p;
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                 c == '.' || c == '-' || c == '_';
        out[n++] = ok ? c : '_';
    }
    out[n] = 0;
}

enum { POLICY_ON, POLICY_QUIET, POLICY_OFF };
static int policy_of(const char *app) {
    char key[WIN_NOTIFY_APP_MAX + 4], v[16];
    app_key(app, key, sizeof key);
    if (!key[4]) return POLICY_ON;
    if (!wm_conf_get(NOTIFY_CONF, key, v, sizeof v)) {
        wm_conf_set(NOTIFY_CONF, key, "on");
        return POLICY_ON;
    }
    return !k_strcmp(v, "off") ? POLICY_OFF : !k_strcmp(v, "quiet") ? POLICY_QUIET : POLICY_ON;
}

// --- history -----------------------------------------------------------------

static int unread_count(void) {
    int n = 0;
    for (int i = 0; i < g_nrows; i++) n += g_rows[i].unread;
    return n;
}

// The clock's mark: the bell-slash while Do not disturb is on, a dot for
// unread. Under Do not disturb the slash wins even with unread rows --
// GNOME's top bar does the same: the person asked not to be told.
static void badge(void) {
    tray_set_clock_mark(g_dnd ? TRAY_CLOCK_DND : unread_count() ? TRAY_CLOCK_UNREAD : TRAY_CLOCK_NONE);
}

static void drop_row(int i) {
    free(g_rows[i].target);
    for (int k = i; k < g_nrows - 1; k++) g_rows[k] = g_rows[k + 1];
    g_nrows--;
}

static int row_of(uint32_t id) {
    for (int i = 0; i < g_nrows; i++) if (g_rows[i].id == id) return i;
    return -1;
}

static uint32_t add_row(const struct nf_note *n, uint32_t id) {
    if (g_nrows >= HISTORY_MAX) {
        wm_logf("notify: history full at %d -- the oldest goes\n", HISTORY_MAX);
        drop_row(0);
    }
    if (!UGROW(g_rows, g_cap, g_nrows + 1)) {
        wm_logf("notify: out of memory -- not kept in the history\n");
        return 0;
    }
    struct nf_row *r = &g_rows[g_nrows++];
    k_memset(r, 0, sizeof *r);
    r->id = id ? id : g_next_id++;
    k_strlcpy(r->app, n->app ? n->app : "Notification", sizeof r->app);
    k_strlcpy(r->icon, n->icon ? n->icon : "tray-bell", sizeof r->icon);
    k_strlcpy(r->title, n->title ? n->title : "", sizeof r->title);
    k_strlcpy(r->body, n->body ? n->body : "", sizeof r->body);
    r->when = time(0);
    r->kind = n->target_kind;
    if (n->target && n->target[0]) {
        size_t l = k_strlen(n->target) + 1;
        r->target = malloc(l);
        if (r->target) k_memcpy(r->target, n->target, l);
        else r->kind = NF_TARGET_NONE;
    }
    r->pid = n->pid;
    r->cid = n->cid;
    r->unread = !calendar_open;   // the card is open: seen as it arrives
    return r->id;
}

int wm_notify_note(const struct nf_note *n, uint32_t *hist) {
    *hist = 0;
    const char *app = n->app ? n->app : "Notification";
    int critical = n->urgency == WIN_NOTIFY_URGENCY_CRITICAL;
    int policy = policy_of(app);
    if (policy == POLICY_OFF && !critical) {
        wm_logf("notify: %s is off -- \"%s\" not shown\n", app, n->title ? n->title : "");
        return 0;
    }
    if (!n->transient) *hist = add_row(n, 0);
    badge();
    if (calendar_open) damage();
    int show = critical || (!g_dnd && policy == POLICY_ON);
    ulogf("wm: notify %s \"%s\" %s\n", app, n->title ? n->title : "",
          show ? "shown" : g_dnd ? "held (do not disturb)" : "held (quiet)");
    return show;
}

void wm_notify_forget(uint32_t hist) {
    int i = hist ? row_of(hist) : -1;
    if (i < 0) return;
    drop_row(i);
    badge();
    if (calendar_open) damage();
}

void wm_notify_answer(int pid, uint32_t id, int action) {
    if (pid <= 0 || !id) return;
    struct win_event ev;
    k_memset(&ev, 0, sizeof ev);
    ev.type = WIN_EV_NOTIFY;
    ev.a = (int32_t)id;
    ev.b = action;
    wm_client_push_event(pid, &ev);
}

// --- the server half -----------------------------------------------------

// One notification being assembled per sender; grown on demand.
struct nf_asm {
    int pid;
    char app[WIN_NOTIFY_APP_MAX], icon[WIN_NOTIFY_ICON_MAX];
    char title[WIN_NOTIFY_TITLE_MAX], body[WIN_NOTIFY_BODY_MAX];
    char action[WIN_NOTIFY_ACTIONS][WIN_NOTIFY_ACTION_MAX];
};
static struct nf_asm *g_asm;
static int g_nasm, g_asm_cap;

static struct nf_asm *asm_of(int pid, int make) {
    for (int i = 0; i < g_nasm; i++) if (g_asm[i].pid == pid) return &g_asm[i];
    if (!make || !UGROW(g_asm, g_asm_cap, g_nasm + 1)) return 0;
    struct nf_asm *a = &g_asm[g_nasm++];
    k_memset(a, 0, sizeof *a);
    a->pid = pid;
    return a;
}

static void asm_done(int pid) {
    for (int i = 0; i < g_nasm; i++)
        if (g_asm[i].pid == pid) { g_asm[i] = g_asm[--g_nasm]; return; }
}

// Appends a piece; a field past its bound is CUT, never refused (the
// sender cut between characters already, so this only ever trims a
// misbehaving one).
static void append(char *dst, int cap, const char *piece) {
    int l = (int)k_strlen(dst);
    if (l < cap - 1) k_strlcpy(dst + l, piece, (size_t)(cap - l));
}

static uint32_t post(int pid, struct nf_asm *a, int flags, uint32_t replaces) {
    if (!a->title[0]) return 0;
    // A sender may name its own icon; otherwise the app's, by its window.
    const char *icon = a->icon[0] ? a->icon : 0;
    if (!icon) {
        for (int i = 0; i < window_count; i++)
            if (windows[i]->client_pid == pid && !windows[i]->popup) { icon = wm_window_icon_name(i); break; }
    }
    // REPLACED IN PLACE: the old card and row go, and the new one takes
    // their id, so the sender's answer still names it.
    uint32_t id = 0;
    if (replaces) {
        int r = row_of(replaces);
        if (r >= 0 && g_rows[r].pid == pid) { id = replaces; drop_row(r); }
        crash_notice_drop_client(pid, replaces);
    }
    if (!id) id = g_next_id++;
    const char *acts[WIN_NOTIFY_ACTIONS];
    int nact = 0;
    for (int k = 0; k < WIN_NOTIFY_ACTIONS; k++) if (a->action[k][0]) acts[nact++] = a->action[k];
    crash_notice_client(pid, id, a->app[0] ? a->app : "Notification", icon, a->title, a->body,
                        acts, nact, flags & WIN_NOTIFY_URGENCY_MASK, (flags & WIN_NOTIFY_F_TRANSIENT) != 0);
    return id;
}

int wm_notify_piece(int pid, int a, int b, int c, const char *text, int *reply) {
    int field = a & 0xff;
    if (field == WIN_NOTIFY_FIELD_END) {
        struct nf_asm *as = asm_of(pid, 1);
        *reply = as ? (int)post(pid, as, b, (uint32_t)c) : 0;
        asm_done(pid);
        return 1;
    }
    struct nf_asm *as = asm_of(pid, 1);
    if (!as) return 0;
    if (field == WIN_NOTIFY_FIELD_APP) append(as->app, sizeof as->app, text);
    else if (field == WIN_NOTIFY_FIELD_ICON) append(as->icon, sizeof as->icon, text);
    else if (field == WIN_NOTIFY_FIELD_TITLE) append(as->title, sizeof as->title, text);
    else if (field == WIN_NOTIFY_FIELD_BODY) append(as->body, sizeof as->body, text);
    else if (field >= WIN_NOTIFY_FIELD_ACTION && field < WIN_NOTIFY_FIELD_ACTION + WIN_NOTIFY_ACTIONS)
        append(as->action[field - WIN_NOTIFY_FIELD_ACTION], WIN_NOTIFY_ACTION_MAX, text);
    return 0;
}

void wm_notify_close_request(int pid, uint32_t id) {
    int r = row_of(id);
    if (r >= 0 && g_rows[r].pid == pid) wm_notify_forget(id);
    crash_notice_drop_client(pid, id);
}

// --- the tray item and its poll ------------------------------------------

void wm_notify_tray_init(void) {
    read_settings();
    g_seen_gen = wm_setting_generation();
    badge();
}

void wm_notify_poll(void) {
    uint32_t gen = wm_setting_generation();
    if (gen != g_seen_gen) {
        g_seen_gen = gen;
        int was = g_dnd;
        read_settings();
        if (was != g_dnd) {
            write_until(g_dnd);   // switched elsewhere: it lasts from now
            badge();
            if (calendar_open) damage();
        }
    }
    // DO NOT DISTURB LIFTS ON ITS OWN when its hour is up.
    if (g_dnd && g_until && (long)time(0) >= g_until) {
        set_dnd(0);
        badge();
        if (calendar_open) damage();
    }
}

// --- the clock card's panel -------------------------------------------------
//
// calendar_popup.c owns the card and its column; this draws and answers
// for the notifications in the rect it is handed. Its foot band is the
// card's (the calendar's link band), so the two links share one line.

struct nf_geom {
    int x, y, w, h;
    int pad, head_h, row_h, rows_y, nshow;   // rows drawn: the newest that fit
    int clr_x, clr_y, clr_w, clr_h;
    int link_y, link_h;                       // the card's foot band
    struct uui_capsule dnd;                   // Do not disturb, above the band
    int menu_x, menu_y, menu_w, menu_row;     // the durations, open over the rows
};

static int g_menu;                 // the durations menu is open

int wm_notify_panel_w(void) { return wm_flyout_column_w(); }

static void dnd_status(char *out, int cap) {
    if (!g_dnd) { k_strlcpy(out, "Off", (size_t)cap); return; }
    if (!g_until) { k_strlcpy(out, "Until turned off", (size_t)cap); return; }
    struct tm tm;
    time_t u = (time_t)g_until;
    localtime_r(&u, &tm);
    char t[16];
    udate_format_tm(t, sizeof t, &tm, UDATE_TIME);
    snprintf(out, (size_t)cap, "Until %s", t);
}

static char g_dnd_status[32];

static void geometry(struct nf_geom *g, int x, int y, int w, int h, int foot_h) {
    k_memset(g, 0, sizeof *g);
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
    g->dnd.on = g_dnd;
    g->dnd.chevron = 1;
    g->dnd.hovered = g_hover == HOVER_SWITCH ? UUI_CAPSULE_BODY : g_hover == HOVER_FOR_MENU ? UUI_CAPSULE_CHEVRON : 0;
    int cw, chh;
    uui_capsule_natural_size(&g->dnd, &cw, &chh);
    uui_capsule_set_geometry(&g->dnd, x + m.pad, g->link_y - m.vpad - chh, w - 2 * m.pad);

    g->rows_y = y + g->head_h;
    int room = g->dnd.y - m.vpad - g->rows_y;
    int fit = room > 0 ? room / g->row_h : 0;   // a short card shows none rather than overlap
    g->nshow = g_nrows < fit ? g_nrows : fit;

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

static void damage(void) { calendar_damage(); }
void wm_notify_damage(void) { damage(); }

void wm_notify_panel_opened(void) {
    g_hover = -1;
    g_menu = 0;
    for (int i = 0; i < g_nrows; i++) g_rows[i].unread = 0;   // seen
    badge();
}

void wm_notify_panel_closed(void) { g_hover = -1; g_menu = 0; }

// The row drawn at slot k is the k-th NEWEST.
static int row_index(int k) { return g_nrows - 1 - k; }

static int row_at(const struct nf_geom *g, int mx, int my) {
    if (mx < g->x || mx >= g->x + g->w || my < g->rows_y) return -1;
    int k = (my - g->rows_y) / g->row_h;
    return k < g->nshow ? k : -1;
}

static int close_box(const struct nf_geom *g, int k, int *x, int *y, int *s) {
    *s = ugfx_char_h() + 4;
    *x = g->x + g->w - g->pad - *s;
    *y = g->rows_y + k * g->row_h + (g->row_h - *s) / 2;
    return 1;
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

static void act_on(int i) {
    struct nf_row r = g_rows[i];
    g_rows[i].target = 0;           // the copy owns it now
    drop_row(i);
    badge();
    if (r.kind == NF_TARGET_FILE && r.target) {
        int pid = uopen_spawn(r.target);
        if (pid > 0) wm_track_launched(pid);
    } else if (r.kind == NF_TARGET_REPORT && r.target) {
        char args[300];
        snprintf(args, sizeof args, "--report %s", r.target);
        wm_spawn("/bin/wm/apps/crashreports", args, 0, 0);
    } else if (r.kind == NF_TARGET_CLIENT) {
        wm_notify_answer(r.pid, r.cid, WIN_NOTIFY_CLICKED);
        crash_notice_drop_client(r.pid, r.cid);
    }
    free(r.target);
}

static void clear_all(void) {
    // Clearing answers nobody: a client's notification CLOSED, as KDE's
    // Clear All closes each one.
    for (int i = 0; i < g_nrows; i++)
        if (g_rows[i].kind == NF_TARGET_CLIENT) wm_notify_answer(g_rows[i].pid, g_rows[i].cid, WIN_NOTIFY_CLOSED);
    while (g_nrows) drop_row(g_nrows - 1);
    badge();
}

int wm_notify_panel_click(int x, int y, int w, int h, int foot_h, int mx, int my) {
    struct nf_geom g;
    geometry(&g, x, y, w, h, foot_h);
    // THE MENU IS A LIGHT-DISMISS POPUP over the rows: a pick turns Do not
    // disturb on for that long (KDE's and macOS's menus do), anywhere
    // else in the panel only closes it.
    if (g_menu) {
        int k = menu_row_at(&g, mx, my);
        g_menu = 0;
        if (k >= 0 && k < 3) {
            wm_setting_set(SET_FOR, FOR_KEYS[k], 0, 0);
            k_strlcpy(g_for, FOR_KEYS[k], sizeof g_for);
            set_dnd(1);
            badge();
        }
        damage();
        return 1;   // a dismissing click only dismisses: never the calendar's too
    }
    if (!uui_hit(x, y, w, h, mx, my)) return 0;
    int part = uui_capsule_hit(&g.dnd, mx, my);
    if (part == UUI_CAPSULE_CHEVRON) { g_menu = 1; damage(); return 1; }
    if (part == UUI_CAPSULE_BODY) { set_dnd(!g_dnd); badge(); damage(); return 1; }
    if (uui_hit(g.clr_x, g.clr_y, g.clr_w, g.clr_h, mx, my)) {
        if (g_nrows) { clear_all(); damage(); }
        return 1;
    }
    if (link_hit(&g, mx, my)) {
        wm_spawn("/bin/wm/system/settings", "desktop.notifications.dnd", 0, 0);
        return 2;
    }
    int k = row_at(&g, mx, my);
    if (k >= 0) {
        int i = row_index(k);
        int bx, by, bs;
        close_box(&g, k, &bx, &by, &bs);
        if (uui_hit(bx, by, bs, bs, mx, my)) {
            if (g_rows[i].kind == NF_TARGET_CLIENT)
                wm_notify_answer(g_rows[i].pid, g_rows[i].cid, WIN_NOTIFY_CLOSED);
            drop_row(i);
            badge();
            damage();
            return 1;
        }
        act_on(i);
        return 2;
    }
    return 1;   // inert, but ours
}

int wm_notify_panel_hover(int x, int y, int w, int h, int foot_h, int mx, int my) {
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
    int bx, by, bs;
    int on_x = hv >= 0 && hv < 1000 && close_box(&g, hv, &bx, &by, &bs) && uui_hit(bx, by, bs, bs, mx, my);
    return hv < 0 ? 0 : hv * 2 + 1 + on_x;
}

int wm_notify_panel_menu_open(void) { return g_menu; }

int wm_notify_panel_key(int key) {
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

void wm_notify_panel_draw(int x, int y, int w, int h, int foot_h) {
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
    wm_flyout_button(g.clr_x, g.clr_y, "Clear all", 0, 1, g_hover == HOVER_CLEAR, g_nrows == 0);

    // Dimmed against the panel it sits on (the calendar's ground), as the
    // calendar's own dim text is -- not the flyouts' popup ground.
    uint32_t dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    if (!g_nrows) {
        const char *none = "No notifications";
        ugfx_draw_string(s, x + (w - ugfx_text_width(none)) / 2,
                         g.rows_y + (g.dnd.y - g.rows_y - ugfx_char_h()) / 2, none, dim, UGFX_TRANSPARENT);
    }
    int isz = ugfx_char_h() + ugfx_char_h() / 2;
    for (int k = 0; k < g.nshow; k++) {
        const struct nf_row *r = &g_rows[row_index(k)];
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
        when_text(r->when, when, sizeof when);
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

    // The link, in the card's foot band (calendar_popup.c draws the band).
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

    // The durations, last: a small menu over the rows.
    if (g_menu) {
        int mh = 3 * g.menu_row + m.vpad;
        int r = ugfx_char_h() / 2;
        wm_shadow_draw(g.menu_x, g.menu_y, g.menu_w, mh, r, WM_SHADOW_POPUP);
        uui_fill_round_rect(s, g.menu_x, g.menu_y, g.menu_w, mh, r, uui_popup_border());
        uui_fill_round_rect(s, g.menu_x + 1, g.menu_y + 1, g.menu_w - 2, mh - 2, r - 1, uui_popup_bg());
        for (int k = 0; k < 3; k++) {
            int ry = g.menu_y + m.vpad / 2 + k * g.menu_row;
            int cur = g_dnd && !k_strcmp(g_for, FOR_KEYS[k]);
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

int wm_notify_state(int *unread, int *dnd, int *open, int *rx, int *ry, int *rw, int *rh,
                    int sw[4], int chev[4], int clear[4], int button[4], int menu[4],
                    struct wm_notify_row_info *out, int max) {
    struct calendar_geom cg;
    calendar_geometry(&cg);
    struct nf_geom g;
    geometry(&g, cg.nf_x, cg.nf_y, cg.nf_w, cg.nf_h, cg.link_h);
    *unread = unread_count();
    *dnd = g_dnd;
    *open = calendar_open;
    *rx = *ry = *rw = *rh = 0;
    if (calendar_open) { *rx = g.x; *ry = g.y; *rw = g.w; *rh = g.h; }
    int cx, cw;
    uui_capsule_chevron_rect(&g.dnd, &cx, &cw);
    sw[0] = g.dnd.x; sw[1] = g.dnd.y; sw[2] = g.dnd.w - cw; sw[3] = g.dnd.h;
    chev[0] = cx; chev[1] = g.dnd.y; chev[2] = cw; chev[3] = g.dnd.h;
    clear[0] = g.clr_x; clear[1] = g.clr_y; clear[2] = g.clr_w; clear[3] = g.clr_h;
    if (!tray_clock_rect(&button[0], &button[1], &button[2], &button[3]))
        button[0] = button[1] = button[2] = button[3] = 0;
    struct wm_flyout_metrics m;
    wm_flyout_metrics(&m);
    menu[0] = g_menu ? g.menu_x : 0;
    menu[1] = g_menu ? g.menu_y + m.vpad / 2 : 0;
    menu[2] = g_menu ? g.menu_w : 0;
    menu[3] = g_menu ? g.menu_row : 0;   // one row's height; three rows from menu[1]
    int n = 0;
    for (int i = g_nrows - 1; i >= 0 && n < max; i--, n++) {
        int k = g_nrows - 1 - i;
        out[n].id = g_rows[i].id;
        out[n].app = g_rows[i].app;
        out[n].title = g_rows[i].title;
        out[n].body = g_rows[i].body;
        int shown = calendar_open && k < g.nshow;
        out[n].x = shown ? g.x : 0;
        out[n].y = shown ? g.rows_y + k * g.row_h : 0;
        out[n].w = shown ? g.w : 0;
        out[n].h = shown ? g.row_h : 0;
        out[n].cx = out[n].cy = out[n].cs = 0;
        if (shown) close_box(&g, k, &out[n].cx, &out[n].cy, &out[n].cs);
    }
    return n;
}
