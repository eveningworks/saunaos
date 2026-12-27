// A grid of equal cells (ui/uui_grid.h).
#include "ui/uui_grid.h"
#include "ui/uui_primitives.h"
#include "ui/uui_scrollbar.h"
#include "ui/utheme.h"
#include "rt/sys.h"
#include "base/udclick.h"
#include "keyboard.h"
#include "win_proto.h"

#include <string.h>

// The theme's when the app left it unset, looked up per paint
// (ui/utheme.h's UUI_COLOR), so a theme switch reaches it.
uint32_t uui_grid_c_bg(const struct uui_grid *g) { return UUI_COLOR(g->bg, UTHEME_WHITE); }


void uui_grid_init(struct uui_grid *g, int cell_w, int cell_h) {
    memset(g, 0, sizeof *g);
    g->cell_w = cell_w > 0 ? cell_w : 32;
    g->cell_h = cell_h > 0 ? cell_h : 32;
    g->selected = g->hot = g->armed = g->activated = g->last_click = -1;
    g->bg = UUI_COLOR_UNSET;
}

static int bar_w(void) { return uui_scrollbar_overlay_width(); }

int uui_grid_columns(const struct uui_grid *g) {
    int c = (g->w - bar_w()) / g->cell_w;
    return c > 0 ? c : 1;
}

// The cell pitch after widening: the leftover shared between columns.
int uui_grid_cell_width(const struct uui_grid *g) { return (g->w - bar_w()) / uui_grid_columns(g); }
static int pitch_x(const struct uui_grid *g) { return uui_grid_cell_width(g); }

// --- the sections: one with no heading when the caller gave none ---------------------------------------------

struct heads { int big, small; };            // a heading's height, both kinds
static struct heads head_heights(const struct uui_grid *g) {
    struct heads h = { 0, 0 };
    if (!g->nsec) return h;
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_title());
    h.big = ugfx_px(14) + ugfx_char_h() + ugfx_px(8);
    ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    h.small = ugfx_px(10) + ugfx_char_h() + ugfx_px(6) + 1;
    ugfx_set_font(was);
    return h;
}

// Section `s` in the content: its first cell, how many, its heading's top and its cells'. Start at { .s = -1 };
// after the last one `top` is the content's height.
struct run { int s, first, n, top, body; struct heads h; };
static int next_run(const struct uui_grid *g, struct run *r) {
    int c = uui_grid_columns(g), all = g->nsec ? g->nsec : 1;
    if (r->s < 0) r->h = head_heights(g);
    r->first += r->n;
    r->top = r->body + (r->n + c - 1) / c * g->cell_h;
    r->n = 0;
    r->body = r->top;
    if (++r->s >= all) return 0;
    const struct uui_grid_section *sec = g->nsec ? &g->sec[r->s] : 0;
    int left = g->count - r->first;
    r->n = sec && r->s < all - 1 && sec->count < left ? sec->count : left;
    if (sec && sec->title) r->body += sec->big ? r->h.big : r->h.small;
    return 1;
}

int uui_grid_content_h(const struct uui_grid *g) {
    struct run r = { .s = -1 };
    while (next_run(g, &r)) {}
    return r.top;
}

static void clamp_scroll(struct uui_grid *g) {
    int max = uui_grid_content_h(g) - g->h;
    if (g->scroll > max) g->scroll = max;
    if (g->scroll < 0) g->scroll = 0;
}

void uui_grid_set(struct uui_grid *g, int count, uui_grid_cell_fn cell, void *ctx) {
    g->count = count;
    g->cell = cell;
    g->ctx = ctx;
    if (g->selected >= count) g->selected = count - 1;
    g->hot = g->armed = -1;
    clamp_scroll(g);
}

void uui_grid_set_sections(struct uui_grid *g, const struct uui_grid_section *sec, int n) {
    g->sec = sec;
    g->nsec = sec ? n : 0;
    g->head_hot = g->head_armed = 0;
}

// Cell `i`'s row in the content. *lead: the top to show with it -- its section's heading above a first row, and
// the headings of empty sections right over that one.
static int row_top(const struct uui_grid *g, int i, int *lead) {
    struct run r = { .s = -1 };
    int over = 0, c = uui_grid_columns(g);
    while (next_run(g, &r) && i >= r.first + r.n)
        if (r.n) over = r.body + (r.n + c - 1) / c * g->cell_h;
    int row = (i - r.first) / c, top = r.body + row * g->cell_h;
    *lead = row ? top : over;
    return top;
}

