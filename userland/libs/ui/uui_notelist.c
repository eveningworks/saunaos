// uui_notelist -- release notes as rows (uui_notelist.h).
#include "ui/uui_notelist.h"
#include "ui/ugfx.h"
#include "ui/utextflow.h"
#include "ui/utheme.h"
#include "ui/uui_describe.h"
#include "ui/uui_primitives.h"
#include "keyboard.h"     // KEY_INSERT, KEY_MOD_CTRL
#include "win_proto.h"    // WIN_CURSOR_HAND
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const KIND_WORD[] = { "NEW", "IMPROVED", "FIXED" };

void uui_notelist_init(struct uui_notelist *l) {
    memset(l, 0, sizeof *l);
    l->bg = UUI_COLOR_UNSET;
    l->hover_fold = l->press_fold = 0;
}

void uui_notelist_free(struct uui_notelist *l) {
    for (int i = 0; i < l->count; i++) uui_para_free(&l->para[i]);
    free(l->para);
    free(l->items);
    free(l->kind);
    free(l->chip);
    l->para = 0;
    l->items = 0;
    l->kind = 0;
    l->chip = 0;
    l->count = l->nvis = l->cap = 0;
}

static int nhidden(const struct uui_notelist *l) { return l->count - l->nvis; }

int uui_notelist_shown(const struct uui_notelist *l) { return l->nvis + (l->open ? nhidden(l) : 0); }

// One note into slot i.
static int put(struct uui_notelist *l, int i, const struct uui_note *n) {
    int ok = uui_para_init(&l->para[i], n->text);
    l->para[i].bg = l->bg;
    l->kind[i] = n->kind;
    if (n->kind >= UUI_NOTE_NEW && n->kind <= UUI_NOTE_FIXED)
        snprintf(l->chip[i], sizeof l->chip[i], "%s", KIND_WORD[n->kind]);
    else
        snprintf(l->chip[i], sizeof l->chip[i], "%s", n->area ? n->area : "");
    l->items[i] = (struct uui_item){ .ops = &uui_para_ops, .widget = &l->para[i] };
    return ok;
}

int uui_notelist_set(struct uui_notelist *l, const struct uui_note *notes, int n) {
    // THE ARRAYS STAY PUT WHEN THE NOTES FIT: a note's paragraph may hold
    // the router's pointer grab (a drag selecting it), and only a list
    // that grows moves it.
    for (int i = 0; i < l->count; i++) uui_para_free(&l->para[i]);
    l->count = l->nvis = 0;
    if (n > l->cap) {
        int open = l->open, wrap = l->wrap_w;
        uint32_t bg = l->bg;
        uui_notelist_free(l);
        l->open = open;
        l->bg = bg;
        l->wrap_w = wrap;
        // Grown together, so each array holds `cap`.
        l->para = calloc((size_t)n, sizeof *l->para);
        l->items = calloc((size_t)n, sizeof *l->items);
        l->kind = calloc((size_t)n, sizeof *l->kind);
        l->chip = calloc((size_t)n, sizeof *l->chip);
        if (!l->para || !l->items || !l->kind || !l->chip) { uui_notelist_free(l); return 0; }
        l->cap = n;
    }
    if (n <= 0) { l->fold_text[0] = '\0'; l->open = 0; return 1; }
    int ok = 1, k = 0;
    // The visible kinds first, then the hidden ones: children() hands out
    // a prefix, the hidden ones only while the fold is open.
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++)
            if ((notes[i].kind == UUI_NOTE_HIDDEN) == pass) ok &= put(l, k++, &notes[i]);
    l->count = k;
    for (l->nvis = 0; l->nvis < k && l->kind[l->nvis] != UUI_NOTE_HIDDEN; l->nvis++) {}
    int nh = nhidden(l);
    if (nh) {
        // "Under the hood -- 14 changes you won't see: Kernel 6, Toolkit 5"
        int at = snprintf(l->fold_text, sizeof l->fold_text, "Under the hood \xe2\x80\x94 %d change%s you won't see:",
                          nh, nh == 1 ? "" : "s");
        for (int i = l->nvis; i < k && at < (int)sizeof l->fold_text - 32; i++) {
            if (i > l->nvis && !strcmp(l->chip[i], l->chip[i - 1])) continue;
            int c = 0;
            for (int j = i; j < k && !strcmp(l->chip[j], l->chip[i]); j++) c++;
            at += snprintf(l->fold_text + at, sizeof l->fold_text - (size_t)at, "%s %s %d",
                           i > l->nvis ? "," : "", l->chip[i], c);
        }
    } else {
        l->fold_text[0] = '\0';
        l->open = 0;
    }
    return ok;
}

