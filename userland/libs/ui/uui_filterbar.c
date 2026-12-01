// See ui/uui_filterbar.h.
#include "ui/uui_filterbar.h"
#include "ui/uui_ctxmenu.h"
#include "ui/uui_describe.h"
#include "ui/uui_popup.h"
#include "ui/uui_primitives.h"
#include "ui/uui_widget.h"
#include "ui/utheme.h"
#include "keyboard.h"    // KEY_* codes, as delivered by WIN_EV_KEY
#include "win_proto.h"   // WIN_CURSOR_*
#include <stdlib.h>
#include <string.h>

static const char *const REL_NAMES[UUI_FILTER_RELS] = {
    [UUI_FILTER_IS] = "is",           [UUI_FILTER_IS_NOT] = "is not",
    [UUI_FILTER_CONTAINS] = "contains", [UUI_FILTER_EXCLUDES] = "excludes",
    [UUI_FILTER_BEGINS] = "begins with", [UUI_FILTER_ENDS] = "ends with",
};

const char *uui_filterbar_rel_name(int rel) {
    return rel >= 0 && rel < UUI_FILTER_RELS ? REL_NAMES[rel] : "";
}

static int rels_of(int kind) { return kind == UUI_FILTER_ENUM ? 2 : UUI_FILTER_RELS; }

// --- the filters ------------------------------------------------------------

// An ENUM's value is one of its choices: one that is not could not be
// shown in the editor, whose Apply would then quietly change it.
static int valid(const struct uui_filterbar *b, int field, int rel, const char *value) {
    if (!value || field < 0 || field >= b->nfields || rel < 0 || rel >= rels_of(b->fields[field].kind))
        return 0;
    const struct uui_filter_field *f = &b->fields[field];
    if (f->kind != UUI_FILTER_ENUM) return 1;
    for (int c = 0; c < f->nchoices; c++)
        if (f->choices[c] && !strcasecmp(f->choices[c], value)) return 1;
    return 0;
}

int uui_filterbar_init(struct uui_filterbar *b, const struct uui_filter_field *fields, int nfields) {
    memset(b, 0, sizeof *b);
    b->bg = UUI_COLOR_UNSET;
    b->hovered = b->armed = b->menu_pill = b->ed_press = -1;
    b->ed_index = -1;
    uui_dropdown_init(&b->dd_field, 0, 0, 0, 0, NULL, 0);
    uui_dropdown_init(&b->dd_rel, 0, 0, 0, 0, REL_NAMES, UUI_FILTER_RELS);
    uui_dropdown_init(&b->dd_enum, 0, 0, 0, 0, NULL, 0);
    uui_button_init(&b->ok, 0, 0, 0, 0, "Add", UUI_COLOR_UNSET, UUI_COLOR_UNSET, 0);
    uui_button_init(&b->cancel, 0, 0, 0, 0, "Cancel", UUI_COLOR_UNSET, UUI_COLOR_UNSET, 0);
    uui_button_set_default(&b->ok, 1);
    b->ok.outlined = b->cancel.outlined = 1;
    // A value is as long as a path can be: the file system's bound, not one made up.
    int r = uui_textbox_init_max(&b->value, "", UUI_TEXTBOX_PATH_MAX);
    b->value.no_complete = 1;
    b->field_names = nfields > 0 ? malloc((size_t)nfields * sizeof *b->field_names) : NULL;
    if (r < 0 || (nfields > 0 && !b->field_names)) {
        uui_filterbar_free(b);
        return -1;
    }
    b->fields = fields;
    b->nfields = nfields;
    for (int i = 0; i < nfields; i++) b->field_names[i] = fields[i].name ? fields[i].name : "";
    uui_dropdown_set_items(&b->dd_field, b->field_names, nfields);
    return 0;
}

void uui_filterbar_free(struct uui_filterbar *b) {
    uui_filterbar_cancel_edit(b);
    uui_filterbar_clear(b);
    free(b->filters);
    free(b->field_names);
    uui_textbox_release(&b->value);
    b->filters = NULL;
    b->field_names = NULL;
    b->cap = 0;
    b->nfields = 0;
}

int uui_filterbar_count(const struct uui_filterbar *b) { return b->count; }

const struct uui_filter *uui_filterbar_get(const struct uui_filterbar *b, int i) {
    return i >= 0 && i < b->count ? &b->filters[i] : NULL;
}

int uui_filterbar_add(struct uui_filterbar *b, int field, int rel, const char *value, int enabled) {
    if (!valid(b, field, rel, value)) return -1;
    if (b->count == b->cap) {
        int cap = b->cap ? b->cap * 2 : 8;
        struct uui_filter *f = realloc(b->filters, (size_t)cap * sizeof *f);
        if (!f) return -1;
        b->filters = f;
        b->cap = cap;
    }
    char *v = strdup(value);
    if (!v) return -1;
    b->filters[b->count] = (struct uui_filter){ field, rel, v, enabled != 0 };
    return b->count++;
}

int uui_filterbar_set(struct uui_filterbar *b, int i, int field, int rel, const char *value) {
    if (i < 0 || i >= b->count || !valid(b, field, rel, value)) return 0;
    char *v = strdup(value);
    if (!v) return 0;
    free(b->filters[i].value);
    b->filters[i].field = field;
    b->filters[i].rel = rel;
    b->filters[i].value = v;
    return 1;
}

