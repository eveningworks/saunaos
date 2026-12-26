// sidebar -- see ui/uui_sidebar.h for the contract, and for why a
// navigation sidebar is not an outline view however alike they look.
//
// The whole widget is one asymmetry: a HEADING is drawn and nothing
// else, an ITEM is everything else. That distinction is applied in five
// separate places below -- hit testing, hover, selection, the arrow
// keys and the focus ring -- and every one of them has to honour it or
// a heading becomes reachable by some route the others closed. They are
// all written against `is_item()` for exactly that reason: one
// predicate, so they cannot drift apart.
#include "ui/uui_sidebar.h"
#include "ui/uui_describe.h"
#include "ui/uui_widget.h"
#include "media/icon_cache.h" // icon_get() -- a heading may carry an icon
#include "keyboard.h" // KEY_* codes, as delivered by WIN_EV_KEY

#define UUI_SIDEBAR_PAD_X   6  // left inset for a heading
#define UUI_SIDEBAR_INDENT  10 // extra inset for an item under one

static int is_item(const struct uui_sidebar *s, int row) {
    return row >= 0 && row < s->count &&
           s->rows[row].kind != UUI_SIDEBAR_HEADING &&
           s->rows[row].kind != UUI_SIDEBAR_SEP;
}

// The first selectable row, or -1 when the sidebar is all headings --
// which is a legal (if useless) state and must not select one of them.
static int first_item(const struct uui_sidebar *s) {
    for (int i = 0; i < s->count; i++)
        if (is_item(s, i)) return i;
    return -1;
}

void uui_sidebar_init(struct uui_sidebar *s, int x, int y, int w, int h,
                       const struct uui_sidebar_row *rows, int count) {
    s->x = x; s->y = y; s->w = w; s->h = h;
    s->rows = rows;
    s->count = count;
    s->selected = -1;
    s->hovered = -1;
    s->top = 0;
    s->reveal_owed = 0;
    s->row_h = 0; // derive from the font
    s->navview = 0;
    s->activated = 0;
    s->enter_activates = 0;
    s->icons_only = 0;
    uui_tip_init(&s->tip);
    uui_sbar_init(&s->sb);
    // The theme's, resolved at draw (ui/utheme.h's UUI_COLOR): see
    // heading_colour() for the one that is not a role of its own.
    s->bg = s->fg = s->heading_fg = s->sel_bg = s->sel_fg = UUI_COLOR_UNSET;
    s->selected = first_item(s);
}

static void clamp_top(struct uui_sidebar *s);

void uui_sidebar_set_rows(struct uui_sidebar *s,
                           const struct uui_sidebar_row *rows, int count) {
    // KEEP THE SELECTION BY ID ACROSS A REBUILD. The rows are the app's
    // array and it may hand over a completely different one; what the
    // user cares about is the page they were on, which is an id. System
    // Settings rebuilds this whenever the setting registry changes, and
    // a rebuild that jumped back to the top would move them off the page
    // they were editing.
    // THE SCROLL POSITION STAYS TOO, clamped to the new rows: an
    // accordion rebuilds whenever a page in another category opens, and
    // a list that jumped to its top under the pointer is lost. A kept
    // selection is revealed below wherever that leaves it.
    int keep = uui_sidebar_selected_id(s);
    s->rows = rows;
    s->count = count;
    s->hovered = -1;
    uui_tip_hover(&s->tip, -1);
    clamp_top(s);
    s->selected = -1;
    if (keep < 0 || !uui_sidebar_select_id(s, keep))
        s->selected = first_item(s);
}

int uui_sidebar_selected_id(const struct uui_sidebar *s) {
    if (!is_item(s, s->selected)) return -1;
    return s->rows[s->selected].id;
}

static void reveal(struct uui_sidebar *s, int row);