void uui_grid_select(struct uui_grid *g, int index) {
    if (index < -1 || index >= g->count) return;
    g->selected = index;
    if (index < 0) return;
    int lead, top = row_top(g, index, &lead);
    if (lead < g->scroll) g->scroll = lead;
    if (top + g->cell_h > g->scroll + g->h) g->scroll = top + g->cell_h - g->h;
    clamp_scroll(g);
}

int uui_grid_take(struct uui_grid *g) {
    int a = g->activated;
    g->activated = -1;
    return a;
}

int uui_grid_cell_rect(const struct uui_grid *g, int index, int *x, int *y, int *w, int *h) {
    if (index < 0 || index >= g->count) return 0;
    int c = uui_grid_columns(g), px = pitch_x(g);
    struct run r = { .s = -1 };
    while (next_run(g, &r) && index >= r.first + r.n) {}
    int cy = g->y + r.body + (index - r.first) / c * g->cell_h - g->scroll;
    *x = g->x + (index - r.first) % c * px;
    *y = cy;
    *w = px;
    *h = g->cell_h;
    return cy + g->cell_h > g->y && cy < g->y + g->h;
}

int uui_grid_cell_at(const struct uui_grid *g, int cx, int cy) {
    if (!uui_hit(g->x, g->y, g->w - bar_w(), g->h, cx, cy)) return -1;
    int c = uui_grid_columns(g), col = (cx - g->x) / pitch_x(g), at = cy - g->y + g->scroll;
    if (col >= c) return -1;
    struct run r = { .s = -1 };
    while (next_run(g, &r)) {
        if (at < r.body) return -1;              // on a heading
        int i = (at - r.body) / g->cell_h * c + col;
        if (i < r.n) return r.first + i;
        if (at < r.body + (r.n + c - 1) / c * g->cell_h) return -1;   // past a last row's end
    }
    return -1;
}

// --- the headings ------------------------------------------------------------------------------------------

static int head_part(int sec, int action) { return 1 + sec * 2 + (action != 0); }
static int arrow_w(void) { return ugfx_char_h() * 2 / 3; }

// Heading `r`'s title or action on screen; the title no wider than the note and the action leave it.
static int part_rect(const struct uui_grid *g, const struct run *r, int action, int *x, int *y, int *w, int *h) {
    const struct uui_grid_section *sec = g->nsec ? &g->sec[r->s] : 0;
    if (!sec || !sec->title || (action && !sec->action)) return 0;
    int left = g->x + g->head_in, right = g->x + g->w - bar_w() - g->head_in, lh = ugfx_char_h();
    int aw = sec->action ? ugfx_text_width(sec->action) + ugfx_px(6) + arrow_w() : 0;
    int nw = sec->note ? ugfx_px(12) + ugfx_text_width(sec->note) : 0;
    const struct ugfx_font *was = ugfx_set_font(sec->big ? ugfx_font_title() : ugfx_font_session(UGFX_FONT_BOLD));
    int tw = ugfx_text_width(sec->title), th = ugfx_char_h();
    ugfx_set_font(was);
    int room = right - left - nw - (aw ? aw + ugfx_px(16) : 0);
    int top = g->y + r->top - g->scroll + ugfx_px(sec->big ? 14 : 10);
    *x = action ? right - aw : left;
    *y = action ? top + th - lh - ugfx_px(2) : top;
    *w = action ? aw : tw < room ? tw : room > 0 ? room : 0;
    *h = action ? lh : th;
    return *y + *h > g->y && *y < g->y + g->h;
}

int uui_grid_heading_rect(const struct uui_grid *g, int sec, int action, int *x, int *y, int *w, int *h) {
    struct run r = { .s = -1 };
    while (next_run(g, &r))
        if (r.s == sec) return part_rect(g, &r, action, x, y, w, h);
    return 0;
}

// The title that opens or the action under the pointer: head_part(), 0 none.
static int part_at(const struct uui_grid *g, int cx, int cy) {
    if (!g->nsec || !uui_hit(g->x, g->y, g->w - bar_w(), g->h, cx, cy)) return 0;
    struct run r = { .s = -1 };
    int x, y, w, h, at = cy - g->y + g->scroll;
    while (next_run(g, &r)) {
        if (at < r.top) break;
        if (at >= r.body) continue;
        for (int a = 0; a < 2; a++)
            if ((a || g->sec[r.s].opens) && part_rect(g, &r, a, &x, &y, &w, &h) &&
                uui_hit(x - ugfx_px(4), y - ugfx_px(4), w + ugfx_px(8), h + ugfx_px(8), cx, cy)) return head_part(r.s, a);
        break;
    }
    return 0;
}

