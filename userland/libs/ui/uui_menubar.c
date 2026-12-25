// menu bar + nested pull-down menus. See ui/uui_menubar.h for the design.
#include "ui/uui_menubar.h"
#include "ui/uui_popup.h" // each level is a popup surface when one is granted
#include "ui/utheme.h"
#include "ui/ustyle.h"
#include "ui/uui_tip.h"      // uui_tip_card()
#include "media/icon_cache.h" // row icons, as uui_toolbar draws them
#include "base/usetting.h"   // desktop.menu_spacing
#include "keyboard.h" // KEY_* codes, as delivered by WIN_EV_KEY
#include <stdlib.h> // realloc: the folded popup's rows
#include <string.h>
#include <ctype.h> // tolower() -- the toolkit's, over k_tolower

// ---------------------------------------------------------------------
// metrics -- all font-derived, per docs/gui-guidelines.md
// ---------------------------------------------------------------------

// **THE SPACING UNIT IS A REPRESENTATIVE GLYPH, NOT THE WIDEST ONE.**
// Every gap in this file used to be a multiple of ugfx_char_w(), which
// is the WIDEST advance in the face. On a monospace face that is the
// same number as every other advance, so it read as "one character".
// On a proportional one it is nearly twice the average, and the day the
// interface face stopped being monospace every title's padding doubled
// and the bar spread out.
//
// `advance('n')` is unchanged on a monospace face -- so this is a
// no-op for anything mono -- and is a sane average on a proportional
// one. Height would also have been stable (utheme_pad() derives from
// it), but it would have changed the monospace look too.
static int unit(void) {
    int u = ugfx_char_advance('n');
    return u > 0 ? u : ugfx_char_w();
}

// THE POPUP IS WINDOWS 11'S CARD (docs/gui-guidelines.md, "Menus"): rows
// a pointer can aim at, a hover that is a rounded pill INSET from the
// edge, an icon gutter, separators edge to edge. Every number below is
// a share of the line height, so 14 px gives Win11's own 32 px rows.
//
// `desktop.menu_spacing` tightens three of them -- the row, the air and
// the icon -- and nothing horizontal. It is read when a menu OPENS
// (open_level() at level 0), so a menu and its submenus keep one
// spacing while they are up, and hit-testing never disagrees with the
// drawing. The bar's own strip is a separate height and never changes.
enum { SPACING_COMFORTABLE, SPACING_COMPACT, SPACING_DENSE };
static int g_spacing = SPACING_COMFORTABLE;

static void read_spacing(void) {
    char v[16];
    g_spacing = SPACING_COMFORTABLE;   // also when the registry cannot be asked
    if (!usetting_get("desktop.menu_spacing", v, sizeof v)) return;
    if (!strcmp(v, "compact"))    g_spacing = SPACING_COMPACT;
    else if (!strcmp(v, "dense")) g_spacing = SPACING_DENSE;
}

static int spacing_of(const char *word) {
    return !word ? g_spacing : !strcmp(word, "compact") ? SPACING_COMPACT
         : !strcmp(word, "dense") ? SPACING_DENSE : SPACING_COMFORTABLE;
}
static int air_for(int sp) {
    int c = ugfx_char_h();
    int a = sp == SPACING_DENSE ? c / 5 : sp == SPACING_COMPACT ? c / 4 : c / 3;
    return a < 3 ? 3 : a;
}
static int air(void) { return air_for(g_spacing); }   // card padding, pill inset
// The card's border and the air inside it, on every side: where the rows
// start. A theme that draws its own menu says how much.
static int edge(void) { return ustyle_metric(USTYLE_M_MENU_FRAME, 1 + air()); }
static int row_pad(void)  { return unit() + unit() / 4; } // inside the pill, either side
static int icon_px_for(int sp) {
    int c = ugfx_char_h();
    return sp == SPACING_DENSE ? c : sp == SPACING_COMPACT ? c + 2 : c + 3;
}
static int icon_px(void)  { return icon_px_for(g_spacing); }
// Read here, not into g_spacing: that changes only as a menu opens.
int uui_menubar_icon_px(void) {
    char v[16];
    return icon_px_for(usetting_get("desktop.menu_spacing", v, sizeof v) ? spacing_of(v)
                                                                       : SPACING_COMFORTABLE);
}
static int gutter(void)   { return icon_px() + unit() * 3 / 2; } // icon/tick + gap to the label
static int arrow_col(void){ return unit() * 2; } // the submenu chevron, with air before it
static int accel_gap(void){ return unit() * 5 / 2; }
static int pill_r(void)   { return air(); }

// 38 px at the default 16 px line; compact is about Windows 11's mouse
// menus (28), dense about Windows 10's classic ones (24).
static int row_height_for(int sp) {
    int c = ugfx_char_h();
    return sp == SPACING_DENSE ? c + 8 : sp == SPACING_COMPACT ? c + 12 : c * 2 + 6;
}
static int row_height(void) { return row_height_for(g_spacing); }

void uui_menu_spacing_metrics(const char *spacing, int *row_h, int *air_px) {
    int sp = spacing_of(spacing);
    if (row_h) *row_h = row_height_for(sp);
    if (air_px) *air_px = air_for(sp);
}

// A separator is a hairline with air above and below it, not a row.
static int sep_height(void) { return 2 * air() + 1; }

// The command strip: buttons a row tall and a little wider than square.
static int strip_btn_w(void) { return unit() * 5; }
static int strip_height(void) { return row_height() + air(); }

// A row button: square, a little inside the row's pill.
static int row_btn_side(void) { return row_height() - air(); }

static int is_sep(const struct uui_menu_item *it) { return it->label == 0; }
static int is_header(const struct uui_menu_item *it) {
    return it->label && (it->style & UUI_MIS_HEADER);
}
// A caption: the bold face's line with a little air, the more above it
// when it opens a section under rows -- QMenu::addSection's shape.
static int header_height(void) { return ugfx_char_h() + 2 * air(); }
static int is_sub(const struct uui_menu_item *it) { return it->sub != 0 && it->sub_count > 0; }
static int in_strip(const struct uui_menu_item *it) {
    return !is_sep(it) && (it->style & UUI_MIS_STRIP) && it->icon;
}

// How many leading items form the strip. Only a LEADING run counts, so a
// stray flag further down is an ordinary row rather than a gap.
static int strip_count(const struct uui_menu_item *items, int count) {
    int n = 0;
    while (n < count && in_strip(&items[n])) n++;
    return n;
}

// The height an item adds to the column below the strip; strip items
// share the strip's one height, which row_offset() accounts for.
static int item_height(const struct uui_menu_item *it) {
    return is_sep(it) ? sep_height() : is_header(it) ? header_height() : row_height();
}

// The one place item state is asked for. A separator has no code and is
// never queried; a submenu IS queried, so an app can grey out a branch --
// but not one with no code: an app that greys what it does not know would
// grey a whole menu (the ≡ popup's rows are the bar's titles, code 0).
static unsigned flags_of(const struct uui_menubar *m, const struct uui_menu_item *it) {
    if (is_sep(it) || is_header(it)) return 0;
    if (it->code == 0 && is_sub(it)) return 0;
    if (it->code == UUI_MENU_SHOW_BAR) return m->folded ? 0 : UUI_MI_CHECKED;
    if (!m->item_flags) return 0;
    return m->item_flags(it->code);
}

static int enabled(const struct uui_menubar *m, const struct uui_menu_item *it) {
    return !is_sep(it) && !is_header(it) && !(flags_of(m, it) & UUI_MI_DISABLED);
}

static int title_w(const struct uui_menu_item *it) {
    return ugfx_text_width(it->label) + 2 * unit();
}

