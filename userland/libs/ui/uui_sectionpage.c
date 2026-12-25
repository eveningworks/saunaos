// uui_sectionpage -- a folder shown as a page of sections; see the header.
#include "ui/uui_sectionpage.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "ui/uui_route.h"        // UUI_NOWHERE
#include "media/icon_cache.h"
#include "media/uimg.h"
#include "keyboard.h"
#include <string.h>

// THE GEOMETRY, all of it from the font (the gaps through ugfx_px()), and
// worked out the same way for drawing, hit-testing and the keys.
struct geo {
    int ch;          // the session's line
    int m;           // the side margin
    int top;         // the title's top
    int title_h;     // the title face's line
    int cap_h;       // a caption and the gap under it
    int sec_gap;     // between one section's end and the next caption
    int tile_w, tile_h, gap, cols, icon;
    int row_h, thumb;
};

static int title_line(void) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_title());
    int h = ugfx_char_h();
    ugfx_set_font(was);
    return h;
}

static struct geo geo_of(int w) {
    struct geo g;
    g.ch = ugfx_char_h();
    g.m = g.ch + g.ch / 4;
    g.top = g.ch * 3 / 4;
    g.title_h = title_line();
    g.cap_h = g.ch + g.ch / 2;
    g.sec_gap = g.ch + g.ch / 4;
    g.gap = ugfx_px(10);
    g.icon = 2 * g.ch + g.ch / 4;
    g.tile_h = ugfx_px(10) + g.icon + ugfx_px(6) + 2 * (g.ch + ugfx_px(2)) + ugfx_px(6);
    // As many columns as tiles of the least width fit (a "Documents" and its
    // padding), then stretched so each row fills the width evenly, as the
    // grid's cells are -- never a strip left over at the right.
    int min_w = 6 * g.ch + g.ch / 2, inner = w - 2 * g.m;
    g.cols = (inner + g.gap) / (min_w + g.gap);
    if (g.cols < 1) g.cols = 1;
    g.tile_w = (inner - (g.cols - 1) * g.gap) / g.cols;
    if (g.tile_w < g.ch * 3) g.tile_w = g.ch * 3;
    g.row_h = g.ch * 5 / 2;
    g.thumb = 2 * g.ch;
    return g;
}

void uui_sectionpage_init(struct uui_sectionpage *p) {
    memset(p, 0, sizeof *p);
    uui_sectionpage_reset(p);
}

void uui_sectionpage_reset(struct uui_sectionpage *p) {
    uui_seek_reset(&p->seek);
    p->sel_sec = p->hov_sec = p->press_sec = p->last_sec = -1;
    p->sel_item = p->hov_item = p->press_item = p->last_item = -1;
}

static int has_title(const struct uui_sectionpage *p) { return p->title && p->title[0]; }

// The top of the first caption.
static int body_top(const struct uui_sectionpage *p, const struct geo *g) {
    return has_title(p) ? g->top + g->title_h + g->ch : g->top;
}

static int sec_rows(const struct uui_section_def *d, const struct geo *g) {
    return d->kind == UUI_SECTION_TILES ? (d->count + g->cols - 1) / g->cols : d->count;
}

static int sec_body_h(const struct uui_section_def *d, const struct geo *g) {
    int r = sec_rows(d, g);
    if (r <= 0) return 0;
    return d->kind == UUI_SECTION_TILES ? r * g->tile_h + (r - 1) * g->gap : r * g->row_h;
}

// Section `k`'s caption top; its items start a caption's height below.
static int sec_top(const struct uui_sectionpage *p, const struct geo *g, int k) {
    int y = body_top(p, g);
    for (int i = 0; i < k && i < p->nsec; i++)
        if (p->sec[i].count > 0) y += g->cap_h + sec_body_h(&p->sec[i], g) + g->sec_gap;
    return y;
}

int uui_sectionpage_tile_cols(const struct uui_sectionpage *p, int w) {
    (void)p;
    return geo_of(w).cols;
}