int uui_sidebar_select_id(struct uui_sidebar *s, int id) {
    for (int i = 0; i < s->count; i++) {
        // is_item() first: a heading's id is never matched, so an app
        // cannot navigate to one by handing back an id it read off the
        // array itself.
        if (is_item(s, i) && s->rows[i].id == id) {
            s->selected = i;
            if (s->h > 0) reveal(s, i);
            else s->reveal_owed = 1;
            return 1;
        }
    }
    return 0;
}

// --- geometry -----------------------------------------------------------

int uui_sidebar_row_h(const struct uui_sidebar *s) {
    if (s->row_h > 0) return s->row_h;
    if (s->icons_only) return ugfx_char_h() * 9 / 4;   // a square cell, near enough
    // A navigation view's rows are a pointer target first (WinUI's are
    // 36 px under 14 px text): the font's height and three quarters.
    int h = s->navview ? ugfx_char_h() * 7 / 4 : ugfx_char_h() + 6;
    return h > 0 ? h : 1;
}

int uui_sidebar_visible_rows(const struct uui_sidebar *s) {
    int rh = uui_sidebar_row_h(s);
    int n = rh > 0 ? s->h / rh : 0;
    return n > 0 ? n : 1;
}

#define row_h(s)        uui_sidebar_row_h(s)
#define visible_rows(s) uui_sidebar_visible_rows(s)

static int scrollbar_visible(const struct uui_sidebar *s) {
    return s->count > visible_rows(s);
}

static int bar_x(const struct uui_sidebar *s) { return s->x + s->w - uui_sbar_width(); }

// The bar, filled in from the rows and `top` before anything asks it.
static void sbar_fill(const struct uui_sidebar *s, struct uui_sbar *b) {
    uui_sbar_place(b, bar_x(s), s->y, s->h);
    uui_sbar_set(b, s->count, visible_rows(s), s->top);
}

static void clamp_top(struct uui_sidebar *s) {
    int max_top = s->count - visible_rows(s);
    if (max_top < 0) max_top = 0;
    if (s->top > max_top) s->top = max_top;
    if (s->top < 0) s->top = 0;
}

// Scrolls until `row` is on screen. Called after any keyboard move, so
// arrowing past the bottom follows rather than silently moving a
// selection nobody can see.
static void reveal(struct uui_sidebar *s, int row) {
    if (row < 0) return;
    int vis = visible_rows(s);
    if (row < s->top) s->top = row;
    else if (row >= s->top + vis) s->top = row - vis + 1;
    clamp_top(s);
}

// A heading's icon is square and sized to the text, so it scales with
// the font rather than pinning a pixel count -- the rule everything
// drawn here follows (docs/gui-guidelines.md: layout is FONT-DERIVED).
static int icon_px(void) { return ugfx_char_h(); }

// THE ICON GUTTER: a column every row reserves, whether or not it has
// an icon, and 0 for a sidebar where no row does.
//
// **PER SIDEBAR, NOT PER ROW, and that is the whole point.** The first
// version indented only the rows that HAD an icon, which pushed the
// headings right while their child items stayed where they were -- so
// the headings ended up further right than the rows beneath them and
// the hierarchy read backwards. An icon that only some rows carry
// cannot also be the thing that sets their indent. Every sidebar in
// every system that has icons does it this way for exactly that reason.
static int icon_gutter(const struct uui_sidebar *s) {
    for (int i = 0; i < s->count; i++)
        if (s->rows[i].kind != UUI_SIDEBAR_ITEM &&
            s->rows[i].kind != UUI_SIDEBAR_SEP && s->rows[i].icon)
            return icon_px() + UUI_SIDEBAR_PAD_X;
    return 0;
}

static int text_x(const struct uui_sidebar *s, int row) {
    // An item is indented under its heading; a heading is not. That is
    // the entire visual grouping -- the icon below decorates a heading,
    // it does not do the grouping. A navigation view lines an item up
    // with its TOP row's LABEL instead: the icon column is the indent.
    return s->x + UUI_SIDEBAR_PAD_X + icon_gutter(s) +
           (s->rows[row].kind == UUI_SIDEBAR_ITEM && !s->navview ? UUI_SIDEBAR_INDENT : 0);
}

