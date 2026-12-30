// toolbar -- see ui/uui_toolbar.h for the contract (one item_flags
// callback shared with the menu bar, tooltips on the app's tick).
#include "ui/uui_toolbar.h"
#include "ui/uui_widget.h"
#include "ui/uui_primitives.h"
#include "ui/uui_popup.h"
#include "ui/utheme.h"
#include "ui/ustyle.h"
#include "media/icon_cache.h"
#include "ui/uui_anim.h"
#include "rt/sys.h" // sys_ticks()
#include <string.h>

// Font-derived, per docs/gui-guidelines.md.
// A COMPACT strip (a status bar's view switch) draws its icons at the
// text's own height; the ordinary one a little larger.
static int icon_px(const struct uui_toolbar *t) { return ugfx_char_h() + (t->compact ? -2 : 4); }
static int btn_w(const struct uui_toolbar *t)   { return icon_px(t) + (t->compact ? 8 : 10); }
static int btn_h(const struct uui_toolbar *t)   { return t->compact ? icon_px(t) + 2 : utheme_bar_h(); }
static int inset(const struct uui_toolbar *t) { return 4 + t->pad; }   // at the strip's two ends
static int sep_w(void)    { return 7; }
static int chev_w(void)   { return 10; }

static int is_control(const struct uui_toolbar_item *it) { return (it->flags & UUI_TB_CONTROL) != 0; }
static int is_sep_item(const struct uui_toolbar_item *it) {
    return it->icon == 0 && !it->label && !is_control(it);
}

// A hosted control's widget, or NULL for a code past `controls`.
static struct uui_item *control_of(const struct uui_toolbar *t, const struct uui_toolbar_item *it) {
    if (!is_control(it) || !t->controls || it->code < 0 || it->code >= t->control_count) return 0;
    return &t->controls[it->code];
}

// A control the APP hid: no room, no gaps -- as if it were not in the strip.
static int absent(const struct uui_toolbar *t, int i) {
    struct uui_item *c = control_of(t, &t->items[i]);
    if (!c) return 0;
    int code = t->items[i].code;
    return c->hidden && !(code < UUI_TOOLBAR_CONTROLS_MAX && (t->folded >> code & 1u));
}

// The room before a control, from a button (two half-lines) or from
// another control (one) -- and after a run of them, before a button.
static int ctl_gap(void) { return ugfx_char_h() / 2; }
static int gap_before(const struct uui_toolbar *t, int i) {
    if (i <= 0 || i >= t->count || absent(t, i)) return 0;
    int p = i - 1;
    while (p >= 0 && absent(t, p)) p--;
    if (p < 0) return 0;
    int a = is_control(&t->items[p]), b = is_control(&t->items[i]);
    return a && b ? ctl_gap() : a || b ? 2 * ctl_gap() : 0;
}

static int label_w(const struct uui_toolbar *t, const struct uui_toolbar_item *it) {
    int w = ugfx_text_width(it->label);
    int widest = t->widest_menu && (it->flags & UUI_TB_MENU) ? ugfx_text_width(t->widest_menu) : 0;
    return w > widest ? w : widest;
}

// A button's width: icon-only is square-ish; a label and a chevron add
// their own widths, so the strip reflows with the font.
static int item_w(const struct uui_toolbar *t, const struct uui_toolbar_item *it) {
    if (is_control(it)) {
        struct uui_item *c = control_of(t, it);
        int w = 0, h = 0;
        if (c && absent(t, (int)(it - t->items))) return 0;
        if (c && c->main_size > 0) return c->main_size;
        if (c && c->main_cells > 0) return c->main_cells * ugfx_char_advance('n');
        if (c && c->ops && c->ops->natural_size) c->ops->natural_size(c->widget, &w, &h);
        return w;
    }
    if (is_sep_item(it)) return sep_w();
    if (it->flags & UUI_TB_TEXT) return 12 + (it->label ? ugfx_text_width(it->label) : 0);
    if (!it->label && !(it->flags & UUI_TB_MENU)) return btn_w(t);
    int w = 12;
    if (it->icon) w += icon_px(t);
    if (it->label) w += (it->icon ? 6 : 0) + label_w(t, it);
    if (it->flags & UUI_TB_MENU) w += chev_w();
    return w < btn_w(t) ? btn_w(t) : w;
}

void uui_toolbar_init(struct uui_toolbar *t,
                       const struct uui_toolbar_item *items, int count) {
    memset(t, 0, sizeof *t);
    t->items = items;
    t->count = count;
    t->hot = t->tip_item = -1;
    t->armed = -1;
    t->committed = -1;
    uui_tip_init(&t->tip);
    // The theme's, resolved at draw (ui/utheme.h's UUI_COLOR).
    t->bg = t->fg = t->border = t->tip_bg = t->tip_fg = UUI_COLOR_UNSET;
    t->more = (struct uui_toolbar_item){ "tb-more", "See more", -1, 0, UUI_TB_MENU, 0, 0 };
    uui_menubar_init(&t->menu, 0, 0);
}