int uui_sectionpage_height(const struct uui_sectionpage *p, int w) {
    struct geo g = geo_of(w);
    int y = sec_top(p, &g, p->nsec);
    if (p->tail_caption) {
        y += g.cap_h;
        if (p->tail_empty_on && p->tail_empty) y += g.ch + g.ch;
    }
    return y;
}

static int valid(const struct uui_sectionpage *p, int sec, int item) {
    return sec >= 0 && sec < p->nsec && item >= 0 && item < p->sec[sec].count;
}

static int rect_g(const struct uui_sectionpage *p, const struct geo *g, int w, int sec, int item,
                  int *x, int *y, int *iw, int *ih) {
    if (!valid(p, sec, item)) return 0;
    int top = sec_top(p, g, sec) + g->cap_h;
    if (p->sec[sec].kind == UUI_SECTION_TILES) {
        *x = g->m + (item % g->cols) * (g->tile_w + g->gap);
        *y = top + (item / g->cols) * (g->tile_h + g->gap);
        *iw = g->tile_w;
        *ih = g->tile_h;
    } else {
        // The band a hover fills: a little wider than the row's content.
        int out = ugfx_px(6);
        *x = g->m - out;
        *y = top + item * g->row_h;
        *iw = w - 2 * g->m + 2 * out;
        *ih = g->row_h - ugfx_px(2);
    }
    return 1;
}

int uui_sectionpage_item_rect(const struct uui_sectionpage *p, int w, int sec, int item,
                              int *x, int *y, int *iw, int *ih) {
    struct geo g = geo_of(w);
    return rect_g(p, &g, w, sec, item, x, y, iw, ih);
}

int uui_sectionpage_label_rect(const struct uui_sectionpage *p, int w, int sec, int item,
                               int *x, int *y, int *lw, int *lh) {
    struct geo g = geo_of(w);
    int rx, ry, rw, rh;
    if (!rect_g(p, &g, w, sec, item, &rx, &ry, &rw, &rh) || p->sec[sec].kind != UUI_SECTION_TILES) return 0;
    *x = rx + ugfx_px(5);
    *y = ry + ugfx_px(10) + g.icon + ugfx_px(6);
    *lw = rw - ugfx_px(10);
    *lh = g.ch;
    return 1;
}

static int paint_g(const struct uui_sectionpage *p, const struct geo *g, int w, int sec, int item,
                   int *x, int *y, int *pw, int *ph) {
    if (!rect_g(p, g, w, sec, item, x, y, pw, ph)) return 0;
    if (p->sec[sec].kind == UUI_SECTION_ROWS) {
        // The row's pitch, from the hairline above it (the row before's,
        // which this one lit hides) to its own at the pitch's last line.
        *y -= 1;
        *ph = g->row_h + 1;
    }
    return 1;
}

int uui_sectionpage_paint_rect(const struct uui_sectionpage *p, int w, int sec, int item,
                               int *x, int *y, int *pw, int *ph) {
    struct geo g = geo_of(w);
    return paint_g(p, &g, w, sec, item, x, y, pw, ph);
}

int uui_sectionpage_item_at(const struct uui_sectionpage *p, int w, int x, int y, int *sec, int *item) {
    if (x == UUI_NOWHERE || y < 0) return 0;
    struct geo g = geo_of(w);
    for (int k = 0; k < p->nsec; k++) {
        const struct uui_section_def *d = &p->sec[k];
        if (d->count <= 0) continue;
        int top = sec_top(p, &g, k) + g.cap_h;
        if (y < top || y >= top + sec_body_h(d, &g)) continue;
        int i;
        if (d->kind == UUI_SECTION_TILES) {
            int lx = x - g.m, ly = y - top;
            if (lx < 0) return 0;
            int col = lx / (g.tile_w + g.gap), row = ly / (g.tile_h + g.gap);
            // The gaps between tiles are the page's, not a tile's.
            if (col >= g.cols || lx - col * (g.tile_w + g.gap) >= g.tile_w ||
                ly - row * (g.tile_h + g.gap) >= g.tile_h) return 0;
            i = row * g.cols + col;
        } else {
            int rx, ry, rw, rh;
            i = (y - top) / g.row_h;
            if (!rect_g(p, &g, w, k, i, &rx, &ry, &rw, &rh) || x < rx || x >= rx + rw) return 0;
        }
        if (i >= d->count) return 0;
        *sec = k;
        *item = i;
        return 1;
    }
    return 0;
}

