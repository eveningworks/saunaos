// uui_fileview's desktop mode: the icons where the person put them, over a
// picture. See ui/uui_fileview_desk.h; uui_fileview.c keeps the listing, the
// selection and the session, uui_fileview_internal.h is the glue.
//
// EVERY CHANGE SAYS WHAT IT CHANGED (fv_damage()), a held drag's too: this view
// is as big as the screen and drawn twice for its alpha, so a repaint of all of
// it on each motion is what a person would feel.
#include "ui/uui_fileview_internal.h"
#include "ui/uui_fileview_desk.h"
#include "ui/uui_label.h"
#include "ui/uui_primitives.h"
#include "ui/uui_route.h"
#include "ui/uui_table.h"
#include "base/icon_grid.h"
#include "base/ugrow.h"
#include "base/ulog.h"
#include "base/upath.h"
#include "media/icon_cache.h"
#include "media/uimg.h"
#include "keyboard.h"
#include <stdlib.h>
#include <string.h>

#define LABEL_LINES 2
// The column's pitch, in ordinary characters: "Control Panel" is thirteen.
// FIXED, not the longest caption's, which one long name would widen for all.
#define LABEL_CHARS 13
#define MARGIN 16

// --- where things are ---------------------------------------------------------

static int px_of(const struct uui_fileview *fv) { return fv->icon_px > 0 ? fv->icon_px : 48; }
static int line_h(void) { return ugfx_char_h() + 1; }
static int label_h(void) { return LABEL_LINES * line_h(); }
static int row_h(const struct uui_fileview *fv) { return px_of(fv) + 4 + label_h() + 10; }

static int col_w(const struct uui_fileview *fv) {
    int per = ugfx_char_advance('n');   // a PITCH for text nobody has seen: not the face's widest
    if (per <= 0) per = ugfx_char_w();
    int w = LABEL_CHARS * per + 8, least = px_of(fv) + 8;
    return w < least ? least : w;
}

static int rows_of(const struct uui_fileview *fv) {
    int n = (fv->table.h - MARGIN) / row_h(fv);
    return n < 1 ? 1 : n;
}

// STRETCHED to share out what whole columns and rows leave over (Plasma's
// folder view), so none of it is a gap past the last column. The COUNTS are the
// natural pitch's: a saved cell means the same one at a given size.
static struct icon_grid grid_of(const struct uui_fileview *fv) {
    const struct uui_table *t = &fv->table;
    int w = t->w - 2 * MARGIN, h = t->h - MARGIN;
    struct icon_grid g = { .origin_x = t->x + MARGIN, .origin_y = t->y + MARGIN };
    g.cols = w / col_w(fv);
    if (g.cols < 1) g.cols = 1;
    g.cell_w = w / g.cols;
    if (g.cell_w < col_w(fv)) g.cell_w = col_w(fv);
    g.cell_h = h / rows_of(fv);
    if (g.cell_h < row_h(fv)) g.cell_h = row_h(fv);
    return g;
}

static int pad_of(const struct uui_fileview *fv, const struct icon_grid *g) { return (g->cell_w - col_w(fv)) / 2; }

// Row's cell on the screen; 0 when it has none.
static int cell_xy(const struct uui_fileview *fv, const struct icon_grid *g, int row, int *x, int *y) {
    const struct icon_place *p = &fv->desk->place;
    if (row < 0 || row >= p->n || p->at[row].col < 0) return 0;
    icon_grid_cell_rect(g, p->at[row].col, p->at[row].row, x, y);
    return 1;
}

int uui_fileview_desk_box(const struct uui_fileview *fv, int row, int *x, int *y, int *w, int *h) {
    if (!fv->desk || fv->mode != UUI_FILEVIEW_DESK) return 0;
    struct icon_grid g = grid_of(fv);
    if (!cell_xy(fv, &g, row, x, y)) return 0;
    *x += pad_of(fv, &g) + (col_w(fv) - px_of(fv)) / 2;
    *w = px_of(fv);
    *h = px_of(fv) + 4 + label_h();
    return 1;
}