// A field the app left unset is the theme's, looked up per paint.
static uint32_t c_bg(const struct uui_toolbar *t)     { return UUI_COLOR(t->bg, UTHEME_PANEL_BG); }
static uint32_t c_fg(const struct uui_toolbar *t)     { return UUI_COLOR(t->fg, UTHEME_TEXT); }
static uint32_t c_border(const struct uui_toolbar *t) { return UUI_COLOR(t->border, UTHEME_SEPARATOR); }
static uint32_t c_tip_bg(const struct uui_toolbar *t) { return UUI_COLOR(t->tip_bg, utheme_current()->tooltip_bg); }
static uint32_t c_tip_fg(const struct uui_toolbar *t) { return UUI_COLOR(t->tip_fg, utheme_current()->tooltip_text); }

// Item `i`, where `count` names the overflow button.
static const struct uui_toolbar_item *item_at(const struct uui_toolbar *t, int i) {
    return i == t->count ? &t->more : &t->items[i];
}

// Items from..to-1 side by side, with the room between their controls --
// each control at its narrowest when `least` (what the left group can
// give way to before the right-hand group must move).
static int ctl_min_w(void) { return ugfx_char_h() * 3; }
static int span_of(const struct uui_toolbar *t, int from, int to, int least) {
    int w = 0;
    for (int j = from; j < to; j++) {
        int wj = item_w(t, &t->items[j]);
        if (least && is_control(&t->items[j]) && wj > ctl_min_w()) wj = ctl_min_w();
        w += wj + (j > from ? gap_before(t, j) : 0);
    }
    return w;
}
// A hosted control with UUI_FILL_W gives way BEFORE anything folds: a text
// field, five lines' width at the least.
static int gives_way(const struct uui_toolbar *t, const struct uui_toolbar_item *it) {
    const struct uui_item *c = is_control(it) ? control_of(t, it) : 0;
    return c && (c->flags & UUI_FILL_W);
}
static int least_w(const struct uui_toolbar *t, int i) {
    int w = item_w(t, &t->items[i]), least = ugfx_char_h() * 5;
    return w > least && gives_way(t, &t->items[i]) ? least : w;
}
static int span_w(const struct uui_toolbar *t, int from, int to) { return span_of(t, from, to, 0); }

// One pass: the longest prefix that fits beside the More button, once
// everything together does not fit without it.
int uui_toolbar_shown(const struct uui_toolbar *t) {
    if (!t->overflow || t->vertical) return t->count;
    int room = t->w - 2 * inset(t) - item_w(t, &t->more), used = 0, n = 0, fit = -1;
    for (; n < t->count; n++) {
        used += least_w(t, n) + gap_before(t, n);
        if (fit < 0 && used > room) fit = n;
    }
    if (used <= t->w - 2 * inset(t) || fit < 0) return t->count;
    n = fit;
    while (n > 0 && is_sep_item(&t->items[n - 1])) n--;   // no dangling separator
    return n;
}

void uui_toolbar_set_bounds(struct uui_toolbar *t, int x, int y, int w, int h) {
    uui_menubar_set_bounds(&t->menu, x, y, w, h);
}

static int is_sep(const struct uui_toolbar_item *it) { return is_sep_item(it); }

static unsigned flags_of(const struct uui_toolbar *t, int i) {
    if (i < 0 || i >= t->count || is_sep(&t->items[i])) return 0;
    if (t->items[i].flags & (UUI_TB_TEXT | UUI_TB_CONTROL)) return 0;
    return t->item_flags ? t->item_flags(t->items[i].code) : 0;
}

// A rail's item height: a button, or a separator's gap.
static int item_h(const struct uui_toolbar *t, const struct uui_toolbar_item *it) {
    return is_sep_item(it) ? sep_w() : btn_h(t);
}

void uui_toolbar_natural_size(const struct uui_toolbar *t, int *out_w, int *out_h) {
    if (t->vertical) {
        int h = 4;
        for (int i = 0; i < t->count; i++) h += item_h(t, &t->items[i]);
        if (out_w) *out_w = btn_w(t) + 8;
        if (out_h) *out_h = h + 4;
        return;
    }
    int w = inset(t) + span_w(t, 0, t->count);
    // The run of controls before the right-hand group keeps its room too.
    int e = 0;
    while (e < t->count && !(t->items[e].flags & UUI_TB_END)) e++;
    if (e < t->count) w += gap_before(t, e);
    if (out_w) *out_w = w + inset(t);
    if (out_h) *out_h = btn_h(t) + (t->compact ? 0 : 4) + 2 * t->pad;
}

int uui_toolbar_least_width(const struct uui_toolbar *t) {
    int w = 2 * inset(t);
    for (int i = 0; i < t->count; i++) w += least_w(t, i) + gap_before(t, i);
    return w;
}

// The first item of the right-hand group, or `count` when there is none.
static int end_group(const struct uui_toolbar *t) {
    for (int i = 0; i < t->count; i++)
        if (t->items[i].flags & UUI_TB_END) return i;
    return t->count;
}