// Whether a row's label is BOLD: a caption always, a TOP row unless the
// navigation view draws it like the items it opens.
static int bold_row(const struct uui_sidebar *s, int row) {
    int k = s->rows[row].kind;
    return k == UUI_SIDEBAR_HEADING || (k == UUI_SIDEBAR_TOP && !s->navview);
}

// THE CHEVRON COLUMN at the right, reserved on every row once any row
// has an expander, so the labels clip at one edge.
static int chevron_col(const struct uui_sidebar *s) {
    for (int i = 0; i < s->count; i++)
        if (s->rows[i].expander) return ugfx_char_h() + UUI_SIDEBAR_PAD_X;
    return 0;
}

// The widget WANTS room for its longest row at its own indent, measured
// over every row -- natural size must not depend on which row happens to
// be selected or scrolled to. See CLAUDE.md on natural_size.
//
// Measured with the HEADING FONT for headings, because bold is wider:
// measuring everything in regular makes a sidebar exactly too narrow for
// its own captions, which is the bug that would be blamed on clipping.
void uui_sidebar_natural_size(const struct uui_sidebar *s, int *out_w, int *out_h) {
    int widest = 0;
    if (s->icons_only) {
        if (out_w) *out_w = row_h(s) + 2 * UUI_SIDEBAR_PAD_X;
        if (out_h) *out_h = row_h(s) * (s->count > 0 ? s->count : 1);
        return;
    }
    for (int i = 0; i < s->count; i++) {
        if (s->rows[i].kind == UUI_SIDEBAR_SEP) continue;
        int heading = bold_row(s, i);
        int indent = s->rows[i].kind == UUI_SIDEBAR_ITEM && !s->navview;
        const struct ugfx_font *was =
            ugfx_set_font(heading ? ugfx_font_session(UGFX_FONT_BOLD) : 0);
        // THE GUTTER COUNTS TOWARDS THE WIDTH. It is added to every
        // row's text_x, so leaving it out here makes the widget ask for
        // exactly the gutter's width less than it needs -- which shows
        // up as the longest label clipped ("System Informati"), and
        // gets blamed on the clipping rather than on the measurement.
        int w = icon_gutter(s) + (indent ? UUI_SIDEBAR_INDENT : 0) +
                ugfx_text_width(s->rows[i].label) + chevron_col(s);
        ugfx_set_font(was);
        if (w > widest) widest = w;
    }
    if (out_w) *out_w = UUI_SIDEBAR_PAD_X * 2 + widest + uui_sbar_width();
    if (out_h) *out_h = row_h(s) * (s->count > 0 ? s->count : 1);
}

// A RESIZE KEEPS A SHOWN SELECTION SHOWN: the window an app opens is
// often laid out taller first and fitted to the screen after, which left
// a selection revealed at the first height below the second.
void uui_sidebar_set_geometry(struct uui_sidebar *s, int x, int y, int w, int h) {
    int shown = s->h > 0 && s->selected >= s->top && s->selected < s->top + visible_rows(s);
    s->x = x; s->y = y; s->w = w; s->h = h;
    clamp_top(s);
    if ((s->reveal_owed || shown) && h > 0) {
        s->reveal_owed = 0;
        reveal(s, s->selected);
    }
}

// --- drawing ------------------------------------------------------------

// A HEADING IS DIMMER THAN AN ITEM, BUT ONLY SLIGHTLY: on a monospace
// face bold changes stroke weight and nothing else, so a caption both
// lighter and the same width reads as regular text in grey and the
// hierarchy disappears (measured: ink per character came out LOWER
// for a heading than for an item beside it at (110,112,120)). So two
// thirds of the way from the text to the muted text -- (64,66,74) on
// Light, and it follows a dark theme's pair the same way.
static uint32_t heading_colour(const struct uui_sidebar *s) {
    return UUI_COLOR(s->heading_fg,
                     ugfx_blend(UTHEME_TEXT, utheme_current()->text_muted, 173));
}