// THE HIGHLIGHT, and so everything an item draws: what is painted and what is
// damaged are this one rect, for a cell at (x, y). A frame round a thumbnail
// and a caption's shadow stay inside it.
static void lit_rect(const struct uui_fileview *fv, const struct icon_grid *g, int x, int y, struct ugfx_clip *r) {
    r->x0 = x + 2 + pad_of(fv, g);
    r->y0 = y - 4;
    r->x1 = r->x0 + col_w(fv) - 4;
    r->y1 = r->y0 + px_of(fv) + 4 + label_h() + 6;
}

static void damage_at(struct uui_fileview *fv, int row, int dx, int dy) {
    struct icon_grid g = grid_of(fv);
    int x, y;
    struct ugfx_clip r;
    if (!cell_xy(fv, &g, row, &x, &y)) return;
    lit_rect(fv, &g, x + dx, y + dy, &r);
    // The rename field is as wide, and one line may reach below.
    fv_damage(fv, r.x0 - 2, r.y0, r.x1 - r.x0 + 4, r.y1 - r.y0 + 2);
}

static int lit(const struct uui_fileview *fv, int row) {
    return row == fv->table.selected || uui_fileview_is_marked(fv, row);
}

static void damage_lit(struct uui_fileview *fv, int dx, int dy) {
    for (int i = 0; i < fv->count; i++)
        if (lit(fv, i)) damage_at(fv, i, dx, dy);
}

static void item_of(const struct uui_fileview *fv, int row, struct uui_desk_item *it) {
    memset(it, 0, sizeof *it);
    if (fv->desk->item) fv->desk->item(fv->desk->ctx, row, fv_entry(fv, row), it);
}

// --- the cells ------------------------------------------------------------------

static void save(struct uui_fileview *fv, int row) {
    struct uui_fileview_desk *d = fv->desk;
    const struct ulist_entry *e = fv_entry(fv, row);
    if (e && !d->auto_arrange && d->save_cell && d->place.at[row].col >= 0)
        d->save_cell(d->ctx, e->name, d->place.at[row]);
}

// An insertion sort by `before`: a desktop holds dozens, a few hundred at most.
static void order_rows(struct uui_fileview_desk *d, int *row, int n) {
    for (int i = 1; d->before && i < n; i++) {
        int r = row[i], j = i;
        for (; j > 0 && d->before(d->ctx, r, row[j - 1]); j--) row[j] = row[j - 1];
        row[j] = r;
    }
}

static void lay(struct uui_fileview *fv, int fresh) {
    struct uui_fileview_desk *d = fv->desk;
    int n = fv->count, shown = 0;
    d->carry = d->over = 0;
    fv->table.hovered = -1;   // a row of the list that was: another file now
    fv->dmg_all = 1;
    if (!icon_place_begin(&d->place, n, grid_of(fv).cols, rows_of(fv)) || !UGROW(d->scratch, d->scratch_cap, n + 1)) {
        ulogf("uui_fileview: out of memory placing %d icons\n", n);
        return;
    }
    for (int view = 0; view < n; view++) {
        int row = uui_table_source_row(&fv->table, view);
        const struct ulist_entry *e = fv_entry(fv, row);
        struct uui_desk_item it;
        struct icon_cell c;
        if (!e) continue;
        item_of(fv, row, &it);
        if (it.hidden) continue;
        d->scratch[shown++] = row;
        if (!fresh && !d->auto_arrange && d->load_cell && d->load_cell(d->ctx, e->name, &c))
            icon_place_put(&d->place, row, c.col, c.row);
    }
    order_rows(d, d->scratch, shown);
    icon_place_rest(&d->place, d->scratch, shown);
    // WHAT IS HIDDEN IS NOT SELECTED: the keys would act on it unseen.
    for (int i = 0; i < n; i++) {
        if (d->place.at[i].col >= 0) continue;
        if (uui_fileview_is_marked(fv, i)) uui_fileview_toggle_mark(fv, i);
        if (fv->table.selected == i) fv->table.selected = -1;
    }
}

void dk_listed(struct uui_fileview *fv) { if (fv->desk) lay(fv, 0); }

void uui_fileview_desk_relay(struct uui_fileview *fv) { dk_listed(fv); }

void uui_fileview_desk_resort(struct uui_fileview *fv) {
    if (!fv->desk) return;
    lay(fv, 1);
    for (int i = 0; i < fv->desk->place.n; i++) save(fv, i);
}

