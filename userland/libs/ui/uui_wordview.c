// uui_wordview -- a machine word in three bases and in bits; see
// ui/uui_wordview.h.
//
// A CELL is what the pointer or the arrows can be on: 0-2 the rows, then
// BIT0 + n for bit n, bit 63 at the top left.
#include "ui/uui_wordview.h"
#include "ui/uui_ctxmenu.h"
#include "ui/uui_describe.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "media/uclip.h"
#include "keyboard.h"
#include <stdio.h>
#include <string.h>

#define ROWS 3
#define BIT0 ROWS
#define CELLS (BIT0 + 64)

static const struct { int base; const char *name; } ROW[ROWS] = { { 16, "HEX" }, { 10, "DEC" }, { 8, "OCT" } };

static int row_h(void)   { return ugfx_char_h() + ugfx_px(6); }
static int bit_h(void)   { return ugfx_char_h() + ugfx_px(2); }
static int gap(void)     { return ugfx_px(8); }
static int line_h(void)  { return bit_h() + ugfx_font_caption()->line_h; }   // a line of bits and its numbers
static int bits_y(void)  { return ROWS * row_h() + gap(); }

static void cell_rect(const struct uui_wordview *v, int cell, int *x, int *y, int *w, int *h) {
    if (cell < BIT0) {
        *x = v->x;
        *y = v->y + cell * row_h();
        *w = v->w;
        *h = row_h();
        return;
    }
    // Every column from the total, so 32 of them end at the right edge.
    int bit = cell - BIT0, col = 31 - bit % 32, room = v->w - 7 * gap();
    int from = col * room / 32, to = (col + 1) * room / 32;
    *x = v->x + from + col / 4 * gap();
    *y = v->y + bits_y() + (bit < 32) * line_h();
    *w = to - from;
    *h = bit_h();
}

static int live(const struct uui_wordview *v, int cell) {
    return cell >= 0 && (cell < BIT0 || (!v->blank && cell - BIT0 < v->type.bits));
}

static int cell_at(const struct uui_wordview *v, int cx, int cy) {
    for (int i = 0; i < CELLS; i++) {
        int x, y, w, h;
        cell_rect(v, i, &x, &y, &w, &h);
        if (uui_hit(x, y, w, h, cx, cy)) return live(v, i) ? i : -1;
    }
    return -1;
}

void uui_wordview_init(struct uui_wordview *v) {
    *v = (struct uui_wordview){ .type = { 64, 0 }, .base = 16, .hovered = -1, .armed = -1, .taken = -1 };
}

int uui_wordview_take(struct uui_wordview *v) {
    int c = v->taken;
    v->taken = -1;
    return c < 0 ? UUI_WORDVIEW_NONE : c < BIT0 ? UUI_WORDVIEW_HEX + c : c - BIT0;
}

static void row_text(const struct uui_wordview *v, int row, int group, char out[UWORD_TEXT_MAX]) {
    out[0] = '\0';
    if (!v->blank) uword_format(v->value, v->type, ROW[row].base, group, out);
}

// --- ops ------------------------------------------------------------------------

static void wv_natural(const void *w, int *ow, int *oh) {
    (void)w;
    *ow = 32 * (ugfx_text_width("0") + ugfx_px(5)) + 7 * gap();
    *oh = bits_y() + 2 * line_h();
}

static void wv_geometry(void *w, int x, int y, int ww, int hh) {
    struct uui_wordview *v = w;
    v->x = x; v->y = y; v->w = ww; v->h = hh;
}

static void wv_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_wordview *v = w;
    *x = v->x; *y = v->y; *ow = v->w; *oh = v->h;
}

static enum uui_state state_of(const struct uui_wordview *v, int cell) {
    return cell == v->armed && cell == v->hovered ? UUI_STATE_PRESSED : cell == v->hovered ? UUI_STATE_HOVER : UUI_STATE_REST;
}

