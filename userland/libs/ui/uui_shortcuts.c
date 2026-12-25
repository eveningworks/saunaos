#include "ui/uui_shortcuts.h"
#include "ui/uapp.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_button.h"
#include "ui/uui_ctxmenu.h"
#include "ui/uui_focus.h"
#include "ui/uui_label.h"
#include "ui/uui_layout.h"
#include "ui/uui_para.h"
#include "ui/uui_primitives.h"
#include "base/ulog.h"
#include "media/uclip.h"
#include "keyboard.h"         // KEY_INSERT, KEY_MOD_*
#include "win_proto.h"        // WIN_CURSOR_TEXT
#include <stdlib.h>
#include <string.h>

// --- the measures: every one from the font, or a pixel through ugfx_px() -----------------------

static int pad_v(void) { return ugfx_px(2); }
static int depth(void) { return ugfx_px(2); }   // a cap's lower edge: the key's side seen from above
static int cap_h(void) { return ugfx_char_h() + 2 * pad_v() + depth(); }
static int row_h(void) { return cap_h() + ugfx_px(6); }
static int head_h(void) { return ugfx_char_h() + ugfx_px(6); }
static int group_gap(void) { return ugfx_px(10); }
static int plus_gap(void) { return ugfx_px(4); }   // either side of the "+"
static int col_gap(void) { return ugfx_px(24); }   // the widest chord to the descriptions

// A cap's width: its label in the cap's bold face, padded, never narrower than the cap is high.
static int cap_w(const char *key) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int w = ugfx_text_width(key) + 2 * ugfx_px(6);
    ugfx_set_font(was);
    return w > cap_h() ? w : cap_h();
}

static int chord_w(const struct uui_shortcut *r) {
    int w = 0;
    for (int k = 0; k < UUI_SHORTCUT_KEYS && r->keys[k]; k++)
        w += (k ? 2 * plus_gap() + ugfx_text_width("+") : 0) + cap_w(r->keys[k]);
    return w;
}

static int keys_col(const struct uui_shortcuts *s) {
    int w = 0;
    for (int g = 0; g < s->count; g++)
        for (int i = 0; i < s->groups[g].count; i++) {
            int c = chord_w(&s->groups[g].rows[i]);
            if (c > w) w = c;
        }
    return w;
}

int uui_shortcuts_text_x(const struct uui_shortcuts *s) { return s->x + keys_col(s) + col_gap(); }

// The flat row `row` as its group and its index there, and its top (relative to the widget's).
static const struct uui_shortcut *find_row(const struct uui_shortcuts *s, int row, int *top) {
    int y = 0, n = 0;
    for (int g = 0; g < s->count; g++) {
        if (g) y += group_gap();
        if (s->groups[g].title) y += head_h();
        for (int i = 0; i < s->groups[g].count; i++, n++, y += row_h())
            if (n == row) {
                if (top) *top = y;
                return &s->groups[g].rows[i];
            }
    }
    return 0;
}

int uui_shortcuts_rows(const struct uui_shortcuts *s) {
    int n = 0;
    for (int g = 0; g < s->count; g++) n += s->groups[g].count;
    return n;
}

int uui_shortcuts_row_rect(const struct uui_shortcuts *s, int row, int *x, int *y, int *w, int *h) {
    int top;
    if (row < 0 || !find_row(s, row, &top)) return 0;
    *x = s->x;
    *y = s->y + top;
    *w = s->w;
    *h = row_h();
    return 1;
}

int uui_shortcuts_cap_rect(const struct uui_shortcuts *s, int row, int key, int *x, int *y, int *w, int *h) {
    int top;
    const struct uui_shortcut *r = row >= 0 ? find_row(s, row, &top) : 0;
    if (!r || key < 0 || key >= UUI_SHORTCUT_KEYS) return 0;
    int at = s->x;
    for (int k = 0; k < UUI_SHORTCUT_KEYS && r->keys[k]; k++) {
        if (k) at += 2 * plus_gap() + ugfx_text_width("+");
        if (k == key) {
            *x = at;
            *y = s->y + top + (row_h() - cap_h()) / 2;
            *w = cap_w(r->keys[k]);
            *h = cap_h();
            return 1;
        }
        at += cap_w(r->keys[k]);
    }
    return 0;
}

