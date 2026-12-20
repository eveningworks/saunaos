// The taskbar strip's layout and click routing -- see wm_taskbar.h for
// what it does and why it is one file rather than three walks.
#include "wm_watch.h" // taskbar_poll_config()'s change counter
#include "wm_internal.h"
#include "wm_taskbar.h"
#include "base/usetting.h" // the MERGED registry -- see setting_get()
#include "wm_anim.h"
#include "wm_tray.h"
#include "context_menu.h"
#include "taskbar_jumplist.h"
#include "wm_recent.h"
#include "ui/uui.h"
#include "kapi.h"
#include "rt/sys.h"
#include "wm_conf.h"   // struct setting_msg, SETTING_OP_*
#include "wm_tooltip.h"
#include "start_menu.h"   // start_menu_open
#include "wm_peek.h"
#include "wm_overlay.h"   // wm_popup_place()
#include "wm_dnd.h"
#include "wm_rawin.h"  // Shift at a press
#include "base/utween.h"
#include "wm_shadow.h"
#include "ui/utheme.h"
#include "close_batch.h"   // taskbar_close_app()
#include "taskbar_menu.h"  // the strip's and the Start button's menus
#include "base/ugrow.h"
#include "wm_log.h"
#include "start_store.h"  // the pinned apps
#include "base/uappreg.h"

#define TB_GAP ugfx_px(4)

// The narrowest a window button is allowed to get before grouping takes
// over. Font-derived, like every other measurement on this strip: three
// characters plus the button's own padding is the point below which a
// label stops telling you anything, which is roughly where Windows and
// KDE both stop shrinking too. An icon-only button never shrinks.
static int btn_floor(void) { return 3 * ugfx_char_w() + 2 * TB_PAD; }

static int g_hidden;
// The windows behind the overflow button, by open_seq, in strip order --
// filled by taskbar_layout(), read by the overflow menu. Grown to one
// per window before each layout; `g_hidden_idx` is note_hidden()'s
// scratch, the slots' windows for their ranks.
static uint32_t *g_hidden_seq;
static int *g_hidden_idx;
static int g_hidden_cap, g_hidden_idx_cap, g_hidden_n;
static int g_ovf_x, g_ovf_w;   // the overflow button; w 0 = there is none

int taskbar_hidden(void) { return g_hidden; }

int taskbar_overflow(int *x, int *w) {
    if (!g_ovf_w || !g_hidden) return 0;
    if (x) *x = g_ovf_x;
    if (w) *w = g_ovf_w;
    return g_hidden;
}

// --- the Start button's appearance ------------------------------------
//
// See wm_taskbar.h. Read through the SETTINGS REGISTRY rather than
// straight out of /etc/desktop.conf, which is the note
// desktop_wallpaper.c's desktop_wall_reload() carries and the reason is the same:
// the registry knows the default and the legal values, so reading the
// file here would put a second copy of the default in a second place
// and the two would disagree the first time either moved.
static enum start_button_mode g_start_mode = START_BUTTON_BOTH;

enum start_button_mode taskbar_start_mode(void) { return g_start_mode; }

int start_icon_size(void) {
    // A narrow column has no room for the word, so it keeps the mark.
    if (g_start_mode == START_BUTTON_TEXT && (!taskbar_vertical() || taskbar_rows())) return 0;
    return taskbar_icon_size();
}

int taskbar_default_h(void) { return TASKBAR_H_DEFAULT; }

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

// The band's slice from `pos` for `len` along the strip -- where a
// button at that place is hit (a button's x and w are ALONG the strip:
// screen x on a row, screen y on a column).
static int slice_hit(int pos, int len, int mx, int my) {
    struct urect r;
    taskbar_band(&r);
    if (taskbar_vertical()) return uui_hit(r.x, pos, r.w, len, mx, my);
    return uui_hit(pos, r.y, len, r.h, mx, my);
}

void taskbar_slice_rect(int pos, int len, int *x, int *y, int *w, int *h) {
    struct urect r;
    taskbar_band(&r);
    if (taskbar_vertical()) { *x = r.x; *y = pos; *w = r.w; *h = len; }
    else                    { *x = pos; *y = r.y; *w = len; *h = r.h; }
}