// An icons-only row: the icon centred in a cell inset from the rail's
// sides, the selection the design language's soft fill.
static void cell_rect(const struct uui_sidebar *s, int ry, int w, int *x, int *y, int *cw, int *ch) {
    *x = s->x + UUI_SIDEBAR_PAD_X;
    *cw = w - 2 * UUI_SIDEBAR_PAD_X;
    *y = ry + 1;
    *ch = row_h(s) - 2;
}

static void draw_cell(struct ugfx_surface *surf, const struct uui_sidebar *s, int row, int ry, int w, uint32_t bg) {
    int x, y, cw, ch;
    cell_rect(s, ry, w, &x, &y, &cw, &ch);
    if (cw <= 0 || !is_item(s, row)) return;
    if (row == s->selected) uui_select_fill(surf, x, y, cw, ch, s->focused);
    else if (row == s->hovered && !uui_row_draw(surf, x, y, cw, ch, bg, 0, 1))
        uui_fill_round_rect(surf, x, y, cw, ch, uui_select_radius(0), uui_row_hover_bg(bg));
    const struct uimg *ic = s->rows[row].icon ? icon_get(s->rows[row].icon, ugfx_char_h() + 2) : 0;
    if (!ic) return;
    int ix = x + (cw - ic->w) / 2, iy = y + (ch - ic->h) / 2;
    // The icon is all the row has: a glyph takes the ink that shows on its
    // ground, the dark theme's or a dark selection's.
    int on = row == s->selected;
    uint32_t ink, fg = on ? UUI_COLOR(s->sel_fg, UTHEME_SELECTION_TEXT) : UUI_COLOR(s->fg, UTHEME_TEXT);
    if (uui_glyph_ink(s->rows[row].icon, fg, on ? UTHEME_SELECTION : bg, &ink))
        ugfx_blit_tinted(surf, ix, iy, ic->w, ic->h, ic->px, ic->w, ink);
    else
        ugfx_blit_alpha(surf, ix, iy, ic->w, ic->h, ic->px, ic->w);
}