int uui_toolbar_item_rect(const struct uui_toolbar *t, int i,
                           int *x, int *y, int *w, int *h) {
    if (i < 0 || i > t->count) return 0;
    if (t->vertical) {
        if (i == t->count) return 0;   // no overflow button
        int iy = t->y + 4;
        for (int j = 0; j < i; j++) iy += item_h(t, &t->items[j]);
        if (x) *x = t->x + (t->w - btn_w(t)) / 2;
        if (y) *y = iy;
        if (w) *w = btn_w(t);
        if (h) *h = item_h(t, &t->items[i]);
        return 1;
    }
    int n = uui_toolbar_shown(t);
    if (i == t->count && n == t->count) return 0;   // no overflow button
    int mw = n < t->count ? item_w(t, &t->more) : 0;
    int right = t->x + t->w - inset(t) - mw;               // the groups end here
    int ix, iw = item_w(t, item_at(t, i)), ih = btn_h(t);
    if (i == t->count) {
        ix = right;
    } else if (i >= n) {
        ix = right;             // folded: ZERO WIDTH under the More button,
        iw = 0;                 // so a popup anchored at it opens there
    } else {
        int e = end_group(t);
        if (e > n) e = n;
        // Packed against the right edge, never over the left group -- its
        // controls at their narrowest, as they give way first.
        int rx = right - span_w(t, e, n);
        int least = t->x + inset(t) + span_of(t, 0, e, 1) + (e < n ? gap_before(t, e) : 0);
        if (rx < least) rx = least;
        if (i >= e) {
            ix = rx + span_w(t, e, i) + (i > e ? gap_before(t, i) : 0);
        } else {
            // The left group one by one: a control narrows to what is left
            // before the right-hand group (and its room), never below three
            // lines' width.
            ix = t->x + inset(t);
            for (int j = 0;; j++) {
                ix += gap_before(t, j);
                int wj = item_w(t, &t->items[j]);
                if (is_control(&t->items[j]) && !absent(t, j)) {
                    int room = (e < t->count ? rx : t->x + t->w) - 2 * ctl_gap() - ix;
                    if (gives_way(t, &t->items[j]))   // ...and to what follows it keeps
                        for (int k = j + 1; k < e; k++) room -= gap_before(t, k) + least_w(t, k);
                    if (wj > room) wj = room;
                    if (wj < ctl_min_w()) wj = ctl_min_w();
                }
                if (j == i) { iw = wj; break; }
                ix += wj;
            }
        }
    }
    if (x) *x = ix;
    if (y) *y = t->y + (t->compact ? 0 : 2) + t->pad;
    if (w) *w = iw;
    if (h) *h = ih;
    return 1;
}

// The item under (cx, cy) -- a greyed one too when `greyed` -- or -1.
static int item_under(const struct uui_toolbar *t, int cx, int cy, int greyed) {
    for (int i = 0; i <= t->count; i++) {
        int x, y, w, h;
        if (!uui_toolbar_item_rect(t, i, &x, &y, &w, &h)) continue;
        if (!uui_hit(x, y, w, h, cx, cy)) continue;
        if (i == t->count) return i;
        if (is_sep(&t->items[i]) || (t->items[i].flags & (UUI_TB_TEXT | UUI_TB_CONTROL))) return -1;
        if (!greyed && (flags_of(t, i) & UUI_MI_DISABLED)) return -1;
        return i;
    }
    return -1;
}

int uui_toolbar_hit_item(const struct uui_toolbar *t, int cx, int cy) { return item_under(t, cx, cy, 0); }

// The hidden items as menu rows: a label (or the tip, for an icon-only
// button), its accel and its code. Readouts are left out, and separators
// survive only BETWEEN rows.
static void open_more(struct uui_toolbar *t) {
    int k = 0;
    for (int i = uui_toolbar_shown(t); i < t->count && k < UUI_TOOLBAR_MENU_MAX; i++) {
        const struct uui_toolbar_item *it = &t->items[i];
        if (it->flags & (UUI_TB_TEXT | UUI_TB_CONTROL)) continue;
        if (!is_sep(it) && !it->label && !it->tip) continue;   // nothing to call the row
        if (is_sep(it)) {
            if (k && t->menu_items[k - 1].label)
                t->menu_items[k++] = (struct uui_menu_item)UUI_MENU_SEP;
            continue;
        }
        t->menu_items[k++] = (struct uui_menu_item)UUI_MENU_ICON(
            it->label ? it->label : it->tip, it->code, it->accel, it->icon, it->tint);
    }
    while (k && !t->menu_items[k - 1].label) k--;
    if (!k) return;
    int x, y, w, h;
    uui_toolbar_item_rect(t, t->count, &x, &y, &w, &h);
    t->menu.item_flags = t->item_flags;
    uui_menubar_open_at(&t->menu, t->menu_items, k, x, y + h);
}