int uui_shortcuts_heading_rect(const struct uui_shortcuts *s, int group, int *x, int *y, int *w, int *h) {
    if (group < 0 || group >= s->count || !s->groups[group].title) return 0;
    int top = 0;
    for (int g = 0; g < group; g++)
        top += (g ? group_gap() : 0) + (s->groups[g].title ? head_h() : 0) + s->groups[g].count * row_h();
    *x = s->x;
    *y = s->y + top + (group ? group_gap() : 0);
    *w = s->w;
    *h = head_h();
    return 1;
}

void uui_shortcuts_init(struct uui_shortcuts *s, const struct uui_shortcut_group *groups, int count) {
    memset(s, 0, sizeof *s);
    s->groups = groups;
    s->count = count;
    s->bg = UUI_COLOR_UNSET;
    s->anchor = s->cur = -1;
}

// --- the ops ------------------------------------------------------------------------------------

static void sc_natural(const void *w, int *ow, int *oh) {
    const struct uui_shortcuts *s = w;
    int text = 0, h = 0;
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    for (int g = 0; g < s->count; g++) {
        const struct uui_shortcut_group *gr = &s->groups[g];
        h += (g ? group_gap() : 0) + (gr->title ? head_h() : 0) + gr->count * row_h();
        if (gr->title && ugfx_text_width(gr->title) > text) text = ugfx_text_width(gr->title);
    }
    ugfx_set_font(was);
    int col = keys_col(s) + col_gap();
    for (int g = 0; g < s->count; g++)
        for (int i = 0; i < s->groups[g].count; i++) {
            const char *t = s->groups[g].rows[i].text;
            int tw = col + (t ? ugfx_text_width(t) : 0);
            if (tw > text) text = tw;
        }
    *ow = text + 1;
    *oh = h;
}

static void sc_geometry(void *w, int x, int y, int ww, int hh) {
    struct uui_shortcuts *s = w;
    s->x = x; s->y = y; s->w = ww; s->h = hh;
}

static void sc_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_shortcuts *s = w;
    *x = s->x; *y = s->y; *ow = s->w; *oh = s->h;
}

static int sc_hit(const void *w, int cx, int cy) {
    const struct uui_shortcuts *s = w;
    return uui_hit(s->x, s->y, s->w, s->h, cx, cy);
}

static int selected(const struct uui_shortcuts *s, int row) {
    if (s->anchor < 0 || s->cur < 0) return 0;
    int a = s->anchor < s->cur ? s->anchor : s->cur, b = s->anchor < s->cur ? s->cur : s->anchor;
    return row >= a && row <= b;
}

// A key: its depth in the outline colour, the face over it in the control's, its label bold.
static void draw_cap(struct ugfx_surface *sf, int x, int y, int w, int h, const char *key) {
    int r = uui_control_radius(0), d = depth();
    uui_fill_round_rect(sf, x, y + d, w, h - d, r, UTHEME_OUTLINE);
    uui_control_frame(sf, x, y, w, h - d, UTHEME_BUTTON_BG, UTHEME_OUTLINE);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int tw = ugfx_text_width(key);
    ugfx_draw_string_clipped(sf, x + (w - tw) / 2, y + pad_v(), w - 2, key, UTHEME_TEXT, UTHEME_BUTTON_BG);
    ugfx_set_font(was);
}

static void sc_draw(struct ugfx_surface *sf, const void *w) {
    const struct uui_shortcuts *s = w;
    uint32_t bg = UUI_COLOR(s->bg, UTHEME_PANEL_BG), sel = UTHEME_SELECTION;
    int tx = uui_shortcuts_text_x(s), row = 0, right = s->x + s->w;
    for (int g = 0; g < s->count; g++) {
        const struct uui_shortcut_group *gr = &s->groups[g];
        int hx, hy, hw, hh;
        if (uui_shortcuts_heading_rect(s, g, &hx, &hy, &hw, &hh)) {
            const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
            ugfx_draw_string_clipped(sf, hx, hy + hh - ugfx_char_h(), hw, gr->title, utheme_current()->text_muted, bg);
            ugfx_set_font(was);
        }
        for (int i = 0; i < gr->count; i++, row++) {
            const struct uui_shortcut *r = &gr->rows[i];
            int rx = 0, ry = 0, rw = 0, rh = 0;
            uui_shortcuts_row_rect(s, row, &rx, &ry, &rw, &rh);
            int on = selected(s, row);
            uint32_t ground = on ? sel : bg;
            uint32_t fg = on ? utheme_on_selection(UTHEME_TEXT) : UTHEME_TEXT, plus = utheme_current()->text_muted;
            if (on) plus = utheme_on_selection(plus);
            if (on && !uui_row_draw(sf, rx, ry, rw, rh, bg, 1, 0))
                uui_fill_round_rect(sf, rx, ry, rw, rh, uui_select_radius(0), sel);
            for (int k = 0; k < UUI_SHORTCUT_KEYS && r->keys[k]; k++) {
                int cx, cy, cw, ch;
                uui_shortcuts_cap_rect(s, row, k, &cx, &cy, &cw, &ch);
                if (k) ugfx_draw_string(sf, cx - plus_gap() - ugfx_text_width("+"), cy + pad_v(), "+",
                                        plus, ground);
                draw_cap(sf, cx, cy, cw, ch, r->keys[k]);
            }
            if (r->text && tx < right)
                ugfx_draw_string_clipped(sf, tx, ry + (rh - cap_h()) / 2 + pad_v(), right - tx, r->text, fg,
                                         ground);
        }
    }
}

