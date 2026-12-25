// The strip's surface: what toywm tells, the pointer over it, what its
// buttons ask, and its reports -- see bar.h. The layout and the drawing are
// taskbar_layout.c's and taskbar_draw.c's, the tray's tray.c's.
#include "bar.h"
#include "taskbar.h"
#include "tray.h"
#include "winlist.h"
#include "deskshell_internal.h"
#include "base/uappreg.h"
#include "base/ustartstore.h"
#include "base/ugrow.h"
#include "base/utween.h"
#include "ui/ugfx.h"
#include "ui/uui_anim.h"
#include "ui/utheme.h"
#include "win_proto.h"
#include "rt/sys.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct uapp_window *g_win;

struct tb_drag tb_drag;
int tb_hover = -1;
int tb_ovf_armed;
int tb_start_up;

// The pointer as last heard, for the report: a test asks whether it got here.
static struct { const char *ev; int x, y; unsigned buttons; } g_last = { "none", -1, -1, 0 };
static unsigned g_motions, g_presses, g_clicks;
// What a slide costs (deskshell_test): WIN_EV_SHELL_BAR heard, frames asked
// for, and of those the tray's own (its clock turning, its facts moving).
static unsigned g_heard_bar, g_redraws, g_tray_redraws;
static int g_px = -1, g_py = -1;   // the pointer in the band, -1 off it
static int g_held;                 // the left button went down on the strip and is not up yet

static int drawn(void) { return tb_told.ok && (tb_told.mods & WIN_BAR_DRAWN); }

static void redraw(void) {
    if (!g_win || !tb_told.ok) return;
    g_redraws++;
    uapp_window_redraw(g_win);
}

// --- the glide ------------------------------------------------------------------
//
// A button whose slot changes GLIDES there over a short tween (`desktop.
// animations` off: at once), one frame per UUI_ANIM_FRAME_MS. AN EVICTING
// CACHE, one entry per button: a button not seen takes the least recently
// asked entry; grown to the most buttons a layout placed, so none on screen
// evicts another's tween.
#define TB_GLIDE_MS 150

static struct glide {
    uint32_t key;
    int target;
    struct utween tw;
    uint64_t used;
} *g_glide;
static int g_glide_cap;
static uint64_t g_frame;
static int g_gliding, g_gliding_prev;
static uint32_t g_glide_frames;   // frames that drew a glide, ever -- a test's counter

static void glide_reserve(int n) {
    int had = g_glide_cap;
    if (!UGROW(g_glide, g_glide_cap, n)) return;   // the cache just evicts more
    for (int k = had; k < g_glide_cap; k++) g_glide[k] = (struct glide){ 0 };
}

int tb_gliding(void) { return g_gliding_prev; }
uint32_t tb_glide_frames(void) { return g_glide_frames; }