void uui_fileview_desk_free(struct uui_fileview_desk *d) {
    icon_place_free(&d->place);
    free(d->scratch);
    d->scratch = 0;
    d->scratch_cap = 0;
}

// --- drawing ----------------------------------------------------------------------

// Caption line `n` of what is left at `rest`: into `out`, `*w` its width, and
// where the next starts. The last one there is room for ends in ".." when the
// name runs on -- two dots, not an ellipsis the bitmap font does not have.
static const char *caption_line(const char *rest, int n, int max_w, char *out, int cap, int *w) {
    rest = uui_label_wrap_name(rest, max_w, out, cap);
    *w = ugfx_text_width(out);
    if (*w > max_w) *w = max_w;
    return n == LABEL_LINES - 1 && *rest ? 0 : rest;
}

// White, and shadowed: no one ink reads on every picture.
static void draw_caption(struct ugfx_surface *s, int left, int y, int max_w, const char *name, int underline) {
    uint32_t fg = ugfx_rgb(255, 255, 255);
    char line[64];
    const char *rest = name;
    for (int n = 0; n < LABEL_LINES && rest && *rest; n++, y += line_h()) {
        int w;
        rest = caption_line(rest, n, max_w, line, sizeof line, &w);
        int dots = rest ? 0 : ugfx_text_width("..");
        if (dots && w > max_w - dots) w = max_w - dots;
        int x = left + (max_w - w - dots) / 2;
        ugfx_draw_string_clipped_shadowed(s, x, y, dots ? max_w - dots : max_w, line, fg);
        if (dots) ugfx_draw_string_clipped_shadowed(s, x + w, y, dots, "..", fg);
        if (underline) ugfx_fill_rect(s, x, y + ugfx_char_h() - 1, w + dots, 1, fg);
    }
}

static void fill_op(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t c, uint8_t op) {
    if (op == 255) { ugfx_fill_rect(s, x, y, w, h, c); return; }
    for (int r = 0; r < h; r++) ugfx_blend_hspan(s, x, y + r, w, c, 0, op);
}

// A photograph laid on the desktop, in a thin white frame; a video with a play mark.
static void draw_thumb(struct ugfx_surface *s, const struct uimg *t, int x, int y, int px, int video, uint8_t op) {
    int tx = x + (px - t->w) / 2, ty = y + (px - t->h) / 2;
    fill_op(s, tx - 2, ty - 1, t->w + 4, t->h + 4, ugfx_rgb(0, 0, 0), op);
    fill_op(s, tx - 2, ty - 2, t->w + 4, t->h + 4, ugfx_rgb(255, 255, 255), op);
    ugfx_blit_alpha_faded(s, tx, ty, t->w, t->h, t->px, t->w, op);
    if (!video) return;
    int r = px / 7, cx = tx + t->w / 2, cy = ty + t->h / 2;
    ugfx_fill_circle(s, cx, cy, r, ugfx_rgb(20, 22, 28));
    int pts_x[3] = { cx - r / 3, cx - r / 3, cx + r / 2 };
    int pts_y[3] = { cy - r / 2, cy + r / 2, cy };
    ugfx_fill_polygon(s, pts_x, pts_y, 3, ugfx_rgb(255, 255, 255));
}

static void draw_peeks(struct ugfx_surface *s, const struct uui_desk_item *it, int x, int y, int px, uint8_t op) {
    for (int k = 0; k < 2; k++) {
        const struct uimg *t = it->peek[k];
        if (!t || !t->px) continue;
        int tx = x + px / 2 - t->w / 2 + (k ? px / 6 : -px / 8);
        int ty = y + px / 2 - t->h / 3 + (k ? px / 12 : 0);
        fill_op(s, tx - 1, ty - 1, t->w + 2, t->h + 2, ugfx_rgb(255, 255, 255), op);
        ugfx_blit_alpha_faded(s, tx, ty, t->w, t->h, t->px, t->w, op);
    }
}

static int renames(const struct uui_fileview *fv, const struct ulist_entry *e) {
    return fv->renaming && fv->rename_from && !strcmp(fv->rename_from, e->name);
}