// ONE geometry for a popup, shared by placement, drawing and hit-testing
// -- the rule docs/gui-guidelines.md states for scrollbars and which
// applies just as hard here, where a click landing one row off is the
// classic symptom of two copies of this arithmetic.
static void level_size(const struct uui_menu_item *items, int count,
                        int *out_w, int *out_h) {
    int widest = 0, widest_accel = 0, buttons = 0;
    int ns = strip_count(items, count);
    int h = 2 * edge() + (ns ? strip_height() : 0);

    for (int i = ns; i < count; i++) {
        const struct uui_menu_item *it = &items[i];
        h += item_height(it);
        if (is_sep(it)) continue;
        int lw = ugfx_text_width(it->label);
        if (is_header(it)) {   // measured in the face it is drawn in
            const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
            lw = ugfx_text_width(it->label) - gutter();   // it starts at the gutter, not after it
            ugfx_set_font(was);
        }
        if (lw > widest) widest = lw;
        if (it->btn_icon) buttons = 1;
        if (it->accel) {                     // a submenu's too: its current value, before the arrow
            int aw = ugfx_text_width(it->accel);
            if (aw > widest_accel) widest_accel = aw;
        }
    }

    // The arrow column is reserved whether or not this menu has a
    // submenu, so labels line up between sibling menus.
    int w = 2 * edge() + 2 * row_pad() + gutter() + widest + arrow_col();
    if (widest_accel) w += accel_gap() + widest_accel;
    if (buttons) w += row_btn_side() + unit();   // a label never runs under it
    int sw = 2 * edge() + ns * strip_btn_w() + (ns > 0 ? (ns - 1) * air() : 0);
    if (w < sw) w = sw;
    if (w < unit() * 16) w = unit() * 16; // Windows' and Plasma's floor: a card, not a tag

    *out_w = w;
    *out_h = h;
}

// A scrolling level's arrow strips, each this tall.
static int arrow_h(void) { return row_height() * 2 / 3; }

// Where a level's rows start and stop, from its top edge: inside the
// border, the air, the strip, and a scrolling level's arrows.
static int rows_top(const struct uui_menu_level *lv) {
    int ns = strip_count(lv->items, lv->count);
    return edge() + (ns ? strip_height() : 0) + (lv->scroll ? arrow_h() : 0);
}
static int rows_bottom(const struct uui_menu_level *lv) {
    return lv->h - edge() - (lv->scroll ? arrow_h() : 0);
}

// The first row shown past the strip.
static int first_row(const struct uui_menu_level *lv) {
    int ns = strip_count(lv->items, lv->count);
    return lv->scroll && lv->top > ns ? lv->top : ns;
}

// y offset of row `index` from the popup's top edge, or -1 when a
// scrolling level has it out of view; a strip item's is the strip's own
// top.
static int row_offset(const struct uui_menu_level *lv, int index) {
    int ns = strip_count(lv->items, lv->count);
    if (index < ns) return edge();
    int first = first_row(lv);
    if (index < first) return -1;
    int y = rows_top(lv);
    for (int i = first; i < index; i++) y += item_height(&lv->items[i]);
    return y + item_height(&lv->items[index]) <= rows_bottom(lv) ? y : -1;
}

// The `top` that shows every row it can with the last one at the
// bottom: how far a level scrolls.
static int max_top(const struct uui_menu_level *lv) {
    int ns = strip_count(lv->items, lv->count);
    int room = rows_bottom(lv) - rows_top(lv), t = lv->count;
    while (t > ns && room - item_height(&lv->items[t - 1]) >= 0) room -= item_height(&lv->items[--t]);
    return t;
}

// Scrolls by `rows`; 1 if it moved.
static int scroll_by(struct uui_menu_level *lv, int rows) {
    if (!lv->scroll) return 0;
    int ns = strip_count(lv->items, lv->count), t = first_row(lv) + rows, mt = max_top(lv);
    if (t > mt) t = mt;
    if (t < ns) t = ns;
    if (t == first_row(lv)) return 0;
    lv->top = t;
    return 1;
}

// Brings row `index` into view.
static void show_row(struct uui_menu_level *lv, int index) {
    int ns = strip_count(lv->items, lv->count);
    if (!lv->scroll || index < ns) return;
    if (index < first_row(lv)) { lv->top = index; return; }
    while (row_offset(lv, index) < 0 && first_row(lv) < max_top(lv)) lv->top = first_row(lv) + 1;
}

// -1 on the top arrow, +1 on the bottom one, 0 elsewhere. Each takes the
// card's air beside it too (it is drawn as one strip) -- but never a
// strip button's.
static int arrow_at(const struct uui_menu_level *lv, int dy) {
    if (!lv->scroll) return 0;
    int t = rows_top(lv), b = rows_bottom(lv);
    int above = strip_count(lv->items, lv->count) ? 0 : edge() - 1;
    if (dy >= t - arrow_h() - above && dy < t) return -1;
    if (dy >= b && dy < lv->h) return +1;
    return 0;
}

// Strip button `i`'s rect relative to the popup's top-left.
static void strip_rect(int i, int *x, int *y, int *w, int *h) {
    *x = edge() + i * (strip_btn_w() + air());
    *y = edge() + (strip_height() - row_height()) / 2;
    *w = strip_btn_w();
    *h = row_height();
}

// Row `index`'s button relative to the popup's top-left; 0 when it has
// none or is scrolled out. ONE rect for drawing, hover and the click.
static int row_btn_rect(const struct uui_menu_level *lv, int index, int *x, int *y, int *w, int *h) {
    if (index < 0 || index >= lv->count || !lv->items[index].btn_icon ||
        index < strip_count(lv->items, lv->count))
        return 0;
    int off = row_offset(lv, index);
    if (off < 0) return 0;
    int side = row_btn_side();
    *x = lv->w - edge() - air() / 2 - side;
    *y = off + (row_height() - side) / 2;
    *w = *h = side;
    return 1;
}

// Is (dx, dy), relative to the level, on its hot row's button?
static int on_row_btn(const struct uui_menu_level *lv, int dx, int dy) {
    int x, y, w, h;
    return row_btn_rect(lv, lv->hot, &x, &y, &w, &h) && uui_hit(x, y, w, h, dx, dy);
}

// Which SELECTABLE item a point falls on, or -1. Separators and the gaps
// between strip buttons deliberately answer -1: they are drawn but are
// not places you can be on.
static int row_at(const struct uui_menu_level *lv, int dx, int dy) {
    int ns = strip_count(lv->items, lv->count);
    for (int i = 0; i < ns; i++) {
        int x, y, w, h;
        strip_rect(i, &x, &y, &w, &h);
        if (uui_hit(x, y, w, h, dx, dy)) return i;
    }
    int y = rows_top(lv), bottom = rows_bottom(lv);
    for (int i = first_row(lv); i < lv->count; i++) {
        int h = item_height(&lv->items[i]);
        if (y + h > bottom) break;
        if (dy >= y && dy < y + h) return is_sep(&lv->items[i]) || is_header(&lv->items[i]) ? -1 : i;
        y += h;
    }
    return -1;
}

// ---------------------------------------------------------------------
// placement -- flip, then slide, then clamp
// ---------------------------------------------------------------------
//
// The same vocabulary as Wayland's xdg_positioner constraint adjustments
// (flip_x/flip_y/slide_x/slide_y), which is what KDE's menus resolve
// through and what Win32 does against the monitor work area. The only
// difference here is which rectangle it is resolved against -- see the
// header. `side` picks the preferred edge: 0 = below the anchor
// (a bar title), 1 = to its right (a submenu).

static void place(const struct uui_menubar *m, int ax, int ay, int aw, int ah,
                   int w, int h, int side, int *out_x, int *out_y) {
    int x, y;

    if (side == 0) {
        x = ax;
        y = ay + ah;
        if (y + h > m->by + m->bh && ay - h >= m->by) y = ay - h; // flip above
    } else {
        x = ax + aw;
        y = ay - edge(); // the submenu's first row lines up with its parent row
        if (x + w > m->bx + m->bw && ax - w >= m->bx) x = ax - w; // flip left
    }

    if (x + w > m->bx + m->bw) x = m->bx + m->bw - w; // slide
    if (x < m->bx) x = m->bx;                          // clamp
    if (y + h > m->by + m->bh) y = m->by + m->bh - h;
    if (y < m->by) y = m->by;

    *out_x = x;
    *out_y = y;
}