int tb_draw_x(const struct tb_button *b, uint64_t now) {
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
    if (b->dragging || !tb_conf.anim) {
        // Under the pointer: exactly where it is, recorded as the resting
        // value, so the drop glides FROM here into its slot.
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

void tb_glide_frame_done(void) {
    g_gliding_prev = g_gliding;
    if (g_gliding) {
        g_glide_frames++;
        uui_anim_request();   // the next frame of it
    }
    g_gliding = 0;
}

// --- the drag ------------------------------------------------------------------------
//
// THE LIVE REORDER: the dragged button leaves its slot and follows the
// pointer, clamped to the row; the slot it is nearest is where it would land,
// and the others close up around it. THE WIDTHS DIFFER -- a pin is its icon, a
// window's button its label too -- so a slot's x is the sum of the buttons
// before it. A DRAG STAYS ON ITS OWN SIDE: pinned buttons among the pins, the
// rest after them (KDE's "Keep launchers separate").
#define TB_DRAG_START 4   // px before a press becomes a drag: Windows' SM_CXDRAG

void tb_apply_drag(struct tb_button *out, int count) {
    int d = -1, npinned = 0;
    for (int k = 0; k < count; k++) {
        if (out[k].key == tb_drag.key) d = k;
        npinned += out[k].pinned;
    }
    if (d < 0 || count < 2) return;
    int lo = out[d].pinned ? 0 : npinned, hi = out[d].pinned ? npinned - 1 : count - 1;
    int x0 = out[0].x;
    struct tb_button moved = out[d];
    for (int k = d; k < count - 1; k++) out[k] = out[k + 1];   // out of the row
    int t = lo, best = 0x7fffffff, vis = tb_drag.mx - tb_drag.grab_dx, vlo = x0, vhi = x0;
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

// --- what is asked of the compositor -----------------------------------------------

static struct tb_button *g_b;
static int g_bcap, g_nb;

static void relayout(void) { g_nb = tb_layout(&g_b, &g_bcap); glide_reserve(g_nb); }

static uint32_t seq_of(const struct tb_button *b) {
    const struct win_view_list *l = winlist();
    return b->first >= 0 && b->first < l->count ? l->r[b->first].open_seq : 0;
}

static void slice_of(const struct tb_button *b, int *x, int *y, int *w, int *h) { tb_slice(b->x, b->w, x, y, w, h); }

// THE BUTTONS' RECTS, sent when a layout moves one: the minimize animation's
// target and a drag-and-drop's hover, in the strip's order -- Start's first,
// a group's every window, the hidden ones with the overflow button's.
struct sent_rect { uint32_t seq; int c; int x, y, w, h; };
static struct sent_rect *g_sent, *g_now;
static unsigned g_drag_rects;   // sent with a drag under way: none should be
static int g_nsent, g_sent_cap, g_now_cap;

static void add_rect(int *n, uint32_t seq, int c, int x, int y, int w, int h) {
    if (!UGROW(g_now, g_now_cap, *n + 1)) return;
    g_now[(*n)++] = (struct sent_rect){ seq, c, x, y, w, h };
}

static void send_rects(void) {
    if (tb_drag.dragging || !tb_told.strip_ok) return;   // the drop sends the set
    const struct win_view_list *l = winlist();
    int n = 0, x, y, w, h;
    tb_start_box(&x, &y, &w, &h);
    add_rect(&n, 0, WIN_RECT_START, x, y, w, h);
    for (int k = 0; k < g_nb; k++) {
        const struct tb_button *b = &g_b[k];
        if (b->first < 0) continue;
        tb_button_box(b, b->x, &x, &y, &w, &h);
        for (int j = 0; j < l->count; j++)
            if (j == b->first || (b->count > 1 && l->r[j].group == l->r[b->first].group))
                add_rect(&n, l->r[j].open_seq, 0, x, y, w, h);
    }
    const uint32_t *hidden;
    int nh = tb_hidden(&hidden), ox, ow;
    if (nh && tb_overflow(&ox, &ow)) {
        struct tb_button fake = { .w = ow };
        tb_button_box(&fake, ox, &x, &y, &w, &h);
        for (int k = 0; k < nh; k++) add_rect(&n, hidden[k], WIN_RECT_HIDDEN, x, y, w, h);
    }
    if (n == g_nsent && !memcmp(g_now, g_sent, (size_t)n * sizeof *g_now)) return;
    if (tb_drag.dragging) g_drag_rects += (unsigned)n;
    for (int k = 0; k < n; k++)
        uapp_shell_win_ask(WIN_SHELL_WIN_RECTS, g_now[k].seq, g_now[k].c | (k ? 0 : WIN_RECT_FIRST), g_now[k].x,
                           g_now[k].y, g_now[k].w, g_now[k].h);
    if (!UGROW(g_sent, g_sent_cap, n)) { g_nsent = 0; return; }
    memcpy(g_sent, g_now, (size_t)n * sizeof *g_now);
    g_nsent = n;
}

// THE TOOLTIP AND THE PEEK, said when what the pointer is on changes.
static struct { int what, c; uint32_t b; int x, y, w, h; } g_tip_sent, g_peek_sent;

static void say_tip(int kind, uint32_t b, int count, int pos, int len) {
    struct tb_geom g;
    tb_geom(&g);
    int x = pos, y = g.btn_y, w = len, h = g.btn_h;
    if (tb_vertical()) { x = g.btn_x; y = pos; w = g.btn_w; h = len; }
    int what = kind ? WIN_SHELL_WIN_TIP : WIN_SHELL_WIN_UNTIP, c = kind | count << 8;
    if (!kind) { b = 0; c = 0; x = y = w = h = 0; }
    if (what == g_tip_sent.what && b == g_tip_sent.b && c == g_tip_sent.c && x == g_tip_sent.x &&
        y == g_tip_sent.y && w == g_tip_sent.w && h == g_tip_sent.h)
        return;
    g_tip_sent.what = what; g_tip_sent.b = b; g_tip_sent.c = c;
    g_tip_sent.x = x; g_tip_sent.y = y; g_tip_sent.w = w; g_tip_sent.h = h;
    uapp_shell_win_ask(what, b, c, x, y, w, h);
}

static void say_peek(uint32_t seq, int group, int pos, int len, int close) {
    int x, y, w, h;
    tb_slice(pos, len, &x, &y, &w, &h);
    if (!seq) x = y = w = h = 0;
    int c = (group ? WIN_PEEK_GROUP : 0) | (close ? WIN_PEEK_CLOSE : 0);
    if (!close && seq == g_peek_sent.b && c == g_peek_sent.c && x == g_peek_sent.x && y == g_peek_sent.y &&
        w == g_peek_sent.w && h == g_peek_sent.h)
        return;
    g_peek_sent.b = seq; g_peek_sent.c = c & ~WIN_PEEK_CLOSE;
    g_peek_sent.x = x; g_peek_sent.y = y; g_peek_sent.w = w; g_peek_sent.h = h;
    uapp_shell_win_ask(WIN_SHELL_WIN_PEEK, seq, c, x, y, w, h);
}

static int in_slice(int pos, int len, int x, int y) {
    int sx, sy, sw, sh;
    tb_slice(pos, len, &sx, &sy, &sw, &sh);
    return x >= sx && y >= sy && x < sx + sw && y < sy + sh;
}

// What the pointer is over, and the tooltip or peek it wants (Explorer's rule:
// a title only where the button does not already say it).
static void update_hover(void) {
    int want = -1;
    if (g_px >= 0 && tb_told.strip_ok && tb_along(g_px, g_py) < tray_left()) {
        int sx, sy, sw, sh;
        tb_start_hit(&sx, &sy, &sw, &sh);
        int ox, ow, hidden = tb_overflow(&ox, &ow);
        if (g_px >= sx && g_py >= sy && g_px < sx + sw && g_py < sy + sh) {
            want = TB_HOVER_START;
            say_peek(0, 0, 0, 0, 0);
            say_tip(0, 0, 0, 0, 0);
        } else if (hidden && in_slice(ox, ow, g_px, g_py)) {
            want = TB_HOVER_OVERFLOW;
            say_peek(0, 0, 0, 0, 0);
            say_tip(WIN_BAR_TIP_OVERFLOW, (uint32_t)hidden, 0, ox, ow);
        } else {
            int k = 0;
            for (; k < g_nb && !in_slice(g_b[k].x, g_b[k].w, g_px, g_py); k++) {}
            const struct tb_button *b = k < g_nb ? &g_b[k] : 0;
            if (b && b->first < 0) {
                want = TB_HOVER_PIN((int)(b->pin_app - gui_app_registry));
                say_peek(0, 0, 0, 0, 0);
                // A row already says the name, unless it was cut short.
                if (!tb_rows() || b->elided)
                    say_tip(WIN_BAR_TIP_PIN, gui_app_hash(b->pin_app->app_id), 0, b->x, b->w);
                else
                    say_tip(0, 0, 0, 0, 0);
            } else if (b) {
                want = b->first;
                say_peek(seq_of(b), b->count > 1, b->x, b->w, 0);
                if ((tb_icons_only() || b->elided) && b->count == 1)
                    say_tip(WIN_BAR_TIP_TITLE, seq_of(b), 0, b->x, b->w);
                else if (tb_icons_only() && b->count > 1 && b->app_badge > 0)
                    say_tip(WIN_BAR_TIP_GROUP, seq_of(b), b->count, b->x, b->w);
                else
                    say_tip(0, 0, 0, 0, 0);
            }
        }
    }
    if (want == -1) {
        say_peek(0, 0, 0, 0, 0);
        say_tip(0, 0, 0, 0, 0);
    }
    if (want == tb_hover) return;
    tb_hover = want;
    redraw();
}

static uint32_t g_click_owed;   // a click drawn, to be asked with its frame

static void send_owed_click(void) {
    if (!g_click_owed) return;
    uapp_shell_win(WIN_SHELL_WIN_CLICK, g_click_owed);
    g_click_owed = 0;
}

// A strip not drawn has no frame to carry it: asked at once.
static void send_owed_click_unless_drawn(void) {
    if (!g_win || !drawn()) send_owed_click();
}

// What a click on a button does: a pin starts its app, a group lists its
// windows, a window comes forward (or goes, when it has the focus).
static void button_act(const struct tb_button *b) {
    int x, y, w, h;
    slice_of(b, &x, &y, &w, &h);
    if (b->pin_app) uapp_shell_win_ask(WIN_SHELL_WIN_LAUNCH, gui_app_hash(b->pin_app->app_id), 0, x, y, w, h);
    else if (b->count > 1) uapp_shell_win_ask(WIN_SHELL_WIN_MENU, seq_of(b), WIN_BAR_MENU_LIST, x, y, w, h);
    else {
        // THE ANSWER IS DRAWN FIRST, and the click goes with that frame
        // (on_draw()): asked first, toywm raised the window in one frame and
        // the button changed a refresh later. Windows' taskbar answers at
        // once the same way.
        winlist_predict_click(seq_of(b));
        g_click_owed = seq_of(b);
        redraw();
        send_owed_click_unless_drawn();
    }
    g_clicks++;
}

// THE DROP: the row as tb_apply_drag() left it becomes the order -- the pins'
// in the store, the windows' ranks -- asked of the compositor, and taken here
// at once so the row does not glide back to where it was until it answers.
static void commit_order(void) {
    relayout();
    static const char **ids;
    static int ids_cap;
    int m = 0;
    if (UGROW(ids, ids_cap, g_nb + 1)) {
        for (int k = 0; k < g_nb; k++) {
            if (!g_b[k].pinned) continue;
            const struct gui_app *a = g_b[k].pin_app ? g_b[k].pin_app : tb_entry_of(g_b[k].first);
            if (!a || !a->app_id) continue;
            int dup = 0;
            for (int j = 0; j < m; j++) dup |= !strcmp(ids[j], a->app_id);
            if (!dup) ids[m++] = a->app_id;
        }
    }
    for (int j = 0; j < m; j++)
        uapp_shell_win_ask(WIN_SHELL_WIN_PIN_ORDER, gui_app_hash(ids[j]),
                           (j ? 0 : WIN_ORDER_FIRST) | (j == m - 1 ? WIN_ORDER_LAST : 0), 0, 0, 0, 0);
    if (m) start_store_tb_reorder(ids, m);   // this process's copy; toywm writes the file
    static uint32_t *seqs;
    static uint8_t *grouped;
    static int scap, gcap;
    int n = 0;
    if (UGROW(seqs, scap, g_nb + 1) && UGROW(grouped, gcap, g_nb + 1))
        for (int k = 0; k < g_nb; k++)
            if (g_b[k].first >= 0) { seqs[n] = g_b[k].key; grouped[n++] = g_b[k].count > 1; }
    for (int k = 0; k < n; k++)
        uapp_shell_win_ask(WIN_SHELL_WIN_ORDER, seqs[k],
                           (grouped[k] ? WIN_ORDER_GROUP : 0) | (k ? 0 : WIN_ORDER_FIRST) |
                           (k == n - 1 ? WIN_ORDER_LAST : 0), 0, 0, 0, 0);
    winlist_order(seqs, grouped, n);
}

// --- the pointer -----------------------------------------------------------------------

static void heard(const char *ev, int x, int y, unsigned buttons) {
    g_last.ev = ev;
    g_last.x = x;
    g_last.y = y;
    g_last.buttons = buttons;
}

static void on_motion(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    heard("motion", x, y, buttons);
    g_motions++;
    g_px = x;
    g_py = y;
    if (!(tb_drag.armed && (buttons & 0x1)) && tray_motion(x, y, buttons)) redraw();
    if (tb_drag.armed && (buttons & 0x1)) {
        int along = tb_along(x, y);
        if (along == tb_drag.mx && tb_drag.dragging) return;
        tb_drag.mx = along;
        int dx = x - tb_drag.press_x, dy = y - tb_drag.press_y;
        if (!tb_drag.dragging && (dx > TB_DRAG_START || dx < -TB_DRAG_START || dy > TB_DRAG_START ||
                                  dy < -TB_DRAG_START))
            tb_drag.dragging = 1;
        if (tb_drag.dragging) { relayout(); redraw(); }
        return;
    }
    // A held button keeps what it had -- the rule every overlay follows.
    if (buttons & 0x1) return;
    update_hover();
    shell_rearm();
}

static void on_leave(struct uapp_window *w) {
    (void)w;
    heard("leave", -1, -1, 0);
    g_px = g_py = -1;
    if (tray_motion(-1, -1, 0)) redraw();
    if (!tb_drag.armed) update_hover();
}

// THE PRESS ONLY ARMS a button: whether it was a click or the start of a drag
// is decided by what the pointer does next. Start acts at once.
static void on_press(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    heard("press", x, y, buttons);
    g_presses++;
    g_px = x;
    g_py = y;
    g_held = 1;
    relayout();
    // THE TRAY'S END: an item, the clock or the show-desktop strip asks the
    // compositor at once, and is drawn pressed while held.
    if (tray_press(x, y)) {
        say_peek(0, 0, 0, 0, 1);
        say_tip(0, 0, 0, 0, 0);
        update_hover();
        redraw();
        return;
    }
    if (!tb_told.strip_ok) return;
    int sx, sy, sw, sh;
    tb_start_hit(&sx, &sy, &sw, &sh);
    if (x >= sx && y >= sy && x < sx + sw && y < sy + sh) {
        uapp_shell_win(WIN_SHELL_WIN_START, 0);
        return;
    }
    int ox, ow;
    if (tb_overflow(&ox, &ow) && in_slice(ox, ow, x, y)) {
        say_peek(0, 0, 0, 0, 1);
        say_tip(0, 0, 0, 0, 0);
        tb_ovf_armed = 1;
        redraw();
        return;
    }
    for (int k = 0; k < g_nb; k++) {
        if (!in_slice(g_b[k].x, g_b[k].w, x, y)) continue;
        say_peek(0, 0, 0, 0, 1);
        say_tip(0, 0, 0, 0, 0);
        tb_drag.armed = 1;
        tb_drag.dragging = 0;
        tb_drag.key = g_b[k].key;
        tb_drag.press_x = x;
        tb_drag.press_y = y;
        tb_drag.mx = tb_along(x, y);
        tb_drag.grab_dx = tb_drag.mx - g_b[k].x;
        redraw();
        return;
    }
}

// THE RELEASE. A drag commits its order; a press that never became one is a
// click -- if it was released on the button it went down on.
static void on_release(struct uapp_window *w, int x, int y, unsigned buttons) {
    (void)w;
    heard("release", x, y, buttons);
    g_px = x;
    g_py = y;
    g_held = 0;
    if (tray_release() | tray_motion(x, y, 0)) redraw();   // and its hover, now the button is up
    if (tb_ovf_armed) {
        tb_ovf_armed = 0;
        int ox, ow;
        relayout();
        if (tb_overflow(&ox, &ow) && in_slice(ox, ow, x, y)) {
            int bx, by, bw, bh;
            tb_slice(ox, ow, &bx, &by, &bw, &bh);
            uapp_shell_win_ask(WIN_SHELL_WIN_MENU, 0, WIN_BAR_MENU_OVERFLOW, bx, by, bw, bh);
        }
        redraw();
    }
    if (tb_drag.armed) {
        if (tb_drag.dragging) {
            commit_order();
        } else {
            relayout();
            for (int k = 0; k < g_nb; k++) {
                if (g_b[k].key != tb_drag.key) continue;
                if (in_slice(g_b[k].x, g_b[k].w, x, y)) button_act(&g_b[k]);
                break;
            }
        }
        tb_drag.armed = tb_drag.dragging = 0;
        relayout();
        send_rects();
        redraw();
    }
    update_hover();
    shell_rearm();
}

// A right press: a button's jump list, a group's, a pin's, the overflow
// button's list, Start's tools, or the strip's options. A middle press: a
// button's app opens a NEW window, as Shift+click does (Windows and KDE both).
static void on_button(struct uapp_window *w, int x, int y, unsigned buttons, int up) {
    (void)w;
    heard(up ? "button-up" : "button", x, y, buttons);
    // The tray takes no right or middle press: its items act on a left one.
    if (up || !tb_told.strip_ok || tb_along(x, y) >= tray_left()) return;
    g_presses++;
    relayout();
    int ox, ow, bx, by, bw, bh;
    if (buttons & WIN_MOUSE_BTN_SECONDARY) {
        if (tb_overflow(&ox, &ow) && in_slice(ox, ow, x, y)) {
            tb_slice(ox, ow, &bx, &by, &bw, &bh);
            uapp_shell_win_ask(WIN_SHELL_WIN_MENU, 0, WIN_BAR_MENU_OVERFLOW, bx, by, bw, bh);
            return;
        }
        for (int k = 0; k < g_nb; k++) {
            const struct tb_button *b = &g_b[k];
            if (!in_slice(b->x, b->w, x, y)) continue;
            slice_of(b, &bx, &by, &bw, &bh);
            if (b->pin_app)
                uapp_shell_win_ask(WIN_SHELL_WIN_MENU, gui_app_hash(b->pin_app->app_id), WIN_BAR_MENU_PIN, bx, by,
                                   bw, bh);
            else if (b->count > 1)
                uapp_shell_win_ask(WIN_SHELL_WIN_MENU, seq_of(b), WIN_BAR_MENU_GROUP, bx, by, bw, bh);
            else
                uapp_shell_win_ask(WIN_SHELL_WIN_MENU, seq_of(b), WIN_BAR_MENU_WINDOW, x, y, 0, 0);
            return;
        }
        int sx, sy, sw, sh;
        tb_start_hit(&sx, &sy, &sw, &sh);
        int start = x >= sx && y >= sy && x < sx + sw && y < sy + sh;
        uapp_shell_win_ask(WIN_SHELL_WIN_MENU, 0, start ? WIN_BAR_MENU_START : WIN_BAR_MENU_STRIP, x, y, 0, 0);
        return;
    }
    if (buttons & WIN_MOUSE_BTN_MIDDLE) {
        for (int k = 0; k < g_nb; k++) {
            const struct tb_button *b = &g_b[k];
            if (!in_slice(b->x, b->w, x, y)) continue;
            say_peek(0, 0, 0, 0, 1);
            say_tip(0, 0, 0, 0, 0);
            if (b->pin_app) uapp_shell_win_ask(WIN_SHELL_WIN_LAUNCH, gui_app_hash(b->pin_app->app_id), 0, 0, 0, 0, 0);
            else uapp_shell_win_ask(WIN_SHELL_WIN_LAUNCH, seq_of(b), 1, 0, 0, 0, 0);
            return;
        }
    }
}

// Over the speaker or the sun, a notch steps its level; elsewhere on the strip
// it does nothing.
static void on_wheel(struct uapp_window *w, int notches) {
    (void)w;
    heard("wheel", g_last.x, g_last.y, (unsigned)notches);
    if (!tray_wheel(g_px, g_py, notches)) return;
    if (tray_refresh()) bar_tray_changed();   // the speaker's glyph follows the level
    shell_rearm();                            // the debounced write's tick
}

// --- the drawing -------------------------------------------------------------------------
//
// DRAWN TWICE, onto black and onto white, for true alpha (ugfx_unmix()), the
// ground being toywm's: what nothing is drawn on comes out alpha 0, a letter's
// edge over glass part of the letter. The two are kept, so a frame makes nothing.
static uint32_t *g_on[2];
static size_t g_on_n;

static int room(size_t n) {
    for (int k = 0; k < 2 && n > g_on_n; k++) {
        uint32_t *p = realloc(g_on[k], n * 4);
        if (!p) return 0;
        g_on[k] = p;
    }
    if (n > g_on_n) g_on_n = n;
    return 1;
}

static void on_draw(struct uapp_window *w, struct uapp_draw *d) {
    (void)w;
    struct ugfx_surface *to = d->surface;
    size_t n = (size_t)to->w * (size_t)to->h;
    relayout();
    if ((tb_told.strip & WIN_STRIP_GLASS) && !room(n)) {   // out of memory: the ground alone
        memset(to->pixels, 0, n * 4);
        ugfx_mark_dirty_rect(to, 0, 0, to->w, to->h);
        send_owed_click();
        return;
    }
    // ONE INSTANT for both: a sweep drawn further along in the second would
    // come out as neither.
    uint64_t now = sys_monotonic_ns();
    uui_anim_frame_begin(now);
    if (tb_told.strip & WIN_STRIP_GLASS) {
        for (int k = 0; k < 2; k++) {
            uint32_t ground = k ? 0xFFFFFFu : 0;
            for (size_t i = 0; i < n; i++) g_on[k][i] = ground;
            struct ugfx_surface s = ugfx_surface_for_pixels(g_on[k], to->w, to->h);
            tb_draw(&s, now);
        }
        ugfx_unmix(to->pixels, g_on[0], g_on[1], n);
    } else {
        // WITHOUT GLASS THE GROUND IS ONE COLOUR, so one pass on it: what is
        // still that colour is left to toywm's ground (alpha 0), the rest is
        // opaque, a letter's edge already blended with the colour it is over.
        uint32_t ground = tb_palette()->bar;
        uint32_t *px = to->pixels;
        for (size_t i = 0; i < n; i++) px[i] = ground;
        tb_draw(to, now);
        for (size_t i = 0; i < n; i++) px[i] = px[i] == ground ? 0 : px[i] | 0xFF000000u;
    }
    uui_anim_frame_end();
    tb_glide_frame_done();   // once a frame, whichever pass saw it glide
    ugfx_mark_dirty_rect(to, 0, 0, to->w, to->h);
    send_rects();
    tray_send_rects();
    // Sent as the frame goes, so toywm takes the two in one pass.
    send_owed_click();
}

// --- what toywm says ---------------------------------------------------------------------

// A HELD BUTTON KEEPS WHAT IT HAD, as on_motion() keeps it: a layout moved
// under a press or a drag (the clock turning, a window's title) re-hovers nothing.
static void hover_unless_held(void) {
    if (!g_held && !tb_drag.armed && !tb_ovf_armed) update_hover();
}

// The next frame a flash or a busy sweep wants, in ms, or the tray's tick
// (its facts and clock each second, the network's frames); -1 none. A strip
// toywm does not draw (a fullscreen window over it) waits for its next word,
// but for the tray's facts: a card hangs from them.
static int g_tick_wanted;   // the last bar_next_ms() asked for a tick

int bar_next_ms(void) {
    g_tick_wanted = 0;
    int tray = tray_next_ms();
    if (!drawn()) return tray;
    uint64_t now = sys_monotonic_ns();
    int best = -1;
    for (int k = 0; k < g_nb; k++) {
        int ms = -1;
        if (g_b[k].progress == WIN_PROGRESS_BUSY && g_b[k].first >= 0) ms = 50;
        if (g_b[k].attention && g_b[k].first >= 0) {
            int a = tb_attention_next_ms(g_b[k].attention_ns, now);
            if (a >= 0 && (ms < 0 || a < ms)) ms = a;
        }
        if (ms >= 0 && (best < 0 || ms < best)) best = ms;
    }
    g_tick_wanted = best >= 0;
    return tray >= 0 && (best < 0 || tray < best) ? tray : best;
}

// THE TICK ASKED FOR IS DRAWN, whatever comes after it: the flash's last edge
// asks for none after it, and is the one that leaves the button lit for good.
// The tray's is drawn when it changed something.
void bar_tick(void) {
    if (tray_tick() && drawn()) {
        g_tray_redraws++;
        bar_tray_changed();
        return;
    }
    if (g_tick_wanted) redraw();
}

// The tray's width may have moved, and the buttons' room with it.
void bar_tray_changed(void) {
    relayout();
    hover_unless_held();
    redraw();
}

static void act_nth(int n) {
    relayout();
    if (n >= 0 && n < g_nb) button_act(&g_b[n]);
}

int bar_event(const struct win_event *ev) {
    if (ev->type == WIN_EV_SHELL_NTH) {
        act_nth(ev->b);
        return 1;
    }
    if (ev->type == WIN_EV_SHELL_NEWS && ev->a == WIN_SHELL_NEWS_TBPINS) {
        start_store_load();
        bar_list_changed();
        return 1;
    }
    if (ev->type == WIN_EV_SHELL_STRIP) {
        tb_told.bar_h = (int)((uint32_t)ev->a & 0xFFFF);
        tb_told.col_w = (int)((uint32_t)ev->a >> 16);
        tb_told.strip = ev->mods;
        tb_told.strip_ok = 1;
        tray_refresh();   // the clock's seconds follow a narrow column
        bar_list_changed();
        return 1;
    }
    if (ev->type != WIN_EV_SHELL_BAR) return 0;
    g_heard_bar++;
    int w = (int)((uint32_t)ev->a & 0xFFFF), h = (int)((uint32_t)ev->a >> 16);
    tb_told.x = (int16_t)((uint32_t)ev->b & 0xFFFF);
    tb_told.y = (int16_t)((uint32_t)ev->b >> 16);
    // ONLY MOVED (a slide's end) is nothing to draw: the place is for the reports.
    int same = tb_told.ok && ev->mods == tb_told.mods && w == tb_told.w && h == tb_told.h && g_win &&
               w == uapp_window_width(g_win) && h == uapp_window_height(g_win);
    tb_told.w = w;
    tb_told.h = h;
    tb_told.mods = ev->mods;
    tb_told.ok = 1;
    if (same || !g_win || w <= 0 || h <= 0) return 1;
    if (w != uapp_window_width(g_win) || h != uapp_window_height(g_win)) uapp_window_resize(g_win, w, h);
    bar_list_changed();   // its size, edge or insets: laid out again
    return 1;
}

void bar_list_changed(void) {
    relayout();
    hover_unless_held();
    redraw();
}

void bar_start_lit(int on) {
    if (tb_start_up == !!on) return;
    tb_start_up = !!on;
    redraw();
}

// EVERY SETTING'S NEWS LANDS HERE, several times for one change: only one the
// strip draws from redraws it.
void bar_setting_changed(void) {
    // The whole theme, its accent and its parts: a themed bar draws from it.
    static struct utheme drawn;
    int changed = tb_conf_read() || memcmp(&drawn, utheme_current(), sizeof drawn);
    drawn = *utheme_current();
    tray_setting_changed();
    int tray = tray_refresh();
    if (changed) bar_list_changed();
    else if (tray) { g_tray_redraws++; bar_tray_changed(); }
}

void bar_start(struct uapp *a) {
    tb_conf_read();
    tray_start();
    g_win = uapp_window_open(a, &(struct uapp_window_desc){
        .title = "Taskbar", .w = 1, .h = 1, .shell = 4, .on_draw = on_draw,
        .on_press = on_press, .on_release = on_release, .on_motion = on_motion, .on_leave = on_leave,
        .on_button = on_button, .on_wheel = on_wheel,
    });
    if (!g_win) fprintf(stderr, "deskshell: no window for the taskbar\n");
}

// --- the reports ---------------------------------------------------------------------------

static char *g_out;
static int g_len, g_cap_out;

static void put(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void put(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(g_out + g_len, (size_t)(g_cap_out - g_len), fmt, ap);
    va_end(ap);
    g_len = n < 0 ? g_len : n >= g_cap_out - g_len ? g_cap_out - 1 : g_len + n;
}

static void put_str(const char *s) {
    for (; *s && g_len < g_cap_out - 8; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') put("\\%c", c);
        else if (c < 0x20) put("\\u%04x", c);
        else g_out[g_len++] = (char)c;
    }
    g_out[g_len] = 0;
}

static void begin(char *out, int cap) {
    g_out = out;
    g_cap_out = cap;
    g_len = 0;
}

static const char *const EDGE[] = { "bottom", "top", "left", "right" };

int bar_report(char *out, int cap) {
    begin(out, cap);
    put("{\"told\":%s,\"w\":%d,\"h\":%d,\"x\":%d,\"y\":%d,\"edge\":\"%s\",\"out\":%s,\"drawn\":%s,"
        "\"insets\":[%d,%d,%d,%d],\"size\":[%d,%d],\"strip\":{\"told\":%s,\"bar_h\":%d,\"col_w\":%d,\"tray\":%d,"
        "\"glass\":%s},\"hover\":%d,"
        "\"last\":{\"ev\":\"%s\",\"x\":%d,\"y\":%d,\"buttons\":%u},\"motions\":%u,\"presses\":%u,\"clicks\":%u,"
        "\"heard\":%u,\"redraws\":%u,\"tray_redraws\":%u,\"drag_rects\":%u}\r\n",
        tb_told.ok ? "true" : "false", tb_told.w, tb_told.h, tb_told.x, tb_told.y, EDGE[tb_edge()],
        tb_told.mods & WIN_BAR_OUT ? "true" : "false", drawn() ? "true" : "false", WIN_BAR_INSET(tb_told.mods, 0),
        WIN_BAR_INSET(tb_told.mods, 1), WIN_BAR_INSET(tb_told.mods, 2), WIN_BAR_INSET(tb_told.mods, 3),
        g_win ? uapp_window_width(g_win) : 0, g_win ? uapp_window_height(g_win) : 0,
        tb_told.strip_ok ? "true" : "false", tb_told.bar_h, tb_told.col_w, tray_left(),
        tb_told.strip & WIN_STRIP_GLASS ? "true" : "false", tb_hover, g_last.ev, g_last.x, g_last.y,
        g_last.buttons, g_motions, g_presses, g_clicks, g_heard_bar, g_redraws, g_tray_redraws, g_drag_rects);
    return g_len;
}

static const char *progress_name(int st) {
    static const char *const names[] = { "none", "normal", "paused", "error", "busy" };
    return st >= 0 && st < (int)(sizeof names / sizeof names[0]) ? names[st] : "?";
}

// IN SCREEN COORDINATES: along the strip the band's are the screen's; across
// it the band's place is added. A thing's centre is the middle of its slice of
// the band, whichever edge the strip is on: what a test clicks.
#define CX(pos, len) (tb_vertical() ? tb_told.x + tb_told.w / 2 : (pos) + (len) / 2)
#define CY(pos, len) (tb_vertical() ? (pos) + (len) / 2 : tb_told.y + tb_told.h / 2)
#define SX(v) (tb_told.x + (v))
#define SY(v) (tb_told.y + (v))

int bar_taskbar_report(char *out, int cap) {
    begin(out, cap);
    relayout();
    const struct win_view_list *l = winlist();
    uint64_t now = sys_monotonic_ns();
    static const char *const COMBINE[] = { "full", "always", "never" };
    // What it was laid out by, for the reader to see it is the compositor's
    // strip as it is now (DebugConsole.taskbar()).
    put("{\"told\":%s,\"serial\":%u,\"band\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d},\"position\":\"%s\","
        "\"conf\":{\"buttons_kind\":\"%s\",\"align_center\":%s,\"start_center\":%s,"
        "\"theme\":\"%s\",\"combine\":\"%s\"},",
        tb_told.ok && tb_told.strip_ok ? "true" : "false", l->serial, tb_told.x, tb_told.y, tb_told.w, tb_told.h,
        EDGE[tb_edge()], tb_conf.icons ? "icons" : "labelled",
        tb_conf.align_center ? "true" : "false", tb_conf.start_center ? "true" : "false",
        tb_conf.dark ? "dark" : "light", COMBINE[tb_conf.combine]);
    // THE TRAY: where it starts, what is pressed, the show-desktop strip, the
    // rects toywm was sent (and keeps), the clock and what each icon shows.
    if (g_len < g_cap_out - 1) g_len += tray_report(g_out + g_len, g_cap_out - g_len, tb_told.x, tb_told.y);
    put(",");
    put("\"pin_ids\":[");
    for (int k = 0; k < start_store_tb_count(); k++) {
        put("%s\"", k ? "," : "");
        put_str(start_store_tb_at(k));
        put("\"");
    }
    put("],");
    int sx, sy, sw, sh, mx, my, msz;
    tb_start_hit(&sx, &sy, &sw, &sh);
    // `start` is the HIT rect (the band's height, and from the corner when
    // Start is first); `mark` the drawn mark's, null for the word.
    put("\"start\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"cx\":%d,\"cy\":%d,\"mark\":", SX(sx), SY(sy), sw, sh,
        SX(sx) + sw / 2, SY(sy) + sh / 2);
    if (tb_start_icon(&mx, &my, &msz)) put("{\"x\":%d,\"y\":%d,\"size\":%d}},", SX(mx), SY(my), msz);
    else put("null},");
    const char *hover_seq = "0";
    char hs[16];
    if (tb_hover >= 0 && tb_hover < l->count) {
        snprintf(hs, sizeof hs, "%u", l->r[tb_hover].open_seq);
        hover_seq = hs;
    }
    // A window's hover is its open_seq (`hover_seq`), which the reader turns
    // into its `gui windows` number; Start's, the overflow's and a pin's are
    // the tokens below -1.
    put("\"hover\":%d,\"hover_seq\":%s,\"armed\":%s,\"dragging\":%s,\"gliding\":%s,\"glide_frames\":%u,",
        tb_hover >= 0 ? 0 : tb_hover, hover_seq, tb_drag.armed ? "true" : "false",
        tb_drag.dragging ? "true" : "false", tb_gliding() ? "true" : "false", (unsigned)tb_glide_frames());
    int ox, ow, oc = tb_overflow(&ox, &ow);
    if (oc)
        put("\"overflow\":{\"x\":%d,\"w\":%d,\"cx\":%d,\"cy\":%d,\"count\":%d,\"open\":%s},", ox, ow, CX(ox, ow),
            CY(ox, ow), oc, tb_told.strip & WIN_STRIP_OVERFLOW ? "true" : "false");
    else
        put("\"overflow\":null,");
    // The numbers Super shows on the buttons (strip order, pins counted).
    put("\"numbers\":[");
    for (int i = 0, shown = 0; i < g_nb; i++) {
        int bx, by, bw, bh;
        if (!tb_number_rect(&g_b[i], i, tb_draw_x(&g_b[i], now), &bx, &by, &bw, &bh)) continue;
        put("%s{\"n\":%d,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}", shown++ ? "," : "", i + 1, SX(bx), SY(by), bw, bh);
    }
    const uint32_t *hseq;
    put("],\"hidden\":%d,\"buttons\":[", tb_hidden(&hseq));
    int listed = 0, cut = 0;
    for (int i = 0; i < g_nb; i++) {
        const struct tb_button *b = &g_b[i];
        if (b->first < 0) continue;   // a pin with no window: in `pins` below
        if (g_len > g_cap_out - 2048) { cut = 1; break; }   // room for the pins and the ending
        const struct win_view_row *r = &l->r[b->first];
        int pos = tb_draw_x(b, now);
        put("%s{\"seq\":%u,\"title\":\"", listed ? "," : "", r->open_seq);
        put_str(r->title);
        put("\",\"app_id\":\"");
        put_str(r->app_id);
        put("\",\"pinned\":%s,\"label\":\"", b->pinned ? "true" : "false");
        put_str(b->label);
        put("\",\"elided\":%s,\"key\":%u,\"dragging\":%s,\"x\":%d,\"w\":%d,\"count\":%d,\"cx\":%d,\"cy\":%d,",
            b->elided ? "true" : "false", (unsigned)b->key, b->dragging ? "true" : "false", b->x, b->w, b->count,
            CX(b->x, b->w), CY(b->x, b->w));
        int px, py, psz;
        if (tb_pin_rect(b, pos, &px, &py, &psz)) put("\"pin\":{\"x\":%d,\"y\":%d,\"size\":%d},", SX(px), SY(py), psz);
        else put("\"pin\":null,");
        int qx, qy, qw, qh;
        if (tb_progress_rect(b, pos, &qx, &qy, &qw, &qh))
            put("\"progress\":{\"state\":\"%s\",\"permille\":%d,\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d},",
                progress_name(b->progress), b->permille, SX(qx), SY(qy), qw, qh);
        else
            put("\"progress\":null,");
        // Attention: asked, and drawn lit at this instant (it flashes).
        put("\"attention\":%s,\"lit\":%s,", b->attention ? "true" : "false",
            b->attention && tb_attention_lit(b->attention_ns, now) ? "true" : "false");
        char num[4];
        int bx, by, bw, bh;
        int bk = tb_badge_rect(b, pos, &bx, &by, &bw, &bh, num, sizeof num);
        if (bk)
            put("\"badge\":{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d,\"text\":\"%s\",\"app\":%s}}", SX(bx), SY(by), bw, bh,
                num, bk == 2 ? "true" : "false");
        else
            put("\"badge\":null}");
        listed++;
    }
    put("],\"listed\":%d,\"truncated\":%s,\"pins\":[", listed, cut ? "true" : "false");
    // THE PINS, in their order: where each one's button is -- its own while
    // the app has no window, its first window's while it runs.
    for (int k = 0; k < start_store_tb_count(); k++) {
        const char *id = start_store_tb_at(k);
        int at = -1;
        for (int i = 0; at < 0 && i < g_nb; i++) {
            const struct gui_app *a = g_b[i].pin_app ? g_b[i].pin_app : g_b[i].pinned ? tb_entry_of(g_b[i].first) : 0;
            if (a && a->app_id && !strcmp(a->app_id, id)) at = i;
        }
        put("%s{\"app_id\":\"", k ? "," : "");
        put_str(id);
        if (at < 0) { put("\",\"shown\":false}"); continue; }
        put("\",\"shown\":true,\"running\":%s,\"label\":\"", g_b[at].first >= 0 ? "true" : "false");
        put_str(g_b[at].label);
        put("\",\"key\":%u,\"x\":%d,\"w\":%d,\"cx\":%d,\"cy\":%d}", (unsigned)g_b[at].key, g_b[at].x, g_b[at].w,
            CX(g_b[at].x, g_b[at].w), CY(g_b[at].x, g_b[at].w));
    }
    put("]}\r\n");
    return g_len;
}