// An element index past the end -- the pointer's, the keyboard's -- slides
// back onto "+ Add", which is always there.
static void clamp_marks(struct uui_filterbar *b) {
    if (b->kfocus > b->count) b->kfocus = b->count;
    if (b->hovered > b->count) b->hovered = -1;
    if (b->armed > b->count) b->armed = -1;
}

// Pill `i` is going: marks on it are dropped, marks after it follow their
// pill down. The hover is re-found on the next motion.
static int shifted(int mark, int i) { return mark == i ? -1 : mark > i ? mark - 1 : mark; }

int uui_filterbar_remove(struct uui_filterbar *b, int i) {
    if (i < 0 || i >= b->count) return 0;
    if (b->ed_open && b->ed_index >= i) {
        if (b->ed_index == i) uui_filterbar_cancel_edit(b);
        else b->ed_index--;
    }
    b->hovered = shifted(b->hovered, i);
    b->armed = shifted(b->armed, i);
    if (b->kfocus > i) b->kfocus--;
    free(b->filters[i].value);
    memmove(&b->filters[i], &b->filters[i + 1], (size_t)(b->count - i - 1) * sizeof *b->filters);
    b->count--;
    clamp_marks(b);
    return 1;
}

int uui_filterbar_set_enabled(struct uui_filterbar *b, int i, int enabled) {
    if (i < 0 || i >= b->count) return 0;
    b->filters[i].enabled = enabled != 0;
    return 1;
}

void uui_filterbar_clear(struct uui_filterbar *b) {
    if (b->ed_open && b->ed_index >= 0) uui_filterbar_cancel_edit(b);
    for (int i = 0; i < b->count; i++) free(b->filters[i].value);
    b->count = 0;
    clamp_marks(b);
}

int uui_filterbar_take(struct uui_filterbar *b) {
    int c = b->changed;
    b->changed = 0;
    return c;
}

// --- the match --------------------------------------------------------------

static int ends_with(const char *s, const char *p) {
    size_t ls = strlen(s), lp = strlen(p);
    return lp <= ls && !strcasecmp(s + ls - lp, p);
}

// The positive relation `rel` reduces to: does `s` hold `p` that way?
static int holds(int rel, const char *s, const char *p) {
    switch (rel) {
    case UUI_FILTER_IS: case UUI_FILTER_IS_NOT:       return !strcasecmp(s, p);
    case UUI_FILTER_CONTAINS: case UUI_FILTER_EXCLUDES: return strcasestr(s, p) != NULL;
    case UUI_FILTER_BEGINS:                            return !strncasecmp(s, p, strlen(p));
    case UUI_FILTER_ENDS:                              return ends_with(s, p);
    }
    return 0;
}

static int negative(int rel) { return rel == UUI_FILTER_IS_NOT || rel == UUI_FILTER_EXCLUDES; }

static const char *row_value(uui_filter_value_fn value_of, void *ctx, int field) {
    const char *v = value_of ? value_of(field, ctx) : NULL;
    return v ? v : "";
}

// Each field's positives are one OR group, asked once at its first member:
// a few filters at most, so the quadratic walk beats allocating per row.
int uui_filterbar_match(const struct uui_filterbar *b, uui_filter_value_fn value_of, void *ctx) {
    for (int i = 0; i < b->count; i++) {
        const struct uui_filter *f = &b->filters[i];
        if (!f->enabled) continue;
        const char *v = row_value(value_of, ctx, f->field);
        if (negative(f->rel)) {
            if (holds(f->rel, v, f->value)) return 0;
            continue;
        }
        int first = 1;
        for (int j = 0; j < i && first; j++) {
            const struct uui_filter *g = &b->filters[j];
            if (g->enabled && !negative(g->rel) && g->field == f->field) first = 0;
        }
        if (!first) continue;
        int any = 0;
        for (int j = i; j < b->count && !any; j++) {
            const struct uui_filter *g = &b->filters[j];
            if (g->enabled && !negative(g->rel) && g->field == f->field) any = holds(g->rel, v, g->value);
        }
        if (!any) return 0;
    }
    return 1;
}

// --- measuring --------------------------------------------------------------

static int pill_h(void) { return ugfx_char_h() + 2 * ugfx_px(4); }
static int gap(void) { return ugfx_px(6); }
static int pad_l(void) { return ugfx_char_advance('n') + ugfx_px(2); }
static int remove_w(void) { return ugfx_char_h(); }
static int pad_r(void) { return ugfx_px(3); }

static int bold_width(const char *s) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int w = ugfx_text_width(s);
    ugfx_set_font(was);
    return w;
}

static const char *field_name(const struct uui_filterbar *b, int field) {
    return field >= 0 && field < b->nfields && b->fields[field].name ? b->fields[field].name : "";
}

// "Process is " -- the regular part in front of the bold value.
static int prefix_width(const struct uui_filterbar *b, const struct uui_filter *f) {
    return ugfx_text_width(field_name(b, f->field)) + ugfx_text_width(" ") +
           ugfx_text_width(uui_filterbar_rel_name(f->rel)) + ugfx_text_width(" ");
}

// Element i's width: a pill, or (i == count) "+ Add". `max` > 0 caps it,
// a long value then elided -- a lone pill wider than the bar gets the bar.
static int elem_w(const struct uui_filterbar *b, int i, int max) {
    int w;
    if (i == b->count) w = 2 * pad_l() + ugfx_text_width("+ Add");
    else w = pad_l() + prefix_width(b, &b->filters[i]) + bold_width(b->filters[i].value) +
             ugfx_px(4) + remove_w() + pad_r();
    return max > 0 && w > max ? max : w;
}