void uui_sidebar_draw(struct ugfx_surface *surf, const struct uui_sidebar *s) {
    uint32_t bg = s->well ? UTHEME_WHITE : UUI_COLOR(s->bg, ugfx_blend(UTHEME_PANEL_BG, UTHEME_WHITE, 141));
    uint32_t fg = UUI_COLOR(s->fg, UTHEME_TEXT), heading_fg = heading_colour(s);
    uint32_t sel_bg = UUI_COLOR(s->sel_bg, UTHEME_SELECTION);
    uint32_t sel_fg = UUI_COLOR(s->sel_fg, UTHEME_SELECTION_TEXT);
    int rh = row_h(s);
    int vis = visible_rows(s);
    int bar = scrollbar_visible(s) ? uui_sbar_width() : 0;

    uui_well_draw(surf, s->well, s->x, s->y, s->w, s->h);
    ugfx_fill_rect(surf, s->x, s->y, s->w, s->h, bg);

    int sel_ry = -1; // the selected row's screen y, or -1 if off-screen

    for (int r = 0; r < vis; r++) {
        int row = s->top + r;
        if (row >= s->count) break;
        int ry = s->y + r * rh;
        // TWO QUESTIONS, NOT ONE. `heading` is about WEIGHT and indent
        // -- true of a caption and of a collapsed top-level row alike --
        // while `inert` is about whether it can be chosen. Conflating
        // them is why a selected TOP row painted no highlight the first
        // time this was written.
        // A RULE AND NOTHING ELSE -- before the weight/indent questions
        // below, none of which a separator has an answer to.
        if (s->rows[row].kind == UUI_SIDEBAR_SEP) {
            int inset = UUI_SIDEBAR_PAD_X * 2;
            ugfx_fill_rect(surf, s->x + inset, ry + rh / 2,
                            s->w - bar - inset * 2, 1, heading_fg);
            continue;
        }
        if (s->icons_only) {
            if (row == s->selected) sel_ry = ry;
            draw_cell(surf, s, row, ry, s->w - bar, bg);
            continue;
        }
        int heading = bold_row(s, row);
        int inert = s->rows[row].kind == UUI_SIDEBAR_HEADING;
        int selected = (row == s->selected) && !inert;
        if (selected) sel_ry = ry;

        // NO HOVER AND NO SELECTION BOX ON A HEADING. A caption that
        // lights up under the pointer is telling the user it can be
        // clicked, and it cannot -- which is the specific lie this
        // widget exists to avoid.
        if (uui_row_draw(surf, s->x, ry, s->w - bar, rh, bg, selected, !inert && row == s->hovered)) {
            // The theme's own row.
        } else if (s->navview) {
            // Rounded and inset, the selection a soft fill with the
            // accent pill at its left edge (WinUI's selection indicator).
            int in = ugfx_px(2), fx = s->x + in, fw = s->w - bar - 2 * in;
            int fy = ry + in / 2, fh = rh - in;
            if (selected) {
                uui_fill_round_rect(surf, fx, fy, fw, fh, uui_select_radius(0), sel_bg);
                int ph = rh * 2 / 5;
                uui_fill_round_rect(surf, fx, ry + (rh - ph) / 2, ugfx_px(3), ph,
                                    UUI_CAPSULE, UTHEME_ACCENT);
            } else if (!inert && row == s->hovered) {
                uui_fill_round_rect(surf, fx, fy, fw, fh, uui_select_radius(0),
                                    uui_state_bg(bg, UUI_STATE_HOVER));
            }
        } else if (selected)
            ugfx_fill_rect(surf, s->x, ry, s->w - bar, rh, sel_bg);
        else if (!inert && row == s->hovered)
            ugfx_fill_rect(surf, s->x, ry, s->w - bar, rh,
                            uui_state_bg(bg, UUI_STATE_HOVER));
        // The row's own ground, for the text and the icon's corners.
        uint32_t ground = selected ? sel_bg
                        : (!inert && row == s->hovered) ? uui_row_hover_bg(bg) : bg;

        // THE HEADING'S ICON, before the label and at the label's own
        // height. ugfx_blit_alpha(), never ugfx_blit(): an icon's
        // corners are transparent and a plain blit lands them as black
        // squares (docs/conventions/INDEX.md).
        if (s->rows[row].kind != UUI_SIDEBAR_ITEM && s->rows[row].icon) {
            int isz = icon_px();
            const struct uimg *ic = icon_get(s->rows[row].icon, isz);
            if (ic)
                ugfx_blit_alpha(surf, s->x + UUI_SIDEBAR_PAD_X,
                                 ry + (rh - isz) / 2, ic->w, ic->h, ic->px, ic->w);
        }

        const struct ugfx_font *was =
            ugfx_set_font(heading ? ugfx_font_session(UGFX_FONT_BOLD) : 0);

        int tx = text_x(s, row);
        int avail = s->x + s->w - bar - tx - UUI_SIDEBAR_PAD_X - chevron_col(s);
        if (avail > 0)
            // CLIPPED, always: a label longer than the pane must not run
            // into the page beside it (docs/gui-guidelines.md -- the
            // identical overlap bug has shipped twice).
            ugfx_draw_string_clipped(surf, tx, ry + (rh - ugfx_char_h()) / 2,
                                      avail, s->rows[row].label,
                                      // SELECTED WINS over the heading colour,
                                      // or a selectable heading row reads dark
                                      // on an accent fill.
                                      selected ? sel_fg
                                               : (heading ? heading_fg : fg),
                                      ground);
        ugfx_set_font(was);
        if (s->rows[row].expander) {
            int cs = ugfx_char_h() / 2;
            uui_draw_chevron(surf, s->x + s->w - bar - UUI_SIDEBAR_PAD_X - ugfx_char_h() / 2,
                             ry + rh / 2, cs, s->rows[row].expander == UUI_SIDEBAR_EXPANDED,
                             selected ? utheme_on_selection(utheme_current()->text_muted) : utheme_current()->text_muted);
        }
    }

    struct uui_sbar sb = s->sb;
    sbar_fill(s, &sb);
    uui_sbar_draw(&sb, surf, bg, fg);

    // On the selected row, or round the pane when it is scrolled off --
    // see uui_listbox.c for why an indicator that can vanish is not one.
    if (s->focused && !(s->icons_only && sel_ry >= 0)) {   // a cell's edge is its ring
        if (sel_ry >= 0) uui_row_ring(surf, s->x, sel_ry, s->w - bar, rh);
        else             uui_focus_ring(surf, s->x, s->y, s->w, s->h);
    }
}