// The pointer's place ALONG the strip, which a button's x is measured in.
static int along(int mx, int my) { return taskbar_vertical() ? my : mx; }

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
static int g_busy_recheck;
static void damage_strip(void) {
    g_busy_recheck = 1;   // a busy sweep's buttons may have moved or changed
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
    // The overflow button is lit while its list is up, and the list
    // closes from places that know nothing of the strip (Esc, a click away).
    static int ovf_lit;
    if (taskbar_overflow_menu_open() != ovf_lit) {
        ovf_lit = !ovf_lit;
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

    // The default when nothing is written; it must match Default= in
    // desktop.conf's [start.button], which is what the registry
    // answers with and what System Settings shows.
    //
    // **EVERY MODE IS NAMED, including the default one.** This tested
    // only `icon` and `both` and let `text` fall through to the
    // initialiser, which was silently the same value -- so moving the
    // default made `text` unreachable while both other modes still
    // worked, and the taskbar simply ignored the setting for one of its
    // three values. Found by icons_test, which had been passing that
    // case for the wrong reason.
    enum start_button_mode want = START_BUTTON_ICON;
    setting_get("desktop.start.button", &msg);
    if (k_strcmp(msg.value, "text") == 0)      want = START_BUTTON_TEXT;
    else if (k_strcmp(msg.value, "icon") == 0) want = START_BUTTON_ICON;
    else if (k_strcmp(msg.value, "both") == 0) want = START_BUTTON_BOTH;
    if (want == g_start_mode) return;

    g_start_mode = want;
    // THE WHOLE STRIP MOVES, not just the button: every window button
    // starts to the right of start_btn_w(), so a mode change relays all
    // of them. Damaging the strip rather than the screen because that
    // is all that can have changed -- the Start MENU is closed-height
    // zero when it is not open, and opening it damages its own rect.
    damage_strip();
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

// Every window is stamped where it is created; a path that forgot
// would make its window invisible to next_in_order(), so one that
// arrives unstamped is stamped here rather than lost.
static void stamp_unopened(void) {
    for (int j = 0; j < window_count; j++) {
        if (windows[j]->shell) continue;   // never on the strip
        if (!windows[j]->open_seq) windows[j]->open_seq = wm_open_seq_for(windows[j]->client_pid);
        // A new window joins at the END of the strip.
        if (!windows[j]->task_rank) windows[j]->task_rank = wm_open_seq_for(windows[j]->client_pid);
    }
}

// Window i starts a group iff no window of its app RANKS before it, so
// a group sits where its first window does, whichever member is raised.
static int starts_group(int i) {
    if (unlisted(i)) return 0;
    for (int j = 0; j < window_count; j++)
        if (j != i && !unlisted(j) && same_app(i, j) &&
            windows[j]->task_rank < windows[i]->task_rank)
            return 0;
    return 1;
}

// How many windows the strip has to fit -- see unlisted().
static int listed_count(void) {
    int n = 0;
    for (int i = 0; i < window_count; i++) if (!unlisted(i)) n++;
    return n;
}

static int group_count(void) {
    int n = 0;
    for (int i = 0; i < window_count; i++) if (starts_group(i)) n++;
    return n;
}

// The frontmost member of i's group -- windows[] is back-to-front, so
// that is the highest index. This is the window a plain click acts on,
// which is what makes a grouped button behave like the app rather than
// like whichever of its windows happened to open first.
static int group_front(int i) {
    int front = i;
    for (int j = 0; j < window_count; j++)
        if (j > front && !unlisted(j) && same_app(i, j)) front = j;
    return front;
}

static int group_size(int i) {
    int n = 1;
    for (int j = 0; j < window_count; j++)
        if (j != i && !unlisted(j) && same_app(i, j)) n++;
    return n;
}

// The widest each of `n` buttons may be to fit `avail` pixels with a gap
// between them: n*w + (n-1)*gap <= avail. Never wider than natural.
static int fit_width(int avail, int n, int natural) {
    if (n <= 0) return natural;
    int w = (avail + TB_GAP) / n - TB_GAP;
    return w > natural ? natural : w;
}

// Copies as much of `src` as fits in a button `w` wide, then appends
// " (N)" when the button stands for more than one window.
//
// TRUNCATED HERE even though uui_button_draw() clips, because it CENTRES
// the label first: an over-long one starts left of the button and is cut
// off on the right, so it loses characters at both ends and reads as
// neither the name nor a truncation of it. Trimming to what fits means
// the text that IS shown is the start of the name, centred.
// The icon square inside a button, derived from the strip's height so it
// scales with the font like everything else on it.
int taskbar_icon_size(void) {
    // From the BAR, not the band -- a floating panel's gap is not room
    // for a bigger icon. Half of it beside a label (24 in the 48px
    // default, Windows 11's size); two thirds when the icon IS the
    // button, since 24 read as "really small" on a 1080p laptop panel.
    int s = taskbar_icons_only() ? g_bar_h * 2 / 3 : g_bar_h / 2;
    // Capped: the masters are 64px and a thick strip would otherwise
    // ask for an upscaled icon.
    if (s > TASKBAR_ICON_MAX) s = TASKBAR_ICON_MAX;
    // ... and by a column narrower than the row is tall.
    if (taskbar_vertical()) {
        struct taskbar_geom g;
        taskbar_geom(&g);
        if (s > g.btn_w - 4) s = g.btn_w - 4;
    }
    return s < 8 ? 0 : s;
}

// Returns 1 when the name was cut short -- and then it ends in "..",
// ugfx_draw_string_elided()'s mark (the font has no U+2026), so a cut
// title reads as cut rather than as a shorter title.
static int make_label(char *dst, int cap, const char *src, int w, int count) {
    // Matches win_btn_w()'s own padding, so a full-width label sits
    // inside the button rather than touching its edges.
    int avail = w - 2 * TB_PAD;
    if (avail < 0) avail = 0;

    char suffix[8];
    int sn = 0;
    if (count > 1) {
        suffix[sn++] = ' '; suffix[sn++] = '(';
        if (count > 99) { suffix[sn++] = '9'; suffix[sn++] = '9'; suffix[sn++] = '+'; }
        else {
            if (count >= 10) suffix[sn++] = (char)('0' + count / 10);
            suffix[sn++] = (char)('0' + count % 10);
        }
        suffix[sn++] = ')';
    }
    suffix[sn] = '\0';

    // **THE NAME IS MEASURED, NOT COUNTED IN CELLS.** This divided the
    // button's width by ugfx_char_w() -- the WIDEST advance -- which is
    // right only on a monospace face; with a proportional interface
    // face it cut "Terminal" to "Termina" on a button with room to
    // spare. The suffix is measured too, and reserved from the width
    // rather than from a character count, because "(12)" is not four
    // cells wide in a face where it is not four cells wide.
    int sufw = sn ? ugfx_text_width(suffix) : 0;
    int nameavail = avail - sufw;
    if (nameavail < 0) nameavail = 0;

    // The name in what is left of the bytes too, then the count.
    int elided = ugfx_text_elide(dst, cap - sn, src, nameavail);
    int n = (int)k_strlen(dst);
    for (int k = 0; k < sn && n < cap - 1; k++) dst[n++] = suffix[k];
    dst[n] = '\0';
    return elided;
}

int taskbar_button_rect_for(int idx, int *x, int *y, int *w, int *h) {
    // STATIC: 3.5 KB of buttons on a 16 KiB ring-3 stack is what the
    // frame budget exists to catch, and the WM has one thread.
    static struct taskbar_button *b;
    static int cap;
    int n = taskbar_layout_grown(&b, &cap);
    // Its own button, its group's -- not another window of its app that
    // happens to have a button of its own (`never`, or room to spare).
    for (int k = 0; k < n; k++) {
        if (b[k].first < 0) continue;   // a pin with no window
        if (b[k].first != idx && !((b[k].count > 1 || unlisted(idx)) && same_app(b[k].first, idx)))
            continue;
        taskbar_button_box(&b[k], b[k].x, x, y, w, h);
        return 1;
    }
    // Hidden: the overflow button stands for it.
    if (idx >= 0 && idx < window_count)
        for (int k = 0; k < g_hidden_n; k++)
            if (g_hidden_seq[k] == windows[idx]->open_seq) {
                int ox, ow;
                if (taskbar_overflow(&ox, &ow) <= 0) return 0;
                struct taskbar_button fake = { .w = ow };
                taskbar_button_box(&fake, ox, x, y, w, h);
                return 1;
            }
    return 0;
}

// Which of two windows' progress states a shared button shows: an error
// outranks a pause, a pause a plain fraction. BUSY has no fraction and
// shows only where nothing else does.
static int progress_rank(int st) {
    switch (st) {
    case WIN_PROGRESS_ERROR:  return 3;
    case WIN_PROGRESS_PAUSED: return 2;
    case WIN_PROGRESS_NORMAL: return 1;
    default:                  return 0;
    }
}

// A count as a badge says it: "9+" past nine.
static void badge_text(int n, char *num, int cap) {
    if (cap < 3) { if (cap > 0) num[0] = 0; return; }
    if (n > 9) { num[0] = '9'; num[1] = '+'; num[2] = 0; }
    else { num[0] = (char)('0' + n); num[1] = 0; }
}

// A badge's capsule around `num`, in the caption face it is drawn in.
static void badge_size(const char *num, int *bw, int *bh) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_caption());
    int th = ugfx_char_h(), tw = ugfx_text_width(num);
    ugfx_set_font(was);
    *bh = th + 2;
    *bw = tw + 6 < *bh ? *bh : tw + 6;
}

// The label and icon for button `slot`, standing for `members` windows
// from `first`, `w` pixels long along the strip. `label_w` is the box the
// label is fitted to -- `w` on a row, the column's button width in the
// rows layout -- and 0 for an icon-only button, whose label is kept whole
// for the tooltip and the debug report.
static void fill_button(struct taskbar_button *b, int starter, int first, int members,
                        int x, int w, int label_w) {
    b->key = windows[starter]->open_seq;
    b->dragging = 0;
    b->x = x;
    b->w = w;
    b->first = first;
    b->count = members;
    b->pin_app = 0;
    b->pinned = 0;
    // A GROUPED button is named after the APPLICATION, an ungrouped
    // one after its window -- which is what Windows and KDE both
    // show, and the only naming that stays true when the group's
    // frontmost window changes underneath it: the registry's name
    // ("Notepad"), else the bare app id, else the title for a window
    // whose client declared none.
    const char *name = windows[first]->title;
    if (members > 1 && windows[first]->app_id[0]) {
        const char *app = wm_window_app_name_of(windows[first]);
        name = app ? app : windows[first]->app_id;
    }
    b->icon = wm_window_icon_name(first);
    b->above = 0;
    b->progress = WIN_PROGRESS_NONE;
    b->permille = 0;
    b->app_badge = 0;
    b->attention = 0;
    b->attention_ns = 0;
    int fractions = 0, busy = 0;
    long sum = 0;
    for (int j = 0; j < window_count; j++) {
        if (!(j == first || (members > 1 && !unlisted(j) && same_app(first, j)))) continue;
        const struct window *wj = windows[j];
        if (wj->above) b->above = 1;
        if (wj->attention) {
            b->attention = 1;
            if (wj->attention_ns > b->attention_ns) b->attention_ns = wj->attention_ns;
        }
        b->app_badge += wj->tb_badge;
        if (wj->tb_progress == WIN_PROGRESS_BUSY) busy = 1;
        else if (wj->tb_progress != WIN_PROGRESS_NONE) {
            fractions++;
            sum += wj->tb_permille;
            if (progress_rank(wj->tb_progress) > progress_rank(b->progress)) b->progress = wj->tb_progress;
        }
    }
    if (fractions) b->permille = (int)(sum / fractions);
    else if (busy) b->progress = WIN_PROGRESS_BUSY;
    if (!label_w) {
        b->elided = 0;
        k_strlcpy(b->label, name, sizeof b->label);
        return;
    }
    // The label gets what the ICON does not take. Reserved from the
    // same taskbar_icon_size() the renderer blits with, so the two
    // cannot disagree about where the text starts.
    label_w -= (b->icon ? taskbar_icon_size() + TB_ICON_GAP : 0) +
               (b->above ? taskbar_pin_size() + TB_ICON_GAP : 0);
    if (b->app_badge > 0) {
        char num[4];
        int bw, bh;
        badge_text(b->app_badge, num, sizeof num);
        badge_size(num, &bw, &bh);
        label_w -= bw + TB_ICON_GAP;
    }
    b->elided = make_label(b->label, (int)sizeof b->label, name, label_w, members);
}