// ---------------------------------------------------------------------
// opening and closing
// ---------------------------------------------------------------------

// EVERY PATH THAT SHORTENS THE CHAIN GOES THROUGH HERE, because a level
// may own a popup surface and dropping the count alone would leave the
// compositor showing a menu nothing hit-tests any more.
static void set_depth(struct uui_menubar *m, int n) {
    if (n < 0) n = 0;
    for (int l = n; l < m->depth; l++) {
        if (m->level[l].surf) uui_popup_close(m->level[l].surf);
        m->level[l].surf = 0;
    }
    m->depth = n;
}

void uui_menubar_close(struct uui_menubar *m) {
    m->open_root = -1;
    set_depth(m, 0);
}

// The compositor dismissed the chain -- a press outside every surface of
// this process (abi/win_proto.h's WIN_EV_POPUP_DONE). The ids are dead
// already; closing here is bookkeeping, and uui_popup_close() on a dead
// id is a no-op.
static void level_done(void *owner) {
    uui_menubar_close((struct uui_menubar *)owner);
}

// Opens level `l` on `items`, anchored to a rect: as a POPUP SURFACE
// when the provider grants one, drawn in-window against the bounds
// otherwise. `side` 0 = below the anchor (a title, the cursor), 1 = to
// its right (a submenu, whose first row lines up with its parent row --
// hence the anchor is nudged up by the popup's border and air).
static void open_level(struct uui_menubar *m, int l,
                        const struct uui_menu_item *items, int count,
                        int ax, int ay, int aw, int ah, int side, int parent) {
    set_depth(m, l);
    if (l == 0) read_spacing();   // once per menu, never under an open one

    int w, full_h;
    level_size(items, count, &w, &full_h);
    // Taller than it may be: capped, and its rows scroll. The room is the
    // work area for a popup surface (the provider's max_h), the bounds
    // for one drawn in-window (when set: they default to the bar's own
    // rect).
    int cap = uui_popup_max_h(), h = full_h;
    int scroll = cap > 0 && h > cap && cap >= 4 * row_height();
    if (scroll) h = cap;

    int px, py;
    // A MENU GRABS: a press outside must dismiss it and be swallowed,
    // which is the whole reason it is a surface and not a rectangle.
    int surf = uui_popup_open(ax, side ? ay - edge() : ay, aw, ah, w, h,
                              side ? UUI_POPUP_RIGHT : UUI_POPUP_BELOW,
                              UUI_POPUP_GRAB | UUI_POPUP_GLASS, level_done, m, &px, &py);
    if (!surf) {   // in-window after all: its room is the bounds
        cap = m->bounds_set ? m->bh : 0;
        h = full_h;
        scroll = cap > 0 && h > cap && cap >= 4 * row_height();
        if (scroll) h = cap;
        place(m, ax, ay, aw, ah, w, h, side, &px, &py);
    }

    struct uui_menu_level *lv = &m->level[l];
    lv->items = items;
    lv->count = count;
    lv->x = px; lv->y = py;
    lv->w = w;  lv->h = h;
    lv->hot = -1;
    lv->parent = parent;
    lv->surf = surf;
    lv->scroll = scroll;
    lv->top = strip_count(items, count);
    m->depth = l + 1;
}

// Next selectable row from `from` in direction `dir`, wrapping. -1 if the
// menu has no selectable row at all (every item disabled).
static int step_sel(const struct uui_menubar *m, const struct uui_menu_item *items,
                     int count, int from, int dir) {
    if (count <= 0) return -1;
    int i = from;
    for (int n = 0; n < count; n++) {
        i = (i < 0) ? (dir > 0 ? 0 : count - 1) : (i + dir + count) % count;
        if (enabled(m, &items[i])) return i;
    }
    return -1;
}

static void open_root(struct uui_menubar *m, int index) {
    m->open_root = index;
    set_depth(m, 0);
    if (index < 0 || index >= m->count) return;

    const struct uui_menu_item *it = &m->items[index];
    if (m->about_to_show) m->about_to_show(it->code);   // before `sub` is read
    if (!is_sub(it)) return; // a bare title commits nothing and opens nothing

    int tx, ty, tw, th;
    if (!uui_menubar_title_rect(m, index, &tx, &ty, &tw, &th)) { m->open_root = -1; return; }
    open_level(m, 0, it->sub, it->sub_count, tx, ty, tw, th, 0, index);
}

// See the header: a context menu is level 0 with no title behind it, so
// `open_root` stays -1 and every path that walks the bar's titles finds
// nothing to walk.
void uui_menubar_open_at(struct uui_menubar *m, const struct uui_menu_item *items,
                          int count, int x, int y) {
    m->open_root = -1;
    set_depth(m, 0);
    if (!items || count <= 0) return;
    // The anchor is the cursor: one pixel wide and ZERO TALL, so
    // "below it" is (x, y) itself and the header's "top-left at (x, y)"
    // is what a caller gets. A 1px-tall anchor put it one row low --
    // caught by a WM menu that has to line up under a title-bar icon.
    open_level(m, 0, items, count, x, y, 1, 0, 0, -1);
}

void uui_menubar_open_below(struct uui_menubar *m, const struct uui_menu_item *items,
                            int count, int ax, int ay, int aw, int ah) {
    m->open_root = -1;
    set_depth(m, 0);
    if (!items || count <= 0) return;
    // A BUTTON AT THE WINDOW'S RIGHT END opens leftwards, its right edge
    // on the button's (Windows 11's and GNOME's ☰): the anchor becomes the
    // menu's own width ending where the button ends, so the provider's
    // left-aligned placement lands it there and still flips at the screen.
    if (m->bounds_set) {
        int w, fh;
        read_spacing();
        level_size(items, count, &w, &fh);
        if (ax + w > m->bx + m->bw && ax + aw - w >= m->bx) { ax = ax + aw - w; aw = w; }
    }
    open_level(m, 0, items, count, ax, ay, aw, ah, 0, -1);
}

void uui_menubar_open_beside(struct uui_menubar *m, const struct uui_menu_item *items,
                             int count, int ax, int ay, int aw, int ah) {
    m->open_root = -1;
    set_depth(m, 0);
    if (items && count > 0) open_level(m, 0, items, count, ax, ay, aw, ah, 1, -1);
}

void uui_menubar_set_folded(struct uui_menubar *m, int folded) {
    if (m->folded == !!folded) return;
    uui_menubar_close(m);
    m->folded = !!folded;
    m->hot_root = -1;
}

// The bar's titles are submenu items already, so the ≡ popup is them,
// a separator and the toggle -- built here, because the tree is const.
void uui_menubar_open_folded(struct uui_menubar *m, int ax, int ay, int aw, int ah) {
    int n = m->count + 2;
    if (n > m->fold_cap) {
        struct uui_menu_item *g = realloc(m->fold_items, (size_t)n * sizeof *g);
        if (!g) return;
        m->fold_items = g;
        m->fold_cap = n;
    }
    for (int i = 0; i < m->count; i++) m->fold_items[i] = m->items[i];
    static const struct uui_menu_item tail[2] = {
        UUI_MENU_SEP,
        UUI_MENU("Show the menu bar", UUI_MENU_SHOW_BAR, "Ctrl+M"),
    };
    m->fold_items[m->count] = tail[0];
    m->fold_items[m->count + 1] = tail[1];
    uui_menubar_open_below(m, m->fold_items, n, ax, ay, aw, ah);
}

// Opens level `lvl + 1` from row `index` of level `lvl`.
static void open_sub(struct uui_menubar *m, int lvl, int index) {
    if (lvl + 1 >= UUI_MENU_MAX_DEPTH) return;
    struct uui_menu_level *parent = &m->level[lvl];
    const struct uui_menu_item *it = &parent->items[index];
    if (m->about_to_show) m->about_to_show(it->code);   // before `sub` is read
    if (!is_sub(it)) return;

    int ax, ay, aw, ah;
    show_row(parent, index);   // a scrolled-off parent row is brought back first
    if (!uui_menubar_item_rect(m, lvl, index, &ax, &ay, &aw, &ah)) return;
    open_level(m, lvl + 1, it->sub, it->sub_count, ax, ay, aw, ah, 1, index);
}