void uui_notelist_set_width(struct uui_notelist *l, int w) { l->wrap_w = w; }

// --- geometry --------------------------------------------------------------

static int pad(void) { return ugfx_char_w(); }

// Every chip is as wide as the widest word on any of them.
static int chip_w(const struct uui_notelist *l) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int w = 0;
    for (int i = 0; i < 3; i++) {
        int t = ugfx_text_width(KIND_WORD[i]);
        if (t > w) w = t;
    }
    for (int i = l->nvis; i < l->count; i++) {
        int t = ugfx_text_width(l->chip[i]);
        if (t > w) w = t;
    }
    ugfx_set_font(was);
    return w + pad() * 2;
}

static int text_x(const struct uui_notelist *l) { return pad() / 2 + chip_w(l) + pad(); }

static int lines_of(const struct uui_para *p, int w) {
    int widest = 0;
    int n = utextflow_measure(p->text, p->len, w > 0 ? w : 1, &widest);
    return n > 0 ? n : 1;
}

// Lays the rows out from `y` at width `w`; the height they take. With
// `place`, each note's para and the folded row go where they are drawn.
static int run_rows(struct uui_notelist *l, int x, int y, int w, int place) {
    int lh = ugfx_char_h(), vp = lh / 2, tx = text_x(l), tw = w - tx - pad() / 2;
    int at = y;
    for (int i = 0; i < l->count; i++) {
        if (i == l->nvis) {   // the folded row, before the hidden notes
            if (place) { l->fold_y = at; l->fold_h = lh + vp * 2; }
            at += lh + vp * 2;
            if (!l->open) break;
        }
        int h = lines_of(&l->para[i], tw) * lh;
        if (place) uui_para_ops.set_geometry(&l->para[i], x + tx, at + vp, tw, h);
        at += h + vp * 2;
    }
    if (!l->count && place) l->fold_h = 0;
    if (l->count && l->count == l->nvis && place) l->fold_h = 0;
    return at - y;
}

static void nl_natural(const void *w, int *ow, int *oh) {
    struct uui_notelist *l = (struct uui_notelist *)w;   // run_rows() reads, it places nothing here
    int width = l->wrap_w > 0 ? l->wrap_w : ugfx_char_advance('n') * 60;
    *ow = width;
    *oh = run_rows(l, 0, 0, width, 0);
}

static void nl_geometry(void *w, int x, int y, int ww, int hh) {
    struct uui_notelist *l = w;
    l->x = x; l->y = y; l->w = ww; l->h = hh;
    run_rows(l, x, y, ww, 1);
}

static void nl_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_notelist *l = w;
    *x = l->x; *y = l->y; *ow = l->w; *oh = l->h;
}

static int nl_hit(const void *w, int cx, int cy) {
    const struct uui_notelist *l = w;
    return cx >= l->x && cx < l->x + l->w && cy >= l->y && cy < l->y + l->h;
}

static int on_fold(const struct uui_notelist *l, int cx, int cy) {
    return l->fold_h > 0 && cx >= l->x && cx < l->x + l->w && cy >= l->fold_y && cy < l->fold_y + l->fold_h;
}

// --- drawing ---------------------------------------------------------------

static uint32_t kind_colour(int kind) {
    switch (kind) {
    case UUI_NOTE_NEW:      return utheme_action(UTHEME_ACT_CREATE);
    case UUI_NOTE_IMPROVED: return UTHEME_ACCENT;
    case UUI_NOTE_FIXED:    return utheme_severity(UTHEME_SEV_WARNING);
    default:                return utheme_current()->text_muted;
    }
}

// A pill with `word` centred in it, tinted by `c` over the page.
static void chip(struct ugfx_surface *s, int x, int y, int w, const char *word, uint32_t c, uint32_t bg) {
    int lh = ugfx_char_h();
    uint32_t face = ugfx_blend(bg, c, 0x38), ink = ugfx_blend(c, UTHEME_TEXT, 0x50);
    uui_fill_round_rect(s, x, y, w, lh + 2, (lh + 2) / 2, face);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int tw = ugfx_text_width(word);
    ugfx_draw_string_clipped(s, x + (w - tw) / 2 > x ? x + (w - tw) / 2 : x, y + 1, w, word, ink, face);
    ugfx_set_font(was);
}