static int row_at(const struct uui_shortcuts *s, int cy) {
    int n = uui_shortcuts_rows(s), x, y, w, h;
    for (int i = 0; i < n; i++)
        if (uui_shortcuts_row_rect(s, i, &x, &y, &w, &h) && cy >= y && cy < y + h) return i;
    return -1;
}

static int sc_press(void *w, int cx, int cy, unsigned mods) {
    struct uui_shortcuts *s = w;
    (void)cx;
    int r = row_at(s, cy);
    if ((mods & KEY_MOD_SHIFT) && s->anchor >= 0 && r >= 0) s->cur = r;
    else s->anchor = s->cur = r;                       // a press off the rows clears it
    s->dragging = r >= 0;
    return 1;
}

static int sc_motion(void *w, int cx, int cy, unsigned buttons) {
    struct uui_shortcuts *s = w;
    (void)cx;
    if (!s->dragging || !buttons) return 0;
    int n = uui_shortcuts_rows(s), x, y, ww, h, r = row_at(s, cy);
    // Off the rows -- a group's heading, the gap between groups, past either end: the last row above
    // the pointer, the first when there is none.
    for (int i = 0; r < 0 && i < n; i++)
        if (uui_shortcuts_row_rect(s, i, &x, &y, &ww, &h) && y <= cy && (i + 1 == n || !uui_shortcuts_row_rect(s, i + 1, &x, &y, &ww, &h) || y > cy))
            r = i;
    if (r < 0 && n > 0) r = 0;
    if (r == s->cur) return 0;
    s->cur = r;
    return 1;
}

static int sc_release(void *w, int cx, int cy) {
    struct uui_shortcuts *s = w;
    (void)cx; (void)cy;
    s->dragging = 0;
    return 1;
}

// The text cursor over the words, the arrow over the caps.
static int sc_cursor(const void *w, int cx, int cy) {
    const struct uui_shortcuts *s = w;
    (void)cy;
    return cx >= uui_shortcuts_text_x(s) ? WIN_CURSOR_TEXT : WIN_CURSOR_DEFAULT;
}

void uui_shortcuts_select_all(struct uui_shortcuts *s) {
    int n = uui_shortcuts_rows(s);
    s->anchor = n ? 0 : -1;
    s->cur = n ? n - 1 : -1;
}

int uui_shortcuts_has_selection(const struct uui_shortcuts *s) { return s->anchor >= 0 && s->cur >= 0; }

// Text that grows as it is written: `out` NULL once a grow failed.
struct grow { char *p; size_t n, cap; };
static void put(struct grow *o, const char *a, const char *b) {
    if (!o->p) return;
    size_t la = strlen(a), lb = b ? strlen(b) : 0, need = o->n + la + lb + 1;
    if (need > o->cap) {
        size_t cap = o->cap * 2 > need ? o->cap * 2 : need;
        char *p = realloc(o->p, cap);
        if (!p) { free(o->p); o->p = 0; return; }
        o->p = p;
        o->cap = cap;
    }
    memcpy(o->p + o->n, a, la);
    if (lb) memcpy(o->p + o->n + la, b, lb);
    o->n += la + lb;
    o->p[o->n] = 0;
}