// --- input --------------------------------------------------------------

// Returns the row under the point, or -1 -- INCLUDING for a heading,
// which is not a target. Everything below routes through this, so there
// is exactly one place that decides a heading cannot be hit.
int uui_sidebar_hit(const struct uui_sidebar *s, int cx, int cy) {
    if (cx < s->x || cx >= s->x + s->w || cy < s->y || cy >= s->y + s->h) return -1;
    if (scrollbar_visible(s) && cx >= bar_x(s)) return -1;
    int row = s->top + (cy - s->y) / row_h(s);
    if (!is_item(s, row)) return -1;
    return row;
}

static int hover(struct uui_sidebar *s, int cx, int cy) {
    int row = uui_sidebar_hit(s, cx, cy);
    if (row == s->hovered) return 0;
    s->hovered = row;
    uui_tip_hover(&s->tip, s->icons_only ? row : -1);
    return 1;
}

int uui_sidebar_press(struct uui_sidebar *s, int cx, int cy) {
    if (!uui_hit(s->x, s->y, s->w, s->h, cx, cy)) return 0;
    sbar_fill(s, &s->sb);
    int r = uui_sbar_press(&s->sb, cx, cy);
    if (r & UUI_SBAR_MOVED) s->top = s->sb.top;
    if (r & UUI_SBAR_TOOK) return 1;
    // ARMED HERE, COMMITTED ON RELEASE (docs/gui-guidelines.md): the
    // press only moves the highlight, so dragging off the row before
    // letting go cancels the navigation. The app is told in release.
    int row = uui_sidebar_hit(s, cx, cy);
    if (row < 0) return 0;
    s->selected = row;
    uui_tip_hover(&s->tip, -1);   // answered: not again until the pointer moves to another
    return 1;
}

int uui_sidebar_motion(struct uui_sidebar *s, int cx, int cy, unsigned buttons) {
    sbar_fill(s, &s->sb);
    int r = uui_sbar_motion(&s->sb, cx, cy, buttons);
    if (r & UUI_SBAR_MOVED) s->top = s->sb.top;
    if (r & UUI_SBAR_TOOK) {
        if (s->hovered != -1) { s->hovered = -1; uui_tip_hover(&s->tip, -1); r |= UUI_SBAR_REDRAW; }
        return (r & (UUI_SBAR_MOVED | UUI_SBAR_REDRAW)) != 0;
    }
    if (r & UUI_SBAR_REDRAW) { hover(s, cx, cy); return 1; }
    if (buttons) {
        // A drag with the button down keeps moving the highlight, the
        // way a listbox does, so a press that landed on the wrong row
        // can be corrected without letting go.
        int row = uui_sidebar_hit(s, cx, cy);
        if (row >= 0 && row != s->selected) { s->selected = row; return 1; }
        return 0;
    }
    return hover(s, cx, cy);
}