// Where elements go, one at a time: left to right, a new row when the next
// would cross `width` (uui_chips' walk, with "+ Add" as the last element).
struct walk { int i, x, y, w; };

static void walk_start(struct walk *k) { *k = (struct walk){ -1, 0, 0, 0 }; }

static int walk_next(const struct uui_filterbar *b, int width, struct walk *k) {
    if (++k->i > b->count) return 0;
    int x = k->i ? k->x + k->w + gap() : 0;
    k->w = elem_w(b, k->i, width);
    if (k->i && x + k->w > width) { x = 0; k->y += pill_h() + gap(); }
    k->x = x;
    return 1;
}

// THE ROWS THE BAR WAS GIVEN, and no more: one laid out at a height for a
// wider bar must not draw over, or take the clicks of, what is below it.
// The layout's next pass asks the wrapped height (natural_size).
static int walk_shown(const struct uui_filterbar *b, struct walk *k) {
    while (walk_next(b, b->w, k))
        if (b->h <= 0 || k->y + pill_h() <= b->h) return 1;
    return 0;
}

void uui_filterbar_natural_size(const struct uui_filterbar *b, int *out_w, int *out_h) {
    int w = 0;
    for (int i = 0; i <= b->count; i++) w += (i ? gap() : 0) + elem_w(b, i, 0);
    *out_w = w;
    *out_h = uui_filterbar_height_for(b, b->w > 0 ? b->w : w);
}

int uui_filterbar_height_for(const struct uui_filterbar *b, int width) {
    struct walk k;
    walk_start(&k);
    int h = pill_h();
    while (walk_next(b, width, &k)) h = k.y + pill_h();
    return h;
}

static void ed_anchor(struct uui_filterbar *b);

void uui_filterbar_set_geometry(struct uui_filterbar *b, int x, int y, int width, int height) {
    b->x = x;
    b->y = y;
    b->w = width;
    b->h = height;
    if (b->ed_open) ed_anchor(b);   // the editor follows its pill
}

void uui_filterbar_set_bounds(struct uui_filterbar *b, int w, int h) {
    b->bound_w = w;
    b->bound_h = h;
    if (b->ed_open) ed_anchor(b);
}

int uui_filterbar_rect(const struct uui_filterbar *b, int i, int *x, int *y, int *w, int *h) {
    struct walk k;
    walk_start(&k);
    while (walk_shown(b, &k)) {
        if (k.i != i) continue;
        *x = b->x + k.x; *y = b->y + k.y; *w = k.w; *h = pill_h();
        return 1;
    }
    return 0;
}

static void remove_rect(int px, int py, int pw, int *x, int *y, int *w, int *h) {
    *w = remove_w();
    *h = pill_h() - 2 * ugfx_px(3);
    *x = px + pw - pad_r() - *w;
    *y = py + ugfx_px(3);
}

int uui_filterbar_at(const struct uui_filterbar *b, int cx, int cy, int *part) {
    struct walk k;
    walk_start(&k);
    while (walk_shown(b, &k)) {
        int x = b->x + k.x, y = b->y + k.y;
        if (!uui_hit(x, y, k.w, pill_h(), cx, cy)) continue;
        int p = UUI_FB_BODY;
        if (k.i < b->count) {
            int rx, ry, rw, rh;
            remove_rect(x, y, k.w, &rx, &ry, &rw, &rh);
            // The whole right end is the x's: a press a pixel off it must not edit.
            if (cx >= rx) p = UUI_FB_REMOVE;
        }
        if (part) *part = p;
        return k.i;
    }
    if (part) *part = -1;
    return -1;
}

// --- drawing the bar --------------------------------------------------------

static uint32_t ground(const struct uui_filterbar *b) { return UUI_COLOR(b->bg, UTHEME_CHROME); }

static void draw_cross(struct ugfx_surface *s, int cx, int cy, uint32_t c) {
    int r = ugfx_char_h() / 5;
    ugfx_draw_line(s, cx - r, cy - r, cx + r, cy + r, c, GEOM_AA);
    ugfx_draw_line(s, cx + r, cy - r, cx - r, cy + r, c, GEOM_AA);
}

static void draw_pill(struct ugfx_surface *s, const struct uui_filterbar *b, int i,
                      int x, int y, int w) {
    const struct uui_filter *f = &b->filters[i];
    int h = pill_h(), r = ugfx_px(6);
    uint32_t text = UTHEME_TEXT, muted = utheme_current()->text_muted;
    uint32_t face = UTHEME_WHITE, edge = UTHEME_OUTLINE;
    if (!f->enabled) {
        // KEPT, NOT APPLIED: the words grey, the edge a step lighter.
        text = muted = uui_state_bg(text, UUI_STATE_DISABLED);
        edge = UTHEME_SEPARATOR;
    }
    if (b->armed == i && b->armed_part == UUI_FB_BODY) face = uui_state_bg(face, UUI_STATE_PRESSED);
    else if (b->hovered == i && b->hover_part == UUI_FB_BODY) face = uui_state_bg(face, UUI_STATE_HOVER);
    uui_fill_round_rect(s, x, y, w, h, r, edge);
    uui_fill_round_rect(s, x + 1, y + 1, w - 2, h - 2, r > 1 ? r - 1 : r, face);

    int rx, ry, rw, rh;
    remove_rect(x, y, w, &rx, &ry, &rw, &rh);
    int tx = x + pad_l(), ty = y + (h - ugfx_char_h()) / 2;
    int room = rx - ugfx_px(4) - tx;   // the text's, up to the x
    const char *parts[4] = { field_name(b, f->field), " ", uui_filterbar_rel_name(f->rel), " " };
    for (int p = 0; p < 4 && room > 0; p++) {
        int pw = ugfx_text_width(parts[p]);
        ugfx_draw_string_clipped(s, tx, ty, room, parts[p], text, face);
        tx += pw;
        room -= pw;
    }
    if (room > 0) {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
        ugfx_draw_string_elided(s, tx, ty, room, f->value, text, face);
        ugfx_set_font(was);
    }

    int hot = (b->hovered == i || b->armed == i) &&
              (b->armed == i ? b->armed_part : b->hover_part) == UUI_FB_REMOVE;
    uint32_t xbg = face;
    if (hot) {
        xbg = uui_state_bg(face, b->armed == i ? UUI_STATE_PRESSED : UUI_STATE_HOVER);
        uui_fill_round_rect(s, rx, ry, rw, rh, ugfx_px(4), xbg);
    }
    draw_cross(s, rx + rw / 2, ry + rh / 2, hot ? text : muted);
}