// `carried`: under the pointer, off its cell. THEN IT IS SEEN THROUGH, and over
// something that answers the drop it has no caption, or the two names are drawn
// on each other and neither is read.
static void draw_item(struct ugfx_surface *s, const struct uui_fileview *fv, const struct icon_grid *g,
                      int row, int dx, int dy, int carried) {
    const struct ulist_entry *e = fv_entry(fv, row);
    int x, y, px = px_of(fv);
    struct ugfx_clip r, c;
    if (!e || !cell_xy(fv, g, row, &x, &y)) return;
    x += dx;
    y += dy;
    lit_rect(fv, g, x, y, &r);
    // Composed before a clip discards it, so the clip is asked first.
    ugfx_clip_save(s, &c);
    if (c.active && (r.x0 - 2 >= c.x1 || r.x1 + 2 <= c.x0 || r.y0 >= c.y1 || r.y1 + 2 <= c.y0)) return;

    struct uui_desk_item it;
    item_of(fv, row, &it);
    char shown[ULIST_NAME_MAX];
    fv_display_name(fv, e, shown, sizeof shown);
    const char *name = it.label ? it.label : shown;

    int selected = lit(fv, row), target = row == fv->drop_row;
    int hovered = row == fv->table.hovered && !fv->desk->carry;
    if (!carried && (selected || hovered || target)) {
        // GLASS, Windows 11's: white laid over the picture, which shows through.
        uint8_t fill = target ? 80 : selected ? (hovered ? 72 : 56) : 28;
        uint8_t edge = target ? 200 : selected ? (hovered ? 160 : 140) : 28;
        uui_glass_round_rect(s, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0, ugfx_char_h() / 2,
                             ugfx_rgb(255, 255, 255), fill, edge);
    }

    int left = x + pad_of(fv, g), ix = left + (col_w(fv) - px) / 2;
    uint8_t op = carried ? 160 : fv_faded(fv, row) ? 128 : 255;
    const char *art = it.icon ? it.icon : fv_icon_name(fv, e);
    const struct uimg *ico = it.thumb && it.thumb->px ? 0 : icon_get(art, px);
    if (it.thumb && it.thumb->px) {
        draw_thumb(s, it.thumb, ix, y, px, it.video, op);
    } else if (ico) {
        ugfx_blit_alpha_faded(s, ix, y, ico->w, ico->h, ico->px, ico->w, op);
        draw_peeks(s, &it, ix, y, px, op);
    } else {
        uint32_t tile = ugfx_rgb(60, 90, 130), ink = ugfx_rgb(230, 230, 235);
        char initial[2] = { it.glyph ? it.glyph : name[0], 0 };
        ugfx_fill_rect(s, ix, y, px, px, tile);
        ugfx_draw_rect(s, ix, y, px, px, ink);
        ugfx_draw_string(s, ix + (px - ugfx_text_width(initial)) / 2, y + (px - ugfx_char_h()) / 2, initial, ink, tile);
    }
    if (!renames(fv, e) && !(carried && fv->drop_row >= 0))
        draw_caption(s, left + 2, y + px + 4, col_w(fv) - 4, name, fv->single_click && hovered);
}

int uui_fileview_desk_lines(const struct uui_fileview *fv, int row) {
    const struct ulist_entry *e = fv_entry(fv, row);
    if (!e || !fv->desk) return 0;
    struct uui_desk_item it;
    item_of(fv, row, &it);
    char shown[ULIST_NAME_MAX], line[64];
    fv_display_name(fv, e, shown, sizeof shown);
    int n = 0, w;
    for (const char *rest = it.label ? it.label : shown; n < LABEL_LINES && rest && *rest; n++)
        rest = caption_line(rest, n, col_w(fv) - 4, line, sizeof line, &w);
    return n;
}

