// uui_selbar -- the floating selection bar. See ui/uui_selbar.h.
#include "ui/uui_selbar.h"
#include "ui/uui_widget.h"
#include "ui/uui_primitives.h"
#include "ui/uui_menubar.h"   // UUI_MI_DISABLED
#include "ui/uui_popup.h"
#include "ui/uui_describe.h"
#include "ui/utheme.h"
#include "media/icon_cache.h"
#include "keyboard.h"   // KEY_* codes, as delivered by WIN_EV_KEY
#include <stdio.h>
#include <string.h>

// Font-derived, per docs/gui-guidelines.md; the fixed gaps through ugfx_px().
static int inset(void)   { return ugfx_px(5); }
static int btn_h(void)   { return ugfx_char_h() + ugfx_px(14); }
static int icon_px(void) { return ugfx_char_h() + 2; }
static int gap(void)     { return ugfx_char_h() / 2; }
static int margin(void)  { return ugfx_char_h(); }
static int drop(void)    { return ugfx_px(3); }   // the shadow's depth below the card

// Where everything is, for a card at (b->x, b->y): the pill, each action
// and the close. `compact` drops the words when the card is too narrow
// for them -- the tooltips still say them. A button that does not fit
// even then has w == 0.
struct lay { int px, pw, x[16], w[16], cx, cw, total, compact; };
#define MAX_ACTIONS 16

static int bold_w(const char *s) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int w = ugfx_text_width(s);
    ugfx_set_font(was);
    return w;
}

static int action_w(const struct uui_selbar_action *a, int compact) {
    int w = 2 * gap() + (a->icon ? icon_px() : 0);
    if (!compact && a->label) w += (a->icon ? ugfx_px(6) : 0) + ugfx_text_width(a->label);
    return w;
}

static int n_actions(const struct uui_selbar *b) {
    return b->count < MAX_ACTIONS ? b->count : MAX_ACTIONS;
}

static int content_w(const struct uui_selbar *b, int compact) {
    int w = inset() + bold_w(b->label) + 2 * ugfx_char_h() + gap();
    for (int i = 0; i < n_actions(b); i++) w += action_w(&b->actions[i], compact);
    return w + btn_h() + inset();
}

static void layout(const struct uui_selbar *b, struct lay *l) {
    memset(l, 0, sizeof *l);
    l->compact = content_w(b, 0) > b->w;
    int x = b->x + inset(), right = b->x + b->w - inset() - btn_h();
    l->px = x;
    l->pw = bold_w(b->label) + 2 * ugfx_char_h();
    x += l->pw + gap();
    for (int i = 0; i < n_actions(b); i++) {
        int w = action_w(&b->actions[i], l->compact);
        if (x + w > right) w = 0;
        l->x[i] = x;
        l->w[i] = w;
        x += w;
    }
    l->cx = b->x + b->w - inset() - btn_h();
    l->cw = btn_h();
    l->total = x;
}

static unsigned flags_of(const struct uui_selbar *b, int i) {
    if (i < 0 || i >= b->count || !b->item_flags) return 0;
    return b->item_flags(b->actions[i].code);
}
static int live(const struct uui_selbar *b, int i) {
    return i == b->count || (i >= 0 && i < b->count && !(flags_of(b, i) & UUI_MI_DISABLED));
}

void uui_selbar_init(struct uui_selbar *b, const struct uui_selbar_action *actions, int count,
                     int clear_code) {
    memset(b, 0, sizeof *b);
    b->clear_code = clear_code;
    b->committed = -1;
    uui_tip_init(&b->tip);
    uui_selbar_set_actions(b, actions, count);
}

void uui_selbar_set_actions(struct uui_selbar *b, const struct uui_selbar_action *actions, int count) {
    if (b->actions == actions && b->count == count) return;
    b->actions = actions;
    b->count = count;
    b->hot = b->armed = -1;
    b->key_at = 0;
    uui_tip_hide(&b->tip);
    uui_tip_hover(&b->tip, -1);
}

