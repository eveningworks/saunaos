// One desklet's pointer and keys -- see desklets_internal.h.
//
// THE STRIP comes with EDIT MODE (g_edit): on every desklet at once, its
// window grown by the strip where there is room, and gone with it --
// outside edit mode a desklet neither moves nor shows one, so nothing on
// the desktop is moved by accident (KDE Plasma 6's shape). Its buttons arm
// on press and act on release, except Move and Resize, which are drags. A MOVE IS THE COMPOSITOR'S
// (uapp_window_move_start()): a drag run here would chase a window whose
// pointer coordinates move with it. It answers where it landed
// (on_placed). A RESIZE is run here -- the card's corner does not move.
#include "desklets_internal.h"
#include "base/ugrow.h"
#include "base/usnap.h"
#include "ui/uapp.h"
#include "ui/uui.h"
#include "ui/uui_ctxmenu.h"
#include "ui/uui_menubar.h"
#include "ui/utheme.h"
#include "win_proto.h"   // WIN_CURSOR_*
#include "rt/sys.h"
#include "query_abi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CMD_SETTINGS = 1, CMD_REMOVE, CMD_EDIT, CMD_ADD = 100 };

void dk_screen(int *w, int *h) {
    struct query_display q;
    *w = 1280;
    *h = 720;
    if (sys_query_record(QUERY_DISPLAY, 0, &q, sizeof q) >= (int)sizeof q && q.width > 0) {
        *w = (int)q.width;
        *h = (int)q.height;
    }
}

static int in_rect(int px, int py, int x, int y, int w, int h) {
    return px >= x && py >= y && px < x + w && py < y + h;
}

static int btn_at(const struct dk *k, int x, int y) {
    for (int b = 0; b < DK_BTN_COUNT; b++) {
        int bx, by, bw, bh;
        if (dk_btn_rect(k, b, &bx, &by, &bw, &bh) && in_rect(x, y, bx, by, bw, bh)) return b;
    }
    return -1;
}

void dk_show_strip(struct dk *k, int on) {
    if (k->strip == on) return;
    k->strip = on;
    k->hover_btn = -1;
    dk_place(k);
}

// A MOVE: the strip hidden from here until the compositor says where the
// card landed (dk_on_placed()), which it always does.
static void move_start(struct dk *k) {
    k->drag = DK_DRAG_MOVE;
    k->hover_btn = k->pressed_btn = -1;
    uapp_window_move_start(k->win, 0);
    dk_redraw(k);
}

// The card's inside, where the plugin's (0, 0) is.
static void content_origin(const struct dk *k, int *ox, int *oy) {
    int x, y, w, h;
    dk_card_rect(k, &x, &y, &w, &h);
    *ox = x + dk_pad();
    *oy = y + dk_pad();
}

// The resize snapped, by the rule the compositor moves them with.
static struct urect g_area;   // asked for as the resize starts

static void snap_size(const struct dk *k, int *w, int *h) {
    static struct urect *card;
    static int cap;
    struct usnap s = { 0, 0, g_area, ugfx_px(16), ugfx_px(8) };
    for (int i = 0; i < g_ndk; i++) {
        const struct dk *o = g_dk[i];
        if (o == k || !o->win || !UGROW(card, cap, s.n + 1)) continue;
        card[s.n++] = (struct urect){ o->x, o->y, o->cw, o->ch };
    }
    s.other = card;
    struct urect r = { k->x, k->y, *w, *h };
    usnap_size(&s, &r);
    *w = r.w;
    *h = r.h;
}