int uui_toolbar_take_code(struct uui_toolbar *t) {
    int code = t->committed;
    t->committed = -1;
    return code;
}

// The tip of the item the pointer rests on, and the button it hangs off;
// NULL when it has none or is no longer in the strip.
static const char *tip_of(const struct uui_toolbar *t, int *bx, int *by, int *bw, int *bh) {
    if (t->tip_item < 0 || !item_at(t, t->tip_item)->tip) return 0;
    if (!uui_toolbar_item_rect(t, t->tip_item, bx, by, bw, bh) || *bw == 0) return 0;
    return item_at(t, t->tip_item)->tip;
}

// Its second line: why a greyed item is greyed, when the app says.
static const char *note_of(const struct uui_toolbar *t) {
    if (t->tip_item < 0 || t->tip_item >= t->count || !t->why) return 0;
    if (!(flags_of(t, t->tip_item) & UUI_MI_DISABLED)) return 0;
    return t->why(t->items[t->tip_item].code);
}

static void tip_hide(struct uui_toolbar *t) { uui_tip_hide(&t->tip); }

int uui_toolbar_tick(struct uui_toolbar *t) {
    int bx = 0, by = 0, bw = 0, bh = 0;
    const char *tip = uui_menubar_is_open(&t->menu) ? 0 : tip_of(t, &bx, &by, &bw, &bh);
    // A reason that changed under a tip already up (the button came back,
    // a pass ended) takes the card down: the next tick sizes it again.
    const char *note = note_of(t);
    int changed = 0;
    if (t->tip.shown && (note != t->tip.note) && (!note || !t->tip.note || strcmp(note, t->tip.note))) {
        uui_tip_hide(&t->tip);
        changed = 1;
    }
    t->tip.note = note;
    return uui_tip_tick(&t->tip, tip, bx, by, bw, bh, t->vertical) | changed;
}

// The item's icon: its own ink, or its tint as a symbolic icon -- in the
// accent's text colour when latched in the accent, where a coloured
// glyph on the accent fill would lose its contrast.
// A DISABLED ICON IS GREYED ITSELF, its action tint dropped -- faint when
// it stands alone (uui_icon_off()), in its label's colour beside one: the
// wash under the item alone barely shows on this chrome, and a coloured
// icon read as live.
static void draw_icon(struct ugfx_surface *s, const struct uui_toolbar *t,
                      const struct uui_toolbar_item *it,
                      const struct uimg *ico, int x, int y, int accent, int disabled) {
    if (disabled) {
        ugfx_blit_tinted(s, x, y, ico->w, ico->h, ico->px, ico->w,
                         it->label ? uui_state_bg(c_fg(t), UUI_STATE_DISABLED) : uui_icon_off(c_fg(t)));
        return;
    }
    if (it->tint) {
        uint32_t c = it->tint < UTHEME_ACT_COUNT ? utheme_action((int)it->tint) : it->tint;
        ugfx_blit_tinted(s, x, y, ico->w, ico->h, ico->px, ico->w,
                         accent ? UTHEME_ACCENT_TEXT : c);
        return;
    }
    // LATCHED IN THE ACCENT a glyph is ACCENT_TEXT on any theme -- the light
    // one draws a glyph in its own dark ink, which on the accent was
    // unreadable (docs/gui-guidelines.md, latched toggles).
    uint32_t ink;
    if (accent && uui_icon_is_glyph(it->icon))
        ugfx_blit_tinted(s, x, y, ico->w, ico->h, ico->px, ico->w, UTHEME_ACCENT_TEXT);
    else if (uui_glyph_ink(it->icon, c_fg(t), c_bg(t), &ink))
        ugfx_blit_tinted(s, x, y, ico->w, ico->h, ico->px, ico->w, ink);
    else
        ugfx_blit_alpha(s, x, y, ico->w, ico->h, ico->px, ico->w);
}

// A rule of the strip's: a hairline, or the theme's separator, two lines
// thick, which keeps its far side where the hairline is.
static void edge(struct ugfx_surface *s, const struct uui_toolbar *t, int x, int y, int w, int h) {
    const struct ustyle_face *f = ustyle_face(USTYLE_MENU_RULE, UUI_STATE_REST);
    if (!f)         ugfx_fill_rect(s, x, y, w, h, c_border(t));
    else if (w > h) ustyle_draw(s, f, x, y - 1, w, 2, c_bg(t));
    else            ustyle_draw(s, f, x - 1, y, 2, h, c_bg(t));
}

// --- a linked run's accent capsule, sliding -------------------------------------
//
// HOW FAR IT STANDS FROM THE LATCHED ITEM this frame, 0 at rest. Decided by the
// DRAW, as a scroll's glide is (ui/uui_scrollanim.h): whatever latched the other
// item -- a click, a key, a folder with a view of its own -- it slides.
static int latched_pill(const struct uui_toolbar *t, int i) {
    unsigned f = flags_of(t, i);
    return t->accent_latch && (f & UUI_MI_CHECKED) && !(f & UUI_MI_DISABLED);
}