int uui_grid_take_heading(struct uui_grid *g, int *action) {
    int t = g->head_taken - 1;
    g->head_taken = 0;
    if (action) *action = t >= 0 && (t & 1);
    return t < 0 ? -1 : t / 2;
}

static void draw_heading(const struct uui_grid *g, struct ugfx_surface *s, const struct run *r) {
    const struct uui_grid_section *sec = &g->sec[r->s];
    uint32_t bg = uui_grid_c_bg(g), dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    int x, y, w, h, lh = ugfx_char_h();
    part_rect(g, r, 0, &x, &y, &w, &h);
    const struct ugfx_font *was = ugfx_set_font(sec->big ? ugfx_font_title() : ugfx_font_session(UGFX_FONT_BOLD));
    ugfx_draw_string_elided(s, x, y, w, sec->title, g->head_hot == head_part(r->s, 0) ? UTHEME_ACCENT : UTHEME_TEXT, bg);
    ugfx_set_font(was);
    if (sec->note) ugfx_draw_string_clipped(s, x + w + ugfx_px(12), y + h - lh - (sec->big ? ugfx_px(2) : 0),
                                            ugfx_text_width(sec->note), sec->note, dim, bg);
    if (!sec->big) ugfx_fill_rect(s, x, g->y + r->body - g->scroll - 1, g->w - bar_w() - 2 * g->head_in, 1,
                                  ugfx_blend(bg, UTHEME_SEPARATOR, 130));
    if (!part_rect(g, r, 1, &x, &y, &w, &h)) return;
    uint32_t ink = g->head_hot == head_part(r->s, 1) ? UTHEME_ACCENT : UTHEME_TEXT;
    ugfx_draw_string_clipped(s, x, y, w, sec->action, ink, bg);
    uui_draw_chevron(s, x + w - arrow_w() / 2, y + h / 2, arrow_w(), 1, ink);
}

static int on_bar(const struct uui_grid *g, int cx, int cy) {
    return uui_grid_content_h(g) > g->h && uui_hit(g->x + g->w - bar_w(), g->y, bar_w(), g->h, cx, cy);
}

// --- ops ------------------------------------------------------------------

static void grid_natural(const void *w, int *ow, int *oh) {
    const struct uui_grid *g = w;
    *ow = g->cell_w * 8 + bar_w();
    *oh = g->cell_h * 4;
}

static void grid_geometry(void *w, int x, int y, int width, int height) {
    struct uui_grid *g = w;
    g->x = x; g->y = y; g->w = width; g->h = height;
    clamp_scroll(g);
}

static void grid_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_grid *g = w;
    *x = g->x; *y = g->y; *ow = g->w; *oh = g->h;
}

static void draw_cell(const struct uui_grid *g, struct ugfx_surface *s, int i, int x, int y, int px) {
    int st = 0;
    if (i == g->selected) {
        st |= UUI_GRID_SELECTED | (g->focused ? UUI_GRID_FOCUSED : 0);
        if (g->ring && !uui_row_draw(s, x + 2, y + 2, px - 4, g->cell_h - 4, uui_grid_c_bg(g), g->focused ? UUI_CHOSEN_FOCUSED : 1, 0)) {
            int r = uui_select_radius(0);
            uui_fill_round_rect(s, x + 2, y + 2, px - 4, g->cell_h - 4, r, UTHEME_ACCENT);
            uui_fill_round_rect(s, x + 4, y + 4, px - 8, g->cell_h - 8, r > 2 ? r - 2 : r, UTHEME_SELECTION);
        } else if (!g->ring) {
            uui_select_fill(s, x + 2, y + 2, px - 4, g->cell_h - 4, g->focused);
        }
    } else if (i == g->hot) {
        st |= UUI_GRID_HOT;
        if (!uui_row_draw(s, x + 2, y + 2, px - 4, g->cell_h - 4, uui_grid_c_bg(g), 0, 1))
            uui_fill_round_rect(s, x + 2, y + 2, px - 4, g->cell_h - 4, uui_select_radius(0), uui_state_bg(uui_grid_c_bg(g), UUI_STATE_HOVER));
    }
    // An app's painter reads the roles itself: on a selection they are the selection's.
    int begun = st & UUI_GRID_SELECTED ? utheme_select_begin() : 0;
    g->cell(s, g->ctx, i, x, y, px, g->cell_h, st);
    utheme_select_end(begun);
}