// ---------------------------------------------------------------------
// setup
// ---------------------------------------------------------------------

void uui_menubar_init(struct uui_menubar *m, const struct uui_menu_item *items,
                       int count) {
    m->x = m->y = m->w = m->h = 0;
    m->items = items;
    m->count = count;
    m->open_root = -1;
    m->hot_root = -1;
    m->depth = 0;
    for (int l = 0; l < UUI_MENU_MAX_DEPTH; l++) m->level[l].surf = 0;
    m->bx = m->by = 0;
    m->bw = m->bh = 0;
    m->bounds_set = 0;
    m->px = m->py = -1;
    m->item_flags = 0;
    m->about_to_show = 0;
    m->committed = -1;
    m->folded = 0;
    m->fold_items = 0;
    m->fold_cap = 0;

    m->bar_bg      = UUI_COLOR_UNSET;
    m->fg          = UUI_COLOR_UNSET;
    m->popup_bg    = UUI_COLOR_UNSET;
    m->hot_bg      = UUI_COLOR_UNSET;
    m->border      = UUI_COLOR_UNSET;
    m->accel_fg    = UUI_COLOR_UNSET;
    m->disabled_fg = UUI_COLOR_UNSET;
}

// Resolved at DRAW time (utheme.h), the popup's from the shared card
// (ui/uui_popup.h) and the rest DERIVED from it, so a theme change
// follows. `border` is the bar's hairline; the card's edge is the card's.
static uint32_t m_bar_bg(const struct uui_menubar *m) { return UUI_COLOR(m->bar_bg, UTHEME_BAR_BG); }
static uint32_t m_fg(const struct uui_menubar *m)     { return UUI_COLOR(m->fg, UTHEME_TEXT); }
static uint32_t m_popup_bg(const struct uui_menubar *m) { return UUI_COLOR(m->popup_bg, uui_popup_bg()); }
static uint32_t m_hot_bg(const struct uui_menubar *m) {
    return UUI_COLOR(m->hot_bg, uui_state_bg(m_popup_bg(m), UUI_STATE_HOVER));
}
static uint32_t m_border(const struct uui_menubar *m) { return UUI_COLOR(m->border, UTHEME_OUTLINE); }
static uint32_t m_accel_fg(const struct uui_menubar *m) {
    return UUI_COLOR(m->accel_fg, ugfx_blend(m_fg(m), m_popup_bg(m), 120));
}
static uint32_t m_disabled_fg(const struct uui_menubar *m) {
    return UUI_COLOR(m->disabled_fg, ugfx_blend(m_fg(m), m_popup_bg(m), 170));
}


void uui_menubar_set_geometry(struct uui_menubar *m, int x, int y, int w, int h) {
    m->x = x; m->y = y; m->w = w; m->h = h;
    if (m->bw <= 0 || m->bh <= 0) { m->bx = x; m->by = y; m->bw = w; m->bh = h; }
}

void uui_menubar_set_bounds(struct uui_menubar *m, int x, int y, int w, int h) {
    m->bx = x; m->by = y; m->bw = w; m->bh = h;
    m->bounds_set = 1;
}

void uui_menubar_natural_size(const struct uui_menubar *m, int *out_w, int *out_h) {
    if (out_w) {
        int w = unit();
        for (int i = 0; i < m->count; i++) w += title_w(&m->items[i]);
        *out_w = w;
    }
    // +1 for the hairline that separates the strip from the content.
    if (out_h) *out_h = m->folded ? 0 : ugfx_char_h() + 7;
}

int uui_menubar_is_open(const struct uui_menubar *m) { return m->depth > 0; }
int uui_menubar_depth(const struct uui_menubar *m) { return m->depth; }

// ---------------------------------------------------------------------
// geometry queries
// ---------------------------------------------------------------------

int uui_menubar_title_rect(const struct uui_menubar *m, int index,
                            int *x, int *y, int *w, int *h) {
    if (index < 0 || index >= m->count || m->folded) {
        // An empty rect, so a caller that hit-tests it anyway hits nothing.
        if (x) *x = 0;
        if (y) *y = 0;
        if (w) *w = 0;
        if (h) *h = 0;
        return 0;
    }
    int tx = m->x + unit() / 2;
    for (int i = 0; i < index; i++) tx += title_w(&m->items[i]);
    if (x) *x = tx;
    if (y) *y = m->y;
    if (w) *w = title_w(&m->items[index]);
    if (h) *h = m->h - 1; // above the hairline
    return 1;
}

int uui_menubar_popup_rect(const struct uui_menubar *m, int level,
                            int *x, int *y, int *w, int *h) {
    if (level < 0 || level >= m->depth) return 0;
    const struct uui_menu_level *lv = &m->level[level];
    if (x) *x = lv->x;
    if (y) *y = lv->y;
    if (w) *w = lv->w;
    if (h) *h = lv->h;
    return 1;
}

int uui_menubar_item_rect(const struct uui_menubar *m, int level, int index,
                           int *x, int *y, int *w, int *h) {
    if (level < 0 || level >= m->depth) return 0;
    const struct uui_menu_level *lv = &m->level[level];
    if (index < 0 || index >= lv->count) return 0;
    if (index < strip_count(lv->items, lv->count)) {
        int sx, sy, sw, sh;
        strip_rect(index, &sx, &sy, &sw, &sh);
        if (x) *x = lv->x + sx;
        if (y) *y = lv->y + sy;
        if (w) *w = sw;
        if (h) *h = sh;
        return 1;
    }
    int off = row_offset(lv, index);
    if (off < 0) return 0;   // scrolled out of view
    if (x) *x = lv->x;
    if (y) *y = lv->y + off;
    if (w) *w = lv->w;
    if (h) *h = item_height(&lv->items[index]);
    return 1;
}

int uui_menubar_row_button_rect(const struct uui_menubar *m, int level, int index,
                                int *x, int *y, int *w, int *h) {
    if (level < 0 || level >= m->depth) return 0;
    const struct uui_menu_level *lv = &m->level[level];
    int bx, by, bw, bh;
    if (!row_btn_rect(lv, index, &bx, &by, &bw, &bh)) return 0;
    if (x) *x = lv->x + bx;
    if (y) *y = lv->y + by;
    if (w) *w = bw;
    if (h) *h = bh;
    return 1;
}

int uui_menubar_button_hot(const struct uui_menubar *m, int level) {
    if (level < 0 || level >= m->depth) return 0;
    const struct uui_menu_level *lv = &m->level[level];
    return on_row_btn(lv, m->px - lv->x, m->py - lv->y);
}

static int title_at(const struct uui_menubar *m, int cx, int cy) {
    for (int i = 0; i < m->count; i++) {
        int x, y, w, h;
        // No rect: a folded bar has no titles.
        if (!uui_menubar_title_rect(m, i, &x, &y, &w, &h)) continue;
        if (uui_hit(x, y, w, h, cx, cy)) return i;
    }
    return -1;
}

int uui_menubar_hit(const struct uui_menubar *m, int cx, int cy) {
    if (uui_hit(m->x, m->y, m->w, m->h, cx, cy)) return 1;
    for (int l = 0; l < m->depth; l++) {
        const struct uui_menu_level *lv = &m->level[l];
        if (uui_hit(lv->x, lv->y, lv->w, lv->h, cx, cy)) return 1;
    }
    return 0;
}

// ---------------------------------------------------------------------
// drawing
// ---------------------------------------------------------------------