static int slide_off(const struct uui_toolbar *t, int first, int last) {
    struct uui_toolbar_slide *sl = &((struct uui_toolbar *)t)->slide;
    int at = -1, was = sl->at - 1, x0, x1, y, w, h;
    for (int i = first; i <= last; i++) {
        if (latched_pill(t, i)) at = i;
        if (t->items[i].label || (t->items[i].flags & UUI_TB_MENU)) return 0;   // glyphs alone are redrawn in two inks
    }
    if (at != was) {
        int stood = sl->off;
        sl->at = at + 1;
        sl->from = sl->off = 0;
        if (t->vertical || at < 0 || was < first || was > last) return 0;
        sl->ms = uui_anim_ms(UUI_TB_SLIDE_MS);
        if (!sl->ms || !uui_toolbar_item_rect(t, was, &x0, &y, &w, &h) || !w ||
            !uui_toolbar_item_rect(t, at, &x1, &y, &w, &h) || !w) return 0;
        sl->from = sl->off = x0 + stood - x1;   // from where it is, not from where it was going
        sl->t0 = 0;
        uui_anim_request();
        return sl->off;
    }
    if (!sl->from) return 0;
    // THE CLOCK STARTS AT THE NEXT FRAME: the one that changed the latch has the
    // new view to draw as well, and a slow one would eat the slide.
    unsigned long long now = uui_anim_now_ns();
    if (!sl->t0) sl->t0 = now;
    unsigned long long gone = (now - sl->t0) / 1000000ull;
    if (gone >= sl->ms) return sl->from = sl->off = 0;
    long long left = 1024 - (long long)(gone * 1024 / sl->ms);   // ease-out, cubic
    sl->off = (int)(sl->from * left * left * left / (1024ll * 1024 * 1024));
    uui_anim_request();
    return sl->off;
}

// A glyph under the sliding capsule: the part of it inside [bx, bx + bw) in the
// latched ink, the rest in its own.
static void draw_crossed(struct ugfx_surface *s, const struct uui_toolbar *t, int i, int x, int y, int w, int h,
                         int bx, int bw) {
    const struct uui_toolbar_item *it = item_at(t, i);
    const struct uimg *ico = icon_get(it->icon, icon_px(t));
    char c[2] = { it->tip ? it->tip[0] : '?', 0 };   // the icon cache's missing-file rule, as at rest
    int off = (flags_of(t, i) & UUI_MI_DISABLED) != 0;
    int from[3] = { x, bx, bx + bw }, to[3] = { bx, bx + bw, x + w };
    for (int k = 0; k < 3; k++) {
        if (to[k] <= from[k]) continue;
        struct ugfx_clip was;
        ugfx_clip_save(s, &was);
        ugfx_clip_intersect(s, from[k], y, to[k] - from[k], h);
        if (ico) draw_icon(s, t, it, ico, x + (w - ico->w) / 2, y + (h - ico->h) / 2, k == 1, off);
        else ugfx_draw_string_centred(s, x, y + (h - ugfx_char_h()) / 2, w, c, k == 1 ? UTHEME_ACCENT_TEXT : c_fg(t), UGFX_TRANSPARENT);
        ugfx_clip_restore(s, &was);
    }
}