int uui_sectionpage_count(const struct uui_sectionpage *p) {
    int n = 0;
    for (int k = 0; k < p->nsec; k++) n += p->sec[k].count > 0 ? p->sec[k].count : 0;
    return n;
}

int uui_sectionpage_flat(const struct uui_sectionpage *p, int sec, int item) {
    if (!valid(p, sec, item)) return -1;
    int n = 0;
    for (int k = 0; k < sec; k++) n += p->sec[k].count > 0 ? p->sec[k].count : 0;
    return n + item;
}

int uui_sectionpage_unflat(const struct uui_sectionpage *p, int flat, int *sec, int *item) {
    if (flat < 0) return 0;
    for (int k = 0; k < p->nsec; k++) {
        int c = p->sec[k].count > 0 ? p->sec[k].count : 0;
        if (flat < c) { *sec = k; *item = flat; return 1; }
        flat -= c;
    }
    return 0;
}

int uui_sectionpage_has_sel(const struct uui_sectionpage *p) { return valid(p, p->sel_sec, p->sel_item); }

int uui_sectionpage_select(struct uui_sectionpage *p, int sec, int item) {
    if (!valid(p, sec, item)) return 0;
    p->sel_sec = sec;
    p->sel_item = item;
    return 1;
}

static void unite(int *x0, int *y0, int *x1, int *y1, int x, int y, int w, int h) {
    if (*x1 <= *x0) { *x0 = x; *y0 = y; *x1 = x + w; *y1 = y + h; return; }
    if (x < *x0) *x0 = x;
    if (y < *y0) *y0 = y;
    if (x + w > *x1) *x1 = x + w;
    if (y + h > *y1) *y1 = y + h;
}

int uui_sectionpage_hover(struct uui_sectionpage *p, int w, int x, int y,
                          int *dx, int *dy, int *dw, int *dh) {
    int sec = -1, item = -1;
    if (!uui_sectionpage_item_at(p, w, x, y, &sec, &item)) sec = item = -1;
    if (sec == p->hov_sec && item == p->hov_item) return 0;
    struct geo g = geo_of(w);
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0, rx, ry, rw, rh;
    if (paint_g(p, &g, w, p->hov_sec, p->hov_item, &rx, &ry, &rw, &rh)) unite(&x0, &y0, &x1, &y1, rx, ry, rw, rh);
    if (paint_g(p, &g, w, sec, item, &rx, &ry, &rw, &rh)) unite(&x0, &y0, &x1, &y1, rx, ry, rw, rh);
    p->hov_sec = sec;
    p->hov_item = item;
    *dx = x0; *dy = y0; *dw = x1 - x0; *dh = y1 - y0;
    return 1;
}