int uui_sidebar_release(struct uui_sidebar *s, int cx, int cy) {
    (void)cx; (void)cy;
    uui_sbar_release(&s->sb);
    return 1;
}

int uui_sidebar_wheel(struct uui_sidebar *s, int notches) {
    if (!scrollbar_visible(s)) return 0;
    int before = s->top;
    s->top -= notches * 3;
    clamp_top(s);
    return s->top != before;
}

int uui_sidebar_key(struct uui_sidebar *s, int key, unsigned mods) {
    (void)mods;
    if (s->count <= 0) return 0;

    // **THE ARROWS STEP OVER HEADINGS**, which is the kind distinction
    // reaching the keyboard. A loop rather than +/-1 because two
    // headings can sit together (an empty category), and landing on one
    // would leave the sidebar with a selection it will not draw.
    if (key == KEY_ARROW_UP || key == KEY_ARROW_DOWN) {
        int dir = (key == KEY_ARROW_DOWN) ? 1 : -1;
        int i = s->selected;
        for (int step = 0; step < s->count; step++) {
            i += dir;
            if (i < 0 || i >= s->count) return 0; // ran off the end -- stay put
            if (is_item(s, i)) {
                s->selected = i;
                reveal(s, i);
                return 1;
            }
        }
        return 0;
    }
    if (s->enter_activates && (key == '\n' || key == '\r') && is_item(s, s->selected)) {
        s->activated = 1;
        return 1;
    }
    if (key == KEY_HOME || key == KEY_END) {
        int target = -1;
        if (key == KEY_HOME) target = first_item(s);
        else for (int i = s->count - 1; i >= 0; i--)
            if (is_item(s, i)) { target = i; break; }
        if (target < 0 || target == s->selected) return 0;
        s->selected = target;
        reveal(s, target);
        return 1;
    }
    return 0;
}

// --- an icons-only sidebar's tooltip -------------------------------------

// The hovered row's label and its rect; NULL when no tip belongs there.
static const char *tip_at(const struct uui_sidebar *s, int *ry) {
    if (!s->icons_only || !is_item(s, s->tip.key) || s->tip.key < s->top) return 0;
    *ry = s->y + (s->tip.key - s->top) * row_h(s);
    return s->rows[s->tip.key].label;
}

int uui_sidebar_tick(struct uui_sidebar *s) {
    int ry = 0;
    const char *text = tip_at(s, &ry);
    return uui_tip_tick(&s->tip, text, s->x, ry, s->w, row_h(s), 1);
}

int uui_sidebar_tip_waiting(const struct uui_sidebar *s) {
    int ry;
    return uui_tip_waiting(&s->tip) && tip_at(s, &ry) != 0;
}

static void overlay_op(struct ugfx_surface *surf, const void *w) {
    const struct uui_sidebar *s = w;
    int ry;
    const char *text = tip_at(s, &ry);
    const struct utheme *th = utheme_current();
    if (text) uui_tip_draw(surf, &s->tip, text, s->x, ry, s->w, row_h(s), 1, th->tooltip_bg, th->tooltip_text, th->outline);
}

// The sidebar's own rect, unless a tip is drawn in the window over what is
// beside it: an overlay with no answer here repaints the whole window.
static int damage_op(const void *w, int *x, int *y, int *dw, int *dh) {
    const struct uui_sidebar *s = w;
    if (s->tip.shown && !s->tip.popup) return 0;
    *x = s->x; *y = s->y; *dw = s->w; *dh = s->h;
    return 1;
}

// --- the ops table ------------------------------------------------------