static void tb_draw(struct ugfx_surface *s, const struct uui_toolbar *t) {
    int themed = ustyle_face(USTYLE_TOOL, USTYLE_CHECKED) != 0;   // uui_tool_draw() has the buttons
    ugfx_fill_rect(s, t->x, t->y, t->w, t->h, c_bg(t));
    if (t->vertical) edge(s, t, t->x + t->w - 1, t->y, 1, t->h);
    else if (!t->compact && !t->edgeless) edge(s, t, t->x, t->y + t->h - 1, t->w, 1);

    // Each run of LINKED items in its capsule track, before the items.
    uint32_t track = themed ? c_bg(t) : ugfx_blend(c_bg(t), UTHEME_TEXT, 14);
    int sl0 = -1, sl1 = -1, bx = 0, bw = 0, runs = 0;   // the run whose capsule is on its way, and where it is
    for (int i = 0; i < t->count && !themed; i++) {
        if (!(t->items[i].flags & UUI_TB_PILL) || (i && (t->items[i - 1].flags & UUI_TB_PILL))) continue;
        int x0, y0, w0, h0, x1, y1, w1, h1, j = i;
        while (j + 1 < t->count && (t->items[j + 1].flags & UUI_TB_PILL)) j++;
        if (uui_toolbar_item_rect(t, i, &x0, &y0, &w0, &h0) && w0 &&
            uui_toolbar_item_rect(t, j, &x1, &y1, &w1, &h1) && w1)
            uui_fill_round_rect(s, x0, y0, x1 + w1 - x0, h0, UUI_CAPSULE, track);
        int off = runs++ ? 0 : slide_off(t, i, j), at = t->slide.at - 1;   // the first run's alone is kept
        if (off && uui_toolbar_item_rect(t, at, &x0, &y0, &w0, &h0) && w0) {
            int in = ugfx_px(2);
            sl0 = i;
            sl1 = j;
            bx = x0 + off + in;
            bw = w0 - 2 * in;
            uui_fill_round_rect(s, bx, y0 + in, bw, h0 - 2 * in, UUI_CAPSULE,
                                uui_state_bg(UTHEME_ACCENT, at == t->armed ? UUI_STATE_PRESSED
                                                          : at == t->hot ? UUI_STATE_HOVER : UUI_STATE_REST));
        }
    }

    for (int i = 0; i <= t->count; i++) {
        int x, y, w, h;
        if (!uui_toolbar_item_rect(t, i, &x, &y, &w, &h) || w == 0) continue;
        const struct uui_toolbar_item *it = item_at(t, i);
        if (is_control(it)) continue;   // its own draw, as the strip's child
        int pill = (it->flags & UUI_TB_PILL) != 0;
        if (i >= sl0 && i <= sl1) { draw_crossed(s, t, i, x, y, w, h, bx, bw); continue; }
        if (it->flags & UUI_TB_TEXT) {
            if (it->label)
                ugfx_draw_string_clipped(s, x + 6, y + (h - ugfx_char_h()) / 2,
                                          w - 6, it->label, c_fg(t), c_bg(t));
            continue;
        }
        if (is_sep(it)) {
            if (t->vertical) edge(s, t, x + 3, y + sep_w() / 2, w - 6, 1);
            else edge(s, t, x + sep_w() / 2, y + 3, 1, h - 6);
            continue;
        }
        unsigned f = flags_of(t, i);

        // A LATCHED toggle draws pressed-in -- or, with `accent_latch`,
        // filled in the accent, which becomes the base the washes shift
        // from. Pressing wins over hover, uui_button's own ordering, and
        // all washes come from uui_state_bg so hover darkens on this
        // theme like everything else.
        int accent = !themed && t->accent_latch && (f & UUI_MI_CHECKED) && !(f & UUI_MI_DISABLED);
        uint32_t base = accent ? UTHEME_ACCENT : pill ? track : c_bg(t);
        uint32_t ink = accent ? UTHEME_ACCENT_TEXT : c_fg(t);
        enum uui_state st = UUI_STATE_REST;
        if (f & UUI_MI_DISABLED) st = UUI_STATE_DISABLED;
        else if (i == t->armed || ((f & UUI_MI_CHECKED) && !accent)) st = UUI_STATE_PRESSED;
        else if (i == t->hot)    st = UUI_STATE_HOVER;
        if (i == t->count && uui_menubar_is_open(&t->menu)) st = UUI_STATE_PRESSED;
        uint32_t bg = uui_state_bg(base, st);
        if (themed) {
            int on = (f & UUI_MI_CHECKED) != 0, nudge = 0;
            if (on && i != t->armed && !(f & UUI_MI_DISABLED)) st = i == t->hot ? UUI_STATE_HOVER : UUI_STATE_REST;
            uui_tool_draw(s, x, y, w, h, st, on, c_bg(t), &ink, &nudge);
            x += nudge;   // the face alone: the item's rect is asked for again
            y += nudge;
            bg = UGFX_TRANSPARENT;
        } else if (pill) {   // a capsule inside the track
            int in = ugfx_px(2);
            if (accent || st != UUI_STATE_REST)
                uui_fill_round_rect(s, x + in, y + in, w - 2 * in, h - 2 * in, UUI_CAPSULE, bg);
            if (!accent && st == UUI_STATE_REST) bg = track;
        } else if (accent || st != UUI_STATE_REST) {
            // Inset by a pixel, or two latched neighbours touch.
            uui_fill_round_rect(s, x + 1, y, w - 2, h, t->round ? UUI_CAPSULE : uui_control_radius(0), bg);
        }

        if (it->label || (it->flags & UUI_TB_MENU)) {
            // Icon, word, chevron, left to right.
            uint32_t fg = (f & UUI_MI_DISABLED) ? uui_state_bg(c_fg(t), UUI_STATE_DISABLED) : ink;
            int cx = x + 6;
            const struct uimg *li = it->icon ? icon_get(it->icon, icon_px(t)) : 0;
            if (li) {
                draw_icon(s, t, it, li, cx, y + (h - li->h) / 2, accent,
                          (f & UUI_MI_DISABLED) != 0);
                cx += icon_px(t) + 6;
            }
            if (it->label) {
                ugfx_draw_string_clipped(s, cx, y + (h - ugfx_char_h()) / 2,
                                          x + w - cx, it->label, fg, bg);
                cx += label_w(t, it);
            }
            if (it->flags & UUI_TB_MENU) {
                int ax = cx + 3, ay = y + h / 2 - 1;
                for (int r = 0; r < 3; r++)
                    ugfx_fill_rect(s, ax + r, ay + r, 7 - 2 * r, 1, fg);
            }
            continue;
        }
        const struct uimg *ico = icon_get(it->icon, icon_px(t));
        if (ico) {
            draw_icon(s, t, it, ico, x + (w - ico->w) / 2, y + (h - ico->h) / 2, accent,
                      (f & UUI_MI_DISABLED) != 0);
        } else {
            // The icon cache's missing-file rule: a letter, never an error.
            char c[2] = { it->tip ? it->tip[0] : '?', 0 };
            ugfx_draw_string_centred(s, x, y + (h - ugfx_char_h()) / 2, w, c, ink, bg);
        }
    }
}