void dk_draw(struct ugfx_surface *s, const struct uui_fileview *fv) {
    const struct uui_table *t = &fv->table;
    if (!fv->desk) return;
    struct ugfx_clip was;
    ugfx_clip_save(s, &was);
    ugfx_clip_intersect(s, t->x, t->y, t->w, t->h);
    struct icon_grid g = grid_of(fv);
    int moving = fv->desk->carry && fv->desk->over;
    for (int i = 0; i < fv->count; i++)
        if (!moving || !lit(fv, i)) draw_item(s, fv, &g, i, 0, 0, 0);
    // WHAT IS CARRIED, over the rest, in the formation it stood in.
    for (int i = 0; moving && i < fv->count; i++)
        if (lit(fv, i)) draw_item(s, fv, &g, i, fv->desk->dx, fv->desk->dy, 1);
    int bx, by, bw, bh;
    if (rb_rect(&fv->band, &bx, &by, &bw, &bh))
        uui_glass_round_rect(s, bx, by, bw, bh, 0, ugfx_rgb(255, 255, 255), 40, 200);
    ugfx_clip_restore(s, &was);
}

const char *dk_rename_label(const struct uui_fileview *fv, int row) {
    struct uui_desk_item it;
    if (!fv->desk || !fv_entry(fv, row)) return 0;
    item_of(fv, row, &it);
    return it.label;
}

int dk_rename_rect(const struct uui_fileview *fv, int row, int *x, int *y, int *w, int *h) {
    struct icon_grid g = grid_of(fv);
    if (!fv->desk || !cell_xy(fv, &g, row, x, y)) return 0;
    *x += 2 + pad_of(fv, &g);
    *y += px_of(fv) + 2;
    *w = col_w(fv) - 4;
    *h = ugfx_char_h() + 6;
    return 1;
}

// --- the pointer -------------------------------------------------------------------

int dk_hit(const struct uui_fileview *fv, int cx, int cy) {
    // The LAST drawn is the one on top, should two ever share a cell.
    for (int i = fv->count - 1; i >= 0; i--) {
        int x, y, w, h;
        if (uui_fileview_desk_box(fv, i, &x, &y, &w, &h) && uui_hit(x, y, w, h, cx, cy)) return i;
    }
    return -1;
}

int dk_hover(struct uui_fileview *fv, int cx, int cy) {
    int row = cx == UUI_NOWHERE ? -1 : dk_hit(fv, cx, cy);
    if (row == fv->table.hovered) return 0;
    damage_at(fv, fv->table.hovered, 0, 0);
    damage_at(fv, row, 0, 0);
    fv->table.hovered = row;
    return 1;
}

int dk_press(struct uui_fileview *fv, int cx, int cy, unsigned mods) {
    struct uui_fileview_desk *d = fv->desk;
    if (!d || !uui_hit(fv->table.x, fv->table.y, fv->table.w, fv->table.h, cx, cy)) return 0;
    fv->press_row = -1;
    fv->deferred_clear = 0;
    d->press_x = cx;
    d->press_y = cy;
    d->carry = d->over = 0;
    int row = dk_hit(fv, cx, cy), prev = fv->table.selected;
    // Shift adds, as Ctrl does: "everything between these two" says nothing of
    // icons that stand anywhere.
    if (mods & KEY_MOD_SHIFT) mods = (mods & ~(unsigned)KEY_MOD_SHIFT) | KEY_MOD_CTRL;
    damage_lit(fv, 0, 0);
    if (row < 0) {
        // A BAND THAT ADDS starts from what is selected, which it must know of.
        rb_clear(&fv->band);
        if (mods & KEY_MOD_CTRL) {
            if (prev >= 0 && !uui_fileview_is_marked(fv, prev)) uui_fileview_toggle_mark(fv, prev);
            for (int i = 0; i < fv->count; i++)
                if (uui_fileview_is_marked(fv, i)) rb_select(&fv->band, i, 1);
        }
        fv_empty_press(fv, cx, cy, mods);
        fv->last_click_row = -1;
        return 1;
    }
    fv->press_row = row;
    fv->table.selected = row;
    fv_press_mods(fv, prev, row, mods);
    // Ctrl took it out of the set: it is not the selection either.
    if ((mods & KEY_MOD_CTRL) && !uui_fileview_is_marked(fv, row)) fv->table.selected = -1;
    damage_lit(fv, 0, 0);
    if (mods & KEY_MOD_CTRL) fv->last_click_row = -1;
    else if (fv_press_double(fv, row)) return 1;
    if (prev != fv->table.selected) fv_report_select(fv);
    return 1;
}