static void draw_row(struct ugfx_surface *s, const struct uui_wordview *v, int row, int name_w) {
    const struct utheme *t = utheme_current();
    int x, y, w, h, on = ROW[row].base == v->base;
    cell_rect(v, row, &x, &y, &w, &h);
    enum uui_state st = state_of(v, row);
    uint32_t ink = on ? utheme_on_selection(t->text) : t->text;
    if (on || st != UUI_STATE_REST)
        uui_fill_round_rect(s, x, y, w, h, uui_select_radius(0), uui_state_bg(on ? t->selection_bg : t->panel_bg, st));
    if (on) ugfx_fill_rect(s, x, y + ugfx_px(5), ugfx_px(3), h - 2 * ugfx_px(5), utheme_on_selection(UTHEME_ACCENT));
    int ty = y + (h - ugfx_char_h()) / 2, pad = ugfx_px(12);
    char digits[UWORD_TEXT_MAX], text[UWORD_TEXT_MAX + 4];
    row_text(v, row, 1, digits);
    int neg = digits[0] == '-';
    snprintf(text, sizeof text, "%s%s", neg ? "\xE2\x88\x92" : "", digits + neg);
    const struct ugfx_font *was = on ? ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD)) : NULL;
    ugfx_draw_string(s, x + pad, ty, ROW[row].name, on ? ink : t->text_muted, UGFX_TRANSPARENT);
    if (was) ugfx_set_font(was);
    ugfx_draw_string_elided(s, x + pad + name_w + pad, ty, w - 3 * pad - name_w, text, ink,
                            UGFX_TRANSPARENT);
}

static void draw_bit(struct ugfx_surface *s, const struct uui_wordview *v, int bit) {
    const struct utheme *t = utheme_current();
    int x, y, w, h, cell = BIT0 + bit;
    cell_rect(v, cell, &x, &y, &w, &h);
    int lit = live(v, cell), on = lit && (v->value >> bit & 1);
    uint32_t off = uui_state_bg(t->text, UUI_STATE_DISABLED), face = on ? t->accent : lit ? t->field_bg : t->panel_bg;
    face = uui_state_bg(face, state_of(v, cell));
    if (on) uui_fill_round_rect(s, x + 1, y, w - 2, h, ugfx_px(3), face);
    else {
        uui_fill_round_rect(s, x + 1, y, w - 2, h, ugfx_px(3), t->separator);
        uui_fill_round_rect(s, x + 2, y + 1, w - 4, h - 2, ugfx_px(2), face);
    }
    const char *digit = on ? "1" : "0";
    ugfx_draw_string(s, x + (w - ugfx_text_width(digit)) / 2, y + (h - ugfx_char_h()) / 2, digit,
                     on ? t->accent_text : lit ? t->text_muted : off, UGFX_TRANSPARENT);
    if (bit % 8 != 7 && bit % 32) return;
    // Its number: under a byte's first bit, and under each line's last.
    char n[4];
    snprintf(n, sizeof n, "%d", bit);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_caption());
    int nw = ugfx_text_width(n), nx = bit % 32 ? x + ugfx_px(1) : x + w - ugfx_px(1) - nw;
    ugfx_draw_string(s, nx, y + h, n, lit ? t->text_muted : off, UGFX_TRANSPARENT);
    ugfx_set_font(was);
}

static void wv_draw(struct ugfx_surface *s, const void *w) {
    const struct uui_wordview *v = w;
    // As wide as the widest of them in the face a chosen one has.
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int name_w = 0;
    for (int i = 0; i < ROWS; i++) {
        int n = ugfx_text_width(ROW[i].name);
        if (n > name_w) name_w = n;
    }
    ugfx_set_font(was);
    for (int i = 0; i < ROWS; i++) draw_row(s, v, i, name_w);
    for (int bit = 0; bit < 64; bit++) draw_bit(s, v, bit);
    if (!v->focused || !live(v, v->at)) return;
    int x, y, cw, ch;
    cell_rect(v, v->at, &x, &y, &cw, &ch);
    if (v->at < BIT0) uui_focus_ring(s, x, y, cw, ch);
    else uui_focus_ring(s, x - 1, y - 2, cw + 2, ch + 4);   // clear of a lit one, which is the ring's colour
}

static int wv_hit(const void *w, int cx, int cy) {
    const struct uui_wordview *v = w;
    return uui_hit(v->x, v->y, v->w, v->h, cx, cy);
}

static int wv_press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_wordview *v = w;
    v->armed = v->hovered = cell_at(v, cx, cy);
    if (v->armed >= 0) v->at = v->armed;
    return v->armed >= 0;
}

static int wv_motion(void *w, int cx, int cy, unsigned buttons) {
    (void)buttons;
    struct uui_wordview *v = w;
    int c = cell_at(v, cx, cy);
    if (v->armed >= 0 && c != v->armed) c = -1;   // the press is its own cell's alone
    if (c == v->hovered) return 0;
    v->hovered = c;
    return 1;
}