// The tooltip, painted by the ROUTER's overlay pass so it lands above
// whatever sits under the strip.
static void tb_draw_tip(struct ugfx_surface *s, const struct uui_toolbar *t) {
    int bx, by, bw, bh;
    const char *tip = tip_of(t, &bx, &by, &bw, &bh);
    if (tip) uui_tip_draw(s, &t->tip, tip, bx, by, bw, bh, t->vertical, c_tip_bg(t), c_tip_fg(t), c_border(t));
}

// --- the ops table ----------------------------------------------------

static void tb_natural_op(const void *w, int *out_w, int *out_h) {
    uui_toolbar_natural_size((const struct uui_toolbar *)w, out_w, out_h);
}

static void tb_geometry_op(void *w, int x, int y, int rw, int rh) {
    struct uui_toolbar *t = w;
    // A resize reshuffles what is hidden; a menu listing the old set
    // would commit items that are now back in the strip.
    if (rw != t->w) {
        uui_menubar_close(&t->menu);
        t->hot = t->tip_item = -1;   // the item under a still pointer may have moved
        tip_hide(t);
    }
    t->x = x; t->y = y; t->w = rw; t->h = rh;
    // The hosted controls: each in its item's place, at most a button
    // high and centred on it; a folded one (or any on a rail) hidden.
    int n = uui_toolbar_shown(t);
    for (int i = 0; i < t->count; i++) {
        struct uui_item *c = control_of(t, &t->items[i]);
        if (!c || absent(t, i)) continue;   // the app's to show again
        int ix, iy, iw, ih, code = t->items[i].code;
        int fold = t->vertical || i >= n || !uui_toolbar_item_rect(t, i, &ix, &iy, &iw, &ih);
        c->hidden = fold;
        if (code < UUI_TOOLBAR_CONTROLS_MAX) t->folded = fold ? t->folded | 1u << code : t->folded & ~(1u << code);
        if (fold || !c->ops || !c->ops->set_geometry) continue;
        int nw = 0, nh = 0;
        if (c->ops->natural_size) c->ops->natural_size(c->widget, &nw, &nh);
        if (nh <= 0 || nh > ih) nh = ih;
        c->ops->set_geometry(c->widget, ix, iy + (ih - nh) / 2, iw, nh);
    }
}

static void tb_bounds_op(const void *w, int *x, int *y, int *out_w, int *out_h) {
    const struct uui_toolbar *t = w;
    if (x) *x = t->x;
    if (y) *y = t->y;
    if (out_w) *out_w = t->w;
    if (out_h) *out_h = t->h;
}

// Drawn as a widget (a layout's pass): the strip, then its controls.
// Routed, it is a container and the router draws the controls itself,
// after children_begin's strip.
static void tb_draw_op(struct ugfx_surface *s, const void *w) {
    const struct uui_toolbar *t = w;
    tb_draw(s, t);
    for (int i = 0; i < t->control_count; i++) {
        const struct uui_item *c = &t->controls[i];
        if (!c->hidden && c->ops && c->ops->draw) c->ops->draw(s, c->widget);
    }
}
static void tb_children_begin_op(struct ugfx_surface *s, void *w) {
    tb_draw(s, (const struct uui_toolbar *)w);
}
static struct uui_item *tb_children_op(void *w, int *out_count) {
    struct uui_toolbar *t = w;
    *out_count = t->controls ? t->control_count : 0;
    return *out_count ? t->controls : 0;
}

static void tb_overlay_op(struct ugfx_surface *s, const void *w) {
    const struct uui_toolbar *t = w;
    tb_draw_tip(s, t);
    uui_menubar_draw_popup(s, &t->menu);
}

static int tb_overlay_active_op(const void *w) {
    return uui_menubar_is_open(&((const struct uui_toolbar *)w)->menu);
}

static int tb_hit_op(const void *w, int cx, int cy) {
    const struct uui_toolbar *t = w;
    // The WHOLE strip, so a press between buttons is consumed rather
    // than falling through to whatever is behind the bar.
    return uui_hit(t->x, t->y, t->w, t->h, cx, cy);
}