static int band_count(void *ctx) { return ((const struct uui_fileview *)ctx)->count; }
static void band_rect(void *ctx, int i, int *x, int *y, int *w, int *h) {
    if (!uui_fileview_desk_box((const struct uui_fileview *)ctx, i, x, y, w, h)) {
        *x = *y = -32768;   // nowhere a band reaches
        *w = *h = 0;
    }
}

static void damage_band(struct uui_fileview *fv) {
    int x, y, w, h;
    if (rb_rect(&fv->band, &x, &y, &w, &h)) fv_damage(fv, x - 1, y - 1, w + 2, h + 2);
}

int dk_drag(struct uui_fileview *fv, int cx, int cy) {
    if (!fv->band.armed) return 0;
    struct rb_ops ops = { band_count, band_rect };
    damage_band(fv);
    rb_motion(&fv->band, cx, cy, &ops, fv);
    damage_band(fv);
    for (int i = 0; i < fv->count; i++)
        if (rb_is_selected(&fv->band, i) != uui_fileview_is_marked(fv, i)) {
            uui_fileview_toggle_mark(fv, i);
            damage_at(fv, i, 0, 0);
        }
    return 1;
}

void dk_release(struct uui_fileview *fv) {
    if (!fv->band.armed) return;
    damage_band(fv);
    rb_end(&fv->band);
}

// --- the keyboard ------------------------------------------------------------------

// The nearest icon that way, one off to the side counting as farther (Explorer's
// arrows on a desktop). With none selected, the first.
static int step(const struct uui_fileview *fv, int dc, int dr) {
    const struct icon_place *p = &fv->desk->place;
    int from = fv->table.selected, best = -1;
    long least = 0;
    for (int i = 0; i < p->n; i++) {
        if (i == from || p->at[i].col < 0) continue;
        long along, aside, far;
        if (from < 0 || from >= p->n) {
            far = p->at[i].col * 10000L + p->at[i].row;
        } else {
            int c = p->at[i].col - p->at[from].col, r = p->at[i].row - p->at[from].row;
            along = dc ? c * dc : r * dr;
            aside = labs((long)(dc ? r : c));
            if (along <= 0) continue;
            far = along + 3 * aside;
        }
        if (best < 0 || far < least) { best = i; least = far; }
    }
    return best;
}

int dk_key(struct uui_fileview *fv, int key) {
    int to = -1;
    if (!fv->desk) return 0;
    switch (key) {
    case KEY_ARROW_LEFT:  to = step(fv, -1, 0); break;
    case KEY_ARROW_RIGHT: to = step(fv, 1, 0); break;
    case KEY_ARROW_UP:    to = step(fv, 0, -1); break;
    case KEY_ARROW_DOWN:  to = step(fv, 0, 1); break;
    case KEY_HOME: case KEY_END: case KEY_PAGE_UP: case KEY_PAGE_DOWN: return 0;
    default: {
        damage_lit(fv, 0, 0);
        int was = fv->table.selected;
        int took = uui_table_key(&fv->table, key);   // a letter: the table's type-ahead
        // NOT TO ONE THAT IS HIDDEN, which a Delete would then be about.
        if (took && fv->table.selected >= 0 && fv->desk->place.at[fv->table.selected].col < 0) {
            fv->table.selected = was;
            took = 0;
        }
        damage_lit(fv, 0, 0);
        if (took) fv_report_select(fv);
        return took;
    }
    }
    if (to < 0) return 0;
    damage_lit(fv, 0, 0);
    uui_fileview_clear_marks(fv);
    fv->table.selected = fv->anchor = to;
    damage_lit(fv, 0, 0);
    fv_report_select(fv);
    return 1;
}

// --- a drag --------------------------------------------------------------------------

// What is carried has moved to (dx, dy) off its cells, or left the view.
static void carry_to(struct uui_fileview *fv, int over, int dx, int dy) {
    struct uui_fileview_desk *d = fv->desk;
    if (d->over == over && d->dx == dx && d->dy == dy) return;
    damage_lit(fv, d->over ? d->dx : 0, d->over ? d->dy : 0);
    d->over = over;
    d->dx = over ? dx : 0;
    d->dy = over ? dy : 0;
    damage_lit(fv, d->dx, d->dy);
}