int uui_selbar_set_count(struct uui_selbar *b, int n) {
    if (n < 0) n = 0;
    if (n == b->selected) return 0;
    b->selected = n;
    snprintf(b->label, sizeof b->label, "%d selected", n);
    if (!n) {
        b->hot = b->armed = -1;
        uui_tip_hide(&b->tip);
        uui_tip_hover(&b->tip, -1);
    }
    return 1;
}

void uui_selbar_natural_size(const struct uui_selbar *b, int *out_w, int *out_h) {
    if (out_w) *out_w = content_w(b, 0);
    if (out_h) *out_h = btn_h() + 2 * inset();
}

int uui_selbar_room(void) { return btn_h() + 2 * inset() + 2 * margin(); }

void uui_selbar_place(struct uui_selbar *b, int x, int y, int w, int h) {
    int cw, ch;
    uui_selbar_natural_size(b, &cw, &ch);
    int max = w - 2 * margin();
    if (cw > max) cw = max > 0 ? max : 0;
    b->w = cw;
    b->h = ch;
    b->x = x + (w - cw) / 2;
    b->y = y + h - ch - margin();
}

int uui_selbar_rect(const struct uui_selbar *b, int *x, int *y, int *w, int *h) {
    if (!b->selected || b->w <= 0) return 0;
    *x = b->x - 1; *y = b->y - 1; *w = b->w + 2; *h = b->h + 1 + drop();
    return 1;
}

int uui_selbar_item_rect(const struct uui_selbar *b, int i, int *x, int *y, int *w, int *h) {
    if (!b->selected || b->w <= 0 || i < -1 || i > b->count || i >= MAX_ACTIONS) return 0;
    struct lay l;
    layout(b, &l);
    *y = b->y + inset();
    *h = btn_h();
    if (i == -1) { *x = l.px; *w = l.pw; return 1; }
    if (i == b->count) { *x = l.cx; *w = l.cw; return 1; }
    if (!l.w[i]) return 0;
    *x = l.x[i];
    *w = l.w[i];
    return 1;
}

static int button_at(const struct uui_selbar *b, int cx, int cy) {
    for (int i = 0; i <= b->count && i < MAX_ACTIONS; i++) {
        int x, y, w, h;
        if (uui_selbar_item_rect(b, i, &x, &y, &w, &h) && uui_hit(x, y, w, h, cx, cy)) return i;
    }
    return -1;
}

int uui_selbar_take_code(struct uui_selbar *b) {
    int c = b->committed;
    b->committed = -1;
    return c;
}

static const char *tip_text(const struct uui_selbar *b, int i) {
    if (i == b->count) return "Select nothing (Esc)";
    if (i >= 0 && i < b->count) return b->actions[i].tip ? b->actions[i].tip : b->actions[i].label;
    return 0;
}

int uui_selbar_tick(struct uui_selbar *b) {
    int x = 0, y = 0, w = 0, h = 0;
    const char *t = b->selected && uui_selbar_item_rect(b, b->hot, &x, &y, &w, &h) ? tip_text(b, b->hot) : 0;
    return uui_tip_tick(&b->tip, t, x, y, w, h, 0);
}

// --- drawing ----------------------------------------------------------------

static void draw_icon(struct ugfx_surface *s, const char *name, uint32_t tint, int x, int y,
                      uint32_t bg, uint32_t grey, int disabled) {
    const struct uimg *ic = name ? icon_get(name, icon_px()) : 0;
    if (!ic) return;
    uint32_t ink;
    if (disabled) ink = grey;
    else if (tint) ink = tint < UTHEME_ACT_COUNT ? utheme_action((int)tint) : tint;
    else if (!uui_glyph_ink(name, UTHEME_TEXT, bg, &ink)) {
        ugfx_blit_alpha(s, x, y, ic->w, ic->h, ic->px, ic->w);
        return;
    }
    ugfx_blit_tinted(s, x, y, ic->w, ic->h, ic->px, ic->w, ink);
}