char *uui_shortcuts_text(const struct uui_shortcuts *s) {
    struct grow o = { calloc(1, 64), 0, 64 };
    int all = !uui_shortcuts_has_selection(s), row = 0;
    for (int g = 0; g < s->count; g++) {
        const struct uui_shortcut_group *gr = &s->groups[g];
        if (all && gr->title) {
            put(&o, o.n ? "\n" : "", gr->title);
            put(&o, "\n", 0);
        }
        for (int i = 0; i < gr->count; i++, row++) {
            if (!all && !selected(s, row)) continue;
            const struct uui_shortcut *r = &gr->rows[i];
            for (int k = 0; k < UUI_SHORTCUT_KEYS && r->keys[k]; k++) put(&o, k ? "+" : "", r->keys[k]);
            put(&o, "\t", r->text ? r->text : "");
            put(&o, "\n", 0);
        }
    }
    return o.p;
}

static int copy(const struct uui_shortcuts *s) {
    char *t = uui_shortcuts_text(s);
    if (!t) return 0;
    uclip_set_text(t, (int)strlen(t));
    free(t);
    return 1;
}

int uui_shortcuts_key(struct uui_shortcuts *s, int key, unsigned mods) {
    if (key == 0x01) {
        uui_shortcuts_select_all(s);
        return 1;
    }
    if (key == 0x03 || (key == KEY_INSERT && (mods & KEY_MOD_CTRL))) return copy(s);
    return 0;
}

enum { M_COPY = 1, M_SELALL };
static const struct uui_menu_item MENU[] = {
    UUI_MENU("Copy", M_COPY, "Ctrl+C"),
    UUI_MENU("Select All", M_SELALL, "Ctrl+A"),
};

static unsigned menu_flags(void *w, int code) {
    return code == M_COPY && !uui_shortcuts_has_selection(w) ? UUI_MI_DISABLED : 0;
}

static int menu_run(void *w, int code) {
    if (code == M_SELALL) uui_shortcuts_select_all(w);
    else if (code == M_COPY) copy(w);
    return 1;
}

static int sc_context_menu(void *w, int cx, int cy, struct uui_ctxmenu_src *out) {
    struct uui_shortcuts *s = w;
    if (!uui_hit(s->x, s->y, s->w, s->h, cx, cy)) return 0;
    *out = (struct uui_ctxmenu_src){ .w = s, .items = MENU, .count = 2, .flags = menu_flags, .run = menu_run };
    return 1;
}

const struct uui_widget_ops uui_shortcuts_ops = {
    .natural_size = sc_natural,
    .set_geometry = sc_geometry,
    .bounds = sc_bounds,
    .draw = sc_draw,
    .hit = sc_hit,
    .context_menu = sc_context_menu,
    .press = sc_press,
    .motion = sc_motion,
    .release = sc_release,
    .cursor = sc_cursor,
};

// --- the dialog (K1): the sheet, a rule, the note, Close ------------------------------------------

#define ID_CLOSE 1

static struct {
    struct uapp_window *win;
    struct uui_shortcuts sheet;
    struct uui_para note;
    int has_note;
    struct uui_label spacer;
    struct uui_button close;
    struct uui_item body_items[2], foot_items[2], root_items[2];
    struct uui_layout body, foot, root;
    struct uui_focusable focusables[1];
    struct uui_focus focus;
    char *title;
} g_sw;

static int margin(void) { return ugfx_px(14); }

static void sw_finish(void) {
    if (g_sw.win) uapp_window_close(g_sw.win);
    g_sw.win = 0;
    if (g_sw.has_note) uui_para_free(&g_sw.note);
    g_sw.has_note = 0;
    free(g_sw.title);
    g_sw.title = 0;
}

static void sw_action(struct uapp_window *w, int code) {
    (void)w;
    if (code == ID_CLOSE) sw_finish();
}

static void sw_key(struct uapp_window *w, int key, unsigned mods) {
    if (key == 0x1B) {
        sw_finish();
        return;
    }
    int copy_key = key == 0x03 || (key == KEY_INSERT && (mods & KEY_MOD_CTRL));
    // The note's own selection is its Ctrl+C; else the sheet's rows -- all of it with none chosen.
    if (copy_key && g_sw.has_note && uui_edit_has_selection(&g_sw.note.ed)) uui_para_key(&g_sw.note, key, mods);
    else if (uui_shortcuts_key(&g_sw.sheet, key, mods)) uapp_window_redraw(w);
}

static void sw_close(struct uapp_window *w) {
    (void)w;
    sw_finish();
}