int taskbar_pin_size(void) { return ugfx_char_h(); }

void taskbar_button_box(const struct taskbar_button *b, int pos, int *x, int *y, int *w, int *h) {
    struct taskbar_geom g;
    taskbar_geom(&g);
    if (taskbar_vertical()) { *x = g.btn_x; *y = pos; *w = g.btn_w; *h = b->w; }
    else                    { *x = pos; *y = g.btn_y; *w = b->w; *h = g.btn_h; }
}

int taskbar_pin_rect(const struct taskbar_button *b, int x, int *px, int *py, int *size) {
    if (!b->above) return 0;
    int bx, by, bw, bh;
    taskbar_button_box(b, x, &bx, &by, &bw, &bh);
    if (taskbar_icons_only()) {
        int isz = taskbar_icon_size();
        *size = isz / 2;
        *px = bx + (bw - isz) / 2 - *size / 3;
        *py = by + (bh - isz) / 2 - *size / 3;
    } else {
        *size = taskbar_pin_size();
        *px = bx + bw - TB_PAD - *size;
        *py = by + (bh - *size) / 2;
    }
    return 1;
}

int taskbar_pill_h(void) {
    int t = taskbar_bar_h() / 16;
    return t < 2 ? 2 : t;
}

int taskbar_badge_rect(const struct taskbar_button *b, int x,
                       int *bx, int *by, int *bw, int *bh, char *num, int cap) {
    int app = b->first >= 0 && b->app_badge > 0;
    int icons = taskbar_icons_only();
    if (cap < 3 || !(app || (icons && b->count >= 2))) return 0;
    badge_text(app ? b->app_badge : b->count, num, cap);
    badge_size(num, bw, bh);
    if (!icons) {
        // A LABELLED button's count sits at its right end, left of the
        // pin when there is one -- the room fill_button() kept for it.
        int ox, oy, ow, oh;
        taskbar_button_box(b, x, &ox, &oy, &ow, &oh);
        int px, py, psz, right = ox + ow - TB_PAD;
        if (taskbar_pin_rect(b, x, &px, &py, &psz)) right = px - TB_ICON_GAP;
        *bx = right - *bw;
        *by = oy + (oh - *bh) / 2;
        return 2;
    }
    // CENTRED ON THE ICON'S TOP-RIGHT CORNER, a little in from it --
    // where Windows and every phone put a count -- and kept inside the
    // button, whose rect is what gets damaged.
    int isz = taskbar_icon_size();
    int ox, oy, ow, oh;
    taskbar_button_box(b, x, &ox, &oy, &ow, &oh);
    int ir = ox + (ow + isz) / 2, it = oy + (oh - isz) / 2;
    *bx = ir - *bw / 2 - 1;
    *by = it + 3 - *bh / 2;
    if (*bx + *bw > ox + ow - 1) *bx = ox + ow - 1 - *bw;
    if (*by < oy + 1) *by = oy + 1;
    return app ? 2 : 1;
}

int taskbar_progress_rect(const struct taskbar_button *b, int x,
                          int *px, int *py, int *pw, int *ph) {
    if (b->first < 0 || b->progress == WIN_PROGRESS_NONE) return 0;
    *ph = taskbar_pill_h();
    int bx, by, bw, bh;
    taskbar_button_box(b, x, &bx, &by, &bw, &bh);
    if (taskbar_icons_only()) {
        // The icon's width, on the pill's own row.
        int isz = taskbar_icon_size();
        *pw = isz;
        *px = bx + (bw - isz) / 2;
        *py = by + bh - *ph - 2;
    } else {
        // The focus underline's span, at the button's foot.
        *px = bx + 8;
        *pw = bw - 16;
        *py = by + bh - *ph - 1;
    }
    return *pw > 0;
}

// THE BUSY SWEEP: a third of the bar crossing it every
// TASKBAR_BUSY_PERIOD_MS, entering from the left and leaving at the
// right -- Windows' indeterminate state. Clipped to the bar by the caller.
#define TASKBAR_BUSY_PERIOD_MS 1500
#define TASKBAR_BUSY_FRAME_MS  50   // 20 a second: a 32 px bar moves ~1 px a frame

void taskbar_busy_segment(int px, int pw, int *sx, int *sw) {
    int seg = pw / 3 > 4 ? pw / 3 : 4;
    uint64_t ms = wm_frame_ns() / 1000000ull;
    int t = (int)(ms % TASKBAR_BUSY_PERIOD_MS);
    *sx = px - seg + (int)((long)(pw + seg) * t / TASKBAR_BUSY_PERIOD_MS);
    *sw = seg;
}

static int any_busy(void) {
    for (int i = 0; i < window_count; i++)
        if (windows[i]->tb_progress == WIN_PROGRESS_BUSY && !unlisted(i)) return 1;
    return 0;
}

// A SWEEP ON SCREEN, as the last step found it: a button DRAWN busy (a
// group's other state outranks a busy member) on a strip that is drawn.
// Anything that redraws the strip asks again (damage_strip()).
static int g_busy_on, g_busy_covered;
static uint64_t g_busy_drawn_ms;
#define TASKBAR_BUSY_COVERED_MS 1000   // a covered strip is asked again this often

int taskbar_busy_wait_ms(void) {
    if (!any_busy()) { g_busy_on = g_busy_covered = 0; return -1; }
    if (g_busy_recheck) return 0;
    if (!g_busy_on && !g_busy_covered) return -1;
    uint64_t now = sys_monotonic_ns() / 1000000ull;
    uint64_t due = g_busy_drawn_ms + (g_busy_on ? TASKBAR_BUSY_FRAME_MS : TASKBAR_BUSY_COVERED_MS);
    return now >= due ? 0 : (int)(due - now);
}

void taskbar_busy_step(void) {
    if (taskbar_busy_wait_ms() != 0) return;
    g_busy_recheck = 0;
    g_busy_on = 0;
    g_busy_drawn_ms = sys_monotonic_ns() / 1000000ull;
    // Under a fullscreen window nothing sweeps; asked again once a second,
    // since leaving fullscreen need not redraw the strip.
    g_busy_covered = !wm_taskbar_drawn();
    if (g_busy_covered) return;
    // ONLY THE BARS that sweep: the strip under them is glass and a tray.
    static struct taskbar_button *b;
    static int cap;
    int n = taskbar_layout_grown(&b, &cap);
    for (int k = 0; k < n; k++) {
        int px, py, pw, ph;
        if (b[k].progress == WIN_PROGRESS_BUSY &&
            taskbar_progress_rect(&b[k], taskbar_draw_x(&b[k]), &px, &py, &pw, &ph)) {
            wm_damage_rect(px, py, pw, ph);
            WM_REDRAW();
            g_busy_on = 1;
        }
    }
}

// The Start button's left edge, which a centred Start derives from the
// buttons beside it -- so one function answers both.
static int g_start_x;