static void draw_add(struct ugfx_surface *s, const struct uui_filterbar *b, int x, int y, int w) {
    uint32_t bg = ground(b);
    int i = b->count, h = pill_h();
    if (b->armed == i) bg = uui_state_bg(bg, UUI_STATE_PRESSED);
    else if (b->hovered == i) bg = uui_state_bg(bg, UUI_STATE_HOVER);
    if (bg != ground(b)) uui_fill_round_rect(s, x, y, w, h, ugfx_px(6), bg);
    ugfx_draw_string_clipped(s, x + pad_l(), y + (h - ugfx_char_h()) / 2, w - pad_l(), "+ Add",
                             utheme_action(UTHEME_ACT_NAV), bg);
}

void uui_filterbar_draw(struct ugfx_surface *s, const struct uui_filterbar *b) {
    struct walk k;
    walk_start(&k);
    while (walk_shown(b, &k)) {
        int x = b->x + k.x, y = b->y + k.y;
        if (k.i < b->count) draw_pill(s, b, k.i, x, y, k.w);
        else draw_add(s, b, x, y, k.w);
        if (b->focused && !b->ed_open && k.i == b->kfocus)
            uui_focus_ring(s, x - 2, y - 2, k.w + 4, pill_h() + 4);
    }
}

// --- the editor -------------------------------------------------------------

static int ed_kind(const struct uui_filterbar *b) {
    int f = uui_dropdown_selected(&b->dd_field);
    return f >= 0 && f < b->nfields ? b->fields[f].kind : UUI_FILTER_TEXT;
}

static int ed_enum(const struct uui_filterbar *b) { return ed_kind(b) == UUI_FILTER_ENUM; }

// What the editor would commit; NULL when it cannot (an empty text, an
// ENUM with no choices).
static const char *ed_value(const struct uui_filterbar *b) {
    if (ed_enum(b)) {
        int i = uui_dropdown_selected(&b->dd_enum);
        return i >= 0 && i < b->dd_enum.list.count ? b->dd_enum.list.items[i] : NULL;
    }
    const char *t = uui_textbox_text(&b->value);
    return t[0] ? t : NULL;
}

// The field changed: its relations and its value control follow.
static void ed_field_changed(struct uui_filterbar *b) {
    int f = uui_dropdown_selected(&b->dd_field);
    int n = rels_of(ed_kind(b));
    int rel = uui_dropdown_selected(&b->dd_rel);
    uui_dropdown_set_items(&b->dd_rel, REL_NAMES, n);
    uui_dropdown_set_selected(&b->dd_rel, rel >= 0 && rel < n ? rel : 0);
    if (f >= 0 && f < b->nfields && b->fields[f].kind == UUI_FILTER_ENUM) {
        uui_dropdown_set_items(&b->dd_enum, b->fields[f].choices, b->fields[f].nchoices);
        uui_dropdown_set_selected(&b->dd_enum, b->fields[f].nchoices > 0 ? 0 : -1);
    }
}

// Focus marks follow ed_focus; Add greys while there is nothing to add.
static void ed_sync(struct uui_filterbar *b) {
    b->dd_field.focused = b->ed_focus == UUI_FB_ED_FIELD;
    b->dd_rel.focused = b->ed_focus == UUI_FB_ED_REL;
    b->dd_enum.focused = b->ed_focus == UUI_FB_ED_VALUE && ed_enum(b);
    uui_textbox_set_active(&b->value, b->ed_open && b->ed_focus == UUI_FB_ED_VALUE && !ed_enum(b));
    b->ok.focused = b->ed_focus == UUI_FB_ED_OK;
    b->cancel.focused = b->ed_focus == UUI_FB_ED_CANCEL;
    b->ok.disabled = ed_value(b) == NULL;
}

static int dd_width(struct uui_dropdown *d, const char *const *items, int n) {
    const char *const *was = d->list.items;
    int count = d->list.count, sel = uui_dropdown_selected(d), w, h;
    uui_dropdown_set_items(d, items, n);
    uui_dropdown_natural_size(d, &w, &h);
    uui_dropdown_set_items(d, was, count);
    uui_dropdown_set_selected(d, sel);
    return w;
}