static void nl_draw(struct ugfx_surface *s, const void *w) {
    const struct uui_notelist *l = w;
    uint32_t bg = UUI_COLOR(l->bg, utheme_current()->field_bg);
    ugfx_fill_rect(s, l->x, l->y, l->w, l->h, bg);
    int lh = ugfx_char_h(), vp = lh / 2, cw = chip_w(l), cx = l->x + pad() / 2;
    for (int i = 0; i < uui_notelist_shown(l); i++) {
        const struct uui_para *p = &l->para[i];
        ugfx_fill_rect(s, l->x, p->y - vp, l->w, 1, UTHEME_SEPARATOR);
        chip(s, cx, p->y, cw, l->chip[i], kind_colour(l->kind[i]), bg);
    }
    if (l->fold_h > 0) {
        uint32_t rowbg = l->hover_fold ? ugfx_blend(bg, UTHEME_TEXT, 0x10) : bg;
        ugfx_fill_rect(s, l->x, l->fold_y, l->w, l->fold_h, rowbg);
        ugfx_fill_rect(s, l->x, l->fold_y, l->w, 1, UTHEME_SEPARATOR);
        // The chip holds a chevron and the count, as the mockup's "> 14".
        char n[16];
        snprintf(n, sizeof n, "%d", nhidden(l));
        int y = l->fold_y + vp;
        uint32_t muted = utheme_current()->text_muted;
        uui_fill_round_rect(s, cx, y, cw, lh + 2, (lh + 2) / 2, ugfx_blend(rowbg, muted, 0x22));
        int nw = ugfx_text_width(n), cs = lh / 3, gx = cx + (cw - nw - cs * 2 - pad() / 2) / 2;
        uui_draw_chevron(s, gx + cs, y + 1 + lh / 2, cs, l->open, muted);
        ugfx_draw_string_clipped(s, gx + cs * 2 + pad() / 2, y + 1, nw + 1, n, UTHEME_TEXT,
                                 ugfx_blend(rowbg, muted, 0x22));
        int tx = l->x + text_x(l);
        ugfx_draw_string_elided(s, tx, y + 1, l->x + l->w - tx - pad() / 2, l->fold_text, muted, rowbg);
    }
}

// --- input -----------------------------------------------------------------

static int nl_press(void *w, int cx, int cy, unsigned mods) {
    struct uui_notelist *l = w;
    (void)mods;
    l->press_fold = on_fold(l, cx, cy);
    return l->press_fold;
}

static int nl_motion(void *w, int cx, int cy, unsigned buttons) {
    struct uui_notelist *l = w;
    (void)buttons;
    int h = on_fold(l, cx, cy);
    if (h == l->hover_fold) return 0;
    l->hover_fold = h;
    return 1;
}

static int nl_release(void *w, int cx, int cy) {
    struct uui_notelist *l = w;
    int was = l->press_fold;
    l->press_fold = 0;
    if (!was || !on_fold(l, cx, cy)) return 1;
    l->open = !l->open;
    l->toggled = 1;
    return 1;
}

static int nl_cursor(const void *w, int cx, int cy) {
    return on_fold(w, cx, cy) ? WIN_CURSOR_HAND : WIN_CURSOR_DEFAULT;
}

// A container's own draw is not called by the router: it paints here,
// before its children (ui/uui_route.c).
static void nl_begin(struct ugfx_surface *s, void *w) { nl_draw(s, w); }

static struct uui_item *nl_children(void *w, int *out_count) {
    struct uui_notelist *l = w;
    *out_count = uui_notelist_shown(l);
    return l->items;
}

int uui_notelist_key(struct uui_notelist *l, int key, unsigned mods) {
    int copy = key == 0x03 || (key == KEY_INSERT && (mods & KEY_MOD_CTRL));
    if (!copy) return 0;
    for (int i = 0; i < uui_notelist_shown(l); i++)
        if (uui_edit_has_selection(&l->para[i].ed)) return uui_para_key(&l->para[i], key, mods);
    return 0;
}

static void nl_describe(const void *w, const struct uui_describe *d) {
    const struct uui_notelist *l = w;
    for (int i = 0; i < uui_notelist_shown(l); i++) {
        const struct uui_para *p = &l->para[i];
        uui_describe_rect_i(d, "row", i, l->x, p->y, l->w, p->h);
    }
    if (l->fold_h > 0) uui_describe_rect(d, "fold", l->x, l->fold_y, l->w, l->fold_h);
    uui_describe_int(d, "open", l->open);
    uui_describe_int(d, "shown", uui_notelist_shown(l));
}

const struct uui_widget_ops uui_notelist_ops = {
    .natural_size = nl_natural,
    .set_geometry = nl_geometry,
    .bounds = nl_bounds,
    .draw = nl_draw,
    .hit = nl_hit,
    .press = nl_press,
    .motion = nl_motion,
    .release = nl_release,
    .cursor = nl_cursor,
    .children = nl_children,
    .children_begin = nl_begin,
    .describe = nl_describe,
};