// The tick takes the icon gutter, in the accent -- Windows 11's. Two
// strokes a pixel apart, so it reads at the weight of the label beside it.
static void draw_tick(struct ugfx_surface *s, int x, int y, int sz, uint32_t c) {
    int a = sz / 6;
    for (int d = 0; d < 3; d++) {   // three passes: (0,0), (0,1), (1,0)
        int dx = d == 2, dy = d == 1;
        ugfx_draw_line(s, x + a + dx, y + sz / 2 + dy, x + sz * 2 / 5 + dx, y + sz - a - 1 + dy, c, GEOM_AA);
        ugfx_draw_line(s, x + sz * 2 / 5 + dx, y + sz - a - 1 + dy, x + sz - a + dx, y + a + 1 + dy, c, GEOM_AA);
    }
}

// A chevron, not a filled triangle: the submenu mark of Windows 11 and
// Plasma, stroked at the label's weight.
static void draw_chevron(struct ugfx_surface *s, int cx, int cy, uint32_t c) {
    int r = ugfx_char_h() / 3;
    if (r < 3) r = 3;
    for (int d = 0; d < 2; d++) {
        ugfx_draw_line(s, cx - r / 2 + d, cy - r, cx + r / 2 + d, cy, c, GEOM_AA);
        ugfx_draw_line(s, cx + r / 2 + d, cy, cx - r / 2 + d, cy + r, c, GEOM_AA);
    }
}

// A scrolling level's arrow: up (dir < 0) or down, its point at cy's side.
static void draw_arrow(struct ugfx_surface *s, int x, int y, int w, int h, enum uui_state st, uint32_t fg) {
    const struct ustyle_face *arrow = ustyle_face(USTYLE_MENU_ARROW, st);
    if (arrow) ustyle_draw(s, arrow, x, y, w, h, fg);
    else draw_chevron(s, x + w / 2, y + h / 2, fg);
}

void uui_menu_draw_arrow(struct ugfx_surface *s, int x, int y, int w, int h, int hot, uint32_t fg) {
    draw_arrow(s, x, y, w, h, hot ? UUI_STATE_HOVER : UUI_STATE_REST, fg);
}

static void draw_vchevron(struct ugfx_surface *s, int cx, int cy, int dir, uint32_t c) {
    int r = ugfx_char_h() / 3;
    if (r < 3) r = 3;
    int tip = cy + dir * r / 2, base = cy - dir * r / 2;
    for (int d = 0; d < 2; d++) {
        ugfx_draw_line(s, cx - r, base + d, cx, tip + d, c, GEOM_AA);
        ugfx_draw_line(s, cx, tip + d, cx + r, base + d, c, GEOM_AA);
    }
}

// The row's icon: its tint as a symbolic icon, or its own ink. A disabled
// row's icon is drawn in the disabled ink whatever it is -- a full-colour
// icon beside a greyed label reads as enabled. `lit` is the ink of a row the
// theme lights in a colour of its own, which a tint may not show on; 0 = none.
static void draw_item_icon(struct ugfx_surface *s, const struct uui_menubar *m,
                           const struct uui_menu_item *it, int x, int y, int off,
                           const struct ustyle_face *lit) {
    const struct uimg *ico = icon_get(it->icon, icon_px());
    if (!ico) return;
    if (off || it->tint) {
        uint32_t c = off ? m_disabled_fg(m)
                   : lit && lit->text != UUI_COLOR_UNSET ? UUI_COLOR(lit->text, 0)
                   : it->tint < UTHEME_ACT_COUNT ? utheme_action((int)it->tint) : it->tint;
        ugfx_blit_tinted(s, x, y, ico->w, ico->h, ico->px, ico->w, c);
        return;
    }
    uint32_t ink, fg = lit ? UUI_COLOR(lit->text, m_fg(m)) : m_fg(m);
    if (uui_glyph_ink(it->icon, fg, m_popup_bg(m), &ink))
        ugfx_blit_tinted(s, x, y, ico->w, ico->h, ico->px, ico->w, ink);
    else
        ugfx_blit_alpha(s, x, y, ico->w, ico->h, ico->px, ico->w);
}

void uui_menubar_draw(struct ugfx_surface *s, const struct uui_menubar *m) {
    if (m->folded) return;
    ugfx_fill_rect(s, m->x, m->y, m->w, m->h, m_bar_bg(m));
    int themed = ustyle_face(USTYLE_MENU_TITLE, UUI_STATE_REST) != 0;   // and then it has no hairline
    if (!themed) ugfx_fill_rect(s, m->x, m->y + m->h - 1, m->w, 1, m_border(m));

    for (int i = 0; i < m->count; i++) {
        int x, y, w, h;
        uui_menubar_title_rect(m, i, &x, &y, &w, &h);

        // An OPEN title reads as pressed, because it is: the button is
        // conceptually still down for as long as its menu is showing.
        enum uui_state st = UUI_STATE_REST;
        if (m->depth > 0 && m->open_root == i) st = UUI_STATE_PRESSED;
        else if (m->hot_root == i) st = UUI_STATE_HOVER;

        if (themed) {
            const struct ustyle_face *f = ustyle_face(USTYLE_MENU_TITLE, st);
            ustyle_draw(s, f, x, y, w, h, m_bar_bg(m));
            ustyle_draw_text(s, f, x + unit(), y + (h - ugfx_char_h()) / 2, w - 2 * unit() + 2,
                             m->items[i].label, m_fg(m));
            continue;
        }
        uint32_t bg = uui_state_bg(m_bar_bg(m), st);
        if (st != UUI_STATE_REST) uui_fill_round_rect(s, x, y + 2, w, h - 4, pill_r(), bg);
        ugfx_draw_string_clipped(s, x + unit(), y + (h - ugfx_char_h()) / 2,
                                  w - 2 * unit() + 2, m->items[i].label,
                                  m_fg(m), bg);
    }
}

// The card both names below stand on, and its two inks.
static uint32_t draw_tip_card(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t *fg) {
    uint32_t bg;
    if (uui_tip_card(s, x, y, w, h, fg, &bg)) return bg;
    uui_fill_round_rect(s, x, y, w, h, pill_r(), UTHEME_OUTLINE);
    uui_fill_round_rect(s, x + 1, y + 1, w - 2, h - 2, pill_r() - 1, UTHEME_WHITE);
    return UTHEME_WHITE;
}

// The hovered strip button's name, under the strip and inside the card
// -- an icon alone is not a label, and a tooltip of its own would need a
// surface and a timer this widget has neither of.
static void draw_strip_tip(struct ugfx_surface *s, const struct uui_menubar *m,
                           const struct uui_menu_level *lv, int lx, int ly) {
    const struct uui_menu_item *it = &lv->items[lv->hot];
    int bx, by, bw, bh;
    strip_rect(lv->hot, &bx, &by, &bw, &bh);
    int tw = ugfx_text_width(it->label);
    int aw = it->accel ? ugfx_text_width(it->accel) : 0;
    int w = tw + (aw ? unit() + aw : 0) + 2 * unit();
    int h = ugfx_char_h() + 2 * air();
    int x = lx + bx, y = ly + by + bh + air() / 2;
    if (x + w > lx + lv->w - 2) x = lx + lv->w - 2 - w;
    if (x < lx + 2) x = lx + 2;
    uint32_t fg = m_fg(m), bg = draw_tip_card(s, x, y, w, h, &fg);
    int ty = y + (h - ugfx_char_h()) / 2;
    ugfx_draw_string_clipped(s, x + unit(), ty, tw, it->label, fg, bg);
    if (aw) ugfx_draw_string_clipped(s, x + unit() + tw + unit(), ty, aw, it->accel,
                                     m_accel_fg(m), bg);
}