// The editor's rect under the anchor, kept inside the bounds, and its
// controls placed in it: field, relation and value in a row, Cancel and
// Add right-aligned under them.
static void ed_place(struct uui_filterbar *b, int ax, int ay, int ah) {
    int p = ugfx_char_h() / 2, ch = utheme_control_h(), dw, dh;
    uui_dropdown_natural_size(&b->dd_field, &dw, &dh);
    int fw = dw;
    int rw = dd_width(&b->dd_rel, REL_NAMES, UUI_FILTER_RELS);
    int vw = ugfx_char_advance('n') * 24;
    for (int i = 0; i < b->nfields; i++) {
        if (b->fields[i].kind != UUI_FILTER_ENUM) continue;
        int w = dd_width(&b->dd_enum, b->fields[i].choices, b->fields[i].nchoices);
        if (w > vw) vw = w;
    }
    int okw, cw, bh;
    uui_button_natural_size(&b->ok, &okw, &bh);
    uui_button_natural_size(&b->cancel, &cw, &bh);
    b->ew = p + fw + p / 2 + rw + p / 2 + vw + p;
    b->eh = p + ch + p + ch + p;

    int edge = ugfx_px(4);
    int right = b->bound_w > 0 ? b->bound_w - edge : b->x + b->w;
    int left = b->bound_w > 0 ? edge : b->x;
    b->ex = ax + b->ew > right ? right - b->ew : ax;
    if (b->ex < left) b->ex = left;
    b->ey = ay + ah + edge;
    if (b->bound_h > 0 && b->ey + b->eh > b->bound_h - edge && ay - edge - b->eh >= edge)
        b->ey = ay - edge - b->eh;   // no room below: above the anchor

    int x = b->ex + p, y = b->ey + p;
    uui_dropdown_set_geometry(&b->dd_field, x, y, fw, ch);
    x += fw + p / 2;
    uui_dropdown_set_geometry(&b->dd_rel, x, y, rw, ch);
    x += rw + p / 2;
    uui_dropdown_set_geometry(&b->dd_enum, x, y, vw, ch);
    uui_textbox_set_geometry(&b->value, x, y, vw, ch);
    int by = y + ch + p, bx = b->ex + b->ew - p - okw;
    uui_button_set_geometry(&b->ok, bx, by, okw, ch);
    uui_button_set_geometry(&b->cancel, bx - p / 2 - cw, by, cw, ch);
}

// Under the pill being changed, or "+ Add"; the bar's corner when that is
// not drawn.
static void ed_anchor(struct uui_filterbar *b) {
    int ax, ay, aw, ah;
    if (!uui_filterbar_rect(b, b->ed_index >= 0 ? b->ed_index : b->count, &ax, &ay, &aw, &ah)) {
        ax = b->x; ay = b->y; ah = pill_h();
    }
    ed_place(b, ax, ay, ah);
}

void uui_filterbar_edit(struct uui_filterbar *b, int i) {
    if (b->nfields <= 0) return;
    if (i < -1 || i >= b->count) i = -1;
    if (b->ed_open) uui_filterbar_cancel_edit(b);
    const struct uui_filter *f = i >= 0 ? &b->filters[i] : NULL;
    uui_dropdown_set_selected(&b->dd_field, f ? f->field : 0);
    uui_dropdown_set_selected(&b->dd_rel, f ? f->rel : UUI_FILTER_IS);
    ed_field_changed(b);
    uui_dropdown_set_selected(&b->dd_rel, f ? f->rel : UUI_FILTER_IS);
    uui_textbox_set_text(&b->value, f && !ed_enum(b) ? f->value : "");
    uui_textbox_select(&b->value, 0, b->value.len);
    if (f && ed_enum(b))
        for (int c = 0; c < b->dd_enum.list.count; c++)
            if (!strcasecmp(b->dd_enum.list.items[c], f->value)) uui_dropdown_set_selected(&b->dd_enum, c);
    b->ok.label = f ? "Apply" : "Add";
    b->ed_index = i;
    b->ed_open = 1;
    b->armed = -1;   // a press held when it opened is no pill's click now
    b->ed_press = -1;
    b->ed_focus = f ? UUI_FB_ED_VALUE : UUI_FB_ED_FIELD;
    ed_anchor(b);
    ed_sync(b);
}

void uui_filterbar_cancel_edit(struct uui_filterbar *b) {
    struct uui_dropdown *dds[3] = { &b->dd_field, &b->dd_rel, &b->dd_enum };
    for (int i = 0; i < 3; i++)
        if (dds[i]->open) uui_dropdown_key(dds[i], 0x1B);   // its own dismiss
    b->ed_open = 0;
    b->ed_index = -1;
    b->ed_press = -1;
    b->ok.pressed = b->ok.hovered = b->cancel.pressed = b->cancel.hovered = 0;
    uui_textbox_set_active(&b->value, 0);
}

int uui_filterbar_editing(const struct uui_filterbar *b) { return b->ed_open; }

static int ed_commit(struct uui_filterbar *b) {
    const char *v = ed_value(b);
    if (!v) return 0;
    int field = uui_dropdown_selected(&b->dd_field), rel = uui_dropdown_selected(&b->dd_rel);
    int ok = b->ed_index >= 0 ? uui_filterbar_set(b, b->ed_index, field, rel, v)
                              : uui_filterbar_add(b, field, rel, v, 1) >= 0;
    if (!ok) return 0;
    if (b->ed_index < 0) b->kfocus = b->count;
    b->changed = 1;
    uui_filterbar_cancel_edit(b);
    return 1;
}