// A PRESS ON A WINDOW BUTTON, and whether it has become a drag. Held by
// the button's `key`, never by index or position -- both move under it.
static struct {
    int armed, dragging;
    uint32_t key;
    int press_x, press_y;
    int grab_dx;          // pointer x minus the button's x at the press
    int mx;               // the pointer now
    int shift;            // Shift was down at the press: a new window
} g_drag;
#define TB_DRAG_START 4   // px before a press becomes a drag: Windows' SM_CXDRAG

// THE LIVE REORDER: the dragged button leaves its slot and follows the
// pointer, clamped to the row; the slot it is nearest is where it would
// land, and the others close up around that slot. Done HERE, in the one
// layout, so drawing, the drop and `gui taskbar` all see the same row.
// THE WIDTHS DIFFER -- a pin is its icon, a window's button its label
// too -- so a slot's x is the sum of the buttons before it, and the slot
// the dragged one lands in is the one whose x is nearest the pointer's.
// A DRAG STAYS ON ITS OWN SIDE: pinned buttons among the pins, the rest
// after them (KDE's "Keep launchers separate"), so a drop never lands
// somewhere the next layout would move it back from.
static void apply_drag(struct taskbar_button *out, int count) {
    int d = -1, npinned = 0;
    for (int k = 0; k < count; k++) {
        if (out[k].key == g_drag.key) d = k;
        npinned += out[k].pinned;
    }
    if (d < 0 || count < 2) return;
    int lo = out[d].pinned ? 0 : npinned, hi = out[d].pinned ? npinned - 1 : count - 1;
    int x0 = out[0].x;
    struct taskbar_button moved = out[d];
    for (int k = d; k < count - 1; k++) out[k] = out[k + 1];   // out of the row
    int t = lo, best = 0x7fffffff, vis = g_drag.mx - g_drag.grab_dx, vlo = x0, vhi = x0;
    for (int c = 0, x = x0; c <= hi; c++) {
        if (c == lo) vlo = x;
        if (c == hi) vhi = x;
        if (c < count - 1) x += out[c].w + TB_GAP;
    }
    if (vis < vlo) vis = vlo;
    if (vis > vhi) vis = vhi;
    for (int c = 0, x = x0; c <= hi; c++) {
        int dist = x > vis ? x - vis : vis - x;
        if (c >= lo && dist < best) { best = dist; t = c; }
        if (c < count - 1) x += out[c].w + TB_GAP;
    }
    for (int k = count - 1; k > t; k--) out[k] = out[k - 1];
    out[t] = moved;
    for (int k = 0, x = x0; k < count; k++) { out[k].x = x; x += out[k].w + TB_GAP; }
    out[t].x = vis;
    out[t].dragging = 1;
}

// ONE LAYOUT FOR EVERY COMBINATION of the settings: labelled or icon
// buttons, the buttons left or centred, Start left or centred. Start is
// placed first and takes its room out of the strip; the buttons are
// sized for what is left, then placed by alignment.
//
//   Start left     the corner; the buttons get everything after it
//   Start centre   Start leads the centred group (Windows 11). The
//                  buttons cannot be left of a centred Start: the
//                  declaration's Requires=/Otherwise= makes
//                  `desktop.taskbar.align` read `center` meanwhile.
void taskbar_overflow_label(char *buf, int cap, int hidden) {
    k_snprintf(buf, cap, hidden > 99 ? "99+" : "%d", hidden);
}

// One width in both button styles.
void taskbar_overflow_metrics(struct taskbar_ovf_metrics *m) {
    int ch = ugfx_char_h();
    m->k = ch * 7 / 20;
    m->v = ch / 5;
    m->gap = ch / 4;
    m->pad = ugfx_char_w();
    char widest[8];
    taskbar_overflow_label(widest, (int)sizeof widest, 100);
    m->w = 2 * m->pad + 2 * m->k + m->gap + ugfx_text_width(widest);
}

// Records the windows behind the overflow button, in STRIP order: the
// hidden buttons as the layout meets them, a hidden group's members in
// rank order. A group is gathered by ONE scan of windows[] and
// insertion-sorted into place -- each window is in one group, so the
// whole strip costs O(N^2), not a next_in_order() walk per group.
static void note_hidden(int starter, int grouped) {
    int *idx = g_hidden_idx;
    int lim = g_hidden_cap < g_hidden_idx_cap ? g_hidden_cap : g_hidden_idx_cap;
    if (!grouped) {
        if (g_hidden_n < lim) g_hidden_seq[g_hidden_n++] = windows[starter]->open_seq;
        return;
    }
    int from = g_hidden_n, n = g_hidden_n;
    for (int j = 0; j < window_count; j++) {
        if (unlisted(j) || !same_app(j, starter)) continue;
        uint32_t r = windows[j]->task_rank;
        int at = n;
        if (n == lim) {   // full (out of memory): keep the earliest ranks
            if (n == from || r > windows[idx[n - 1]]->task_rank) continue;
            at = n - 1;
        } else {
            n++;
        }
        for (; at > from && windows[idx[at - 1]]->task_rank > r; at--) idx[at] = idx[at - 1];
        idx[at] = j;
    }
    for (int k = from; k < n; k++) g_hidden_seq[k] = windows[idx[k]]->open_seq;
    g_hidden_n = n;
}

static void glide_reserve(int n);

// --- the pins ------------------------------------------------------------
//
// THE PINNED APPS LEAD THE STRIP, in their own order (start_store.h's
// `taskbar` list), and a running one's windows stand IN its place --
// Windows 11's taskbar. Resolved each layout, as everything here is:
// `g_pin_app[k]` the k-th pin's entry, `g_pin_of[i]` window i's pin or -1.
static const struct gui_app **g_pin_app;
static int g_pin_cap, g_npins;
static int *g_pin_of;
static int g_pin_of_cap;
static int *g_pin_running;
static int g_pin_running_cap;

static const struct gui_app *app_by_id(const char *id) {
    for (int i = 0; i < gui_app_registry_count; i++)
        if (gui_app_registry[i].app_id && !k_strcmp(gui_app_registry[i].app_id, id))
            return &gui_app_registry[i];
    return 0;
}

static void resolve_pins(void) {
    g_npins = 0;
    int n = start_store_tb_count();
    if (!UGROW(g_pin_app, g_pin_cap, n + 1) || !UGROW(g_pin_running, g_pin_running_cap, n + 1) ||
        !UGROW(g_pin_of, g_pin_of_cap, window_count + 1))
        return;
    for (int k = 0; k < n; k++) {
        const struct gui_app *a = app_by_id(start_store_tb_at(k));
        if (a) { g_pin_app[g_npins] = a; g_pin_running[g_npins] = 0; g_npins++; }
    }
    for (int i = 0; i < window_count; i++) {
        g_pin_of[i] = -1;
        if (unlisted(i)) continue;
        const struct gui_app *e = wm_window_entry(i);
        for (int k = 0; e && k < g_npins; k++)
            if (g_pin_app[k] == e) { g_pin_of[i] = k; g_pin_running[k] = 1; break; }
    }
}

// A pin's own key: stable while the app is pinned, never an open_seq.
static uint32_t pin_key(const struct gui_app *a) {
    return 0xF0000000u | (uint32_t)(a - gui_app_registry);
}

// `label_w` as fill_button()'s: in the rows layout a pin shows its app's
// name too, fitted beside its icon; elsewhere it is the icon alone.
static void fill_pin(struct taskbar_button *b, const struct gui_app *a, int x, int w, int label_w) {
    k_memset(b, 0, sizeof *b);
    b->key = pin_key(a);
    b->x = x;
    b->w = w;
    b->first = -1;
    b->count = 0;
    b->icon = a->icon_name;
    b->pin_app = a;
    b->pinned = 1;
    const char *name = a->name ? a->name : "";
    if (!label_w) { k_strlcpy(b->label, name, sizeof b->label); return; }
    label_w -= b->icon ? taskbar_icon_size() + TB_ICON_GAP : 0;
    b->elided = make_label(b->label, (int)sizeof b->label, name, label_w, 1);
}