int uui_sectionpage_key(struct uui_sectionpage *p, int w, int key) {
    int n = uui_sectionpage_count(p);
    int fwd = key == KEY_ARROW_DOWN || key == KEY_ARROW_RIGHT || key == '\t';
    if (n <= 0) return fwd ? UUI_SECTIONPAGE_PAST : 0;
    if (!uui_sectionpage_has_sel(p)) {
        if (!fwd && key != KEY_ARROW_UP && key != KEY_ARROW_LEFT && key != KEY_HOME) return 0;
        uui_sectionpage_unflat(p, 0, &p->sel_sec, &p->sel_item);
        return 1;
    }
    int sec = p->sel_sec, item = p->sel_item, flat = uui_sectionpage_flat(p, sec, item);
    const struct uui_section_def *d = &p->sec[sec];
    int to = -1;   // a flat index
    if (key == KEY_HOME) {
        to = 0;
    } else if (key == '\t') {
        int k = sec + 1;
        while (k < p->nsec && p->sec[k].count <= 0) k++;
        if (k >= p->nsec) return UUI_SECTIONPAGE_PAST;
        to = uui_sectionpage_flat(p, k, 0);
    } else if (key == KEY_ARROW_LEFT) {
        to = flat - 1;
    } else if (key == KEY_ARROW_RIGHT) {
        if (flat + 1 >= n) return UUI_SECTIONPAGE_PAST;
        to = flat + 1;
    } else if (key == KEY_ARROW_UP || key == KEY_ARROW_DOWN) {
        int cols = d->kind == UUI_SECTION_TILES ? geo_of(w).cols : 1;
        if (key == KEY_ARROW_UP) {
            // Up out of a tile's first row lands on the section before's last item.
            to = item - cols >= 0 ? flat - cols : flat - item - 1;
        } else if (item + cols < d->count) {
            to = flat + cols;
        } else if (item / cols < (d->count - 1) / cols) {
            to = flat - item + d->count - 1;   // the short last row's last tile
        } else {
            to = flat - item + d->count;       // the next section's first item
            if (to >= n) return UUI_SECTIONPAGE_PAST;
        }
    } else {
        return 0;
    }
    if (to < 0 || to == flat) return 0;
    return uui_sectionpage_unflat(p, to, &p->sel_sec, &p->sel_item);
}

// --- drawing ------------------------------------------------------------------

static void caption(struct ugfx_surface *s, int x, int y, int w, const char *text, uint32_t bg) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    ugfx_draw_string_elided(s, x, y, w, text, utheme_current()->text_muted, bg);
    ugfx_set_font(was);
}

// A selected item: the grid's soft fill with a 1px edge, the full accent
// when the view has the keyboard (uui_fileview's selected cell).
static void sel_fill(struct ugfx_surface *s, int x, int y, int w, int h, int focused, uint32_t fill) {
    if (uui_row_draw(s, x, y, w, h, UTHEME_WHITE, focused ? UUI_CHOSEN_FOCUSED : 1, 0)) return;
    uint32_t edge = focused ? UTHEME_ACCENT : ugfx_blend(UTHEME_WHITE, UTHEME_ACCENT, 130);
    uui_fill_round_rect(s, x, y, w, h, uui_select_radius(0), edge);
    uui_fill_round_rect(s, x + 1, y + 1, w - 2, h - 2, uui_select_radius(1), fill);
}

static void draw_art(struct ugfx_surface *s, const struct uui_sectionpage *p, int sec, int item,
                     int x, int y, int box) {
    const struct uimg *t = p->thumb ? p->thumb(p->ctx, sec, item, box) : 0;
    if (t) {
        int tx = x + (box - t->w) / 2, ty = y + (box - t->h) / 2;
        if (t->has_alpha) ugfx_blit_alpha(s, tx, ty, t->w, t->h, t->px, t->w);
        else ugfx_blit(s, tx, ty, t->w, t->h, t->px, t->w);
        return;
    }
    const char *name = p->icon ? p->icon(p->ctx, sec, item) : 0;
    const struct uimg *ic = icon_get(name ? name : "file", box);
    if (ic) ugfx_blit_alpha(s, x + (box - ic->w) / 2, y + (box - ic->h) / 2, ic->w, ic->h, ic->px, ic->w);
}

static void centred(struct ugfx_surface *s, int x, int y, int w, const char *text, uint32_t fg, uint32_t bg) {
    char line[160];
    ugfx_text_elide(line, sizeof line, text, w);
    int tw = ugfx_text_width(line);
    if (tw > w) tw = w;
    ugfx_draw_string_clipped(s, x + (w - tw) / 2, y, w, line, fg, bg);
}