static void grid_draw(struct ugfx_surface *s, const void *w) {
    const struct uui_grid *g = w;
    ugfx_fill_rect(s, g->x, g->y, g->w, g->h, uui_grid_c_bg(g));
    if (!g->cell) return;
    struct ugfx_clip saved;
    ugfx_clip_save(s, &saved);
    ugfx_clip_intersect(s, g->x, g->y, g->w, g->h);
    int c = uui_grid_columns(g), px = pitch_x(g), foot = g->scroll + g->h;
    struct run r = { .s = -1 };
    while (next_run(g, &r) && r.top < foot) {
        if (r.body > r.top && r.body > g->scroll) draw_heading(g, s, &r);
        int skip = r.body < g->scroll ? (g->scroll - r.body) / g->cell_h * c : 0;
        for (int i = skip; i < r.n && r.body + i / c * g->cell_h < foot; i++)
            draw_cell(g, s, r.first + i, g->x + i % c * px, g->y + r.body + i / c * g->cell_h - g->scroll, px);
    }
    ugfx_clip_restore(s, &saved);
    uui_scrollbar_draw_overlay(s, g->x + g->w - bar_w(), g->y, bar_w(), g->h, uui_grid_content_h(g), g->h,
                               uui_scrollbar_flip(uui_grid_content_h(g), g->h, g->scroll), uui_grid_c_bg(g), UTHEME_TEXT, (g->bar_hot || g->bar_drag) ? 255 : 0,
                               g->bar_drag ? UUI_SCROLLBAR_HELD : 0);
}

// The whole rect: the overlay bar is inside it and must stay live.
static int grid_hit(const void *w, int cx, int cy) {
    const struct uui_grid *g = w;
    return uui_hit(g->x, g->y, g->w, g->h, cx, cy);
}

static int grid_press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_grid *g = w;
    if (on_bar(g, cx, cy)) {
        int zone = uui_scrollbar_hit(g->x + g->w - bar_w(), g->y, bar_w(), g->h, uui_grid_content_h(g), g->h,
                                     uui_scrollbar_flip(uui_grid_content_h(g), g->h, g->scroll), cx, cy, 0);
        if (zone == UUI_SB_THUMB) {
            int ty, th;
            uui_scrollbar_thumb_rect(g->y, g->h, uui_grid_content_h(g), g->h, uui_scrollbar_flip(uui_grid_content_h(g), g->h, g->scroll),
                                     &ty, &th, bar_w(), 0);
            g->bar_drag = 1;
            g->bar_grab = cy - ty;
        } else if (zone == UUI_SB_ABOVE) {
            g->scroll -= g->h;
        } else if (zone == UUI_SB_BELOW) {
            g->scroll += g->h;
        } else if (zone == UUI_SB_UP || zone == UUI_SB_DOWN) {
            g->scroll += zone == UUI_SB_UP ? -ugfx_char_h() * 2 : ugfx_char_h() * 2;
        }
        clamp_scroll(g);
        return 1;
    }
    g->armed = uui_grid_cell_at(g, cx, cy);
    g->head_armed = part_at(g, cx, cy);
    if (g->armed >= 0) g->selected = g->armed;
    return uui_hit(g->x, g->y, g->w, g->h, cx, cy);
}

static int grid_motion(void *w, int cx, int cy, unsigned buttons) {
    struct uui_grid *g = w;
    if (g->bar_drag) {
        g->scroll = uui_scrollbar_flip(uui_grid_content_h(g), g->h,
                        uui_scrollbar_offset_for_drag(g->y, g->h, uui_grid_content_h(g), g->h, cy, g->bar_grab, bar_w(), 0));
        clamp_scroll(g);
        return 1;
    }
    int hot = buttons ? g->hot : uui_grid_cell_at(g, cx, cy);
    int bh = on_bar(g, cx, cy);
    int part = buttons ? g->head_hot : part_at(g, cx, cy);
    if (bh) hot = -1;
    int changed = hot != g->hot || bh != g->bar_hot || part != g->head_hot;
    g->head_hot = part;
    g->hot = hot;
    g->bar_hot = bh;
    return changed;
}

static int grid_release(void *w, int cx, int cy) {
    struct uui_grid *g = w;
    if (g->bar_drag) { g->bar_drag = 0; return 1; }
    if (g->head_armed && g->head_armed == part_at(g, cx, cy)) g->head_taken = g->head_armed;
    g->head_armed = 0;
    int i = uui_grid_cell_at(g, cx, cy);
    if (g->armed >= 0 && i == g->armed) {
        uint64_t now = sys_monotonic_ns();
        if (g->click_opens || (i == g->last_click && now - g->last_click_ns < udclick_ns())) {
            g->activated = i;
            g->last_click = -1;
        } else {
            g->last_click = i;
            g->last_click_ns = now;
        }
    }
    g->armed = -1;
    return 1;
}