// With the menu open every press arrives here first (overlay_active) and
// is the MENU's: a row arms, anything else dismisses -- including a press
// on the overflow button, which therefore toggles the menu shut.
static int tb_press_op(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_toolbar *t = w;
    // Set by EVERY press, so a grab dropped before its release cannot
    // leave the next ordinary click routed to a closed menu.
    t->menu_press = uui_menubar_is_open(&t->menu);
    if (t->menu_press) {
        t->armed = -1;
        uui_menubar_press(&t->menu, cx, cy);
        return 1;
    }
    t->armed = uui_toolbar_hit_item(t, cx, cy);
    return 1; // inside the strip: always consumed (and takes the grab)
}

static int tb_motion_op(void *w, int cx, int cy, unsigned buttons) {
    (void)buttons; // armed vs hover is resolved at release, by position
    struct uui_toolbar *t = w;
    t->dmg_all = uui_menubar_is_open(&t->menu) || (t->tip.shown && !t->tip.popup);
    if (uui_menubar_is_open(&t->menu)) return uui_menubar_motion(&t->menu, cx, cy);
    int over = uui_toolbar_hit_item(t, cx, cy), tipped = item_under(t, cx, cy, 1);
    if (over == t->hot && tipped == t->tip_item) return 0;
    t->hot = over;
    t->tip_item = tipped;
    uui_tip_hover(&t->tip, tipped);
    return 1;
}

// A hover's damage: the strip, unless a tip drawn in the window (no popup
// surface) or the menu may have moved outside it.
static int tb_damage_op(const void *w, int *x, int *y, int *dw, int *dh) {
    const struct uui_toolbar *t = w;
    if (t->dmg_all || uui_menubar_is_open(&t->menu) || (t->tip.shown && !t->tip.popup)) return 0;
    *x = t->x; *y = t->y; *dw = t->w; *dh = t->h;
    return 1;
}

// The overflow button OPENS on release, like any button here -- not on
// press as a menu bar title does, because this gesture's release would
// then land on whichever row opened under the pointer.
static int tb_release_op(void *w, int cx, int cy) {
    struct uui_toolbar *t = w;
    if (t->menu_press) {
        t->menu_press = 0;
        int code = uui_menubar_release(&t->menu, cx, cy);
        if (code >= 0) t->committed = code;
        return 1;
    }
    int over = uui_toolbar_hit_item(t, cx, cy);
    int hit = (t->armed >= 0 && over == t->armed);
    if (hit && t->armed == t->count) {
        tip_hide(t);
        t->hot = t->tip_item = -1;   // motion goes to the menu now, not the strip
        open_more(t);
    } else if (hit) {
        t->committed = t->items[t->armed].code;
    }
    t->armed = -1;
    return 1;
}

// Only while the menu is open: the router hands an open overlay the key
// wherever focus is, and the menu walks, commits or closes on it.
static int tb_key_op(void *w, int key, unsigned mods) {
    (void)mods;
    struct uui_toolbar *t = w;
    if (!uui_menubar_is_open(&t->menu)) return 0;
    int code;
    uui_menubar_key(&t->menu, key, &code);
    if (code >= 0) t->committed = code;
    return 1;
}

static int tb_accepts_focus_op(const void *w) {
    (void)w;
    return 0;   // it takes keys only through its open menu, never as focus
}

// An OVERFLOWING strip or a rail only (the others' logs predate this):
// button i for each one in the strip, more, shown, and the open menu's
// rows in uui_menubar's own vocabulary (popup 0, item 0 i, open).
static void tb_describe_op(const void *w, const struct uui_describe *d) {
    const struct uui_toolbar *t = w;
    if (!t->overflow && !t->vertical) return;
    int x, y, iw, ih;
    for (int i = 0; i < t->count; i++)
        if (uui_toolbar_item_rect(t, i, &x, &y, &iw, &ih) && iw > 0)
            uui_describe_rect_i(d, "button", i, x, y, iw, ih);
    if (uui_toolbar_item_rect(t, t->count, &x, &y, &iw, &ih))
        uui_describe_rect(d, "more", x, y, iw, ih);
    uui_describe_int(d, "shown", uui_toolbar_shown(t));
    // The tooltip up, and its reason line, so a test reads what a person reads.
    if (t->tip.shown && t->tip_item >= 0 && t->tip_item < t->count && t->items[t->tip_item].tip) {
        uui_describe_str(d, "tip", t->items[t->tip_item].tip);
        if (t->tip.note) uui_describe_str(d, "tipnote", t->tip.note);
    }
    uui_menubar_ops.describe(&t->menu, d);
}

const struct uui_widget_ops uui_toolbar_ops = {
    .natural_size = tb_natural_op,
    .set_geometry = tb_geometry_op,
    .bounds       = tb_bounds_op,
    .draw         = tb_draw_op,
    .draw_overlay = tb_overlay_op,
    .hit          = tb_hit_op,
    .press        = tb_press_op,
    .motion       = tb_motion_op,
    .release      = tb_release_op,
    .key          = tb_key_op,
    .accepts_focus = tb_accepts_focus_op,
    .overlay_active = tb_overlay_active_op,
    .describe     = tb_describe_op,
    .damage       = tb_damage_op,
    .children     = tb_children_op,
    .children_begin = tb_children_begin_op,
};