int taskbar_layout_grown(struct taskbar_button **b, int *cap) {
    static int said;
    int need = (window_count > 0 ? window_count : 1) + start_store_tb_count();
    if (!UGROW(*b, *cap, need) && !said) {
        said = 1;
        wm_logf("taskbar: out of memory for %d buttons, the rest overflow\n", need);
    }
    return taskbar_layout(*b, *cap);
}

int taskbar_layout(struct taskbar_button *out, int max) {
    g_hidden = 0;
    g_hidden_n = 0;
    {
        static int said;
        int ok = UGROW(g_hidden_seq, g_hidden_cap, window_count);
        ok &= UGROW(g_hidden_idx, g_hidden_idx_cap, window_count);
        if (!ok && !said) {
            said = 1;
            wm_logf("taskbar: out of memory listing %d hidden windows\n", window_count);
        }
    }
    g_ovf_w = 0;
    stamp_unopened();
    struct taskbar_geom g;
    taskbar_geom(&g);
    int icons = taskbar_icons_only();
    // ALONG THE STRIP from here on: x on a row, y on a column.
    int vert = taskbar_vertical();
    int mid = (vert ? screen_h : screen_w) / 2;
    int sw = start_btn_w();
    int lo = (vert ? g.py : g.px) + 4, hi = tray_left() - 8;
    int with_group = g_start_center;

    if (!g_start_center) {
        g_start_x = lo;
        lo += sw + TB_GAP;
    } else {
        g_start_x = mid - sw / 2;   // alone until there are buttons
    }
    int avail = hi - lo - (with_group ? sw + TB_GAP : 0);

    int listed = listed_count();
    resolve_pins();
    int npo = 0;   // pins with no window: each an icon-wide button of its own
    for (int k = 0; k < g_npins; k++) npo += !g_pin_running[k];
    if (!out || max <= 0 || (listed <= 0 && npo <= 0) || avail <= 0) { g_hidden = listed; return 0; }
    // An icon button: the icon and a margin on a row, a row's height on a
    // column -- which is every button's length in the rows layout.
    int rows = taskbar_rows();
    int icon_len = vert ? g.btn_h : g.btn_h + 8;
    int pw = icon_len;                         // a pin is its icon, as an icon button is
    // What a label is fitted to: the button's own width on a row (below),
    // the column's in the rows layout.
    int label_box = rows ? g.btn_w : 0;
    if (npo > max) npo = max;
    int pins_w = npo * (pw + TB_GAP);
    avail -= pins_w;
    if (avail < 0) avail = 0;

    // THE WIDTH, and whether to group -- `desktop.taskbar.combine`.
    // `full`: labelled buttons shrink first and group only if shrinking
    // is not enough, since grouping is a response to pressure. `always`
    // groups from the first window, `never` not at all. An icon button
    // never shrinks; it is already the icon.
    int grouped = g_combine == TASKBAR_COMBINE_ALWAYS;
    int may_group = g_combine == TASKBAR_COMBINE_FULL;
    int n = grouped ? group_count() : listed, w;
    if (icons || rows) {
        // A ROW never shrinks either: the column is long and its rows
        // fixed, so pressure groups, then overflows.
        w = icon_len;                          // 48 at the default: the icon is the button
        if (may_group && n * (w + TB_GAP) - TB_GAP > avail) { n = group_count(); grouped = 1; }
    } else {
        int natural = win_btn_w(), floor_w = btn_floor();
        w = fit_width(avail, n, natural);
        if (w < floor_w && may_group) {
            n = group_count();
            grouped = 1;
            w = fit_width(avail, n, natural);
        }
        if (w < floor_w) w = floor_w;          // past this, the overflow button
        // A GROUPED button may be wider than a plain one: there are few of
        // them and its label carries a count as well as a name ("notepad
        // (32)" at the plain width is "not (32)"). The icon is part of the
        // allowance, since make_label() is handed w minus the icon column.
        if (grouped) {
            int icon = taskbar_icon_size();
            int cap = natural + ugfx_text_width(" (99+)") + (icon ? icon + TB_ICON_GAP : 0);
            int wide = fit_width(avail, n, cap);
            if (wide > w) w = wide;
        }
    }
    // THE OVERFLOW BUTTON takes its room from the row only when something
    // will not fit -- Windows 11's "..." at the end of the strip.
    // WHENEVER ANYTHING IS HIDDEN AND IT FITS, IT IS THERE, the buttons
    // giving way to it down to none -- every window keeps a handle. A
    // strip too narrow for it alone keeps the buttons that fit: some
    // handles beat none. AN ACCEPTED LIMIT: the hidden windows then have
    // no handle on the strip at all, at widths no real screen reaches.
    int fit = (avail + TB_GAP) / (w + TB_GAP);
    if (fit > max - npo) fit = max - npo;
    int ovf = 0;
    if (n > fit) {
        struct taskbar_ovf_metrics om;
        taskbar_overflow_metrics(&om);
        if (avail >= om.w) {
            ovf = om.w;
            fit = (avail - ovf) / (w + TB_GAP);
            if (fit > max - npo) fit = max - npo;
            if (fit < 0) fit = 0;
        }
    }
    if (n > fit) n = fit;

    // THE PLACE. A centred group is centred on the SCREEN, as Windows'
    // is, and pushed aside only by what it would otherwise overlap.
    int row = n > 0 ? n * (w + TB_GAP) - TB_GAP : 0;
    if (npo) row += pins_w - (n > 0 ? 0 : TB_GAP);
    if (ovf) row += (n > 0 || npo ? TB_GAP : 0) + ovf;
    int group = row + (with_group ? sw + (row > 0 ? TB_GAP : 0) : 0);
    int x = lo;
    if (g_align_center || with_group) {
        x = mid - group / 2;
        if (x + group > hi) x = hi - group;
        if (x < lo) x = lo;
    }
    if (with_group) {
        g_start_x = x;
        x += sw + TB_GAP;
    }

    // THE ROW: each pin in its order -- its windows' buttons if it runs,
    // else the pin itself -- then every other window in rank order.
    int count = 0, wins = 0, cx = x;
    for (int k = -1; k < g_npins; k++) {
        if (k >= 0 && !g_pin_running[k]) {
            if (count < max) {
                fill_pin(&out[count++], g_pin_app[k], cx, pw, label_box);
                cx += pw + TB_GAP;
            }
            continue;
        }
        if (k < 0) continue;   // the unpinned come last, below
        uint32_t seq = 0;
        for (int i; (i = next_in_order(&seq)) >= 0; ) {
            if (g_pin_of[i] != k || unlisted(i) || (grouped && !starts_group(i))) continue;
            int members = grouped ? group_size(i) : 1;
            if (wins >= n || count >= max) { g_hidden += members; note_hidden(i, grouped); continue; }
            fill_button(&out[count], i, grouped ? group_front(i) : i, members, cx, w,
                        icons ? 0 : rows ? label_box : w);
            out[count].pinned = 1;
            count++; wins++;
            cx += w + TB_GAP;
        }
    }
    uint32_t seq = 0;
    for (int i; (i = next_in_order(&seq)) >= 0; ) {
        if (unlisted(i) || (g_npins && g_pin_of[i] >= 0)) continue;
        if (grouped && !starts_group(i)) continue;
        int members = grouped ? group_size(i) : 1;
        if (wins >= n || count >= max) {
            g_hidden += members;
            note_hidden(i, grouped);
            continue;
        }
        fill_button(&out[count], i, grouped ? group_front(i) : i, members, cx, w,
                        icons ? 0 : rows ? label_box : w);
        count++; wins++;
        cx += w + TB_GAP;
    }
    if (g_hidden && ovf) {
        g_ovf_x = cx;
        g_ovf_w = ovf;
    }
    if (g_drag.dragging) apply_drag(out, count);
    glide_reserve(count);
    return count;
}