void dk_on_motion(struct uapp_window *w, int x, int y, unsigned buttons) {
    struct dk *k = dk_of(w);
    if (!k) return;
    if (k->drag == DK_DRAG_RESIZE && (buttons & 0x1)) {
        int sx = k->win_x + x, sy = k->win_y + y;   // the corner stays: these do not drift
        int nw = k->drag_w0 + (sx - k->drag_px), nh = k->drag_h0 + (sy - k->drag_py);
        int was = k->guides;
        // Alt: free. So is a press that has hardly moved, as a move's is
        // (toywm's wm_desklet_drag()).
        int slop = ugfx_px(4), dx = sx - k->drag_px, dy = sy - k->drag_py;
        k->guides = !(uapp_keyboard_mods() & KEY_MOD_ALT) && dx * dx + dy * dy >= slop * slop;
        if (k->guides) snap_size(k, &nw, &nh);
        int minw = ugfx_px(k->type->min_w), minh = ugfx_px(k->type->min_h);
        int scw, sch;
        dk_screen(&scw, &sch);
        // THE SCREEN FIRST, THEN THE FLOOR: a card at the edge keeps its MinSize.
        // Nor wider than leaves its margin and strip on it: a window's
        // buffer is never bigger than the screen.
        if (k->x + nw > scw) nw = scw - k->x;
        if (k->y + nh > sch) nh = sch - k->y;
        if (nw > scw - 2 * dk_margin() - dk_strip_w()) nw = scw - 2 * dk_margin() - dk_strip_w();
        if (nh > sch - 2 * dk_margin()) nh = sch - 2 * dk_margin();
        if (nw < minw) nw = minw;
        if (nh < minh) nh = minh;
        if (nw != k->cw || nh != k->ch) dk_set_size(k, nw, nh);
        else if (was != k->guides) dk_place(k);
        return;
    }
    if (k->drag == DK_DRAG_PLUGIN) {
        int ox, oy;
        content_origin(k, &ox, &oy);
        if (k->plugin->motion) k->plugin->motion(&k->d, x - ox, y - oy, buttons);
        return;
    }
    if (buttons) return;
    // THE POINTER'S SHAPE: the plugin's over its content (the Note's
    // I-beam), the arrow everywhere else -- sent only when it changes.
    int ox, oy, cx, cy, cw, ch, want = WIN_CURSOR_DEFAULT;
    content_origin(k, &ox, &oy);
    dk_card_rect(k, &cx, &cy, &cw, &ch);
    if (k->plugin->cursor_at && x >= ox && y >= oy && x < ox + k->d.w && y < oy + k->d.h)
        want = k->plugin->cursor_at(&k->d, x - ox, y - oy);
    if (want != k->cursor) {
        k->cursor = want;
        uapp_window_set_cursor(w, want);
    }
    // A HOVER over the content is the plugin's too (the Note's bar widens),
    // and its leaving -- (-1, -1) -- once the pointer is off it.
    int inside = x >= ox && y >= oy && x < ox + k->d.w && y < oy + k->d.h;
    if (k->plugin->motion && (inside || k->hover_in)) {
        k->plugin->motion(&k->d, inside ? x - ox : -1, inside ? y - oy : -1, 0);
        k->hover_in = inside;
    }
    int b = btn_at(k, x, y);
    if (b != k->hover_btn) { k->hover_btn = b; dk_redraw(k); }
}

void dk_on_leave(struct uapp_window *w) {
    struct dk *k = dk_of(w);
    if (!k) return;
    if (k->hover_in && k->plugin->motion) k->plugin->motion(&k->d, -1, -1, 0);
    k->hover_in = 0;
    if (k->hover_btn >= 0) { k->hover_btn = -1; dk_redraw(k); }
}

void dk_on_press(struct uapp_window *w, int x, int y, unsigned buttons) {
    struct dk *k = dk_of(w);
    if (!k) return;
    int b = btn_at(k, x, y);
    if (b == DK_BTN_MOVE) {
        move_start(k);
        return;
    }
    if (b == DK_BTN_RESIZE) {
        k->drag = DK_DRAG_RESIZE;
        uapp_work_area(0, &g_area.x, &g_area.y, &g_area.w, &g_area.h);
        k->drag_px = k->win_x + x;
        k->drag_py = k->win_y + y;
        k->drag_w0 = k->cw;
        k->drag_h0 = k->ch;
        k->hover_btn = -1;
        dk_redraw(k);   // the strip hidden
        return;
    }
    if (b >= 0) { k->pressed_btn = b; dk_redraw(k); return; }
    int cx, cy, cw, ch;
    dk_card_rect(k, &cx, &cy, &cw, &ch);
    if (!in_rect(x, y, cx, cy, cw, ch)) return;
    if (k->plugin->press) {
        int ox, oy;
        content_origin(k, &ox, &oy);
        k->drag = DK_DRAG_PLUGIN;
        k->plugin->press(&k->d, x - ox, y - oy, buttons);
        return;
    }
    // A DESKLET THAT TAKES NO PRESS IS DRAGGED BY ITS CARD in edit mode, as
    // by its handle; outside it, the press does nothing.
    if (g_edit) move_start(k);
}

void dk_on_release(struct uapp_window *w, int x, int y, unsigned buttons) {
    struct dk *k = dk_of(w);
    if (!k) return;
    int drag = k->drag, pressed = k->pressed_btn;
    if (drag == DK_DRAG_MOVE) return;   // the compositor's now: dk_on_placed() ends it
    k->drag = DK_DRAG_NONE;
    k->pressed_btn = -1;
    if (drag == DK_DRAG_RESIZE) {
        k->guides = 0;
        dk_save();
        dk_place(k);
        return;
    }
    if (drag == DK_DRAG_PLUGIN) {
        int ox, oy;
        content_origin(k, &ox, &oy);
        if (k->plugin->release) k->plugin->release(&k->d, x - ox, y - oy, buttons);
        return;
    }
    if (pressed < 0) return;
    dk_redraw(k);
    if (btn_at(k, x, y) != pressed) return;   // dragged off: nothing
    if (pressed == DK_BTN_SETTINGS) dk_settings_open(k);
    else if (pressed == DK_BTN_DONE) uapp_desklet_edit(0);   // heard back as WIN_EV_DESKLET_EDIT
    else if (pressed == DK_BTN_REMOVE) dk_remove(k);   // k is gone
}