// The hot row's button, and its name under it while the pointer is on
// it (above, when the card ends first) -- drawn last, over the rows.
static void draw_row_btn(struct ugfx_surface *s, const struct uui_menubar *m,
                         const struct uui_menu_level *lv, int lx, int ly) {
    int bx, by, bw, bh;
    if (lv->hot < 0 || !row_btn_rect(lv, lv->hot, &bx, &by, &bw, &bh)) return;
    const struct uui_menu_item *it = &lv->items[lv->hot];
    if (!enabled(m, it)) return;
    int hot = on_row_btn(lv, m->px - lv->x, m->py - lv->y);
    bx += lx; by += ly;
    // On a row the theme lights: a button of the theme's, and the row's ink
    // until the pointer is on it.
    const struct ustyle_face *lit = ustyle_face(USTYLE_MENU_ITEM, UUI_STATE_HOVER);
    const struct ustyle_face *btn = lit ? ustyle_face(USTYLE_BUTTON, UUI_STATE_HOVER) : 0;
    if (hot && btn) { ustyle_draw(s, btn, bx, by, bw, bh, m_popup_bg(m)); lit = 0; }
    else if (hot) uui_fill_round_rect(s, bx, by, bw, bh, pill_r(), ugfx_blend(m_hot_bg(m), m_fg(m), 28));
    struct uui_menu_item ico = { .icon = it->btn_icon };
    draw_item_icon(s, m, &ico, bx + (bw - icon_px()) / 2, by + (bh - icon_px()) / 2, 0, lit);
    if (!hot || !it->btn_tip) return;
    int tw = ugfx_text_width(it->btn_tip);
    int w = tw + 2 * unit(), h = ugfx_char_h() + 2 * air();
    int x = bx + bw - w, y = by + bh + air();
    if (y + h > ly + lv->h - 2) y = by - air() - h;
    if (x < lx + 2) x = lx + 2;
    uint32_t fg = m_fg(m), bg = draw_tip_card(s, x, y, w, h, &fg);
    ugfx_draw_string_clipped(s, x + unit(), y + (h - ugfx_char_h()) / 2, tw, it->btn_tip, fg, bg);
}

// A row's text: in the theme's ink for the row, or in `fg` over `bg`.
static void row_text(struct ugfx_surface *s, const struct ustyle_face *f, int x, int y, int w,
                     const char *text, uint32_t fg, uint32_t bg) {
    if (f) ustyle_draw_text(s, f, x, y, w, text, fg);
    else   ugfx_draw_string_clipped(s, x, y, w, text, fg, bg);
}

// One level, with its origin moved by (-ox, -oy): 0,0 when it is drawn
// into the window it hit-tests in, the level's own x/y when it is drawn
// into its popup surface, whose top-left IS the level's.
static void draw_level_at(struct ugfx_surface *s, const struct uui_menubar *m,
                           const struct uui_menu_level *lv, int ox, int oy,
                           int on_surface) {
    int lx = lv->x - ox, ly = lv->y - oy;
    uint32_t bg = m_popup_bg(m), line = uui_popup_border();
    // What a resting row's text blends against: the ground, or -- over
    // the compositor's glass -- whatever it painted there.
    uint32_t ground = bg;
    uui_glass_painter glass = on_surface ? 0 : uui_popup_glass();
    const struct ustyle_face *card = ustyle_face(USTYLE_MENU, UUI_STATE_REST);
    const struct ustyle_face *lit = ustyle_face(USTYLE_MENU_ITEM, UUI_STATE_HOVER);
    if (card) {
        ustyle_draw(s, card, lx, ly, lv->w, lv->h, bg);   // opaque, frame and all
    } else if (on_surface) {
        // SQUARE: the compositor rounds a popup surface's corners against
        // what is really behind it, and carries this edge round the arc.
        // The ground is MARKED as glass (UUI_POPUP_GLASS_PX); the text on
        // it stays opaque, its edges blended against the tint.
        ugfx_fill_rect(s, lx, ly, lv->w, lv->h, bg | UUI_POPUP_GLASS_PX);
        ugfx_draw_rect(s, lx, ly, lv->w, lv->h, line);
    } else if (glass) {
        int r = uui_popup_radius();
        glass(s, lx, ly, lv->w, lv->h, r, bg);
        uui_glass_round_rect(s, lx, ly, lv->w, lv->h, r, line, 0, 255);
        ground = UGFX_TRANSPARENT;
    } else {
        int r = uui_popup_radius();
        uui_fill_round_rect(s, lx, ly, lv->w, lv->h, r, line);
        uui_fill_round_rect(s, lx + 1, ly + 1, lv->w - 2, lv->h - 2, r - 1, bg);
    }

    int ns = strip_count(lv->items, lv->count);
    for (int i = 0; i < ns; i++) {
        const struct uui_menu_item *it = &lv->items[i];
        int bx, by, bw, bh;
        strip_rect(i, &bx, &by, &bw, &bh);
        bx += lx; by += ly;
        int off = (flags_of(m, it) & UUI_MI_DISABLED) != 0;
        int hot = i == lv->hot && !off;
        if (hot && lit) ustyle_draw(s, lit, bx, by, bw, bh, bg);
        else if (hot) uui_fill_round_rect(s, bx, by, bw, bh, pill_r(), m_hot_bg(m));
        draw_item_icon(s, m, it, bx + (bw - icon_px()) / 2, by + (bh - icon_px()) / 2, off, hot ? lit : 0);
    }

    int y = ly + rows_top(lv), bottom = ly + rows_bottom(lv);
    int px = lx + edge(), pw = lv->w - 2 * edge();
    if (lv->scroll) {   // greyed at the end it cannot scroll past
        uint32_t on = m_fg(m), off = m_disabled_fg(m);
        draw_vchevron(s, lx + lv->w / 2, y - arrow_h() / 2, -1, first_row(lv) > ns ? on : off);
        draw_vchevron(s, lx + lv->w / 2, bottom + arrow_h() / 2, +1,
                      first_row(lv) < max_top(lv) ? on : off);
    }
    for (int i = first_row(lv); i < lv->count; i++) {
        const struct uui_menu_item *it = &lv->items[i];
        int h = item_height(it);
        if (y + h > bottom) break;

        if (is_sep(it)) {
            const struct ustyle_face *rule = ustyle_face(USTYLE_MENU_RULE, UUI_STATE_REST);
            if (rule) ustyle_draw(s, rule, px, y, pw, h, bg);
            else ugfx_fill_rect(s, lx + 1, y + h / 2, lv->w - 2, 1, ugfx_blend(line, bg, 96));
            y += h;
            continue;
        }
        if (is_header(it)) {   // at the icon's edge, so it heads the column it names
            const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
            int hx = px + row_pad();
            ugfx_draw_string_clipped(s, hx, y + h - air() - ugfx_char_h(), px + pw - row_pad() - hx,
                                     it->label, m_accel_fg(m), ground);
            ugfx_set_font(was);
            y += h;
            continue;
        }

        unsigned f = flags_of(m, it);
        int off = (f & UUI_MI_DISABLED) != 0;
        uint32_t rb = ground;
        int hot = i == lv->hot && !off;
        enum uui_state st = off ? UUI_STATE_DISABLED : hot ? UUI_STATE_HOVER : UUI_STATE_REST;
        const struct ustyle_face *face = ustyle_face(USTYLE_MENU_ITEM, st);
        if (face) {
            ustyle_draw(s, face, px, y, pw, h, bg);
        } else if (hot) {
            rb = m_hot_bg(m);
            uui_fill_round_rect(s, px, y, pw, h, pill_r(), rb);
        }
        uint32_t fg = off ? m_disabled_fg(m) : m_fg(m);
        int ty = y + (h - ugfx_char_h()) / 2;
        int gx = px + row_pad(), gy = y + (h - icon_px()) / 2;

        const struct ustyle_face *tick = ustyle_face(USTYLE_MENU_CHECK, st);
        if ((f & UUI_MI_CHECKED) && tick) ustyle_draw(s, tick, gx, gy, icon_px(), icon_px(), fg);
        else if (f & UUI_MI_CHECKED) draw_tick(s, gx, gy, icon_px(), off ? fg : UTHEME_ACCENT);
        else if (it->icon) draw_item_icon(s, m, it, gx, gy, off, hot ? face : 0);

        int label_x = gx + gutter();
        int right = px + pw - row_pad() - arrow_col();
        int avail = right - label_x;
        if (it->btn_icon) avail -= row_btn_side() + unit();

        if (is_sub(it)) {
            draw_arrow(s, right, y, arrow_col(), h, st, fg);
            if (it->accel) {
                int aw = ugfx_text_width(it->accel);
                avail -= aw + accel_gap();
                row_text(s, face, right - aw, ty, aw, it->accel, off ? fg : m_accel_fg(m), rb);
            }
        } else if (it->accel) {
            int aw = ugfx_text_width(it->accel);
            avail -= aw + accel_gap();
            row_text(s, face, right + arrow_col() - aw, ty, aw, it->accel, off ? fg : m_accel_fg(m), rb);
        }

        row_text(s, face, label_x, ty, avail, it->label, fg, rb);
        y += h;
    }

    if (lv->hot >= 0 && lv->hot < ns) draw_strip_tip(s, m, lv, lx, ly);
    draw_row_btn(s, m, lv, lx, ly);
}