void taskbar_start_rect(int *x, int *y, int *w, int *h) {
    static struct taskbar_button *b;   // static: see taskbar_layout_grown()
    static int cap;
    taskbar_layout_grown(&b, &cap);    // places g_start_x
    struct taskbar_geom g;
    taskbar_geom(&g);
    if (taskbar_vertical()) { *x = g.btn_x; *y = g_start_x; *w = g.btn_w; *h = start_btn_w(); }   // its length along
    else                    { *x = g_start_x; *y = g.btn_y; *w = start_btn_w(); *h = g.btn_h; }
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

// ---- hover -----------------------------------------------------------

static int g_hover = -1;
static int g_tip_ours;   // the panel tooltip is showing OUR text, so ours to cancel

int taskbar_hover(void) { return g_hover; }

void taskbar_update_hover(int mx, int my, uint8_t buttons) {
    // A held button keeps what it had -- the rule wm_overlay_hover()
    // applies to every overlay.
    if (buttons & 0x1) return;
    int want = -1;
    const char *tip = 0;
    int tx = 0, tw = 0;
    int peek_wins[8], peek_n = 0, peek_x = 0, peek_w = 0;
    int band = taskbar_band_hit(mx, my) && !wm_top_covers_screen();
    if (band) {
        int sx, sy, sw, sh;
        taskbar_start_hit_rect(&sx, &sy, &sw, &sh);
        if (uui_hit(sx, sy, sw, sh, mx, my)) {
            want = TASKBAR_HOVER_START;
        } else {
            static struct taskbar_button *b;
            static int cap;
            static char ovf_tip[32];
            int n = taskbar_layout_grown(&b, &cap);
            int ox, ow, hidden = taskbar_overflow(&ox, &ow);
            if (hidden && slice_hit(ox, ow, mx, my)) {
                want = TASKBAR_HOVER_OVERFLOW;
                k_snprintf(ovf_tip, sizeof ovf_tip, "%d more window%s", hidden, hidden == 1 ? "" : "s");
                tip = ovf_tip; tx = ox; tw = ow;
                n = 0;
            }
            for (int k = 0; k < n; k++) {
                if (!slice_hit(b[k].x, b[k].w, mx, my))
                    continue;
                if (b[k].first < 0) {
                    // A PIN: its app's name, and nothing to peek at.
                    want = TASKBAR_HOVER_PIN((int)(b[k].pin_app - gui_app_registry));
                    // A row already says the name, unless it was cut short.
                    if (!taskbar_rows() || b[k].elided) {
                        tip = b[k].pin_app->name ? b[k].pin_app->name : b[k].label;
                        tx = b[k].x; tw = b[k].w;
                    }
                    break;
                }
                want = b[k].first;
                // THE PEEK CARD, where it can show every window the
                // button stands for -- in open order, as the strip is.
                if (wm_peek_mode() != WM_PEEK_OFF) {
                    uint32_t seq = 0;
                    for (int i; peek_n < 8 && (i = next_in_order(&seq)) >= 0; )
                        if (!unlisted(i) && (i == b[k].first ||
                                             (b[k].count > 1 && same_app(i, b[k].first))))
                            peek_wins[peek_n++] = i;
                    for (int j = 0; j < peek_n; j++)
                        if (!wm_peek_can_show(peek_wins[j])) peek_n = 0;
                    peek_x = b[k].x; peek_w = b[k].w;
                }
                // Otherwise the title, only where the button does not
                // already say it -- Explorer's rule. A grouped button's
                // list is one click away.
                if (!peek_n && (taskbar_icons_only() || b[k].elided) &&
                    b[k].count == 1)
                    { tip = windows[b[k].first]->title; tx = b[k].x; tw = b[k].w; }
                // An app's count took the group's corner: the group's
                // count is said here instead.
                else if (!peek_n && taskbar_icons_only() && b[k].count > 1 &&
                         b[k].app_badge > 0) {
                    static char group_tip[64];
                    k_snprintf(group_tip, sizeof group_tip, "%s, %d windows", b[k].label, b[k].count);
                    tip = group_tip; tx = b[k].x; tw = b[k].w;
                }
                break;
            }
        }
    }
    wm_peek_hover(peek_wins, peek_n, peek_x, peek_w, mx, my);
    if (tip && !start_menu_open) {
        struct taskbar_geom g;
        taskbar_geom(&g);
        if (taskbar_vertical()) wm_tooltip_track(tip, g.btn_x, tx, g.btn_w, tw);
        else                    wm_tooltip_track(tip, tx, g.btn_y, tw, g.btn_h);
        g_tip_ours = 1;
    } else if (g_tip_ours) {
        wm_tooltip_cancel();
        g_tip_ours = 0;
    }
    if (want == g_hover) return;
    if (want >= 0 && g_hover < 0) wm_recent_refresh();   // its jump list's files, checked
    g_hover = want;
    damage_strip();
}

// ---- clicks ----------------------------------------------------------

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
static int g_ovf_armed;   // pressed on the overflow button; it opens on the release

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

// Opens the list of windows a collapsed button stands for -- Windows'
// jump list, KDE's grouped-task popup. Anchored at the button's top-left
// on the taskbar; context_menu_open_at() lifts it clear of the strip.
static void open_group_menu(const struct taskbar_button *b) {
    int n = 0, want = 0;
    uint32_t seq = 0;
    // Counted by the loop's own test, so the rows fit what it writes.
    for (int j = 0; j < window_count; j++) want += !unlisted(j) && same_app(b->first, j);
    if (!tb_rows_fit(&g_group, want, 4)) {
        wm_logf("taskbar: out of memory listing a group\n");
        return;
    }
    struct context_menu_item *rows = g_group.rows;
    for (int i; n < want && (i = next_in_order(&seq)) >= 0; ) {
        if (unlisted(i) || !same_app(b->first, i)) continue;
        k_strlcpy(g_group.label[n], windows[i]->title, sizeof g_group.label[n]);
        g_group.target[n] = windows[i]->open_seq;
        rows[n] = (struct context_menu_item){ .label = g_group.label[n], .on_select = row_raise,
                                                .ctx = &g_group.target[n],
                                                .icon = wm_window_icon_name(i) };
        n++;
    }
    if (n == 0) return;
    const struct gui_app *app = wm_window_entry(b->first);
    if (app && app->app_id) {
        rows[n++] = (struct context_menu_item){ .separator = 1 };
        rows[n++] = (struct context_menu_item){ .label = taskbar_pin_label(app),
                                                  .on_select = taskbar_pin_toggle,
                                                  .ctx = (void *)app, .icon = "tb-pin" };
    }
    int all = taskbar_app_windows(b->first);
    if (all > 1) {
        g_group_seq = windows[b->first]->open_seq;
        k_snprintf(g_close_all_label, sizeof g_close_all_label, "Close all %d windows", all);
        rows[n++] = (struct context_menu_item){ .separator = 1 };
        rows[n++] = (struct context_menu_item){ .label = g_close_all_label,
                                                  .on_select = group_close_all,
                                                  .ctx = &g_group_seq, .icon = "tb-close-all",
                                                  .tint = UTHEME_ACT_DANGER };
    }
    int ax, ay;
    taskbar_menu_anchor(b->x, &ax, &ay);
    context_menu_open_at(ax, ay, rows, n);
}

// The windows behind the overflow button, in strip order.
static void open_overflow_menu(void) {
    int ox, ow, n = 0;
    if (!taskbar_overflow(&ox, &ow)) return;
    if (!tb_rows_fit(&g_ovf, g_hidden_n, 0)) {
        wm_logf("taskbar: out of memory listing %d hidden windows\n", g_hidden_n);
        return;
    }
    for (int k = 0; k < g_hidden_n; k++) {
        int i = wm_window_by_seq(g_hidden_seq[k]);
        if (i < 0) continue;
        k_strlcpy(g_ovf.label[n], windows[i]->title, sizeof g_ovf.label[n]);
        g_ovf.target[n] = g_hidden_seq[k];
        g_ovf.rows[n] = (struct context_menu_item){ .label = g_ovf.label[n], .on_select = row_raise,
                                                    .ctx = &g_ovf.target[n],
                                                    .icon = wm_window_icon_name(i) };
        n++;
    }
    int ax, ay;
    taskbar_menu_anchor(ox, &ax, &ay);
    if (n) context_menu_open_at(ax, ay, g_ovf.rows, n);
}

// Acting on one window: raise it, recover it, or minimize it. Unchanged
// behaviour, moved here so the button rect it is tested against is the
// one taskbar_layout() placed.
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

// What a click on a button does: a pin starts its app, a group lists
// its windows, a window comes forward (or goes, when it has the focus).
static void button_act(struct taskbar_button *b) {
    if (b->pin_app) open_app(b->pin_app);
    else if (b->count > 1) open_group_menu(b);
    else taskbar_activate(b->first);
}

// A NEW WINDOW of the button's app -- its pin, or the entry its window was
// started from. A single-instance app's twin hands over and raises the one
// it has. 0 for a window no entry started (a program run from a Terminal).
static int button_new_window(const struct taskbar_button *b) {
    const struct gui_app *app = b->pin_app ? b->pin_app : wm_window_entry(b->first);
    if (!app || !app->exec_path) return 0;
    open_app(app);
    return 1;
}

int taskbar_activate_nth(int n) {
    static struct taskbar_button *b;
    static int cap;
    int count = taskbar_layout_grown(&b, &cap);
    if (n < 0 || n >= count) return 0;
    button_act(&b[n]);
    return 1;
}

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

int taskbar_number_rect(const struct taskbar_button *b, int index, int x,
                        int *bx, int *by, int *bw, int *bh) {
    if (!g_numbers || index < 0 || index >= 9 || b->dragging) return 0;
    int isz = taskbar_icon_size();
    int icons = taskbar_icons_only() || (b->first < 0 && !taskbar_rows());
    int ox, oy, ow, oh;
    taskbar_button_box(b, x, &ox, &oy, &ow, &oh);
    int ix = icons ? ox + (ow - isz) / 2 : ox + TB_PAD;
    // In the caption face the digit is drawn in, and INSIDE the icon's
    // top-right corner: past it, it covers a labelled button's title.
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_caption());
    *bh = ugfx_char_h();
    ugfx_set_font(was);
    *bw = *bh;
    *bx = ix + isz - *bw;
    *by = oy + 1;
    return 1;
}