static void sb_draw(struct ugfx_surface *s, const void *w) {
    const struct uui_selbar *b = w;
    if (!b->selected || b->w <= 0) return;
    // A SOLID SHADOW a step darker than the ground beneath, then the
    // popup's hairline and surface: depth without blur or translucency.
    uint32_t ground = UTHEME_PANEL_BG, bg = uui_popup_bg();
    uui_fill_round_rect(s, b->x - 1, b->y + drop() - 1, b->w + 2, b->h + 2, UUI_CAPSULE,
                        ugfx_blend(ground, ugfx_rgb(0, 0, 0), 22));
    uui_fill_round_rect(s, b->x, b->y, b->w, b->h, UUI_CAPSULE, uui_popup_border());
    uui_fill_round_rect(s, b->x + 1, b->y + 1, b->w - 2, b->h - 2, UUI_CAPSULE, bg);

    struct ugfx_clip saved;
    ugfx_clip_save(s, &saved);
    ugfx_clip_intersect(s, b->x, b->y, b->w, b->h);
    struct lay l;
    layout(b, &l);
    int by = b->y + inset(), bh = btn_h(), ty = by + (bh - ugfx_char_h()) / 2;
    uint32_t grey = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);

    // "N selected", bold on the accent.
    uui_fill_round_rect(s, l.px, by, l.pw, bh, UUI_CAPSULE, UTHEME_ACCENT);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int lw = ugfx_text_width(b->label);
    ugfx_draw_string_clipped(s, l.px + (l.pw - lw) / 2, ty, l.pw - ugfx_char_h() / 2, b->label,
                             UTHEME_ACCENT_TEXT, UTHEME_ACCENT);
    ugfx_set_font(was);

    for (int i = 0; i <= b->count && i < MAX_ACTIONS; i++) {
        int x, y, bw, h;
        if (!uui_selbar_item_rect(b, i, &x, &y, &bw, &h)) continue;
        int dis = !live(b, i);
        enum uui_state st = dis ? UUI_STATE_REST : i == b->armed ? UUI_STATE_PRESSED
                          : i == b->hot ? UUI_STATE_HOVER : UUI_STATE_REST;
        uint32_t face = uui_state_bg(bg, st);
        if (st != UUI_STATE_REST) uui_fill_round_rect(s, x, y, bw, h, UUI_CAPSULE, face);
        if (b->focused && i == b->key_at) uui_focus_ring(s, x, y, bw, h);
        int iy = y + (h - icon_px()) / 2;
        if (i == b->count) {
            draw_icon(s, "tb-close", 0, x + (bw - icon_px()) / 2, iy, face, grey, 0);
            continue;
        }
        const struct uui_selbar_action *a = &b->actions[i];
        int cx = x + gap();
        if (a->icon) {
            draw_icon(s, a->icon, a->tint, cx, iy, face, grey, dis);
            cx += icon_px() + ugfx_px(6);
        }
        if (!l.compact && a->label)
            ugfx_draw_string_clipped(s, cx, ty, x + bw - cx, a->label, dis ? grey : UTHEME_TEXT, face);
    }
    ugfx_clip_restore(s, &saved);
}

static void sb_overlay(struct ugfx_surface *s, const void *w) {
    const struct uui_selbar *b = w;
    int x, y, bw, h;
    if (!b->tip.shown || !uui_selbar_item_rect(b, b->hot, &x, &y, &bw, &h)) return;
    const char *t = tip_text(b, b->hot);
    if (t) uui_tip_draw(s, &b->tip, t, x, y, bw, h, 0, utheme_current()->tooltip_bg,
                        utheme_current()->tooltip_text, UTHEME_SEPARATOR);
}

// --- input -----------------------------------------------------------------

static int sb_hit(const void *w, int cx, int cy) {
    const struct uui_selbar *b = w;
    // The WHOLE card, gaps and pill included: a click there must not
    // reach the view under it.
    return b->selected && b->w > 0 && uui_hit(b->x, b->y, b->w, b->h, cx, cy);
}

static int sb_press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_selbar *b = w;
    int i = button_at(b, cx, cy);
    b->armed = live(b, i) ? i : -1;
    uui_tip_hide(&b->tip);
    return 1;
}

static int sb_motion(void *w, int cx, int cy, unsigned buttons) {
    (void)buttons;
    struct uui_selbar *b = w;
    b->dmg_all = b->tip.shown && !b->tip.popup;
    int i = sb_hit(b, cx, cy) ? button_at(b, cx, cy) : -1;
    if (i == b->hot) return 0;
    b->hot = i;
    uui_tip_hover(&b->tip, i);
    return 1;
}