static void draw_level(struct ugfx_surface *s, const struct uui_menubar *m,
                        const struct uui_menu_level *lv) {
    if (lv->surf) {
        struct ugfx_surface *ps = uui_popup_surface(lv->surf);
        if (ps) { draw_level_at(ps, m, lv, lv->x, lv->y, 1); return; }
    }
    draw_level_at(s, m, lv, 0, 0, 0);
}

void uui_menubar_draw_popup(struct ugfx_surface *s, const struct uui_menubar *m) {
    // Outermost first: a child overlaps its parent's right edge, so call
    // order IS z-order here too (and the compositor stacks the surfaces
    // in the order they were opened, which is the same order).
    for (int l = 0; l < m->depth; l++) draw_level(s, m, &m->level[l]);
}

// ---------------------------------------------------------------------
// mouse
// ---------------------------------------------------------------------

static void after_scroll(struct uui_menubar *m, int l, int px, int py);   // below

int uui_menubar_press(struct uui_menubar *m, int cx, int cy) {
    int t = title_at(m, cx, cy);
    if (t >= 0) {
        // Clicking the open title closes it, as every real menu bar does.
        if (m->depth > 0 && m->open_root == t) uui_menubar_close(m);
        else open_root(m, t);
        return 1;
    }

    if (uui_hit(m->x, m->y, m->w, m->h, cx, cy)) {
        uui_menubar_close(m); // the bar's empty space is still the bar's
        return 1;
    }

    if (m->depth > 0) {
        for (int l = 0; l < m->depth; l++) {
            const struct uui_menu_level *lv = &m->level[l];
            if (uui_hit(lv->x, lv->y, lv->w, lv->h, cx, cy)) {
                int a = arrow_at(lv, cy - lv->y);
                if (a && scroll_by(&m->level[l], a)) after_scroll(m, l, cx, cy);   // a row a click
                else if (!a) uui_menubar_motion(m, cx, cy);
                return 1;
            }
        }
        // A click anywhere else DISMISSES rather than falling through to
        // whatever is underneath -- an open menu owns the next click.
        uui_menubar_close(m);
        return 1;
    }
    return 0;
}

int uui_menubar_motion(struct uui_menubar *m, int cx, int cy) {
    int changed = 0;
    int was_btn[UUI_MENU_MAX_DEPTH];
    for (int l = 0; l < m->depth; l++) was_btn[l] = uui_menubar_button_hot(m, l);
    m->px = cx;
    m->py = cy;

    int t = title_at(m, cx, cy);
    if (t != m->hot_root) { m->hot_root = t; changed = 1; }
    if (m->depth <= 0) return changed;

    // Sliding along the bar with a menu open switches menus -- Windows,
    // KDE, GTK and macOS all do this, and it is what makes a menu bar
    // browsable in one gesture.
    if (t >= 0) {
        if (t != m->open_root) { open_root(m, t); return 1; }
        return changed;
    }

    for (int l = m->depth - 1; l >= 0; l--) {
        struct uui_menu_level *lv = &m->level[l];
        if (!uui_hit(lv->x, lv->y, lv->w, lv->h, cx, cy)) continue;

        int idx = row_at(lv, cx - lv->x, cy - lv->y);
        if (idx != lv->hot) { lv->hot = idx; changed = 1; }
        if (uui_menubar_button_hot(m, l) != was_btn[l]) changed = 1;   // onto or off its button

        int want = l + 1;
        if (idx >= 0 && is_sub(&lv->items[idx]) && enabled(m, &lv->items[idx])) {
            // Re-opening an already-open submenu every motion event would
            // repaint continuously, which is the on_hover contract's
            // "return 1 only when it actually changed" in another guise.
            if (m->depth <= l + 1 || m->level[l + 1].parent != idx) {
                open_sub(m, l, idx);   // closes anything deeper first
                changed = 1;
            }
            want = m->depth;
        }
        if (m->depth != want) { set_depth(m, want); changed = 1; }
        return changed;
    }

    // Off every popup: the chain stays as it is. Sweeping the cursor
    // diagonally toward a submenu leaves the parent briefly, and closing
    // there would make submenus nearly unreachable.
    return changed;
}

// Level `l` scrolled under a still pointer at (px, py): what it is on now
// is hot, and a submenu whose row may have left closes.
static void after_scroll(struct uui_menubar *m, int l, int px, int py) {
    struct uui_menu_level *lv = &m->level[l];
    lv->hot = row_at(lv, px - lv->x, py - lv->y);
    if (m->depth > l + 1) set_depth(m, l + 1);
}

int uui_menubar_wheel(struct uui_menubar *m, int notches) {
    for (int l = m->depth - 1; l >= 0; l--) {
        struct uui_menu_level *lv = &m->level[l];
        if (!uui_hit(lv->x, lv->y, lv->w, lv->h, m->px, m->py)) continue;
        if (!scroll_by(lv, -notches * 3)) return 0;   // up is positive, as uui_listbox's
        after_scroll(m, l, m->px, m->py);
        return 1;
    }
    return 0;
}

int uui_menubar_release(struct uui_menubar *m, int cx, int cy) {
    if (m->depth <= 0) return -1;

    for (int l = m->depth - 1; l >= 0; l--) {
        const struct uui_menu_level *lv = &m->level[l];
        if (!uui_hit(lv->x, lv->y, lv->w, lv->h, cx, cy)) continue;

        int idx = row_at(lv, cx - lv->x, cy - lv->y);
        if (idx < 0) return -1;
        const struct uui_menu_item *it = &lv->items[idx];
        if (!enabled(m, it) || is_sub(it)) return -1;

        int bx, by, bw, bh;
        int code = row_btn_rect(lv, idx, &bx, &by, &bw, &bh) &&
                   uui_hit(bx, by, bw, bh, cx - lv->x, cy - lv->y) ? it->btn_code : it->code;
        uui_menubar_close(m);
        return code;
    }
    return -1;
}

// ---------------------------------------------------------------------
// keyboard
// ---------------------------------------------------------------------

static void hot_to_first(struct uui_menubar *m) {
    if (m->depth <= 0) return;
    struct uui_menu_level *lv = &m->level[m->depth - 1];
    lv->hot = step_sel(m, lv->items, lv->count, -1, +1);
    show_row(lv, lv->hot);
}

// A popup with no title behind it -- a context menu, a button's, the
// folded bar's ≡ -- has nowhere to walk to.
static void move_root(struct uui_menubar *m, int dir) {
    if (m->count <= 0 || m->open_root < 0) return;
    int i = m->open_root;
    open_root(m, (i + dir + m->count) % m->count);
    hot_to_first(m);
}

// Enter/Space, and the unique-letter case. 1 if consumed.
static int activate(struct uui_menubar *m, int *out_code) {
    struct uui_menu_level *lv = &m->level[m->depth - 1];
    if (lv->hot < 0) return 1;
    const struct uui_menu_item *it = &lv->items[lv->hot];
    if (!enabled(m, it)) return 1;

    if (is_sub(it)) {
        open_sub(m, m->depth - 1, lv->hot);
        hot_to_first(m);
        return 1;
    }
    if (out_code) *out_code = it->code;
    uui_menubar_close(m);
    return 1;
}

// k_tolower() is the toolkit's (reached as tolower() here, lib/string.h)
// -- this was a private copy of a function that already existed.
#define lower(c) ((char)tolower((int)(unsigned char)(c)))