// --- the menu ---------------------------------------------------------------

static struct dk *g_menu_dk;
static struct uui_menu_item *g_add_items;
static struct uui_menu_item g_menu[5];

static unsigned menu_flags(void *w, int code) {
    (void)w;
    return code == CMD_EDIT && g_edit ? UUI_MI_CHECKED : 0;
}

static int menu_run(void *w, int code) {
    (void)w;
    dk_on_command(g_app, code);
    return 0;
}

void dk_on_command(struct uapp *a, int code) {
    (void)a;
    struct dk *k = g_menu_dk;
    int alive = 0;
    for (int i = 0; i < g_ndk; i++) alive |= g_dk[i] == k;
    if (code >= CMD_ADD && code < CMD_ADD + g_ntypes) {
        // BESIDE THE ONE IT WAS ASKED FROM, or at the screen's corner.
        int x = alive ? k->x + ugfx_px(24) : ugfx_px(40), y = alive ? k->y + ugfx_px(24) : ugfx_px(40);
        dk_add(&g_types[code - CMD_ADD], x, y);
        return;
    }
    if (code == CMD_EDIT) { uapp_desklet_edit(!g_edit); return; }
    if (!alive) return;
    if (code == CMD_SETTINGS) dk_settings_open(k);
    else if (code == CMD_REMOVE) dk_remove(k);
    else if (code == CMD_EDIT) uapp_desklet_edit(!g_edit);
}

void dk_on_button(struct uapp_window *w, int x, int y, unsigned buttons, int up) {
    struct dk *k = dk_of(w);
    (void)buttons;
    if (!k || !up) return;   // a menu opens on the release
    if (!g_add_items && g_ntypes) {
        g_add_items = calloc((size_t)g_ntypes, sizeof *g_add_items);
        for (int i = 0; g_add_items && i < g_ntypes; i++) {
            g_add_items[i].label = g_types[i].name;
            g_add_items[i].code = CMD_ADD + i;
            g_add_items[i].icon = g_types[i].icon;
            g_add_items[i].tint = UTHEME_ACT_CREATE;
        }
    }
    // AN ICON ON EVERY ROW, as the desktop's own menu: a row without one
    // sits its text in the gutter's column and the menu reads crooked.
    // REMOVE LAST, set apart and named, away from Settings... where a slip
    // lands (and undoable for a while: dk_remove()).
    static char remove_label[96];
    snprintf(remove_label, sizeof remove_label, "Remove %s", k->type->name);
    g_menu[0] = (struct uui_menu_item){ .label = "Settings...", .code = CMD_SETTINGS,
                                        .icon = "tb-gear", .tint = UTHEME_ACT_NONE };
    g_menu[1] = (struct uui_menu_item){ .label = "Edit widgets", .code = CMD_EDIT,
                                        .icon = "tb-drag", .tint = UTHEME_ACT_ARRANGE };
    g_menu[2] = (struct uui_menu_item){ .label = "Add widget", .code = CMD_ADD - 1,
                                        .sub = g_add_items, .sub_count = g_add_items ? g_ntypes : 0,
                                        .icon = "tb-plus", .tint = UTHEME_ACT_CREATE };
    g_menu[3] = (struct uui_menu_item){ 0 };   // a separator
    g_menu[4] = (struct uui_menu_item){ .label = remove_label, .code = CMD_REMOVE,
                                        .icon = "tb-close", .tint = UTHEME_ACT_DANGER };
    g_menu_dk = k;
    static struct uui_ctxmenu_src src;
    src = (struct uui_ctxmenu_src){ k, g_menu, 5, menu_flags, menu_run };
    uapp_popup_menu(&src, 0, x, y);
}

// --- the keyboard -----------------------------------------------------------

void dk_on_wheel(struct uapp_window *w, int notches) {
    struct dk *k = dk_of(w);
    if (k && k->plugin->wheel) {
        k->plugin->wheel(&k->d, notches);
        dk_redraw(k);
    }
}

void dk_on_key(struct uapp_window *w, int key, unsigned mods) {
    struct dk *k = dk_of(w);
    if (k && k->plugin->key && k->plugin->key(&k->d, key, mods)) dk_redraw(k);
}

void dk_on_focus(struct uapp_window *w, int focused) {
    struct dk *k = dk_of(w);
    if (!k) return;
    k->d.focused = focused;
    if (k->plugin->focus) k->plugin->focus(&k->d, focused);
    dk_redraw(k);
}

void dk_on_placed(struct uapp_window *w, int x, int y) {
    struct dk *k = dk_of(w);
    if (!k) return;
    int dragged = k->drag == DK_DRAG_MOVE;
    if (dragged) k->drag = DK_DRAG_NONE;
    k->x = x;
    k->y = y;
    k->win_x = x - k->card_x;
    k->win_y = y - k->card_y;
    if (dragged || k->strip) dk_place(k);   // the strip back, where there is room
    dk_save();
}