// The PRESS only arms the button: whether it was a click or the start of
// a drag is decided by what the pointer does next (taskbar_update_press).
int taskbar_handle_click(int mx, int my) {
    static struct taskbar_button *btns;
    static int cap;
    int n = taskbar_layout_grown(&btns, &cap);
    int ox, ow;
    if (taskbar_overflow(&ox, &ow) && slice_hit(ox, ow, mx, my)) {
        if (g_tip_ours) { wm_tooltip_cancel(); g_tip_ours = 0; }
        wm_peek_close();
        g_ovf_armed = 1;
        damage_strip();
        return 1;
    }
    for (int b = 0; b < n; b++) {
        if (!slice_hit(btns[b].x, btns[b].w, mx, my)) continue;
        if (g_tip_ours) { wm_tooltip_cancel(); g_tip_ours = 0; }
        wm_peek_close();
        g_drag.armed = 1;
        g_drag.dragging = 0;
        g_drag.key = btns[b].key;
        g_drag.press_x = mx;
        g_drag.press_y = my;
        g_drag.mx = along(mx, my);
        g_drag.grab_dx = g_drag.mx - btns[b].x;
        g_drag.shift = (wm_rawin_pointer_mods() & KEY_MOD_SHIFT) != 0;
        damage_strip();
        return 1;
    }
    return 0;
}

int taskbar_handle_middle_click(int mx, int my) {
    if (!taskbar_band_hit(mx, my) || wm_top_covers_screen()) return 0;
    static struct taskbar_button *btns;
    static int cap;
    int n = taskbar_layout_grown(&btns, &cap);
    for (int b = 0; b < n; b++) {
        if (!slice_hit(btns[b].x, btns[b].w, mx, my)) continue;
        if (g_tip_ours) { wm_tooltip_cancel(); g_tip_ours = 0; }
        wm_peek_close();
        button_new_window(&btns[b]);
        break;
    }
    return 1;
}

uint32_t taskbar_armed_key(void) { return g_drag.armed ? g_drag.key : 0; }
int taskbar_overflow_armed(void) { return g_ovf_armed; }

int taskbar_drag_state(int *armed, int *dragging) {
    if (armed) *armed = g_drag.armed;
    if (dragging) *dragging = g_drag.dragging;
    return g_drag.armed;
}

// THE DROP: the row as apply_drag() left it becomes the order. Every
// listed window is re-ranked, a group's members together and in their
// existing order, from the same counter new windows draw from -- so the
// ranks stay unique and a window opened later still lands at the end.
//
// THE WINDOWS BEHIND THE OVERFLOW BUTTON ARE RE-RANKED TOO, after the
// row and in their own order: left on their older ranks they would sort
// FIRST, and the drop would swap the row the user just arranged into
// the overflow list.
static void commit_order(void) {
    static struct taskbar_button *b;
    static int cap;
    int n = taskbar_layout_grown(&b, &cap);
    // THE PINS' ORDER is the order their buttons now stand in, a pin's
    // windows counting as the pin; an unpinned window dropped among them
    // goes back behind them, as the layout always places it.
    static const char **ids;
    static int ids_cap;
    if (g_npins && UGROW(ids, ids_cap, n + 1)) {
        int m = 0;
        for (int k = 0; k < n; k++) {
            if (!b[k].pinned) continue;
            const struct gui_app *a = b[k].pin_app ? b[k].pin_app : wm_window_entry(b[k].first);
            if (!a || !a->app_id || (m && !k_strcmp(ids[m - 1], a->app_id))) continue;
            int dup = 0;
            for (int j = 0; j < m; j++) dup |= !k_strcmp(ids[j], a->app_id);
            if (!dup) ids[m++] = a->app_id;
        }
        start_store_tb_reorder(ids, m);
    }
    uint32_t first_new = 0;
    for (int k = 0; k < n; k++) {
        int starter = -1;
        for (int i = 0; b[k].first >= 0 && i < window_count; i++)
            if (windows[i]->open_seq == b[k].key) starter = i;
        if (starter < 0) continue;
        if (!first_new) first_new = wm_next_open_seq();
        if (b[k].count == 1) { windows[starter]->task_rank = wm_next_open_seq(); continue; }
        // A group: its members in their current rank order.
        uint32_t seq = 0;
        static int *members;
        static int mcap;
        if (!UGROW(members, mcap, window_count)) continue;   // its old ranks stay
        int m = 0;
        for (int i; m < mcap && (i = next_in_order(&seq)) >= 0; )
            if (strip_window(i) && same_app(i, starter)) members[m++] = i;
        for (int j = 0; j < m; j++) windows[members[j]]->task_rank = wm_next_open_seq();
    }
    if (!first_new) return;
    // Every strip window still ranked below the row is a hidden one --
    // or one unlisted for now (a screenshot hiding its tool), which would
    // otherwise come back at the front. The walk stops at the first new
    // rank, where it would meet the windows it has just re-ranked.
    uint32_t seq = 0;
    for (int i; (i = next_in_order(&seq)) >= 0 && seq < first_new; )
        if (strip_window(i)) windows[i]->task_rank = wm_next_open_seq();
}

// Raise without the toggle a click has: a drag-over wants the window IN
// FRONT, and minimizing it because it happened to be focused would be
// the opposite of what the drop needs.
static void bring_forward(int i) {
    if (i < 0 || i >= window_count) return;
    wm_window_unminimize(i);
    wm_ensure_reachable(i);
    raise_with_dialogs(i);
    WM_REDRAW();
}

#define TB_DND_RAISE_MS 600   // a drag resting this long on a button raises its window