static void ed_draw(struct ugfx_surface *s, const struct uui_filterbar *b) {
    int r = uui_popup_radius();
    uui_fill_round_rect(s, b->ex, b->ey, b->ew, b->eh, r, uui_popup_border());
    uui_fill_round_rect(s, b->ex + 1, b->ey + 1, b->ew - 2, b->eh - 2, r > 1 ? r - 1 : r,
                        uui_popup_bg());
    uui_dropdown_draw(s, &b->dd_field);
    uui_dropdown_draw(s, &b->dd_rel);
    if (ed_enum(b)) uui_dropdown_draw(s, &b->dd_enum);
    else uui_textbox_draw(s, &b->value);
    uui_button_draw_one(s, &b->cancel);
    uui_button_draw_one(s, &b->ok);
    const struct uui_button *fb = b->ok.focused ? &b->ok : b->cancel.focused ? &b->cancel : NULL;
    if (fb) uui_focus_ring(s, fb->x - 2, fb->y - 2, fb->w + 4, fb->h + 4);
    // An open list last, over everything else in the card.
    uui_dropdown_draw_popup(s, &b->dd_field);
    uui_dropdown_draw_popup(s, &b->dd_rel);
    if (ed_enum(b)) uui_dropdown_draw_popup(s, &b->dd_enum);
}

// The editor's part under (cx, cy), or -1 -- the CLOSED controls; an open
// list is asked first, by its own press.
static int ed_part_at(const struct uui_filterbar *b, int cx, int cy) {
    if (uui_dropdown_hit(&b->dd_field, cx, cy)) return UUI_FB_ED_FIELD;
    if (uui_dropdown_hit(&b->dd_rel, cx, cy)) return UUI_FB_ED_REL;
    if (ed_enum(b) ? uui_dropdown_hit(&b->dd_enum, cx, cy) : uui_textbox_hit(&b->value, cx, cy))
        return UUI_FB_ED_VALUE;
    if (uui_hit(b->ok.x, b->ok.y, b->ok.w, b->ok.h, cx, cy)) return UUI_FB_ED_OK;
    if (uui_hit(b->cancel.x, b->cancel.y, b->cancel.w, b->cancel.h, cx, cy)) return UUI_FB_ED_CANCEL;
    return -1;
}

static struct uui_dropdown *ed_open_dd(struct uui_filterbar *b) {
    if (b->dd_field.open) return &b->dd_field;
    if (b->dd_rel.open) return &b->dd_rel;
    if (b->dd_enum.open) return &b->dd_enum;
    return NULL;
}

static struct uui_dropdown *ed_dd(struct uui_filterbar *b, int part) {
    if (part == UUI_FB_ED_FIELD) return &b->dd_field;
    if (part == UUI_FB_ED_REL) return &b->dd_rel;
    if (part == UUI_FB_ED_VALUE && ed_enum(b)) return &b->dd_enum;
    return NULL;
}

// A field dropdown that moved swaps the relations and the value control.
static void ed_after(struct uui_filterbar *b, int field_was) {
    if (uui_dropdown_selected(&b->dd_field) != field_was) ed_field_changed(b);
    ed_sync(b);
}

// The part an open list belongs to.
static int part_of(const struct uui_filterbar *b, const struct uui_dropdown *d) {
    return d == &b->dd_field ? UUI_FB_ED_FIELD : d == &b->dd_rel ? UUI_FB_ED_REL : UUI_FB_ED_VALUE;
}

static int ed_press(struct uui_filterbar *b, int cx, int cy, unsigned mods) {
    int field_was = uui_dropdown_selected(&b->dd_field);
    struct uui_dropdown *open = ed_open_dd(b);
    if (open) {
        // An open list owns the next press: a row, its bar, or a dismiss.
        // Its motion and release go back to it (ed_press names it).
        b->ed_press = part_of(b, open);
        uui_dropdown_ops.press(open, cx, cy, mods);
        ed_after(b, field_was);
        return 1;
    }
    if (!uui_hit(b->ex, b->ey, b->ew, b->eh, cx, cy)) {
        // Light dismiss: the press goes on to whatever is under it.
        uui_filterbar_cancel_edit(b);
        return 0;
    }
    int part = ed_part_at(b, cx, cy);
    b->ed_press = part;
    if (part < 0) return 1;
    if (part != UUI_FB_ED_OK || !b->ok.disabled) b->ed_focus = part;
    struct uui_dropdown *d = ed_dd(b, part);
    if (d) uui_dropdown_ops.press(d, cx, cy, mods);
    else if (part == UUI_FB_ED_VALUE) {
        uui_textbox_set_active(&b->value, 1);
        uui_textbox_ops.press(&b->value, cx, cy, mods);
    } else if (part == UUI_FB_ED_OK) b->ok.pressed = !b->ok.disabled;
    else if (part == UUI_FB_ED_CANCEL) b->cancel.pressed = 1;
    ed_after(b, field_was);
    return 1;
}

static int ed_motion(struct uui_filterbar *b, int cx, int cy, unsigned buttons) {
    int part = b->ed_press;
    // Held: the control the press went to. Not held: an open list's hover.
    struct uui_dropdown *d = buttons ? ed_dd(b, part) : ed_open_dd(b);
    if (d) return uui_dropdown_ops.motion(d, cx, cy, buttons);
    if (buttons && part == UUI_FB_ED_VALUE) return uui_textbox_ops.motion(&b->value, cx, cy, buttons);
    int at = ed_part_at(b, cx, cy);
    int okh = !buttons && at == UUI_FB_ED_OK, ch = !buttons && at == UUI_FB_ED_CANCEL;
    int okp = part == UUI_FB_ED_OK && at == UUI_FB_ED_OK && !b->ok.disabled;
    int cp = part == UUI_FB_ED_CANCEL && at == UUI_FB_ED_CANCEL;
    int changed = okh != b->ok.hovered || ch != b->cancel.hovered ||
                  okp != b->ok.pressed || cp != b->cancel.pressed;
    b->ok.hovered = okh;
    b->cancel.hovered = ch;
    b->ok.pressed = okp;
    b->cancel.pressed = cp;
    return changed;
}