static void draw_op(struct ugfx_surface *surf, const void *w) {
    uui_sidebar_draw(surf, (const struct uui_sidebar *)w);
}
// THE WHOLE CONTROL, headings and scrollbar strip included --
// uui_sidebar_hit() answers "which ITEM row", which is a different
// question. The router gates press AND wheel on this slot
// (uui_route.c), so answering the row question here left the scrollbar
// undraggable and the wheel dead over every heading. Same conflation
// uui_listbox, uui_table and uui_fileview each shipped; a boolean, so
// row 0 is not the falsey trap those three also hit.
static int hit_op(const void *w, int cx, int cy) {
    const struct uui_sidebar *s = (const struct uui_sidebar *)w;
    return uui_hit(s->x, s->y, s->w, s->h, cx, cy);
}
static int press_op(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    return uui_sidebar_press(w, cx, cy);
}
static int motion_op(void *w, int cx, int cy, unsigned buttons) {
    return uui_sidebar_motion(w, cx, cy, buttons);
}
static int release_op(void *w, int cx, int cy) { return uui_sidebar_release(w, cx, cy); }
static int wheel_op(void *w, int notches) { return uui_sidebar_wheel(w, notches); }
static int key_op(void *w, int key, unsigned mods) { return uui_sidebar_key(w, key, mods); }
static void natural_op(const void *w, int *out_w, int *out_h) {
    uui_sidebar_natural_size((const struct uui_sidebar *)w, out_w, out_h);
    if (((const struct uui_sidebar *)w)->icons_only) return;   // a rail, not a list: no well
    if (out_w) *out_w += 2 * uui_well();
    if (out_h) *out_h += 2 * uui_well();
}
static void set_geometry_op(void *w, int x, int y, int rw, int rh) {
    struct uui_sidebar *s = w;
    if (s->icons_only) s->well = 0;
    else uui_well_take(&s->well, &x, &y, &rw, &rh);
    uui_sidebar_set_geometry(w, x, y, rw, rh);
}

// A sidebar with no ITEMS has nothing to navigate, so it is skipped in
// the tab order rather than being a stop that does nothing. Note it is
// items and not rows: a sidebar of nothing but headings is unreachable,
// which is correct and is the whole point of the distinction.
static void set_focused_op(void *w, int focused) {
    ((struct uui_sidebar *)w)->focused = focused;
}

static int accepts_focus_op(const void *w) {
    return first_item((const struct uui_sidebar *)w) >= 0;
}

static void sb_ops_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_sidebar *s = (const struct uui_sidebar *)w;
    *x = s->x - s->well; *y = s->y - s->well; *ow = s->w + 2 * s->well; *oh = s->h + 2 * s->well;
}

// THE ROW PITCH, THE COUNT AND THE SELECTION. A sidebar reports no
// per-row rect -- its rows are a uniform grid, so the pitch plus the
// strip's own bounds is the whole answer, and a test that had to guess
// the pitch would be re-deriving a font-derived number.
static void sb_describe(const void *w, const struct uui_describe *d) {
    const struct uui_sidebar *s = (const struct uui_sidebar *)w;
    uui_describe_int(d, "row_h", uui_sidebar_row_h(s));
    uui_describe_int(d, "rows", s->count);
    uui_describe_int(d, "top", s->top);
    uui_describe_int(d, "selected", s->selected);
    int ry;
    const char *text = tip_at(s, &ry);
    if (text && s->tip.shown) uui_describe_str(d, "tip", text);
}

const struct uui_widget_ops uui_sidebar_ops = {
    .draw = draw_op,
    .draw_overlay = overlay_op,
    .damage = damage_op,
    .accepts_focus = accepts_focus_op,
    .set_focused = set_focused_op,
    .hit = hit_op,
    .press = press_op,
    .motion = motion_op,
    .release = release_op,
    .wheel = wheel_op,
    .key = key_op,
    .natural_size = natural_op,
    .set_geometry = set_geometry_op,
    .bounds = sb_ops_bounds,
    .describe = sb_describe,
};
