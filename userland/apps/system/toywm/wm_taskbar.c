// The taskbar strip's geometry, its settings and what its buttons do to a
// window -- see wm_taskbar.h. The buttons themselves are the desktop
// shell's (deskshell's taskbar*.c), which asks for each of these.
#include "wm_watch.h" // taskbar_poll_config()'s change counter
#include "wm_internal.h"
#include "wm_shellbar.h"
#include "wm_taskbar.h"
#include "base/usetting.h" // the MERGED registry -- see setting_get()
#include "wm_anim.h"
#include "wm_tray.h"
#include "context_menu.h"
#include "ui/uui.h"
#include "kapi.h"
#include "rt/sys.h"
#include "wm_conf.h"   // struct setting_msg, SETTING_OP_*
#include "wm_peek.h"
#include "wm_overlay.h"   // wm_popup_place()
#include "wm_shadow.h"
#include "ui/utheme.h"
#include "close_batch.h"   // taskbar_close_app()
#include "base/ugrow.h"
#include "wm_log.h"
#include "base/ustartstore.h"  // the pinned apps
#include "base/uappreg.h"
#include "wm_winview.h"

int taskbar_default_h(void) { return TASKBAR_H_DEFAULT; }

// A labelled button's padding either side and its icon's gap, as the shell's
// strip draws one (deskshell's taskbar.h): the wide column's minimum below is
// a row of them, and the shell is told the answer (WIN_STRIP_WIDE).
#define TB_PAD      ugfx_px(12)
#define TB_ICON_GAP ugfx_px(8)

// --- style, theme and the panel's geometry ------------------------------

static enum taskbar_buttons g_buttons = TASKBAR_BUTTONS_LABELLED;
static enum taskbar_combine g_combine = TASKBAR_COMBINE_FULL;
static int g_float;
static int g_locked = 1;   // `desktop.taskbar.locked`: the edge does not resize
static int g_align_center;
static int g_start_center;
static int g_dark = 1;
static int g_bar_h = TASKBAR_H_DEFAULT;
static int g_col_w = TASKBAR_W_DEFAULT;   // `desktop.taskbar.width`, scaled
// A DRAGGED THICKNESS (wm_taskbar_resize.c), or one just written and not
// yet read back: a column's width when `g_live_vert`, else a row's height.
static int g_live, g_live_vert, g_live_pending;
static int g_deflated;   // a floating panel filling its band, see below
static int g_config_primed;   // taskbar_poll_config() has read the settings once

enum taskbar_buttons taskbar_buttons(void) { return g_buttons; }
int taskbar_col_w(void) { return g_live && g_live_vert ? g_live : g_col_w; }

// The narrowest WIDE column: a labelled row's padding, its icon, and room
// for a few characters of the name -- less than that and a label would
// be an icon and a letter. Measured from the row's own metrics, so it
// moves with the height (the icon) and the font.
int taskbar_wide_min(void) {
    int inset = g_bar_h / 12 < 2 ? 2 : g_bar_h / 12;
    int per = ugfx_char_advance('n');
    if (per <= 0) per = ugfx_char_w();
    return 2 * inset + 2 * TB_PAD + g_bar_h / 2 + TB_ICON_GAP + 6 * per;
}

int taskbar_wide_column(void) { return taskbar_vertical() && taskbar_col_w() >= taskbar_wide_min(); }
int taskbar_rows(void) { return g_buttons == TASKBAR_BUTTONS_LABELLED && taskbar_wide_column(); }
// A narrow column has no room for a label: its buttons are icons, whatever the setting.
int taskbar_icons_only(void) {
    return g_buttons == TASKBAR_BUTTONS_ICONS || (taskbar_vertical() && !taskbar_rows());
}
enum taskbar_combine taskbar_combine(void) { return g_combine; }
int taskbar_align_centered(void) { return g_align_center; }
int taskbar_dark(void) { return g_dark; }
int taskbar_bar_h(void) { return g_bar_h; }
int taskbar_float_on(void) { return g_float; }
int taskbar_locked(void) { return g_locked; }
int taskbar_start_centered(void) { return g_start_center; }
int taskbar_floating(void) { return g_float && !g_deflated; }

static struct taskbar_palette g_pal;
static int g_pal_for = -1;   // which theme g_pal holds; -1 = not yet filled