void dk_carry(struct uui_fileview *fv, int on) {
    if (!fv->desk) return;
    if (!on) carry_to(fv, 0, 0, 0);
    fv->desk->carry = on;
}

int dk_drag_over(struct uui_fileview *fv, int cx, int cy, const struct uui_drag *dg) {
    struct uui_fileview_desk *d = fv->desk;
    int was = fv->drop_row, mine = d && d->carry && dg->source == fv;
    if (!d || dg->kind != UUI_DRAG_FILES) return 0;
    d->says[0] = 0;
    d->refused = 0;
    if (cx == UUI_NOWHERE) {
        damage_at(fv, was, 0, 0);
        fv->drop_row = -2;
        if (mine) carry_to(fv, 0, 0, 0);
        return 0;
    }
    if (mine) carry_to(fv, 1, cx - d->press_x, cy - d->press_y);
    int row = dk_hit(fv, cx, cy);
    if (row >= 0 && mine && lit(fv, row)) row = -1;   // its own empty place
    const struct ulist_entry *e = row >= 0 ? fv_entry(fv, row) : 0;
    // ASKED OF THE CALLER FIRST: a launcher is a folder's entry like any other.
    int t = e && d->takes ? d->takes(d->ctx, row, dg, d->says, sizeof d->says) : 0;
    int takes = e && (t > 0 || e->is_dir);
    d->refused = !takes && t < 0;
    if (!takes && !d->refused) d->says[0] = 0;
    char *target = takes ? fv_entry_path(fv, e) : strdup(fv_dir(fv));
    // Files of this very folder, from another window: nothing to do.
    int ok = target && !d->refused && (takes || mine || strcmp(fv_dir(fv), dg->dir) != 0);
    int now = d->refused ? row : !ok ? -2 : takes ? row : -1;
    if (now != was) {
        damage_at(fv, was, 0, 0);
        damage_at(fv, now, 0, 0);
        fv->drop_row = now;
    }
    if (ok) {
        free(fv->drop_target);
        fv->drop_target = target;
    } else {
        free(target);
    }
    return ok;
}

const char *dk_drop_says(const struct uui_fileview *fv) {
    return fv->desk && fv->desk->says[0] ? fv->desk->says : 0;
}

// ON THE BARE DESKTOP, what is carried from here is MOVED TO OTHER CELLS and
// nothing is dropped: 0, and the app hears of no drop. 1 for one it must act on.
int dk_drop(struct uui_fileview *fv, int cx, int cy, const struct uui_drag *dg) {
    struct uui_fileview_desk *d = fv->desk;
    int on = fv->drop_row;
    if (!d || on == -2) return 0;
    damage_at(fv, on, 0, 0);
    fv->drop_row = -2;
    if (d->refused) {   // back to its cell, not into the next free one
        d->refused = 0;
        d->says[0] = 0;
        carry_to(fv, 0, 0, 0);
        return 0;
    }
    if (!d->carry || dg->source != fv) return 1;
    int dx = cx - d->press_x, dy = cy - d->press_y, x, y;
    carry_to(fv, 0, 0, 0);
    if (on >= 0) return 1;

    struct icon_grid g = grid_of(fv);
    int row = fv->press_row, n = 0, col, r;
    d->place.cols = g.cols;   // as they are NOW: a new font moves them with no reload
    d->place.rows = rows_of(fv);
    if (!cell_xy(fv, &g, row, &x, &y)) return 0;
    struct icon_cell from = d->place.at[row];
    icon_grid_nearest_cell(&g, x + dx, y + dy, &col, &r);
    damage_lit(fv, 0, 0);
    if (fv->mark_count > 1) {
        for (int i = 0; i < fv->count && n < d->scratch_cap; i++)
            if (lit(fv, i)) d->scratch[n++] = i;
        icon_place_drop_set(&d->place, d->scratch, n, col - from.col, r - from.row);
        for (int k = 0; k < n; k++) save(fv, d->scratch[k]);
    } else if (icon_place_drop(&d->place, row, col, r, 1)) {
        save(fv, row);
    }
    if (d->auto_arrange) lay(fv, 0);   // back into its place in the order
    damage_lit(fv, 0, 0);
    return 0;
}