static int grid_wheel(void *w, int notches) {
    struct uui_grid *g = w;
    int before = g->scroll;
    g->scroll -= notches * (g->cell_h * 4 > g->h ? g->cell_h : g->cell_h * 2);   // tall cells: a row, not a screenful
    clamp_scroll(g);
    return g->scroll != before;
}

// Cell `s` a row down or up (`dir` 1, -1), over a heading into the next section with cells: the same column, or that
// row's last. `s` itself where there is no such row.
static int row_step(const struct uui_grid *g, int s, int dir) {
    int c = uui_grid_columns(g), before = -1, before_n = 0;
    struct run r = { .s = -1 };
    while (next_run(g, &r) && s >= r.first + r.n)
        if (r.n) { before = r.first; before_n = r.n; }
    int in = s - r.first, col = in % c;
    if (dir < 0) {
        if (in >= c) return s - c;
        if (before < 0) return s;
        int to = (before_n - 1) / c * c + col;
        return before + (to < before_n ? to : before_n - 1);
    }
    if (in + c < r.n) return s + c;
    if (g->nsec && in / c < (r.n - 1) / c) return r.first + r.n - 1;
    while (next_run(g, &r))
        if (r.n) return r.first + (col < r.n ? col : r.n - 1);
    return s;
}

static int grid_key(void *w, int key, unsigned mods) {
    (void)mods;
    struct uui_grid *g = w;
    if (!g->count) return 0;
    int s = g->selected < 0 ? 0 : g->selected, page = g->h / g->cell_h;
    if (page < 1) page = 1;
    switch (key) {
    case KEY_ARROW_LEFT:  s = s > 0 ? s - 1 : 0; break;
    case KEY_ARROW_RIGHT: s = s < g->count - 1 ? s + 1 : s; break;
    case KEY_ARROW_UP:    s = row_step(g, s, -1); break;
    case KEY_ARROW_DOWN:  s = row_step(g, s, 1); break;
    case KEY_PAGE_UP:     while (page--) s = row_step(g, s, -1); break;
    case KEY_PAGE_DOWN:
        while (page--) {
            int to = row_step(g, s, 1);
            if (to == s) { s = g->count - 1; break; }
            s = to;
        }
        break;
    case KEY_HOME:        s = 0; break;
    case KEY_END:         s = g->count - 1; break;
    case '\n': case '\r':
        if (g->selected >= 0) g->activated = g->selected;
        return g->selected >= 0;
    default: return 0;
    }
    uui_grid_select(g, s);
    return 1;
}

static int grid_cursor(const void *w, int cx, int cy) {
    return part_at(w, cx, cy) ? WIN_CURSOR_HAND : WIN_CURSOR_DEFAULT;
}

static int grid_accepts(const void *w) { return ((const struct uui_grid *)w)->count > 0; }
static void grid_focused(void *w, int f) { ((struct uui_grid *)w)->focused = f; }

static void grid_describe(const void *w, const struct uui_describe *d) {
    const struct uui_grid *g = w;
    int x, y, cw, ch;
    uui_describe_int(d, "columns", uui_grid_columns(g));
    uui_describe_int(d, "selected", g->selected);
    if (uui_grid_cell_rect(g, g->selected, &x, &y, &cw, &ch)) uui_describe_rect(d, "selected_cell", x, y, cw, ch);
    if (uui_grid_cell_rect(g, 0, &x, &y, &cw, &ch)) uui_describe_rect(d, "first_cell", x, y, cw, ch);
    for (int i = 0; i < g->nsec; i++) {
        if (uui_grid_heading_rect(g, i, 0, &x, &y, &cw, &ch)) uui_describe_rect_i(d, "heading", i, x, y, cw, ch);
        if (uui_grid_heading_rect(g, i, 1, &x, &y, &cw, &ch)) uui_describe_rect_i(d, "action", i, x, y, cw, ch);
    }
}

const struct uui_widget_ops uui_grid_ops = {
    .natural_size = grid_natural,
    .set_geometry = grid_geometry,
    .bounds = grid_bounds,
    .draw = grid_draw,
    .hit = grid_hit,
    .key = grid_key,
    .set_focused = grid_focused,
    .accepts_focus = grid_accepts,
    .press = grid_press,
    .motion = grid_motion,
    .release = grid_release,
    .wheel = grid_wheel,
    .cursor = grid_cursor,
    .describe = grid_describe,
};