static uint32_t hex(uint32_t rgb) {
    return ugfx_rgb((uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb);
}

// FILLED AT RUNTIME, as utheme's is: ugfx_rgb() knows the surface's
// pixel format and a static initialiser cannot.
const struct taskbar_palette *taskbar_palette(void) {
    if (g_pal_for == g_dark) return &g_pal;
    struct taskbar_palette *p = &g_pal;
    uint32_t accent = UTHEME_ACCENT;
    if (g_dark) {
        p->bar_rgb = 0x1E1E22; p->edge_rgb = 0x2E2E35;
        p->focus = hex(0x383842);
        p->focus_edge = 0;
        p->text_rgb = 0xE6E6E6; p->dim = hex(0x9C9CA6);
        p->running = hex(0x8A8A94);
        p->accent = ugfx_blend(accent, hex(0xFFFFFF), 77);
    } else {
        p->bar_rgb = 0xECECEC; p->edge_rgb = 0xCDCDD2;
        p->focus = hex(0xFFFFFF);
        p->focus_edge = hex(0xC8C8D0);
        p->text_rgb = 0x141414; p->dim = hex(0x62626A);
        p->running = hex(0x8C8C96);
        p->accent = accent;
    }
    p->bar = hex(p->bar_rgb);
    p->edge = hex(p->edge_rgb);
    p->text = hex(p->text_rgb);
    // Derived, never picked: uui_state_bg() lightens a dark ground and
    // darkens a light one, as every control's hover does.
    p->hover = uui_state_bg(p->bar, UUI_STATE_HOVER);
    g_pal_for = g_dark;
    return p;
}

static enum taskbar_edge g_edge = TASKBAR_EDGE_BOTTOM;
enum taskbar_edge taskbar_edge(void) { return g_edge; }
int taskbar_vertical(void) { return g_edge == TASKBAR_EDGE_LEFT || g_edge == TASKBAR_EDGE_RIGHT; }

void taskbar_band(struct urect *r) {
    int t = taskbar_thick, o = taskbar_slide();   // slid off its edge while auto-hidden
    switch (g_edge) {
    case TASKBAR_EDGE_TOP:   r->x = 0; r->y = -o; r->w = screen_w; r->h = t; break;
    case TASKBAR_EDGE_LEFT:  r->x = -o; r->y = 0; r->w = t; r->h = screen_h; break;
    case TASKBAR_EDGE_RIGHT: r->x = screen_w - t + o; r->y = 0; r->w = t; r->h = screen_h; break;
    default:                 r->x = 0; r->y = screen_h - t + o; r->w = screen_w; r->h = t; break;
    }
}

int taskbar_band_hit(int mx, int my) {
    struct urect r;
    taskbar_band(&r);
    return uui_hit(r.x, r.y, r.w, r.h, mx, my);
}

void taskbar_slice_rect(int pos, int len, int *x, int *y, int *w, int *h) {
    struct urect r;
    taskbar_band(&r);
    if (taskbar_vertical()) { *x = r.x; *y = pos; *w = r.w; *h = len; }
    else                    { *x = pos; *y = r.y; *w = len; *h = r.h; }
}

void taskbar_menu_anchor(int pos, int *x, int *y) {
    struct urect r;
    taskbar_band(&r);
    switch (g_edge) {
    case TASKBAR_EDGE_TOP:   *x = pos; *y = r.y + r.h; break;
    case TASKBAR_EDGE_LEFT:  *x = r.x + r.w; *y = pos; break;
    case TASKBAR_EDGE_RIGHT: *x = r.x; *y = pos; break;
    default:                 *x = pos; *y = r.y; break;
    }
}

// The screen less `t` pixels on the strip's edge.
static void screen_less(int t, struct urect *r) {
    r->x = 0; r->y = 0; r->w = screen_w; r->h = screen_h;
    switch (g_edge) {
    case TASKBAR_EDGE_TOP:   r->y = t; r->h -= t; break;
    case TASKBAR_EDGE_LEFT:  r->x = t; r->w -= t; break;
    case TASKBAR_EDGE_RIGHT: r->w -= t; break;
    default:                 r->h -= t; break;
    }
}

void wm_workarea(struct urect *r) { screen_less(taskbar_reserved(), r); }
void wm_dock_area(struct urect *r) { screen_less(taskbar_thick, r); }

void wm_damage_workarea(void) {
    struct urect r;
    wm_workarea(&r);
    wm_damage_rect(r.x, r.y, r.w, r.h);
}

void taskbar_popup_place(int pos, int len, int w, int h, int lift, int *x, int *y) {
    struct urect a;
    wm_dock_area(&a);
    int cx = pos + len / 2 - w / 2, cy = pos + len / 2 - h / 2;
    switch (g_edge) {
    case TASKBAR_EDGE_TOP:   wm_popup_place(cx, a.y + lift, w, h, x, y); break;
    case TASKBAR_EDGE_LEFT:  wm_popup_place(a.x + lift, cy, w, h, x, y); break;
    case TASKBAR_EDGE_RIGHT: wm_popup_place(a.x + a.w - lift - w, cy, w, h, x, y); break;
    default:                 wm_popup_place(cx, a.y + a.h - lift - h, w, h, x, y); break;
    }
}

void taskbar_geom(struct taskbar_geom *g) {
    struct urect band;
    taskbar_band(&band);
    int vert = taskbar_vertical();
    g->px = band.x; g->py = band.y; g->pw = band.w; g->ph = band.h;
    g->radius = 0;
    if (taskbar_floating()) {
        // Off every screen edge by the gap: the band already holds the
        // gap on its own edge, so the panel is the bar's thickness at
        // the band's inner side.
        int gap = TASKBAR_FLOAT_GAP;
        if (vert) {
            g->py = gap; g->ph = screen_h - 2 * gap; g->pw = taskbar_col_w();
            if (g_edge == TASKBAR_EDGE_LEFT) g->px = band.x + gap;
        } else {
            g->px = gap; g->pw = screen_w - 2 * gap; g->ph = g_bar_h;
            if (g_edge == TASKBAR_EDGE_TOP) g->py = band.y + gap;
        }
        // Plasma's proportion -- half the line height -- the radius
        // this desktop's windows already use.
        g->radius = ugfx_char_h() / 2;
    }
    int across = vert ? g->pw : g->ph;
    if (g->radius > across / 2) g->radius = across / 2;
    int inset = g_bar_h / 12;             // 4 at the 48px default
    if (inset < 2) inset = 2;
    // A row's buttons are as long along a column as they are thick
    // across a row; the column's width is its own (struct taskbar_geom).
    g->btn_h = g->btn_w = g_bar_h - 2 * inset;
    if (vert) g->btn_w = g->pw - 2 * inset;
    g->btn_y = g->py + (g->ph - g->btn_h) / 2;
    g->btn_x = g->px + (g->pw - g->btn_w) / 2;
    // Nested corners stay concentric: the panel's radius less the inset.
    g->btn_r = g->radius > inset ? g->radius - inset : 4;
}

// A floating panel DEFLATES while any window is maximized -- the one
// case where a gap under the panel would be a strip of wallpaper
// between the window and the bar. Asked once a frame (taskbar_poll_config)
// so the drawing and the hit tests of one frame agree.
static int want_deflated(void) {
    for (int i = 0; i < window_count; i++)
        if (windows[i]->state == WIN_MAXIMIZED && !windows[i]->popup) return 1;
    return 0;
}

// The band, and the shadow a floating panel casts above it.
static void damage_strip(void) {
    wm_winview_dirty();   // whatever the strip shows, the shell's list shows
    int m = wm_shadow_margin();
    struct urect r;
    taskbar_band(&r);
    WM_REDRAW();
    wm_damage_rect(r.x - m, r.y - m, r.w + 2 * m, r.h + 2 * m);
}

void taskbar_damage(void) { damage_strip(); }

void taskbar_thick_set(int t, int pending) {
    g_live_pending = pending;
    // 0: the write has taken, or not -- the next poll reads the setting
    // and lets the live value go, relaying only if the two differ.
    if (!t) { g_config_primed = 0; return; }
    if (t == g_live && g_live_vert == taskbar_vertical()) return;
    damage_strip();   // where it was
    g_live = t;
    g_live_vert = taskbar_vertical();
    if (!g_live_vert) g_bar_h = t;   // a row's height is the bar's, which everything reads
    taskbar_thick = t + (g_float ? TASKBAR_FLOAT_GAP : 0);
    damage_strip();
}

// **THROUGH usetting_get(), NOT sys_setting().** These settings are
// DECLARED by files in /usr/share/settings rather than registered in the
// kernel, so the syscall does not know them -- it answers for the
// kernel's half alone, and asking it reads every one of them as unset.
static void setting_get(const char *name, struct setting_msg *msg) {
    for (unsigned i = 0; i < sizeof *msg; i++) ((uint8_t *)msg)[i] = 0;
    if (!usetting_get(name, msg->value, sizeof msg->value)) msg->value[0] = 0;
}

// `desktop.taskbar.height` as the registry answers it, or the default
// if the registry could not be asked. The registry bounds a WRITTEN
// value; the clamp here covers a hand-edited file, since a 4px strip
// has no button left to recover from.
static int read_height(void) {
    struct setting_msg msg;
    setting_get("desktop.taskbar.height", &msg);
    int64_t v;
    if (!msg.value[0] || !k_parse_i64(msg.value, &v)) return ugfx_px(taskbar_default_h());
    if (v < TASKBAR_H_MIN) v = TASKBAR_H_MIN;
    if (v > TASKBAR_H_MAX) v = TASKBAR_H_MAX;
    return ugfx_px((int)v);   // the setting is the height at 100%
}

// `desktop.taskbar.width`, the same way: clamped, then scaled.
static int read_width(void) {
    struct setting_msg msg;
    setting_get("desktop.taskbar.width", &msg);
    int64_t v;
    if (!msg.value[0] || !k_parse_i64(msg.value, &v)) v = TASKBAR_W_DEFAULT;
    if (v < TASKBAR_W_MIN) v = TASKBAR_W_MIN;
    if (v > TASKBAR_W_MAX) v = TASKBAR_W_MAX;
    return ugfx_px((int)v);
}


// The scale moved (fontd's beacon, after the config write the poll
// already saw): the height and every gap are re-read now.
void taskbar_rescale(void) {
    g_config_primed = 0;
    taskbar_poll_config();
}

void taskbar_poll_config(void) {
    int defl = g_float && want_deflated();
    if (defl != g_deflated) {
        g_deflated = defl;
        damage_strip();
    }
    static uint64_t seen_gen;
    uint64_t gen = wm_watch_config_gen();
    if (g_config_primed && gen == seen_gen) return;
    seen_gen = gen;
    g_config_primed = 1;

    // THE HEIGHT FIRST, because everything below the strip moves with
    // it: the desktop grid, every maximized window, the Start menu's
    // anchor. wm_layout_changed() re-derives all of that, the same walk
    // a screen-size change makes.
    struct setting_msg msg;
    setting_get("desktop.taskbar.buttons", &msg);
    enum taskbar_buttons buttons = k_strcmp(msg.value, "icons") == 0
        ? TASKBAR_BUTTONS_ICONS : TASKBAR_BUTTONS_LABELLED;
    setting_get("desktop.taskbar.align", &msg);
    int ac = k_strcmp(msg.value, "center") == 0;
    setting_get("desktop.taskbar.float", &msg);
    int fl = k_strcmp(msg.value, "on") == 0;
    setting_get("desktop.taskbar.locked", &msg);
    g_locked = k_strcmp(msg.value, "off") != 0;   // locked unless it says otherwise, as Default= does
    setting_get("desktop.start.position", &msg);
    int sc = k_strcmp(msg.value, "center") == 0;
    setting_get("desktop.taskbar.theme", &msg);
    int dark = k_strcmp(msg.value, "light") != 0;
    // Every value named, the default included (see start_button below).
    setting_get("desktop.taskbar.combine", &msg);
    enum taskbar_combine combine =
        k_strcmp(msg.value, "always") == 0 ? TASKBAR_COMBINE_ALWAYS :
        k_strcmp(msg.value, "never") == 0  ? TASKBAR_COMBINE_NEVER : TASKBAR_COMBINE_FULL;
    setting_get("desktop.taskbar.position", &msg);
    enum taskbar_edge edge = k_strcmp(msg.value, "top") == 0   ? TASKBAR_EDGE_TOP :
                             k_strcmp(msg.value, "left") == 0  ? TASKBAR_EDGE_LEFT :
                             k_strcmp(msg.value, "right") == 0 ? TASKBAR_EDGE_RIGHT : TASKBAR_EDGE_BOTTOM;
    setting_get("desktop.taskbar.visibility", &msg);
    enum taskbar_visibility vis = k_strcmp(msg.value, "autohide") == 0 ? TASKBAR_VIS_AUTOHIDE :
                                  k_strcmp(msg.value, "dodge") == 0    ? TASKBAR_VIS_DODGE : TASKBAR_VIS_SHOW;
    // ATTENTION (wm_attention.c): the look, its colour, whether a mark
    // brings the strip out, and how new windows earn the focus.
    {
        setting_get("desktop.taskbar.attention", &msg);
        enum wm_attn_look look = k_strcmp(msg.value, "stay") == 0 ? WM_ATTN_STAY :
                                 k_strcmp(msg.value, "keep") == 0 ? WM_ATTN_KEEP :
                                 k_strcmp(msg.value, "off") == 0  ? WM_ATTN_OFF : WM_ATTN_FLASH;
        setting_get("desktop.taskbar.attention.colour", &msg);
        enum wm_attn_colour colour = k_strcmp(msg.value, "accent") == 0 ? WM_ATTN_ACCENT :
                                     k_strcmp(msg.value, "red") == 0    ? WM_ATTN_RED : WM_ATTN_AMBER;
        setting_get("desktop.taskbar.attention.show", &msg);
        int reveal = k_strcmp(msg.value, "off") != 0;
        setting_get("desktop.windows.focus_stealing", &msg);
        enum wm_focus_steal level = k_strcmp(msg.value, "off") == 0    ? WM_STEAL_OFF :
                                    k_strcmp(msg.value, "strict") == 0 ? WM_STEAL_STRICT : WM_STEAL_NORMAL;
        wm_attention_configure(look, colour, reveal, level);
    }
    setting_get("desktop.taskbar.peek", &msg);
    wm_peek_set_mode(k_strcmp(msg.value, "off") == 0 ? WM_PEEK_OFF :
                     k_strcmp(msg.value, "highlight") == 0 ? WM_PEEK_HIGHLIGHT :
                     WM_PEEK_PREVIEW);

    int look_changed = buttons != g_buttons || ac != g_align_center ||
                       sc != g_start_center || dark != g_dark || combine != g_combine;
    g_buttons = buttons;
    g_combine = combine;
    g_align_center = ac;
    g_float = fl;
    g_start_center = sc;
    g_dark = dark;
    g_deflated = g_float && want_deflated();

    // The BAND grows by the float gap while the panel floats, so a
    // float change can move the work area as a height change does.
    g_bar_h = read_height();
    g_col_w = read_width();
    // A drag's thickness stands until its write has taken (taskbar_thick_set()).
    if (g_live && !g_live_pending && !taskbar_resizing()) g_live = 0;
    if (g_live && !g_live_vert) g_bar_h = g_live;
    int across = edge == TASKBAR_EDGE_LEFT || edge == TASKBAR_EDGE_RIGHT ? taskbar_col_w() : g_bar_h;
    int h = across + (g_float ? TASKBAR_FLOAT_GAP : 0);
    // THE EDGE AND THE MODE MOVE THE WORK AREA as the thickness does: the
    // icon grid, maximized windows and the clamps are re-derived by the
    // same walk. The strip is damaged where it was and where it goes.
    if (h != taskbar_thick || edge != g_edge || vis != taskbar_visibility()) {
        damage_strip();
        int was_narrow = taskbar_vertical() && !taskbar_wide_column();
        taskbar_thick = h;
        g_edge = edge;
        taskbar_set_visibility(vis);
        taskbar_autohide_rescale();
        // A narrow column drops the seconds.
        if (was_narrow != (taskbar_vertical() && !taskbar_wide_column())) tray_update_clock();
        wm_layout_changed();
        damage_strip();
    } else if (look_changed) {
        damage_strip();
    }
}

// Do these two windows belong to the same application?
//
// By app_identity: an opaque number the KERNEL derived from each owning
// process's spawn path (wm.h), so two Notepad processes group and
// Notepad plus Calculator cannot -- whatever either of them declares
// about itself.
//
// It used to compare `app_id`, the name an app gives itself, and that
// cannot be made safe: two apps declaring the same string would merge
// into one taskbar button, and no check at this end could tell that
// from the legitimate case of two copies of one program, which MUST
// merge. An identity the app cannot influence has no such case.
//
// -1 means "no identity" -- a client with no scheduler slot. Those fall back to the client pid, which groups a
// single process's own windows and can never merge two unrelated ones;
// pid 0 is nobody's peer, hence the explicit `!= 0`, without which
// every such window would collapse into one button.
static int same_app(int a, int b) {
    int ia = windows[a]->app_identity, ib = windows[b]->app_identity;
    if (ia >= 0 || ib >= 0) return ia == ib;
    return windows[a]->client_pid != 0 &&
            windows[a]->client_pid == windows[b]->client_pid;
}

// A menu is not a window the strip lists -- and neither is a DIALOG,
// which belongs to the window that owns it (Win32 gives an owned window
// no button of its own either). Both are `unlisted`.
// A popup or a dialog is NEVER a strip window; a window a screenshot is
// hiding (WIN_SHOT_NO_SELF) is one, but not SHOWN NOW: the tool is not
// in its own picture, taskbar included. A rank belongs to every strip
// window; a button only to those shown now.
//
// NOR IS A CLIENT WINDOW THAT HAS NOT DRAWN YET: it is on screen from its
// first frame, and so is its button -- a Wayland toplevel reaches the
// taskbar when it maps. A window holding its first frame for a fullscreen
// answer (uapp) otherwise put a button in the strip for the length of the
// hold, under the screensaver that was about to cover it.
// An unowned dialog is listed: it is its program's only window (WIN_DIALOG_NO_OWNER).
// A desklet is never one of the person's windows (wm_desklets.h): this is
// also what keeps it out of Alt+Tab and Show desktop.
static int strip_window(int i) {
    return !windows[i]->popup && !windows[i]->desklet &&
           (!windows[i]->dialog || windows[i]->dialog_owner == WIN_DIALOG_NO_OWNER);
}
static int shown_now(int i) {
    if (!wm_client_is_client_window(windows[i])) return 1;
    if (!windows[i]->first_w) return 0;
    int hidden = wm_render_hidden_pid();
    return !(hidden && windows[i]->client_pid == hidden);
}
static int unlisted(int i) { return !strip_window(i) || !shown_now(i); }
int taskbar_lists_window(int i) { return i >= 0 && i < window_count && !unlisted(i); }
int taskbar_same_app(int a, int b) { return same_app(a, b); }

// THE STRIP LISTS IN `task_rank` ORDER, never windows[] order:
// windows[] is z-order, a click raises, and a raise moves the window to
// the end -- so a button listed by index jumped to the end of the strip
// every time it was clicked. Walked by next_in_order(), which needs no
// buffer for a table that can grow. Ranks are unique: every one comes
// from wm_next_open_seq().
static int next_in_order(uint32_t *rank) {
    int best = -1;
    for (int j = 0; j < window_count; j++)
        if (windows[j]->task_rank > *rank &&
            (best < 0 || windows[j]->task_rank < windows[best]->task_rank))
            best = j;
    if (best >= 0) *rank = windows[best]->task_rank;
    return best;
}

int taskbar_next_in_order(uint32_t *rank) { return next_in_order(rank); }


// --- the Start button ------------------------------------------------------

void taskbar_start_rect(int *x, int *y, int *w, int *h) {
    if (wm_shellbar_start_box(x, y, w, h)) return;
    // NOT LAID OUT YET (no shell, or it has not said): a button's room at
    // the panel's start, so Start's menu and the hit rect have somewhere.
    struct taskbar_geom g;
    taskbar_geom(&g);
    if (taskbar_vertical()) { *x = g.btn_x; *y = g.py + 4; *w = g.btn_w; *h = g.btn_h; }
    else                    { *x = g.px + 4; *y = g.btn_y; *w = g.btn_h; *h = g.btn_h; }
}

void taskbar_start_hit_rect(int *x, int *y, int *w, int *h) {
    int sx, sy, sw, sh;
    taskbar_start_rect(&sx, &sy, &sw, &sh);
    struct taskbar_geom g;
    taskbar_geom(&g);
    // The screen's corner is the Start button whenever nothing sits
    // between them -- Windows' rule since 95.
    int vert = taskbar_vertical();
    int pos = vert ? sy : sx, len = vert ? sh : sw;
    if (pos <= (vert ? g.py : g.px) + 4) { len += pos; pos = 0; }
    taskbar_slice_rect(pos, len, x, y, w, h);
}

// ---- the lists a button's click opens --------------------------------------

// A window list's rows: every window, then the list's own rows. Kept
// past the call because context_menu_open_at() keeps the caller's array
// for as long as the menu is open (context_menu.h), and GROWN only before
// an open, never under one. A list taller than the screen scrolls
// (ui/uui_menubar.h).
struct tb_rows {
    struct context_menu_item *rows;
    uint32_t *target;                              // open_seq: see row_raise()
    char (*label)[WIN_LABEL_MAX_CHARS * 3];
    int rows_cap, target_cap, label_cap;
};

// Room for `windows` windows and `extra` more rows; 0 out of memory.
static int tb_rows_fit(struct tb_rows *r, int windows, int extra) {
    return UGROW(r->rows, r->rows_cap, windows + extra) && UGROW(r->target, r->target_cap, windows) &&
           UGROW(r->label, r->label_cap, windows);
}

// The group popup's: its windows, then the pin and "Close all N windows".
static struct tb_rows g_group;
static uint32_t g_group_seq;                   // the group, for its Close all
static char g_close_all_label[32];

// The overflow button's: the windows behind it.
static struct tb_rows g_ovf;

int taskbar_overflow_menu_open(void) { return g_ovf.rows && context_menu_showing(g_ovf.rows); }

int taskbar_app_windows(int idx) {
    if (idx < 0 || idx >= window_count || unlisted(idx)) return 0;
    int n = 0;
    for (int j = 0; j < window_count; j++) n += !unlisted(j) && same_app(idx, j);
    return n;
}

void taskbar_close_app(int idx) {
    if (taskbar_app_windows(idx) <= 0) return;
    static int *which;
    static int cap;
    if (!UGROW(which, cap, window_count)) {
        wm_logf("taskbar: out of memory to close %d windows\n", window_count);
        return;
    }
    int n = 0;
    uint32_t seq = 0;
    for (int j; n < cap && (j = next_in_order(&seq)) >= 0; )
        if (!unlisted(j) && same_app(idx, j)) which[n++] = j;
    close_all_begin(which, n);
}

static void group_close_all(void *ctx) {
    int i = wm_window_by_seq(*(uint32_t *)ctx);
    if (i >= 0) taskbar_close_app(i);
}

// BY open_seq, NOT INDEX: any window closing while the menu is open
// compacts windows[], and a held index would raise another app's window.
static void row_raise(void *ctx) {
    int i = wm_window_by_seq(*(uint32_t *)ctx);
    if (i < 0) return;   // it closed while the menu was open
    wm_bring_forward(i);
}

// Opens the list of windows a collapsed button stands for -- Windows' jump
// list, KDE's grouped-task popup -- anchored at the button's place along the
// strip; context_menu_open_at() lifts it clear of the strip.
void taskbar_open_group_menu(int first, int pos) {
    if (!taskbar_lists_window(first)) return;
    int n = 0, want = 0;
    uint32_t seq = 0;
    // Counted by the loop's own test, so the rows fit what it writes.
    for (int j = 0; j < window_count; j++) want += !unlisted(j) && same_app(first, j);
    if (!tb_rows_fit(&g_group, want, 4)) {
        wm_logf("taskbar: out of memory listing a group\n");
        return;
    }
    struct context_menu_item *rows = g_group.rows;
    for (int i; n < want && (i = next_in_order(&seq)) >= 0; ) {
        if (unlisted(i) || !same_app(first, i)) continue;
        k_strlcpy(g_group.label[n], windows[i]->title, sizeof g_group.label[n]);
        g_group.target[n] = windows[i]->open_seq;
        rows[n] = (struct context_menu_item){ .label = g_group.label[n], .on_select = row_raise,
                                                .ctx = &g_group.target[n],
                                                .icon = wm_window_icon_name(i) };
        n++;
    }
    if (n == 0) return;
    const struct gui_app *app = wm_window_entry(first);
    if (app && app->app_id) {
        rows[n++] = (struct context_menu_item){ .separator = 1 };
        rows[n++] = (struct context_menu_item){ .label = taskbar_pin_label(app),
                                                  .on_select = taskbar_pin_toggle,
                                                  .ctx = (void *)app, .icon = "tb-pin" };
    }
    int all = taskbar_app_windows(first);
    if (all > 1) {
        g_group_seq = windows[first]->open_seq;
        k_snprintf(g_close_all_label, sizeof g_close_all_label, "Close all %d windows", all);
        rows[n++] = (struct context_menu_item){ .separator = 1 };
        rows[n++] = (struct context_menu_item){ .label = g_close_all_label,
                                                  .on_select = group_close_all,
                                                  .ctx = &g_group_seq, .icon = "tb-close-all",
                                                  .tint = UTHEME_ACT_DANGER };
    }
    int ax, ay;
    taskbar_menu_anchor(pos, &ax, &ay);
    context_menu_open_at(ax, ay, rows, n);
}

// The windows behind the overflow button, in strip order.
void taskbar_open_overflow_menu(const uint32_t *seqs, int count, int pos) {
    int n = 0;
    if (count <= 0) return;
    if (!tb_rows_fit(&g_ovf, count, 0)) {
        wm_logf("taskbar: out of memory listing %d hidden windows\n", count);
        return;
    }
    for (int k = 0; k < count; k++) {
        int i = wm_window_by_seq(seqs[k]);
        if (!taskbar_lists_window(i)) continue;
        k_strlcpy(g_ovf.label[n], windows[i]->title, sizeof g_ovf.label[n]);
        g_ovf.target[n] = seqs[k];
        g_ovf.rows[n] = (struct context_menu_item){ .label = g_ovf.label[n], .on_select = row_raise,
                                                    .ctx = &g_ovf.target[n],
                                                    .icon = wm_window_icon_name(i) };
        n++;
    }
    int ax, ay;
    taskbar_menu_anchor(pos, &ax, &ay);
    if (n) context_menu_open_at(ax, ay, g_ovf.rows, n);
}

// Acting on one window: raise it, recover it, or minimize it.
// **THE STRIP RAISES A WINDOW'S DIALOGS WITH IT.** The button is the
// only handle a window with a modal dialog has out here -- its own title
// bar takes no press (wm_handle_left_click()) -- so raising it and
// burying the dialog underneath would leave the app looking wedged.
void taskbar_activate(int i) {
    if (i < 0 || i >= window_count) return;
    if (windows[i]->state == WIN_MINIMIZED) {
        wm_window_unminimize(i);
        wm_ensure_reachable(i);
        raise_with_dialogs(i);
    } else if (wm_ensure_reachable(i)) {
        // It was somewhere it could not be grabbed -- off an edge, or
        // behind the taskbar. RECOVERING it is the action, taking
        // priority over the minimize toggle below: minimizing something
        // the user cannot see does nothing they can perceive, and this
        // button is the only handle such a window has left.
        raise_with_dialogs(i);
    } else if (i == wm_focus_index()) {
        wm_window_minimize(i);
    } else {
        raise_with_dialogs(i);
    }
    WM_REDRAW();
}

void taskbar_activate_nth(int n) { wm_shellbar_nth(n); }

// --- the numbers while Super is held ------------------------------------
//
// AFTER A REST, so a Super tap (Start) or a quick Super+E never flashes
// them; gone the moment Super comes up.
#define NUMBERS_AFTER_MS 600
static uint64_t g_super_at;   // when Super went down, 0 while it is up
static int g_numbers;         // drawn now

// A HELD KEY REPEATS ITS PRESS: only the first one starts the rest.
void taskbar_super_held(int down) {
    if (!down) g_super_at = 0;
    else if (!g_super_at) g_super_at = wm_frame_ns() | 1;
    taskbar_numbers_poll();
}

static int numbers_due(void) {
    return g_super_at && wm_frame_ns() - g_super_at >= (uint64_t)NUMBERS_AFTER_MS * 1000000ull;
}

void taskbar_numbers_poll(void) {
    int now = numbers_due();
    if (now == g_numbers) return;
    g_numbers = now;
    damage_strip();
    WM_REDRAW();
}

int taskbar_numbers(void) { return g_numbers; }

int taskbar_numbers_wait_ms(void) {
    if (!g_super_at || g_numbers) return -1;
    uint64_t due = g_super_at + (uint64_t)NUMBERS_AFTER_MS * 1000000ull, now = wm_frame_ns();
    return now >= due ? 0 : (int)((due - now + 999999) / 1000000);
}

const char *taskbar_pin_label(const struct gui_app *app) {
    return app && app->app_id && start_store_tb_index(app->app_id) >= 0 ? "Unpin from taskbar"
                                                                         : "Pin to taskbar";
}

void taskbar_pin_toggle(void *ctx) {
    const struct gui_app *app = ctx;
    if (!app || !app->app_id) return;
    if (start_store_tb_index(app->app_id) >= 0) start_store_tb_unpin(app->app_id);
    else start_store_tb_pin(app->app_id);
    wm_shellbar_pins_changed();
}

void taskbar_pins_set(const char *const *ids, int n) {
    for (int k = start_store_tb_count() - 1; k >= 0; k--) {
        const char *id = start_store_tb_at(k);
        int keep = 0;
        for (int j = 0; j < n; j++) keep |= !k_strcmp(ids[j], id);
        if (!keep) start_store_tb_unpin(id);
    }
    for (int j = 0; j < n; j++) start_store_tb_pin(ids[j]);
    start_store_tb_reorder(ids, n);
    wm_shellbar_pins_changed();
}

// From the same counter new windows draw from, so the ranks stay unique and a
// window opened later still lands at the end; a group's members together, in
// their existing order.
static uint32_t g_order_first;   // the first rank the order being set gave out

void taskbar_order_button(uint32_t seq, int group, int first, int last) {
    if (first) g_order_first = 0;
    int starter = wm_window_by_seq(seq);
    if (taskbar_lists_window(starter)) {
        if (!g_order_first) g_order_first = wm_next_open_seq();
        if (!group) {
            windows[starter]->task_rank = wm_next_open_seq();
        } else {
            static int *members;
            static int mcap;
            if (UGROW(members, mcap, window_count)) {   // else its old ranks stay
                int m = 0;
                uint32_t r = 0;
                for (int i; m < mcap && (i = next_in_order(&r)) >= 0; )
                    if (strip_window(i) && same_app(i, starter)) members[m++] = i;
                for (int j = 0; j < m; j++) windows[members[j]]->task_rank = wm_next_open_seq();
            }
        }
    }
    if (!last || !g_order_first) { damage_strip(); return; }
    // The walk stops at the first new rank, where it would meet the windows it
    // has just ranked.
    uint32_t r = 0;
    for (int i; (i = next_in_order(&r)) >= 0 && r < g_order_first; )
        if (strip_window(i)) windows[i]->task_rank = wm_next_open_seq();
    g_order_first = 0;
    damage_strip();
}