// A staged cut's art, taken halfway to the ground (uui_fileview's ic_wash).
static void wash(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t bg) {
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++) ugfx_blend_pixel(s, xx, yy, bg, 128);
}

void uui_sectionpage_draw(struct ugfx_surface *s, const struct uui_sectionpage *p, int x, int y, int w,
                          uint32_t bg, int sel_live, int focused,
                          int (*lit)(const void *lit_ctx, int sec, int item), const void *lit_ctx) {
    struct geo g = geo_of(w);
    uint32_t page_fg = UTHEME_TEXT, page_muted = utheme_current()->text_muted, sel_bg = UTHEME_SELECTION;
    char buf[160];
    // Only what the clip lets through is worth asking for its words.
    int clip_y0 = -(1 << 30), clip_y1 = 1 << 30;
    {
        struct ugfx_clip c;
        ugfx_clip_save(s, &c);
        if (c.active) { clip_y0 = c.y0; clip_y1 = c.y1; }
    }
    int inner = w - 2 * g.m;
    if (has_title(p)) {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_title());
        int tw = ugfx_text_width(p->title);
        if (tw > inner) tw = inner;
        ugfx_draw_string_clipped(s, x + g.m, y + g.top, inner, p->title, page_fg, bg);
        ugfx_set_font(was);
        int nx = x + g.m + tw + g.ch * 3 / 4;
        if (p->note && p->note[0] && nx < x + g.m + inner)
            ugfx_draw_string_elided(s, nx, y + g.top + g.title_h - g.ch - g.ch / 8,
                                    x + g.m + inner - nx, p->note, page_muted, bg);
    }
    for (int k = 0; k < p->nsec; k++) {
        const struct uui_section_def *d = &p->sec[k];
        if (d->count <= 0) continue;
        int top = y + sec_top(p, &g, k);
        if (top > clip_y1) break;
        if (d->caption) caption(s, x + g.m, top, inner, d->caption, bg);
        if (top + g.cap_h + sec_body_h(d, &g) < clip_y0) continue;
        for (int i = 0; i < d->count; i++) {
            int rx, ry, rw, rh;
            rect_g(p, &g, w, k, i, &rx, &ry, &rw, &rh);
            rx += x;
            ry += y;
            if (ry > clip_y1) break;
            if (ry + rh < clip_y0) continue;
            int sel, hov, foc = focused, faded = 0;
            if (d->external) {
                int l = lit ? lit(lit_ctx, k, i) : 0;
                sel = (l & UUI_SECTIONPAGE_LIT_SEL) != 0;
                hov = (l & UUI_SECTIONPAGE_LIT_HOVER) != 0;
                foc = (l & UUI_SECTIONPAGE_LIT_FOCUS) != 0;
                faded = (l & UUI_SECTIONPAGE_LIT_FADED) != 0;
            } else {
                sel = sel_live && k == p->sel_sec && i == p->sel_item;
                hov = k == p->hov_sec && i == p->hov_item;
            }
            uint32_t fg = sel ? utheme_on_selection(page_fg) : page_fg;
            uint32_t muted = sel ? utheme_on_selection(page_muted) : page_muted;
            if (d->kind == UUI_SECTION_TILES) {
                uint32_t face = ugfx_blend(bg, page_fg, 10), ground = face;
                if (sel) {
                    sel_fill(s, rx, ry, rw, rh, foc, sel_bg);
                    ground = sel_bg;
                } else {
                    // SELECTION OUTRANKS HOVER; a hover is the quiet fill a shade on.
                    if (hov) ground = uui_state_bg(face, UUI_STATE_HOVER);
                    int r = 2 * uui_control_radius(0);
                    uui_fill_round_rect(s, rx, ry, rw, rh, r, UTHEME_SEPARATOR);
                    uui_fill_round_rect(s, rx + 1, ry + 1, rw - 2, rh - 2, r > 1 ? r - 1 : 0, ground);
                }
                draw_art(s, p, k, i, rx + (rw - g.icon) / 2, ry + ugfx_px(10), g.icon);
                if (faded) wash(s, rx + (rw - g.icon) / 2, ry + ugfx_px(10), g.icon, g.icon, ground);
                int ty = ry + ugfx_px(10) + g.icon + ugfx_px(6);
                p->text(p->ctx, k, i, 0, buf, sizeof buf);
                centred(s, rx + ugfx_px(5), ty, rw - ugfx_px(10), buf, fg, ground);
                buf[0] = '\0';
                p->text(p->ctx, k, i, 1, buf, sizeof buf);
                centred(s, rx + ugfx_px(5), ty + g.ch + ugfx_px(2), rw - ugfx_px(10), buf, muted, ground);
            } else {
                uint32_t ground = bg;
                if (sel) {
                    sel_fill(s, rx, ry, rw, rh, foc, sel_bg);
                    ground = sel_bg;
                } else if (hov) {
                    ground = uui_state_bg(bg, UUI_STATE_HOVER);
                    uui_fill_round_rect(s, rx, ry, rw, rh, uui_select_radius(0), ground);
                }
                int cx = x + g.m, cy = ry + (rh - g.ch) / 2, rw_ = inner;
                draw_art(s, p, k, i, cx, ry + (rh - g.thumb) / 2, g.thumb);
                int name_x = cx + g.thumb + g.ch * 3 / 4;
                int c1 = cx + rw_ * 38 / 100, c2 = cx + rw_ * 60 / 100, end = cx + rw_ - g.ch / 2;
                if (c1 < name_x + 4 * g.ch) c1 = name_x + 4 * g.ch;
                // The right-aligned cell first: the others stop short of it.
                buf[0] = '\0';
                p->text(p->ctx, k, i, 3, buf, sizeof buf);
                int sw = ugfx_text_width(buf), sx = end - sw;
                if (buf[0] && sx > c1) ugfx_draw_string_clipped(s, sx, cy, sw, buf, muted, ground);
                else sx = end;
                int gap = g.ch;
                p->text(p->ctx, k, i, 0, buf, sizeof buf);
                ugfx_draw_string_elided(s, name_x, cy, (c1 < sx ? c1 : sx) - gap - name_x, buf, fg, ground);
                if (c1 + gap < sx) {
                    buf[0] = '\0';
                    p->text(p->ctx, k, i, 1, buf, sizeof buf);
                    ugfx_draw_string_elided(s, c1, cy, (c2 < sx ? c2 : sx) - gap - c1, buf, muted, ground);
                }
                if (c2 + 2 * gap < sx) {
                    buf[0] = '\0';
                    p->text(p->ctx, k, i, 2, buf, sizeof buf);
                    ugfx_draw_string_elided(s, c2, cy, sx - gap - c2, buf, muted, ground);
                }
                // An inset hairline between two rows, unless either is lit.
                int next_lit = (sel_live && k == p->sel_sec && i + 1 == p->sel_item) ||
                               (k == p->hov_sec && i + 1 == p->hov_item);
                if (i + 1 < d->count && !sel && !hov && !next_lit)
                    ugfx_fill_rect(s, name_x, ry + g.row_h - 1, cx + rw_ - name_x, 1, UTHEME_SEPARATOR);
            }
        }
    }
    if (p->tail_caption) {
        int top = y + sec_top(p, &g, p->nsec);
        caption(s, x + g.m, top, inner, p->tail_caption, bg);
        if (p->tail_empty_on && p->tail_empty)
            ugfx_draw_string_elided(s, x + g.m, top + g.cap_h + g.ch / 4, inner, p->tail_empty, page_muted, bg);
    }
}