void taskbar_update_press(int mx, int my, uint8_t buttons) {
    int down = buttons & 0x1;

    // A CROSS-WINDOW DRAG resting on a button brings that window forward,
    // as Windows and KDE do, so the drop can land in it. Once per rest.
    static uint32_t dnd_key;
    static uint64_t dnd_since;
    if (wm_dnd_active() && down && taskbar_band_hit(mx, my) && !wm_top_covers_screen()) {
        static struct taskbar_button *b;
        static int cap;
        int n = taskbar_layout_grown(&b, &cap);
        uint32_t key = 0;
        int first = -1;
        for (int k = 0; k < n; k++)
            if (slice_hit(b[k].x, b[k].w, mx, my))
                { key = b[k].key; first = b[k].first; }
        uint64_t now = sys_monotonic_ns();
        if (key != dnd_key) { dnd_key = key; dnd_since = key ? now | 1 : 0; }
        else if (key && dnd_since && now - dnd_since >= (uint64_t)TB_DND_RAISE_MS * 1000000ull) {
            bring_forward(first);
            dnd_since = 0;
        }
    } else {
        dnd_key = 0;
    }

    if (g_ovf_armed && !down) {
        g_ovf_armed = 0;
        int ox, ow;
        if (taskbar_overflow(&ox, &ow) && slice_hit(ox, ow, mx, my))
            open_overflow_menu();
        damage_strip();
    }
    if (!g_drag.armed) return;
    if (down) {
        if (along(mx, my) == g_drag.mx && g_drag.dragging) return;
        g_drag.mx = along(mx, my);
        int dx = mx - g_drag.press_x, dy = my - g_drag.press_y;
        if (!g_drag.dragging && (dx > TB_DRAG_START || dx < -TB_DRAG_START ||
                                 dy > TB_DRAG_START || dy < -TB_DRAG_START))
            g_drag.dragging = 1;
        if (g_drag.dragging) damage_strip();
        return;
    }

    // THE RELEASE. A drag commits its order; a press that never became
    // one is a click -- if it was released on the button it went down on.
    if (g_drag.dragging) {
        commit_order();
    } else {
        static struct taskbar_button *b;
        static int cap;
        int n = taskbar_layout_grown(&b, &cap);
        for (int k = 0; k < n; k++) {
            if (b[k].key != g_drag.key) continue;
            if (!slice_hit(b[k].x, b[k].w, mx, my)) break;
            if (!g_drag.shift || !button_new_window(&b[k])) button_act(&b[k]);
            break;
        }
    }
    g_drag.armed = 0;
    g_drag.dragging = 0;
    damage_strip();
}

// ---- the glide ----------------------------------------------------------

#define TB_GLIDE_MS 150

// AN EVICTING CACHE, one entry per button on the strip: a button the
// cache has not seen takes the least recently asked entry. Grown to the
// most buttons a layout has placed (glide_reserve()), so no button on
// screen evicts another's tween.
static struct glide {
    uint32_t key;
    int target;
    struct utween tw;
    uint64_t used;        // the frame it was last asked about; oldest is reused
} *g_glide;
static int g_glide_cap;
static uint64_t g_frame;
static int g_gliding, g_gliding_prev;
static uint32_t g_glide_frames;   // frames that drew a glide, ever -- a test's counter
static uint64_t g_glide_drawn_ns; // when the last glide frame was drawn

static void glide_reserve(int n) {
    int had = g_glide_cap;
    if (!UGROW(g_glide, g_glide_cap, n)) return;   // the cache just evicts more
    for (int k = had; k < g_glide_cap; k++) g_glide[k] = (struct glide){ 0 };
}

int taskbar_gliding(void) { return g_gliding_prev; }
uint32_t taskbar_glide_frames(void) { return g_glide_frames; }

int taskbar_draw_x(const struct taskbar_button *b) {
    unsigned long long now = wm_frame_ns();
    if (g_glide_cap <= 0) glide_reserve(1);
    if (g_glide_cap <= 0) return b->x;   // out of memory: no glide
    struct glide *e = 0, *oldest = &g_glide[0];
    for (int k = 0; k < g_glide_cap; k++) {
        if (g_glide[k].key == b->key) { e = &g_glide[k]; break; }
        if (g_glide[k].used < oldest->used) oldest = &g_glide[k];
    }
    if (!e) {
        // A button seen for the first time APPEARS where it belongs.
        e = oldest;
        e->key = b->key;
        e->target = b->x;
        utween_start(&e->tw, b->x, b->x, 0, now);
    }
    e->used = ++g_frame;
    if (b->dragging || !wm_anim_enabled()) {
        // Under the pointer: exactly where it is. Recorded as the
        // resting value, so the drop glides FROM here into its slot.
        e->target = b->x;
        utween_start(&e->tw, b->x, b->x, 0, now);
        return b->x;
    }
    if (b->x != e->target) {
        e->target = b->x;
        utween_retarget(&e->tw, b->x, TB_GLIDE_MS, now);
    }
    int x = utween_value(&e->tw, now);
    if (utween_active(&e->tw)) g_gliding = 1;
    return x;
}

// Called once per strip draw: whether anything glided this frame decides
// whether the strip wants another. It does NOT ask for it here --
// see taskbar_glide_step().
void taskbar_glide_frame_done(void) {
    g_gliding_prev = g_gliding;
    if (g_gliding) {
        g_glide_frames++;
        g_glide_drawn_ns = sys_monotonic_ns();
    }
    g_gliding = 0;
}

static int glide_due_in_ms(void) {
    if (!g_gliding_prev) return -1;
    uint64_t since = (sys_monotonic_ns() - g_glide_drawn_ns) / 1000000;
    return since >= WM_ANIM_FRAME_MS ? 0 : (int)(WM_ANIM_FRAME_MS - since);
}

int taskbar_glide_wait_ms(void) { return glide_due_in_ms(); }

void taskbar_glide_step(void) {
    if (glide_due_in_ms() == 0) damage_strip();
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
    damage_strip();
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
    damage_strip();
}


int taskbar_handle_right_click(int mx, int my) {
    static struct taskbar_button *btns;
    static int cap;
    int n = taskbar_layout_grown(&btns, &cap);
    int ox, ow;
    if (taskbar_overflow(&ox, &ow) && slice_hit(ox, ow, mx, my)) {
        open_overflow_menu();
        return 1;
    }
    for (int b = 0; b < n; b++) {
        if (!slice_hit(btns[b].x, btns[b].w, mx, my)) continue;
        int ax, ay;
        taskbar_menu_anchor(btns[b].x, &ax, &ay);
        if (btns[b].pin_app) {
            // A PIN WITH NO WINDOW: its jump list, which starts it or
            // takes the pin away in place of a window's rows.
            taskbar_jumplist_open(btns[b].pin_app, -1, ax, ay);
        } else if (btns[b].count > 1) {
            // A group of an app with an entry: its jump list, the windows
            // left to the left click's list (open_group_menu()).
            const struct gui_app *app = wm_window_entry(btns[b].first);
            if (app && app->app_id) taskbar_jumplist_open_group(app, btns[b].first, ax, ay);
            else open_group_menu(&btns[b]);
        } else {
            // The app's jump list, the window's own menu under More --
            // KDE's task menu (wm_open_taskbar_window_menu()).
            wm_open_taskbar_window_menu(btns[b].first, mx, my);
        }
        return 1;
    }
    // Not a window button: the Start button has its tools menu, the
    // empty strip the taskbar's own, and the tray nothing -- its items
    // act on a left click, and one may want a menu of its own later.
    int sx, sy, sw, sh;
    taskbar_start_hit_rect(&sx, &sy, &sw, &sh);
    if (uui_hit(sx, sy, sw, sh, mx, my)) {
        taskbar_menu_open_start(mx, my);
        return 1;
    }
    if (along(mx, my) >= tray_left()) return 0;
    taskbar_menu_open_strip(mx, my);
    return 1;
}