static int letter_jump(struct uui_menubar *m, int key, int *out_code) {
    struct uui_menu_level *lv = &m->level[m->depth - 1];
    char want = lower((char)key);

    int matches = 0, first = -1;
    for (int i = 0; i < lv->count; i++) {
        if (!enabled(m, &lv->items[i])) continue;
        if (lower(lv->items[i].label[0]) != want) continue;
        matches++;
        if (first < 0) first = i;
    }
    if (matches == 0) return 1; // an open menu swallows the key regardless

    if (matches == 1) {
        lv->hot = first;
        return activate(m, out_code); // unique match acts, as in Windows
    }

    // Several: cycle to the next one after the highlight.
    for (int n = 1; n <= lv->count; n++) {
        int i = (lv->hot + n + lv->count) % lv->count;
        if (lv->hot < 0) i = (n - 1) % lv->count;
        if (!enabled(m, &lv->items[i])) continue;
        if (lower(lv->items[i].label[0]) == want) { lv->hot = i; show_row(lv, i); return 1; }
    }
    return 1;
}

int uui_menubar_key(struct uui_menubar *m, int key, int *out_code) {
    // ALWAYS WRITTEN, so no caller has to pick a sentinel of its own.
    // It used to be "left alone unless something commits", and six apps
    // then chose two different conventions for what an untouched value
    // means -- four of them settling on 0, which is only safe while no
    // command has id 0, and all four numbered their command enums from 1
    // to stay compatible without anything recording that they had to.
    if (out_code) *out_code = -1;
    if (m->depth <= 0) {
        if (key == KEY_F10 && m->count > 0 && !m->folded) {
            open_root(m, 0);
            hot_to_first(m);
            return 1;
        }
        return 0;
    }

    switch (key) {
    case 0x1B: // Esc closes the deepest menu, not the whole chain
        if (m->depth > 1) set_depth(m, m->depth - 1);
        else uui_menubar_close(m);
        return 1;

    case KEY_ARROW_UP:
    case KEY_ARROW_DOWN: {
        struct uui_menu_level *lv = &m->level[m->depth - 1];
        // The strip is ONE row to Up/Down: Down leaves it for the list.
        int ns = strip_count(lv->items, lv->count);
        int from = (key == KEY_ARROW_DOWN && lv->hot >= 0 && lv->hot < ns) ? ns - 1 : lv->hot;
        lv->hot = step_sel(m, lv->items, lv->count, from,
                            key == KEY_ARROW_DOWN ? +1 : -1);
        show_row(lv, lv->hot);
        return 1;
    }

    case KEY_HOME:
    case KEY_END: {
        struct uui_menu_level *lv = &m->level[m->depth - 1];
        lv->hot = step_sel(m, lv->items, lv->count, key == KEY_HOME ? -1 : lv->count,
                            key == KEY_HOME ? +1 : -1);
        show_row(lv, lv->hot);
        return 1;
    }

    case KEY_ARROW_RIGHT: {
        struct uui_menu_level *lv = &m->level[m->depth - 1];
        int ns = strip_count(lv->items, lv->count);
        if (lv->hot >= 0 && lv->hot + 1 < ns) { // along the strip
            for (int i = lv->hot + 1; i < ns; i++)
                if (enabled(m, &lv->items[i])) { lv->hot = i; break; }
            return 1;
        }
        if (lv->hot >= 0 && is_sub(&lv->items[lv->hot]) && enabled(m, &lv->items[lv->hot])) {
            open_sub(m, m->depth - 1, lv->hot);
            hot_to_first(m);
            return 1;
        }
        move_root(m, +1);
        return 1;
    }

    case KEY_ARROW_LEFT: {
        struct uui_menu_level *lv = &m->level[m->depth - 1];
        if (lv->hot > 0 && lv->hot < strip_count(lv->items, lv->count)) {
            for (int i = lv->hot - 1; i >= 0; i--)
                if (enabled(m, &lv->items[i])) { lv->hot = i; break; }
            return 1;
        }
    }
        if (m->depth > 1) { set_depth(m, m->depth - 1); return 1; }
        move_root(m, -1);
        return 1;

    case '\n':
    case '\r':
    case ' ':
        return activate(m, out_code);

    default:
        break;
    }

    if (key >= 33 && key < 127) return letter_jump(m, key, out_code);
    return 1; // an open menu owns the keyboard
}

// --- as a routed widget -------------------------------------------------
//
// See ui/uui_menubar.h. The whole point of this table is `overlay_active`:
// the popup is drawn outside the bar's own rect and over whatever is
// below it, so the router has to offer this widget every press BEFORE it
// hit-tests anything else.

int uui_menubar_take_code(struct uui_menubar *m) {
    int c = m->committed;
    m->committed = -1;
    return c;
}

static void ops_natural(const void *w, int *ow, int *oh) {
    uui_menubar_natural_size((const struct uui_menubar *)w, ow, oh);
}

static void ops_geometry(void *w, int x, int y, int width, int height) {
    uui_menubar_set_geometry((struct uui_menubar *)w, x, y, width, height);
}

static void ops_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_menubar *m = (const struct uui_menubar *)w;
    if (x)  *x  = m->x;
    if (y)  *y  = m->y;
    if (ow) *ow = m->w;
    if (oh) *oh = m->h;
}

static void ops_draw(struct ugfx_surface *s, const void *w) {
    uui_menubar_draw(s, (const struct uui_menubar *)w);
}

static void ops_draw_overlay(struct ugfx_surface *s, const void *w) {
    uui_menubar_draw_popup(s, (const struct uui_menubar *)w);
}

static int ops_overlay_active(const void *w) {
    return uui_menubar_is_open((const struct uui_menubar *)w);
}

static int ops_hit(const void *w, int cx, int cy) {
    return uui_menubar_hit((const struct uui_menubar *)w, cx, cy);
}

static int ops_press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    return uui_menubar_press((struct uui_menubar *)w, cx, cy);
}

static int ops_motion(void *w, int cx, int cy, unsigned buttons) {
    (void)buttons;
    return uui_menubar_motion((struct uui_menubar *)w, cx, cy);
}

static int ops_release(void *w, int cx, int cy) {
    struct uui_menubar *m = (struct uui_menubar *)w;
    int code = uui_menubar_release(m, cx, cy);
    if (code < 0) return 0;
    m->committed = code;
    return 1;
}

static int ops_wheel(void *w, int notches) {
    return uui_menubar_wheel((struct uui_menubar *)w, notches);
}

// title i, popup l, item l i -- the rects tests click, in one vocabulary
// for every app (ui/uui_describe.h). `open` says whether a popup is up.
static void ops_describe(const void *w, const struct uui_describe *d) {
    const struct uui_menubar *m = (const struct uui_menubar *)w;
    int x, y, wd, h;
    for (int i = 0; i < m->count; i++)
        if (uui_menubar_title_rect(m, i, &x, &y, &wd, &h))
            uui_describe_rect_i(d, "title", i, x, y, wd, h);
    for (int l = 0; l < m->depth; l++) {
        if (uui_menubar_popup_rect(m, l, &x, &y, &wd, &h))
            uui_describe_rect_i(d, "popup", l, x, y, wd, h);
        // A scrolling level's rows out of view have no rect: left out.
        for (int i = 0; i < m->level[l].count; i++)
            if (uui_menubar_item_rect(m, l, i, &x, &y, &wd, &h))
                uui_describe_rect_ij(d, "item", l, i, x, y, wd, h);
    }
    uui_describe_int(d, "open", m->depth > 0);
}

const struct uui_widget_ops uui_menubar_ops = {
    .natural_size   = ops_natural,
    .set_geometry   = ops_geometry,
    .bounds         = ops_bounds,
    .draw           = ops_draw,
    .draw_overlay   = ops_draw_overlay,
    .hit            = ops_hit,
    .press          = ops_press,
    .motion         = ops_motion,
    .release        = ops_release,
    .wheel          = ops_wheel,
    .overlay_active = ops_overlay_active,
    .describe       = ops_describe,
};