static int wv_release(void *w, int cx, int cy) {
    struct uui_wordview *v = w;
    if (v->armed >= 0 && cell_at(v, cx, cy) == v->armed) v->taken = v->armed;
    v->armed = -1;
    v->hovered = cell_at(v, cx, cy);
    return 1;
}

static int step(const struct uui_wordview *v, int at, int key) {
    int bit = at - BIT0, top = v->blank ? 0 : v->type.bits - 1;
    if (at < BIT0) {
        if (key == KEY_ARROW_UP) return at > 0 ? at - 1 : at;
        if (key == KEY_ARROW_DOWN) return at < ROWS - 1 ? at + 1 : v->blank ? at : BIT0 + top;
        return at;
    }
    switch (key) {
    case KEY_ARROW_LEFT:  bit++; break;
    case KEY_ARROW_RIGHT: bit--; break;
    case KEY_ARROW_UP:    if (bit + 32 > top) return ROWS - 1; bit += 32; break;
    case KEY_ARROW_DOWN:  if (bit >= 32) bit -= 32; break;
    case KEY_HOME:        bit = top; break;
    case KEY_END:         bit = 0; break;
    }
    return bit < 0 || bit > top ? at : BIT0 + bit;
}

static int wv_key(void *w, int key, unsigned mods) {
    struct uui_wordview *v = w;
    if (mods & (KEY_MOD_CTRL | KEY_MOD_ALT)) return 0;
    if (!live(v, v->at)) {   // the word got smaller under it: Space was meant for a bit that is gone
        v->at = 0;
        if (key == ' ') return 1;
    }
    if (key == ' ') { v->taken = v->at; return 1; }
    if (key != KEY_ARROW_LEFT && key != KEY_ARROW_RIGHT && key != KEY_ARROW_UP && key != KEY_ARROW_DOWN &&
        key != KEY_HOME && key != KEY_END) return 0;
    v->at = step(v, v->at, key);
    return 1;
}

static void wv_focused(void *w, int f) { ((struct uui_wordview *)w)->focused = f; }
static int  wv_accepts(const void *w) { (void)w; return 1; }

// --- a row's own menu -------------------------------------------------------------

static const struct uui_menu_item MENU[] = { UUI_MENU_ICON("Copy", 1, 0, "tb-copy", 0) };

static unsigned menu_flags(void *w, int code) {
    (void)code;
    return ((struct uui_wordview *)w)->blank ? UUI_MI_DISABLED : 0;
}

static int menu_run(void *w, int code) {
    (void)code;
    const struct uui_wordview *v = w;
    char t[UWORD_TEXT_MAX];
    row_text(v, v->menu_row, 0, t);
    if (t[0]) uclip_set_text(t, (int)strlen(t));
    return 0;
}

static int wv_context_menu(void *w, int cx, int cy, struct uui_ctxmenu_src *out) {
    struct uui_wordview *v = w;
    int c = cell_at(v, cx, cy);
    if (c < 0 || c >= BIT0) return 0;
    v->menu_row = c;
    *out = (struct uui_ctxmenu_src){ v, MENU, 1, menu_flags, menu_run };
    return 1;
}

static void wv_describe(const void *w, const struct uui_describe *d) {
    const struct uui_wordview *v = w;
    static const char *const PART[ROWS] = { "hex", "dec", "oct" };
    for (int i = 0; i < CELLS; i++) {
        int x, y, cw, ch;
        cell_rect(v, i, &x, &y, &cw, &ch);
        if (i < BIT0) uui_describe_rect(d, PART[i], x, y, cw, ch);
        else uui_describe_rect_i(d, "bit", i - BIT0, x, y, cw, ch);
    }
    uui_describe_int(d, "base", v->base);
}

const struct uui_widget_ops uui_wordview_ops = {
    .natural_size = wv_natural,
    .set_geometry = wv_geometry,
    .bounds = wv_bounds,
    .draw = wv_draw,
    .hit = wv_hit,
    .key = wv_key,
    .set_focused = wv_focused,
    .accepts_focus = wv_accepts,
    .press = wv_press,
    .motion = wv_motion,
    .release = wv_release,
    .context_menu = wv_context_menu,
    .describe = wv_describe,
};