static int ed_release(struct uui_filterbar *b, int cx, int cy) {
    int part = b->ed_press, field_was = uui_dropdown_selected(&b->dd_field);
    b->ed_press = -1;
    b->ok.pressed = b->cancel.pressed = 0;
    struct uui_dropdown *d = ed_dd(b, part);
    if (d) {
        uui_dropdown_ops.release(d, cx, cy);
        ed_after(b, field_was);
        return 1;
    }
    int at = ed_part_at(b, cx, cy);
    if (part == UUI_FB_ED_OK && at == part) ed_commit(b);
    else if (part == UUI_FB_ED_CANCEL && at == part) uui_filterbar_cancel_edit(b);
    else ed_sync(b);
    return 1;
}

static int ed_key(struct uui_filterbar *b, int key, unsigned mods) {
    int field_was = uui_dropdown_selected(&b->dd_field);
    struct uui_dropdown *open = ed_open_dd(b);
    if (open) {
        uui_dropdown_key(open, key);
        ed_after(b, field_was);
        return 1;
    }
    if (key == 0x1B) { uui_filterbar_cancel_edit(b); return 1; }
    if (key == '\t') {
        int step = (mods & KEY_MOD_SHIFT) ? UUI_FB_ED_PARTS - 1 : 1;
        do b->ed_focus = (b->ed_focus + step) % UUI_FB_ED_PARTS;
        while (b->ed_focus == UUI_FB_ED_OK && b->ok.disabled);
        ed_sync(b);
        return 1;
    }
    if (key == '\n' || key == '\r') {
        if (b->ed_focus == UUI_FB_ED_CANCEL) uui_filterbar_cancel_edit(b);
        else ed_commit(b);   // Enter adds, from anywhere in it
        return 1;
    }
    struct uui_dropdown *d = ed_dd(b, b->ed_focus);
    if (d) uui_dropdown_key(d, key);
    else if (b->ed_focus == UUI_FB_ED_VALUE) uui_textbox_key_mods(&b->value, key, mods);
    else if (key == ' ' && b->ed_focus == UUI_FB_ED_OK) ed_commit(b);
    else if (key == ' ' && b->ed_focus == UUI_FB_ED_CANCEL) uui_filterbar_cancel_edit(b);
    if (b->ed_open) ed_after(b, field_was);
    // Every key while it is open: one let through would act behind it.
    return 1;
}

// --- the right-click menu ---------------------------------------------------

enum { M_TOGGLE = 1, M_REMOVE };
static const struct uui_menu_item MENU_ON[] = {
    UUI_MENU("Disable", M_TOGGLE, 0), UUI_MENU(0, 0, 0), UUI_MENU("Remove", M_REMOVE, 0),
};
static const struct uui_menu_item MENU_OFF[] = {
    UUI_MENU("Enable", M_TOGGLE, 0), UUI_MENU(0, 0, 0), UUI_MENU("Remove", M_REMOVE, 0),
};

static unsigned menu_flags(void *w, int code) { (void)w; (void)code; return 0; }

static int menu_run(void *w, int code) {
    struct uui_filterbar *b = w;
    int i = b->menu_pill;
    if (i < 0 || i >= b->count) return 0;
    int done = code == M_TOGGLE ? uui_filterbar_set_enabled(b, i, !b->filters[i].enabled)
             : code == M_REMOVE ? uui_filterbar_remove(b, i) : 0;
    if (done) b->changed = 1;
    return done;
}

static int op_context_menu(void *w, int cx, int cy, struct uui_ctxmenu_src *out) {
    struct uui_filterbar *b = w;
    if (b->ed_open) return 0;
    int i = uui_filterbar_at(b, cx, cy, NULL);
    if (i < 0 || i >= b->count) return 0;
    b->menu_pill = i;
    out->w = b;
    out->items = b->filters[i].enabled ? MENU_ON : MENU_OFF;
    out->count = 3;
    out->flags = menu_flags;
    out->run = menu_run;
    return 1;
}

// --- ops --------------------------------------------------------------------

static void op_natural(const void *w, int *ow, int *oh) { uui_filterbar_natural_size(w, ow, oh); }
static void op_geometry(void *w, int x, int y, int width, int height) {
    uui_filterbar_set_geometry(w, x, y, width, height);
}
static void op_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_filterbar *b = w;
    *x = b->x; *y = b->y; *ow = b->w; *oh = b->h;
}
static void op_draw(struct ugfx_surface *s, const void *w) { uui_filterbar_draw(s, w); }
static void op_draw_overlay(struct ugfx_surface *s, const void *w) {
    const struct uui_filterbar *b = w;
    if (b->ed_open) ed_draw(s, b);
}
static int op_hit(const void *w, int cx, int cy) { return uui_filterbar_at(w, cx, cy, NULL) >= 0; }
static int op_overlay(const void *w) { return ((const struct uui_filterbar *)w)->ed_open; }

static int op_press(void *w, int cx, int cy, unsigned mods) {
    struct uui_filterbar *b = w;
    if (b->ed_open) return ed_press(b, cx, cy, mods);
    b->armed = uui_filterbar_at(b, cx, cy, &b->armed_part);
    if (b->armed >= 0) b->kfocus = b->armed;
    return b->armed >= 0;
}