// A hover's damage: the card, unless a tip drawn in the window went down.
static int sb_damage(const void *w, int *x, int *y, int *dw, int *dh) {
    const struct uui_selbar *b = w;
    if (b->dmg_all || (b->tip.shown && !b->tip.popup)) return 0;
    return uui_selbar_rect(b, x, y, dw, dh);
}

static void commit(struct uui_selbar *b, int i) {
    b->committed = i == b->count ? b->clear_code : b->actions[i].code;
}

static int sb_release(void *w, int cx, int cy) {
    struct uui_selbar *b = w;
    int i = button_at(b, cx, cy);
    if (b->armed >= 0 && i == b->armed && live(b, i)) commit(b, i);
    b->armed = -1;
    return 1;
}

static int sb_key(void *w, int key, unsigned mods) {
    (void)mods;
    struct uui_selbar *b = w;
    if (!b->selected) return 0;
    int n = b->count + 1;
    if (key == KEY_ARROW_LEFT || key == KEY_ARROW_RIGHT) {
        int d = key == KEY_ARROW_LEFT ? -1 : 1;
        for (int k = 1; k < n; k++) {
            int i = ((b->key_at + d * k) % n + n) % n;
            if (live(b, i)) { b->key_at = i; break; }
        }
        return 1;
    }
    if (key == '\n' || key == '\r' || key == ' ') {
        if (live(b, b->key_at)) commit(b, b->key_at);
        return 1;
    }
    if (key == 0x1B) { b->committed = b->clear_code; return 1; }
    return 0;
}

static int sb_accepts_focus(const void *w) { return ((const struct uui_selbar *)w)->selected > 0; }
static void sb_set_focused(void *w, int on) {
    struct uui_selbar *b = w;
    b->focused = on;
    if (on && !live(b, b->key_at)) b->key_at = b->count;
}

static void sb_natural(const void *w, int *ow, int *oh) { uui_selbar_natural_size(w, ow, oh); }
static void sb_geometry(void *w, int x, int y, int bw, int bh) {
    struct uui_selbar *b = w;
    b->x = x; b->y = y; b->w = bw; b->h = bh;
}
static void sb_bounds(const void *w, int *x, int *y, int *bw, int *bh) {
    const struct uui_selbar *b = w;
    *x = b->x; *y = b->y; *bw = b->selected ? b->w : 0; *bh = b->selected ? b->h : 0;
}

// What a test reads: the count, the pill, each button and which are greyed.
static void sb_describe(const void *w, const struct uui_describe *d) {
    const struct uui_selbar *b = w;
    uui_describe_int(d, "count", b->selected);
    int x, y, bw, h;
    if (uui_selbar_item_rect(b, -1, &x, &y, &bw, &h)) uui_describe_rect(d, "pill", x, y, bw, h);
    char greyed[64] = "";
    for (int i = 0; i < b->count && i < MAX_ACTIONS; i++) {
        if (uui_selbar_item_rect(b, i, &x, &y, &bw, &h)) uui_describe_rect_i(d, "button", i, x, y, bw, h);
        if (!live(b, i)) {
            size_t n = strlen(greyed);
            snprintf(greyed + n, sizeof greyed - n, "%s%d", n ? "," : "", i);
        }
    }
    if (uui_selbar_item_rect(b, b->count, &x, &y, &bw, &h)) uui_describe_rect(d, "close", x, y, bw, h);
    uui_describe_str(d, "greyed", greyed[0] ? greyed : "-");
}

const struct uui_widget_ops uui_selbar_ops = {
    .natural_size  = sb_natural,
    .set_geometry  = sb_geometry,
    .bounds        = sb_bounds,
    .draw          = sb_draw,
    .draw_overlay  = sb_overlay,
    .hit           = sb_hit,
    .press         = sb_press,
    .motion        = sb_motion,
    .release       = sb_release,
    .key           = sb_key,
    .set_focused   = sb_set_focused,
    .accepts_focus = sb_accepts_focus,
    .describe      = sb_describe,
    .damage        = sb_damage,
};