// The page on the field colour, the rule between the sheet and the note, the button strip below in the
// panel colour -- uui_msgbox's two bands.
static void sw_draw(struct uapp_window *w, struct uapp_draw *d) {
    int ww = uapp_window_width(w), wh = uapp_window_height(w);
    int foot = g_sw.close.y - margin();
    ugfx_fill_rect(d->surface, 0, 0, ww, foot, UTHEME_WHITE);
    ugfx_fill_rect(d->surface, 0, foot, ww, wh - foot, UTHEME_PANEL_BG);
    ugfx_fill_rect(d->surface, 0, foot, ww, 1, UTHEME_SEPARATOR);
    if (g_sw.has_note) {
        int y = (g_sw.sheet.y + g_sw.sheet.h + g_sw.note.y) / 2;
        ugfx_fill_rect(d->surface, g_sw.sheet.x, y, g_sw.sheet.w, 1, UTHEME_SEPARATOR);
    }
}

int uui_shortcuts_is_open(void) { return g_sw.win != 0; }

int uui_shortcuts_open(struct uapp *a, const struct uui_shortcuts_sheet *sh) {
    if (g_sw.win || !a || !sh) return 0;
    g_sw.title = strdup(sh->title ? sh->title : "");
    g_sw.has_note = sh->note && uui_para_init(&g_sw.note, sh->note);
    if (!g_sw.title) {
        sw_finish();
        return 0;
    }
    uui_shortcuts_init(&g_sw.sheet, sh->groups, sh->count);
    g_sw.sheet.bg = UUI_ROLE(field_bg);
    int nb = 0;
    g_sw.body_items[nb++] = (struct uui_item){ .ops = &uui_shortcuts_ops, .widget = &g_sw.sheet,
                                               .flags = UUI_FILL_W, .name = "shortcuts" };
    if (g_sw.has_note) {
        g_sw.note.bg = UUI_ROLE(field_bg);
        g_sw.note.wrap_chars = 52;
        g_sw.body_items[nb++] = (struct uui_item){ .ops = &uui_para_ops, .widget = &g_sw.note,
                                                   .flags = UUI_FILL_W, .name = "note" };
    }
    // The note a rule's width below the sheet: a gap of two margins, the rule in its middle.
    g_sw.body = (struct uui_layout){ .dir = UUI_COLUMN, .items = g_sw.body_items, .count = nb, .gap = 2 * margin() };

    uui_label_init(&g_sw.spacer, "");
    uui_button_init(&g_sw.close, 0, 0, 0, 0, "Close", UUI_COLOR_UNSET, UUI_COLOR_UNSET, ID_CLOSE);
    g_sw.close.outlined = 1;
    uui_button_set_default(&g_sw.close, 1);
    g_sw.foot_items[0] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_sw.spacer, .flags = UUI_FILL_W };
    g_sw.foot_items[1] = (struct uui_item){ .ops = &uui_button_ops, .widget = &g_sw.close, .id = ID_CLOSE,
                                            .name = "close" };
    g_sw.foot = (struct uui_layout){ .dir = UUI_ROW, .items = g_sw.foot_items, .count = 2, .gap = ugfx_px(8) };
    g_sw.root_items[0] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &g_sw.body, .flags = UUI_FILL_W | UUI_FILL_H };
    g_sw.root_items[1] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &g_sw.foot, .flags = UUI_FILL_W };
    g_sw.root = (struct uui_layout){ .dir = UUI_COLUMN, .items = g_sw.root_items, .count = 2,
                                     .margin = margin(), .gap = 2 * margin() };
    g_sw.focusables[0] = (struct uui_focusable){ &g_sw.close, &uui_button_ops };
    uui_focus_init(&g_sw.focus, g_sw.focusables, 1);
    uui_focus_set(&g_sw.focus, 0);

    int w, h, minw = ugfx_char_advance('n') * 30;
    uui_layout_natural_size(&g_sw.root, &w, &h);
    if (w < minw) w = minw;
    struct uapp_window_desc d = {
        .title = g_sw.title,
        .w = w, .h = h,
        .flags = UAPP_WIN_MODAL,
        .owner = sh->owner,
        .widgets = g_sw.root_items,
        .widget_count = 2,
        .layout = &g_sw.root,
        .focus = &g_sw.focus,
        .on_action = sw_action,
        .on_key = sw_key,
        .on_close = sw_close,
        .on_draw = sw_draw,
        .log_prefix = "shortcuts",
        .default_button = &g_sw.close,
    };
    g_sw.win = uapp_window_open(a, &d);
    if (!g_sw.win) {
        sw_finish();
        return 0;
    }
    ulogf("shortcuts: '%s', %d rows\n", g_sw.title, uui_shortcuts_rows(&g_sw.sheet));
    return 1;
}