static int op_motion(void *w, int cx, int cy, unsigned buttons) {
    struct uui_filterbar *b = w;
    if (b->ed_open) return ed_motion(b, cx, cy, buttons);
    int part, at = uui_filterbar_at(b, cx, cy, &part);
    if (at == b->hovered && part == b->hover_part) return 0;
    b->hovered = at;
    b->hover_part = part;
    return 1;
}

// On the release, over the element and part that were pressed -- the x
// removes, a pill or "+ Add" opens the editor; dragged off, nothing.
static int op_release(void *w, int cx, int cy) {
    struct uui_filterbar *b = w;
    if (b->ed_open && b->armed < 0) return ed_release(b, cx, cy);
    int part, at = uui_filterbar_at(b, cx, cy, &part);
    int i = b->armed, p = b->armed_part;
    b->armed = -1;
    if (i < 0 || at != i || part != p) return 1;
    if (i < b->count && p == UUI_FB_REMOVE) {
        uui_filterbar_remove(b, i);
        b->changed = 1;
    } else {
        uui_filterbar_edit(b, i < b->count ? i : -1);
    }
    return 1;
}

static int op_wheel(void *w, int notches) {
    struct uui_filterbar *b = w;
    struct uui_dropdown *d = b->ed_open ? ed_open_dd(b) : NULL;
    return d ? uui_dropdown_ops.wheel(d, notches) : 0;
}

static int op_key(void *w, int key, unsigned mods) {
    struct uui_filterbar *b = w;
    if (b->ed_open) return ed_key(b, key, mods);
    int to = b->kfocus;
    switch (key) {
    case KEY_ARROW_LEFT:  to = to > 0 ? to - 1 : 0; break;
    case KEY_ARROW_RIGHT: to = to < b->count ? to + 1 : b->count; break;
    case KEY_HOME:        to = 0; break;
    case KEY_END:         to = b->count; break;
    case '\n': case '\r': case ' ':
        uui_filterbar_edit(b, to < b->count ? to : -1);
        return 1;
    case KEY_DELETE:
        if (to >= b->count || !uui_filterbar_remove(b, to)) return 0;
        b->changed = 1;
        return 1;
    default:
        return 0;
    }
    b->kfocus = to;
    return 1;
}

static void op_set_focused(void *w, int f) { ((struct uui_filterbar *)w)->focused = f; }
static int op_accepts_focus(const void *w) { return ((const struct uui_filterbar *)w)->nfields > 0; }

static int op_cursor(const void *w, int cx, int cy) {
    const struct uui_filterbar *b = w;
    if (b->ed_open && !ed_enum(b) && !b->dd_field.open && !b->dd_rel.open &&
        uui_textbox_hit(&b->value, cx, cy))
        return WIN_CURSOR_TEXT;
    return WIN_CURSOR_DEFAULT;
}

static int op_edit_target(void *w, int cx, int cy, struct uui_edit_target *out) {
    struct uui_filterbar *b = w;
    if (!b->ed_open || ed_enum(b)) return 0;
    return uui_textbox_edit_target(&b->value, cx, cy, out);
}

static void op_describe(const void *w, const struct uui_describe *d) {
    const struct uui_filterbar *b = w;
    struct walk k;
    walk_start(&k);
    while (walk_shown(b, &k)) {
        int x = b->x + k.x, y = b->y + k.y;
        if (k.i == b->count) {
            uui_describe_rect(d, "add", x, y, k.w, pill_h());
            continue;
        }
        int rx, ry, rw, rh;
        remove_rect(x, y, k.w, &rx, &ry, &rw, &rh);
        uui_describe_rect_i(d, "pill", k.i, x, y, k.w, pill_h());
        uui_describe_rect_i(d, "remove", k.i, rx, ry, rw, rh);
    }
    uui_describe_int(d, "count", b->count);
    uui_describe_int(d, "editing", b->ed_open);
    if (!b->ed_open) return;
    const struct uui_dropdown *v = ed_enum(b) ? &b->dd_enum : NULL;
    uui_describe_rect(d, "ed_field", b->dd_field.x, b->dd_field.y, b->dd_field.w, b->dd_field.h);
    uui_describe_rect(d, "ed_rel", b->dd_rel.x, b->dd_rel.y, b->dd_rel.w, b->dd_rel.h);
    uui_describe_rect(d, "ed_value", v ? v->x : b->value.x, v ? v->y : b->value.y,
                      v ? v->w : b->value.w, v ? v->h : b->value.h);
    uui_describe_rect(d, "ed_ok", b->ok.x, b->ok.y, b->ok.w, b->ok.h);
    uui_describe_rect(d, "ed_cancel", b->cancel.x, b->cancel.y, b->cancel.w, b->cancel.h);
}

const struct uui_widget_ops uui_filterbar_ops = {
    .natural_size   = op_natural,
    .set_geometry   = op_geometry,
    .bounds         = op_bounds,
    .draw           = op_draw,
    .draw_overlay   = op_draw_overlay,
    .hit            = op_hit,
    .key            = op_key,
    .set_focused    = op_set_focused,
    .accepts_focus  = op_accepts_focus,
    .edit_target    = op_edit_target,
    .context_menu   = op_context_menu,
    .press          = op_press,
    .motion         = op_motion,
    .release        = op_release,
    .wheel          = op_wheel,
    .cursor         = op_cursor,
    .overlay_active = op_overlay,
    .describe       = op_describe,
};
