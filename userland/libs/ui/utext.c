// See utext.h for the design: caller-owned flat storage, a wrap
// derived on demand, and a sparse index that only accelerates it.
//
// **THIS BUFFER IS A FIXED GRID, AND THAT IS A CONTRACT ON ITS
// CALLERS.** Every glyph is placed at `col * ugfx_char_w()` and every
// hit-test divides by it, which is a measurement only in a monospace
// face. So a caller must select one around anything here that draws or
// measures -- Notepad's `doc_font()` and `uui_textview.c`'s
// `grid_font()` are the two that do. Drawn in the proportional
// interface face this spreads text at cell pitch with ragged gaps and
// puts the caret nowhere near the click.
//
// **A CELL IS A CHARACTER, NOT A BYTE** (docs/design/utf8-design.md): the buffer
// is UTF-8 and every index is a byte offset on a character boundary, but
// every column is counted by decoding -- one cell a character, two for
// an East Asian Wide one (base/uwcwidth.h), a tab to its stop. A stray
// byte is one character drawn as its Latin-1 letter.
#include "ui/utext.h"
#include <string.h>
#include "base/uutf8.h"
#include "base/uwcwidth.h"
#include "base/uemoji.h"
#include "base/uunicode.h"   // uunicode_abbrev: what show_ws labels
#include "ui/uui_primitives.h"
#include "ui/utheme.h"   // UUI_COLOR: a mark may name a role
#include "ui/uui_caret.h"
#include "ui/uui_undo.h"
#include "ui/uui_widget.h"   // uui_key_is_shortcut

#define CURSOR_BAR_W 2

// **A TAB IS AS WIDE AS THE GAP TO THE NEXT STOP**, counted from the
// start of the visual row. `tab_width` 0 or 1 keeps the old one cell.
// Every pass that turns indices into columns goes through these two --
// drawing and hit-testing disagreeing by a tab is the bug they prevent.
//
// AN EMOJI-PRESENTATION CHARACTER (one a U+FE0F followed) IS TWO CELLS,
// as UTS #51 makes an emoji presentation sequence wide -- ❤️ next to ❤.
//
// **WITH `show_ws`, A CHARACTER THAT DRAWS NOTHING IS ITS LABEL'S WIDTH**
// ("ZWSP", "NBSP", a C0 control's "ESC"; base/uunicode.h), and a selector
// folded into the character before it adds its own ("VS16") -- so the
// caret, a click and a wrap all agree with what is drawn.
// A label's cells: one an ASCII letter, in the fixed grid.
static int label_cells(const char *s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

static const char *reveal_label(const struct utext *t, uint32_t v) {
    return t->show_ws ? uunicode_abbrev(v) : NULL;
}

static const char *selector_label(const struct utext *t, uint32_t c) {
    if (!t->show_ws || !(c & (UGFX_CP_EMOJI | UGFX_CP_TEXT))) return NULL;
    return c & UGFX_CP_EMOJI ? "VS16" : "VS15";
}

static int base_cells(const struct utext *t, uint32_t c, int col) {
    uint32_t v = c & UGFX_CP_VALUE;
    const char *lab = reveal_label(t, v);
    if (lab) return label_cells(lab);
    if (v != '\t' || t->tab_width <= 1) {
        if (v == '\t') return 1;
        const uint32_t *cps;
        int n = ugfx_cluster_cps(c, &cps);
        if (n) return uwcwidth_cluster(cps, n);
        return (c & UGFX_CP_EMOJI) && v > 0x7F ? 2 : uwcwidth(v);
    }
    return t->tab_width - col % t->tab_width;
}

static int cells_at(const struct utext *t, uint32_t c, int col) {
    const char *vs = selector_label(t, c);
    return base_cells(t, c, col) + (vs ? label_cells(vs) : 0);
}

// The character -- the grapheme CLUSTER -- at byte `k`: its value and the
// index after it, exactly as ugfx_text_decode() steps text (ugfx.h): a
// selector tags the code point, decomposed accents arrive composed, and an
// emoji sequence is one token -- so a click, a wrap and a column never land
// inside ❤️ or a family. Compare a returned value with a letter by its value.
static int char_at(const struct utext *t, int k, uint32_t *cp) {
    if (k >= t->count) { *cp = 0; return t->count; }
    int nx = ugfx_text_decode(t->buf, k, t->count, cp);
    if (nx > k) return nx;
    *cp = 0;            // a NUL in the buffer: a character of its own, never a stall
    return k + 1;
}

int utext_char(const struct utext *t, int i, uint32_t *cp) { return char_at(t, i, cp); }

static int char_before(const struct utext *t, int k) {
    if (k <= 0) return 0;
    if (k > t->count) k = t->count;
    return ugfx_text_prev(t->buf, k);
}

// The column of index `k` on the visual row that begins at `row`.
static int col_of(const struct utext *t, int row, int k) {
    int col = 0;
    for (int i = row; i < k && i < t->count;) {
        uint32_t cp;
        i = char_at(t, i, &cp);
        col += cells_at(t, cp, col);
    }
    return col;
}

// The inverse on one logical line: the index in [start, end] whose
// column is `col`, or the last one before it -- where Up and Down land.
static int index_at_col(const struct utext *t, int start, int end, int col) {
    int c = 0, i = start;
    while (i < end) {
        uint32_t cp;
        int nx = char_at(t, i, &cp);
        int w = cells_at(t, cp, c);
        if (c + w > col) break;
        c += w;
        i = nx;
    }
    return i;
}

char utext_at(const struct utext *t, int i) {
    if (i < 0 || i >= t->count) return 0;
    return t->buf[i];
}

// A load is not an edit: what was recorded no longer describes the text.
static void forget_history(struct utext *t) {
    if (t->ed.undo) uui_undo_reset(t->ed.undo);
}

// THE TEXT CHANGED AT `at`: every edit comes through here, so the syntax
// index keeps what lies before it. A caller that writes the buffer itself
// bumps `rev` alone, and the index starts over.
static void changed(struct utext *t, int at) {
    if (t->syn.rev == t->rev) {
        while (t->syn.n > 0 && t->syn.idx[t->syn.n - 1] > at) t->syn.n--;
        t->syn.rev++;
    }
    t->rev++;
}

void utext_set(struct utext *t, int i, char c) {
    if (i < 0 || i >= t->count) return;
    t->buf[i] = c;
    changed(t, i);
    forget_history(t);
}

void utext_init_buf(struct utext *t, char *buf, int cap) {
    t->buf = buf;
    t->cap = buf ? cap : 0;
    t->count = 0;
    t->rev = 0;
    t->wrap = UTEXT_WRAP_WORD;
    t->hscroll = 0;
    t->scroll_offset = 0;
    t->animate = 0;
    uui_scrollanim_init(&t->anim);
    uui_edit_init(&t->ed);
    t->wrap_cache.valid = 0;
    t->gutter = 0;
    t->line_highlight = 0;
    t->gutter_fg = t->gutter_bg = t->line_bg = 0;
    t->tab_width = t->tab_spaces = t->auto_indent = t->show_ws = t->scroll_margin = 0;
    t->leading = t->pad_x = t->pad_y = 0;
    t->syntax = 0;
    t->bold = t->italic = 0;
    t->syn.of = 0;
    t->syn.n = 0;
    t->syn.rev = 0;
    t->marks = 0;
    t->mark_count = 0;
    t->nl_cache.valid = 0;
}

void utext_clear(struct utext *t) {
    t->count = 0;
    changed(t, 0);
    t->scroll_offset = 0;
    t->ed.cursor = 0;
    t->ed.sel_anchor = 0;
    t->ed.sel_active = 0;
    forget_history(t);
}

int utext_putc(struct utext *t, char c) {
    if (t->count >= t->cap) return 0;   // refuses; see utext.h
    t->buf[t->count++] = c;
    t->ed.cursor = t->count;
    changed(t, t->count - 1);
    forget_history(t);
    return 1;
}

// --- logical lines, for the gutter and for callers ---------------------

int utext_line_count(struct utext *t) {
    if (t->nl_cache.valid && t->nl_cache.rev == t->rev) return t->nl_cache.lines;
    int n = 1;
    for (int i = 0; i < t->count; i++) if (t->buf[i] == '\n') n++;
    t->nl_cache.valid = 1;
    t->nl_cache.rev = t->rev;
    t->nl_cache.lines = n;
    return n;
}

void utext_line_col(const struct utext *t, int i, int *line, int *col) {
    if (i > t->count) i = t->count;
    int ln = 0, start = 0;
    for (int k = 0; k < i; k++) if (t->buf[k] == '\n') { ln++; start = k + 1; }
    if (line) *line = ln;
    if (col) *col = uutf8_count(t->buf + start, i - start);   // CHARACTERS, as editors count
}

int utext_line_index(const struct utext *t, int line) {
    if (line <= 0) return 0;
    for (int k = 0; k < t->count; k++)
        if (t->buf[k] == '\n' && --line == 0) return k + 1;
    return t->count;
}

// --- the ONE wrap accounting ------------------------------------------
//
// Every pass over the document -- building the index, finding a line,
// drawing, hit-testing -- goes through line_span() and nothing else.
// Two copies of it is how draw() and index_at_point() end up one
// character apart on a wrapped line.

// Where the visual line beginning at `start` ends.
//
//   *draw_end  one past the last character DRAWN on it
//   *next      where the NEXT visual line begins
//
// The two differ by whatever the break consumed: a '\n' is not drawn,
// and neither are the spaces a word wrap breaks at -- which is what
// stops a wrapped line beginning with the blanks that ended the last
// one.
static void line_span(const struct utext *t, int cols, int start,
                       int *draw_end, int *next) {
    if (cols < 1) cols = 1;

    // NO WRAP: a line is exactly what the author typed. It may be far
    // wider than the view; that is what hscroll is for.
    if (t->wrap == UTEXT_WRAP_OFF) {
        int i = start;
        while (i < t->count && t->buf[i] != '\n') i++;
        *draw_end = i;
        *next = i < t->count ? i + 1 : i;
        return;
    }

    int col = 0;
    int run = -1;        // first character of the current run of spaces
    int cand_end = -1;   // best break so far: draw to here...
    int cand_next = -1;  // ...and resume there
    for (int i = start, nx; i < t->count; i = nx) {
        uint32_t c;
        nx = char_at(t, i, &c);
        uint32_t v = c & UGFX_CP_VALUE;
        if (v == '\n') { *draw_end = i; *next = nx; return; }

        if (v == ' ' || v == '\t') {
            // A SPACE NEVER TRIGGERS A BREAK. Trailing blanks are
            // invisible, so pushing a line over the edge with them
            // would break before a word that fits perfectly well.
            if (run < 0) run = i;
            col += cells_at(t, c, col);
            continue;
        }

        // The first character after a run of spaces completes a break
        // candidate. Not one at `start` -- breaking there would make no
        // progress and the caller would loop forever on the same line.
        if (run > start) { cand_end = run; cand_next = i; }
        run = -1;

        // A WIDE CHARACTER THAT WOULD STRADDLE THE EDGE goes to the next
        // line whole; `i > start` keeps one wider than the view from
        // looping forever on a line it can never fit.
        int wd = cells_at(t, c, col);
        if (col + wd > cols && i > start) {
            if (cand_end > start) { *draw_end = cand_end; *next = cand_next; return; }
            // A WORD WIDER THAN THE VIEW. It has nowhere else to go, so
            // it breaks hard -- as it does in every editor, and as this
            // widget did for every word before word wrap existed.
            *draw_end = i;
            *next = i;
            return;
        }
        col += wd;
    }
    *draw_end = t->count;
    *next = t->count;
}

// **WHERE THE WALK STOPS, STATED ONCE.** A span is the last one when it
// reached the end of the text AND the break consumed nothing -- because
// a break that DID consume something (a '\n', or the spaces a word wrap
// swallowed) leaves a real, empty line after it, which an editor shows
// and a caret can sit on. Getting this wrong counts a phantom line at
// the end of every document, which then shifts the scroll clamp and the
// whole visible window by a row.
static int last_span(const struct utext *t, int draw_end, int next) {
    return next >= t->count && next == draw_end;
}

static void wrap_build(struct utext *t, int cols) {
    struct utext_wrap *w = &t->wrap_cache;
    w->cols = cols;
    w->rev = t->rev;
    w->wrap = t->wrap;
    w->tab_width = t->tab_width;
    w->show_ws = t->show_ws;
    w->stride = 1;
    w->n = 0;
    w->lno[w->n] = 0;
    w->idx[w->n++] = 0; // line 0 begins at 0, whatever the text is

    int line = 0, i = 0, logical = 0;
    for (;;) {
        int draw_end, next;
        line_span(t, cols, i, &draw_end, &next);
        if (last_span(t, draw_end, next)) break;
        if (next <= i) break;   // line_span never fails to advance; belt and braces
        if (t->buf[next - 1] == '\n') logical++;
        i = next;
        line++;
        if (line % w->stride) continue;
        if (w->n == UTEXT_CKPTS) {
            // Full: keep every second entry and double the stride, so
            // idx[k] still names line k * stride. One pass, no second
            // scan to decide the stride up front.
            for (int k = 0; k * 2 < w->n; k++) {
                w->idx[k] = w->idx[k * 2];
                w->lno[k] = w->lno[k * 2];
            }
            w->n = (w->n + 1) / 2;
            w->stride *= 2;
            if (line % w->stride) continue;
        }
        w->lno[w->n] = logical;
        w->idx[w->n++] = i;
    }
    w->total_lines = line + 1;
    w->valid = 1;
}

static void wrap_ensure(struct utext *t, int cols) {
    struct utext_wrap *w = &t->wrap_cache;
    if (w->valid && w->cols == cols && w->rev == t->rev && w->wrap == t->wrap &&
        w->tab_width == t->tab_width && w->show_ws == t->show_ws)
        return;
    wrap_build(t, cols);
}

// The character index at which visual line `line` begins, and the
// logical line it is part of. Scans from the nearest checkpoint at or
// before it -- at most `stride` lines.
static int line_begin_ex(struct utext *t, int cols, int line, int *logical) {
    struct utext_wrap *w = &t->wrap_cache;
    if (line <= 0) { if (logical) *logical = 0; return 0; }
    int k = line / w->stride;
    if (k >= w->n) k = w->n - 1;
    int cur = k * w->stride;
    int i = w->idx[k];
    int lg = w->lno[k];
    while (cur < line) {
        int draw_end, next;
        line_span(t, cols, i, &draw_end, &next);
        if (last_span(t, draw_end, next) || next <= i) break;
        if (t->buf[next - 1] == '\n') lg++;
        i = next;
        cur++;
    }
    if (logical) *logical = lg;
    return i;
}

static int line_begin(struct utext *t, int cols, int line) {
    return line_begin_ex(t, cols, line, 0);
}

// Where character index `target` is drawn: its visual line, and its
// column WITHIN that line. A target sitting in the gap a break consumed
// -- a '\n', or the spaces a word wrap swallowed -- reports the end of
// the line it belongs to, which is where a caret there should sit.
static void pos_of_index(struct utext *t, int cols, int target,
                          int *out_line, int *out_col) {
    struct utext_wrap *w = &t->wrap_cache;
    int lo = 0, hi = w->n - 1, k = 0;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (w->idx[m] <= target) { k = m; lo = m + 1; } else hi = m - 1;
    }
    int line = k * w->stride;
    int i = w->idx[k];
    for (;;) {
        int draw_end, next;
        line_span(t, cols, i, &draw_end, &next);
        if (target <= draw_end || last_span(t, draw_end, next) || next <= i) {
            *out_line = line;
            *out_col = target < i ? 0 : col_of(t, i, target > draw_end ? draw_end : target);
            return;
        }
        i = next;
        line++;
    }
}

int utext_row_h(const struct utext *t) {
    int h = ugfx_char_h() + t->leading;
    return h > 0 ? h : 1;
}

static void grid(const struct utext *t, int w, int h, int *max_cols, int *visible_rows) {
    int cw = ugfx_char_w(), chh = utext_row_h(t);
    // text-measure-ok: the caller selected a mono face; see the top of this file
    *max_cols = cw > 0 ? w / cw : 1;
    if (*max_cols < 1) *max_cols = 1;
    *visible_rows = h / chh;
    if (*visible_rows < 1) *visible_rows = 1;
}

// THE GUTTER'S WIDTH: the widest line number (three digits at least,
// so it does not jump at line 10 and 100) plus a cell either side.
static int gutter_digits(struct utext *t) {
    int n = utext_line_count(t), d = 1;
    while (n >= 10) { n /= 10; d++; }
    return d < 3 ? 3 : d;
}

static int gutter_px(struct utext *t) {
    if (!t->gutter) return 0;
    // text-measure-ok: the caller selected a mono face; see the top of this file
    return (gutter_digits(t) + 2) * ugfx_char_w();
}

int utext_gutter_width(struct utext *t) { return gutter_px(t) + t->pad_x; }

// Every box a caller passes is the gutter, the air AND the text; this is
// the text's share of it, stated once so draw and hit-test cannot disagree.
static void text_box(struct utext *t, int *x, int *y, int *w, int *h) {
    int g = gutter_px(t) + t->pad_x, top = t->pad_y;
    if (g > *w - ugfx_char_w()) g = *w - ugfx_char_w();
    if (g < 0) g = 0;
    if (top > *h - utext_row_h(t)) top = *h - utext_row_h(t);
    if (top < 0) top = 0;
    *x += g;
    *w -= g;
    *y += top;
    *h -= top;
}

// Clamps the scroll and answers the two numbers a scrollbar needs.
static int clamp_scroll(struct utext *t, int total_lines, int visible_rows) {
    int max_scroll = total_lines > visible_rows ? total_lines - visible_rows : 0;
    if (t->scroll_offset > max_scroll) t->scroll_offset = max_scroll;
    if (t->scroll_offset < 0) t->scroll_offset = 0;
    int first = total_lines - visible_rows - t->scroll_offset;
    return first < 0 ? 0 : first;
}

void utext_scroll(struct utext *t, int delta_lines) {
    if (t->animate) uui_scrollanim_arm(&t->anim);
    t->scroll_offset += delta_lines;
    if (t->scroll_offset < 0) t->scroll_offset = 0;
    // The upper clamp needs a width, so it happens in the next measure.
}

// A number no document can exceed: one line per character is the worst
// case, so this cannot fall short and is clamped on the next measure.
void utext_scroll_top(struct utext *t)    { utext_scroll_set(t, t->count + 1); }
void utext_scroll_bottom(struct utext *t) { utext_scroll_set(t, 0); }

void utext_scroll_set(struct utext *t, int offset) {
    uui_scrollanim_cancel(&t->anim);
    t->scroll_offset = offset < 0 ? 0 : offset;
}

int utext_anim_disp(const struct utext *t) { return t->anim.disp; }

void utext_bar_units(const struct utext *t, int total_lines, int visible_rows,
                     int *out_total, int *out_visible, int *out_offset) {
    int ch = utext_row_h(t);
    int max_px = (total_lines - visible_rows) * ch;
    if (max_px < 0) max_px = 0;
    // offset counts lines from the BOTTOM; content displaced DOWN
    // (disp > 0) is content that has not finished scrolling down, so the
    // thumb is still that much higher.
    int off_px = t->scroll_offset * ch + t->anim.disp;
    if (off_px < 0) off_px = 0;
    if (off_px > max_px) off_px = max_px;
    *out_total = total_lines * ch;
    *out_visible = visible_rows * ch;
    *out_offset = off_px;
}

void utext_metrics(struct utext *t, int w, int h,
                    int *out_total_lines, int *out_visible_rows) {
    int max_cols, visible_rows, x = 0, y = 0;
    text_box(t, &x, &y, &w, &h);
    grid(t, w, h, &max_cols, &visible_rows);
    wrap_ensure(t, max_cols);
    clamp_scroll(t, t->wrap_cache.total_lines, visible_rows);
    if (out_total_lines) *out_total_lines = t->wrap_cache.total_lines;
    if (out_visible_rows) *out_visible_rows = visible_rows;
}

int utext_top_line(struct utext *t, int w, int h) {
    int max_cols, visible_rows, x = 0, y = 0, lg = 0;
    text_box(t, &x, &y, &w, &h);
    grid(t, w, h, &max_cols, &visible_rows);
    wrap_ensure(t, max_cols);
    int first = clamp_scroll(t, t->wrap_cache.total_lines, visible_rows);
    line_begin_ex(t, max_cols, first, &lg);
    return lg;
}

int utext_top_index(struct utext *t, int w, int h) {
    int max_cols, visible_rows, x = 0, y = 0;
    text_box(t, &x, &y, &w, &h);
    grid(t, w, h, &max_cols, &visible_rows);
    wrap_ensure(t, max_cols);
    return line_begin(t, max_cols, clamp_scroll(t, t->wrap_cache.total_lines, visible_rows));
}

void utext_scroll_index_to_top(struct utext *t, int w, int h, int index) {
    int max_cols, visible_rows, x = 0, y = 0, line, col;
    text_box(t, &x, &y, &w, &h);
    grid(t, w, h, &max_cols, &visible_rows);
    wrap_ensure(t, max_cols);
    pos_of_index(t, max_cols, index, &line, &col);
    uui_scrollanim_cancel(&t->anim);
    t->scroll_offset = t->wrap_cache.total_lines - visible_rows - line;
    clamp_scroll(t, t->wrap_cache.total_lines, visible_rows);
}

void utext_reveal_cursor(struct utext *t, int w, int h) {
    int max_cols, visible_rows, x = 0, y = 0;
    text_box(t, &x, &y, &w, &h);
    grid(t, w, h, &max_cols, &visible_rows);
    wrap_ensure(t, max_cols);
    int total = t->wrap_cache.total_lines;
    int first = clamp_scroll(t, total, visible_rows);

    int cl, cc;
    pos_of_index(t, max_cols, t->ed.cursor, &cl, &cc);

    // SIDEWAYS TOO, when there is a sideways. Without this, typing past
    // the right edge of an unwrapped document changes text nobody can
    // see -- the caret is off-screen and the view never follows it.
    if (t->wrap == UTEXT_WRAP_OFF) {
        if (cc < t->hscroll) t->hscroll = cc;
        else if (cc >= t->hscroll + max_cols) t->hscroll = cc - max_cols + 1;
        if (t->hscroll < 0) t->hscroll = 0;
    }

    // A MARGIN, when asked, keeps lines in view around the caret (Vim's
    // 'scrolloff'); never more than leaves a row to stand on.
    int m = t->scroll_margin;
    if (m > (visible_rows - 1) / 2) m = (visible_rows - 1) / 2;
    if (m < 0) m = 0;
    int want = first;
    if (cl < first + m) want = cl - m;
    else if (cl >= first + visible_rows - m) want = cl - visible_rows + 1 + m;
    if (want < 0) want = 0;
    if (want > total - visible_rows) want = total - visible_rows > 0 ? total - visible_rows : 0;
    if (want == first) return;

    t->scroll_offset = total - visible_rows - want;
    clamp_scroll(t, total, visible_rows);
}

static int line_start(const struct utext *t, int pos);
static int line_end(const struct utext *t, int pos);

// A blend of two colours, `t` of 255 toward `b` -- the gutter's and the
// caret line's defaults, derived so a dark document gets dark ones.
static uint32_t mix(uint32_t a, uint32_t b, unsigned t) {
    uint32_t out = 0xFF000000u;
    for (int sh = 0; sh <= 16; sh += 8) {
        unsigned ca = (a >> sh) & 0xFF, cb = (b >> sh) & 0xFF;
        out |= ((ca * (255 - t) + cb * t) / 255) << sh;
    }
    return out;
}

// A label in a soft box over `cells` cells of the grid: what show_ws
// draws for a character that draws nothing.
static void draw_label(struct ugfx_surface *s, int x, int y, int cells, const char *label,
                       uint32_t fg, uint32_t bg) {
    // text-measure-ok: a fixed grid by contract -- see the top of this file
    int cw = ugfx_char_w(), ch = ugfx_char_h(), w = cells * cw, inset = ch / 10;
    uui_fill_round_rect(s, x + 1, y + inset, w - 2, ch - 2 * inset, ugfx_px(3), mix(bg, fg, 34));
    ugfx_draw_string_clipped(s, x, y, w, label, mix(bg, fg, 190), UGFX_TRANSPARENT);
}

// --- coloured text -------------------------------------------------------

enum { FACE_REGULAR, FACE_BOLD, FACE_ITALIC };
struct ink { int plain, face; uint32_t colour; };   // plain: the draw call's fg

// A face fits when it steps exactly as the regular one does: the grid is
// the regular face's (the top of this file). Its cell may stand taller, so
// it is drawn with its baseline on the regular one's.
static int on_grid(const struct ugfx_font *f, const struct ugfx_font *base) {
    return f && f->char_w == base->char_w;
}

static int baseline_shift(const struct ugfx_font *f, const struct ugfx_font *base) {
    return f->src_baseline && base->src_baseline ? base->src_baseline - f->src_baseline : 0;
}

// THE THEME'S COLOURS, by role, so a dark theme's text is coloured for dark.
static struct ink ink_of(int style) {
    static const struct { signed char role, face; } LOOK[USYN_STYLES] = {
        [USYN_KEYWORD] = { UTHEME_ACT_NAV, FACE_BOLD },      [USYN_STRING]  = { UTHEME_ACT_CREATE, 0 },
        [USYN_COMMENT] = { -1, FACE_ITALIC },                [USYN_NUMBER]  = { UTHEME_ACT_EDIT, 0 },
        [USYN_PREPROC] = { UTHEME_ACT_ARRANGE, 0 },          [USYN_HEADING] = { UTHEME_ACT_NAV, FACE_BOLD },
        [USYN_BOLD]    = { 0, FACE_BOLD },                   [USYN_ITALIC]  = { 0, FACE_ITALIC },
        [USYN_CODE]    = { UTHEME_ACT_EDIT, 0 },             [USYN_LINK]    = { UTHEME_ACT_NAV, 0 },
        [USYN_BULLET]  = { UTHEME_ACT_ARRANGE, FACE_BOLD },  [USYN_QUOTE]   = { -1, 0 },
        [USYN_MARK]    = { UTHEME_ACT_NAV, FACE_BOLD },
    };
    struct ink k = { LOOK[style].role == 0, LOOK[style].face, 0 };
    if (LOOK[style].role < 0) k.colour = utheme_current()->text_muted;
    else if (!k.plain) k.colour = utheme_action(LOOK[style].role);
    if (style == USYN_MARK) k.colour = mix(k.colour, UTHEME_WHITE, 100);
    return k;
}

// The syntax state at the start of the logical line at `ls`, walking on from
// the nearest line known and noting some on the way.
static int state_at(struct utext *t, int ls) {
    struct utext_syn *y = &t->syn;
    if (y->of != t->syntax || y->rev != t->rev || !y->n) {
        y->of = t->syntax;
        y->rev = t->rev;
        y->n = 1;
        y->stride = 1024;
        y->idx[0] = y->state[0] = 0;
    }
    int lo = 0, hi = y->n - 1, k = 0;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (y->idx[m] <= ls) { k = m; lo = m + 1; } else hi = m - 1;
    }
    int i = y->idx[k], state = y->state[k];
    while (i < ls) {
        const char *nl = memchr(t->buf + i, '\n', (size_t)(t->count - i));
        int e = nl ? (int)(nl - t->buf) : t->count;
        state = usyntax_line_state(t->syntax, t->buf, i, e, state);
        i = e + 1;
        if (i > ls || i - y->idx[y->n - 1] < y->stride) continue;
        if (y->n == UTEXT_CKPTS) {   // full: every second one, twice as far apart
            for (int j = 0; j * 2 < y->n; j++) {
                y->idx[j] = y->idx[j * 2];
                y->state[j] = y->state[j * 2];
            }
            y->n = (y->n + 1) / 2;
            y->stride *= 2;
            if (i - y->idx[y->n - 1] < y->stride) continue;
        }
        y->idx[y->n] = i;
        y->state[y->n++] = state;
    }
    return state;
}

// The scan that runs along with the rows being drawn: paint_at() is asked
// for rising indices, and steps line by line and piece by piece to them.
struct paint { struct usyn_scan sc; int line_end; int style; struct ink ink; };

static void paint_line(struct utext *t, struct paint *p, int ls, int state) {
    const char *nl = ls < t->count ? memchr(t->buf + ls, '\n', (size_t)(t->count - ls)) : 0;
    p->line_end = nl ? (int)(nl - t->buf) : t->count;
    usyntax_begin(&p->sc, ls, p->line_end, state);
}

static void paint_begin(struct utext *t, struct paint *p, int at) {
    *p = (struct paint){ .style = USYN_TEXT, .ink = { 1, FACE_REGULAR, 0 } };
    if (!t->syntax) return;
    int ls = line_start(t, at);
    paint_line(t, p, ls, state_at(t, ls));
}

static const struct ink *paint_at(struct utext *t, struct paint *p, int at) {
    if (!t->syntax) return &p->ink;
    while (at >= p->line_end && p->line_end < t->count) {
        while (p->sc.pos < p->sc.end) usyntax_next(t->syntax, t->buf, &p->sc);
        paint_line(t, p, p->line_end + 1, p->sc.state);
    }
    while (p->sc.pos <= at && p->sc.pos < p->sc.end) {
        int style = usyntax_next(t->syntax, t->buf, &p->sc);
        if (style != p->style) p->ink = ink_of(p->style = style);
    }
    return &p->ink;
}

void utext_draw(struct utext *t, struct ugfx_surface *s,
                 int x, int y, int w, int h,
                 uint32_t fg, uint32_t bg, uint32_t sel_bg, int show_cursor) {
    uint32_t page_fg = fg, sel_fg = sel_bg == UTHEME_SELECTION ? utheme_on_selection(fg) : fg;
    int gx = x, gy = y, gw = gutter_px(t), box_h = h, right = x + w;
    text_box(t, &x, &y, &w, &h);
    if (gw > x - gx) gw = x - gx;
    int lx = gx + gw;   // where the page begins: a line's tint, the ground
    int max_cols, visible_rows;
    grid(t, w, h, &max_cols, &visible_rows);
    int char_w = ugfx_char_w(), char_h = ugfx_char_h();
    int row_h = utext_row_h(t), above = (row_h - char_h) / 2;   // a row's text sits in its middle
    const struct ugfx_font *base = ugfx_set_font(0), *face[3];
    ugfx_set_font(base);
    face[FACE_REGULAR] = base;
    face[FACE_BOLD] = on_grid(t->bold, base) ? t->bold : base;
    face[FACE_ITALIC] = on_grid(t->italic, base) ? t->italic : base;

    uint32_t gut_bg = t->gutter_bg ? t->gutter_bg : mix(bg, fg, 10);
    uint32_t gut_fg = t->gutter_fg ? t->gutter_fg : mix(bg, fg, 110);
    uint32_t cur_bg = t->line_bg ? t->line_bg : mix(bg, sel_bg == UTHEME_SELECTION ? UTHEME_ACCENT_SOFT : sel_bg, 90);

    ugfx_fill_rect(s, lx, gy, right - lx, box_h, bg);
    if (gw > 0) {
        ugfx_fill_rect(s, gx, gy, gw, box_h, gut_bg);
        // With air beside the text the two grounds are edge enough.
        if (!t->pad_x) ugfx_fill_rect(s, gx + gw - 1, gy, 1, box_h, mix(gut_bg, fg, 24));
    }

    wrap_ensure(t, max_cols);
    int first_line = clamp_scroll(t, t->wrap_cache.total_lines, visible_rows);

    int sel_start = 0, sel_end = 0;
    int has_sel = utext_sel_present(t);
    if (has_sel) utext_sel_range(t, &sel_start, &sel_end);

    // The caret's LOGICAL line, as a range of indices: a row whose span
    // starts inside it is one of its rows.
    int cur_ls = -1, cur_le = -1;
    if (t->line_highlight) {
        cur_ls = line_start(t, t->ed.cursor);
        cur_le = line_end(t, t->ed.cursor);
    }
    int digits = gw > 0 ? gutter_digits(t) : 0;

    // THE GLIDE: the lines are drawn `disp` px from where first_line puts
    // them for a few frames after a scroll (ui/uui_scrollanim.h), plus
    // the lines the displacement uncovers above or below, clipped to the
    // box. Off (disp stays 0) unless the host set `animate`.
    int disp = uui_scrollanim_sync(&t->anim, first_line * row_h);
    if (!t->animate) disp = 0;
    int extra = uui_scrollanim_extra_rows(disp, row_h);
    int start_line = disp > 0 ? first_line - extra : first_line;
    if (start_line < 0) start_line = 0;
    int rows_to_draw = visible_rows + 1 + extra;
    struct ugfx_clip saved;
    ugfx_clip_save(s, &saved);
    ugfx_clip_intersect(s, gx, y, right - gx, h);

    // ROW BY ROW, from the first VISIBLE line -- which is why a
    // document of any size costs a screenful of work per frame rather
    // than a documentful.
    int logical = 0;
    int i = line_begin_ex(t, max_cols, start_line, &logical);
    int mi = 0;   // the first mark that may still be ahead
    struct paint pt;
    paint_begin(t, &pt, i);
    for (int row = 0; row < rows_to_draw && i <= t->count; row++) {
        int draw_end, next;
        line_span(t, max_cols, i, &draw_end, &next);

        int rt = y + (start_line - first_line + row) * row_h + disp, ry = rt + above;
        int on_cur = t->line_highlight && i >= cur_ls && i <= cur_le;
        uint32_t row_bg = on_cur ? cur_bg : bg;
        if (on_cur) ugfx_fill_rect(s, lx, rt, right - lx, row_h, row_bg);

        // The number, on the first row of a logical line only.
        if (gw > 0 && (i == 0 || t->buf[i - 1] == '\n')) {
            char num[12];
            int n = logical + 1, len = 0;
            do { num[len++] = (char)('0' + n % 10); n /= 10; } while (n && len < 11);
            for (int d = 0; d < len; d++)
                // text-measure-ok: a fixed grid by contract -- see the top of this file
                // text-loop-ok: ASCII digits this loop wrote itself
                ugfx_draw_char(s, gx + (digits - d) * char_w, ry, num[d],
                               on_cur ? fg : gut_fg, gut_bg);
        }

        while (mi < t->mark_count && t->marks[mi].end <= i) mi++;
        int mk = mi;
        int vc = 0;   // the visual column, tabs expanded
        for (int k = i, kn; k < draw_end; k = kn) {
            uint32_t ch;
            kn = char_at(t, k, &ch);
            int n = cells_at(t, ch, vc);
            int col = vc - t->hscroll;   // hscroll is 0 while wrapping
            vc += n;
            if (col + n <= 0) continue;
            // A LABEL CUT BY THE LEFT EDGE is not drawn: the row's clip
            // takes in the gutter, and four cells of "VS16" would land on
            // the line numbers. Its own cells show the background.
            if (col < 0 && t->show_ws && (reveal_label(t, ch & UGFX_CP_VALUE) || selector_label(t, ch))) continue;
            if (col >= max_cols) break;
            while (mk < t->mark_count && t->marks[mk].end <= k) mk++;
            uint32_t cell = row_bg, fg = page_fg;
            int in_sel = has_sel && k >= sel_start && k < sel_end;
            if (in_sel) { cell = sel_bg; fg = sel_fg; }
            else if (mk < t->mark_count && t->marks[mk].start <= k) cell = UUI_COLOR(t->marks[mk].bg, 0);
            // text-measure-ok: a fixed grid by contract -- see the top of this file
            int rx = x + col * char_w;
            // text-measure-ok: a tab is n cells of the fixed grid -- see the top of this file
            if (cell != row_bg) ugfx_fill_rect(s, rx, rt, n * char_w, row_h, cell);
            uint32_t chv = ch & UGFX_CP_VALUE;
            if (chv == '\t' || (chv == ' ' && t->show_ws)) {
                // SPACES AND TABS, when asked: a centred dot for a space and
                // a rule to an arrowhead for a tab, faint (gedit's and
                // Kate's marks). Drawn, not glyphs: the grid font has none.
                if (t->show_ws) {
                    uint32_t ink = mix(cell, fg, 80);
                    int cy = ry + char_h / 2;
                    if (chv == ' ') ugfx_fill_rect(s, rx + char_w / 2 - 1, cy - 1, 2, 2, ink);
                    else {
                        // text-measure-ok: a tab is n cells of the fixed grid -- see the top of this file
                        int x0 = rx + 2, x1 = rx + n * char_w - 3;
                        ugfx_fill_rect(s, x0, cy, x1 - x0, 1, ink);
                        ugfx_fill_rect(s, x1 - 2, cy - 2, 1, 5, ink);
                        ugfx_fill_rect(s, x1 - 1, cy - 1, 1, 3, ink);
                    }
                }
                continue;
            }
            const char *lab = reveal_label(t, chv), *vs = selector_label(t, ch);
            int vn = vs ? label_cells(vs) : 0;
            if (lab) draw_label(s, rx, ry, n - vn, lab, fg, cell);
            else {
                const struct ink *ink = paint_at(t, &pt, k);
                if (ink->face) ugfx_set_font(face[ink->face]);
                ugfx_draw_cp(s, rx, ry + baseline_shift(face[ink->face], base), ch, ink->plain || (in_sel && sel_fg != page_fg) ? fg : ink->colour, cell);   // tagged by char_at(): U+FE0F decides
                if (ink->face) ugfx_set_font(base);
            }
            // text-measure-ok: a fixed grid by contract -- see the top of this file
            if (vs) draw_label(s, rx + (n - vn) * char_w, ry, vn, vs, fg, cell);
        }
        // A selection running THROUGH a line break should read as
        // reaching the end of the line, so paint one cell past the last
        // character rather than stopping short.
        if (has_sel && draw_end >= sel_start && draw_end < sel_end) {
            int col = col_of(t, i, draw_end) - t->hscroll;
            if (col >= 0 && col < max_cols)
                // text-measure-ok: same grid contract
                ugfx_fill_rect(s, x + col * char_w, rt, char_w, row_h, sel_bg);
        }
        // THE LINE'S END, with show_ws: a faint return arrow in the cell
        // after it (Notepad++'s and Word's paragraph mark). A wrapped row
        // ends at no character, so it gets none. After the selection's fill,
        // which covers the same cell, and tinted against it.
        if (t->show_ws && draw_end < t->count && t->buf[draw_end] == '\n') {
            int col = col_of(t, i, draw_end) - t->hscroll;
            if (col >= 0 && col < max_cols) {
                // text-measure-ok: same grid contract
                int ax = x + col * char_w, cy = ry + char_h / 2;
                int in_sel = has_sel && draw_end >= sel_start && draw_end < sel_end;
                uint32_t ink = mix(in_sel ? sel_bg : row_bg, in_sel ? sel_fg : fg, 80);
                int x0 = ax + 2, x1 = ax + char_w - 3, top = ry + char_h / 4;
                ugfx_fill_rect(s, x1, top, 1, cy - top + 1, ink);   // down...
                ugfx_fill_rect(s, x0, cy, x1 - x0, 1, ink);         // ...and back
                ugfx_fill_rect(s, x0 + 1, cy - 1, 1, 3, ink);       // the head
                ugfx_fill_rect(s, x0 + 2, cy - 2, 1, 5, ink);
            }
        }

        if (last_span(t, draw_end, next) || next <= i) break;
        if (t->buf[next - 1] == '\n') logical++;
        i = next;
    }
    ugfx_clip_restore(s, &saved);

    if (show_cursor) {
        int cl, cc;
        pos_of_index(t, max_cols, t->ed.cursor, &cl, &cc);
        cc -= t->hscroll;
        // text-measure-ok: same grid contract
        int cx = x + cc * char_w, cy = y + (cl - first_line) * row_h + above + disp;
        int shown = cl >= first_line && cl - first_line < visible_rows && cc >= 0 && cc <= max_cols;
        if (shown) uui_caret_at(s, cx, cy, CURSOR_BAR_W, char_h);
        if (shown && uui_caret_visible()) ugfx_fill_rect(s, cx, cy, CURSOR_BAR_W, char_h, fg);
    }
}

// `under`: the CHARACTER whose cells hold the point (a double click's
// word), and past a row's end its last character -- else the caret
// BOUNDARY nearest it, a click's.
static int hit(struct utext *t, int x, int y, int w, int h, int px, int py, int under) {
    int max_cols, visible_rows;
    text_box(t, &x, &y, &w, &h);
    grid(t, w, h, &max_cols, &visible_rows);
    int char_w = ugfx_char_w();

    wrap_ensure(t, max_cols);
    int first_line = clamp_scroll(t, t->wrap_cache.total_lines, visible_rows);

    int want_row = (py - y) / utext_row_h(t);
    if (want_row < 0) want_row = 0;
    if (want_row >= visible_rows) want_row = visible_rows - 1;
    int want_col = (px - x) / char_w + t->hscroll;
    if (want_col < 0) want_col = 0;

    // The SAME spans draw() used, walked the same way. Clicking past a
    // line's end lands at that end, which is what makes clicking in the
    // blank space after a short line behave.
    int i = line_begin(t, max_cols, first_line);
    for (int row = 0; row <= want_row; row++) {
        int draw_end, next;
        line_span(t, max_cols, i, &draw_end, &next);
        if (row == want_row) {
            // The character whose cells hold the column; past a tab's
            // middle is the far side of it, as in every editor.
            int vc = 0;
            for (int k = i, kn; k < draw_end; k = kn) {
                uint32_t cp;
                kn = char_at(t, k, &cp);
                int n = cells_at(t, cp, vc);
                if (want_col < vc + n)
                    return !under && n > 1 && want_col - vc >= (n + 1) / 2 ? kn : k;
                vc += n;
            }
            return under && draw_end > i ? char_before(t, draw_end) : draw_end;
        }
        if (last_span(t, draw_end, next) || next <= i)   // clicked below the last line
            return under && draw_end > i ? char_before(t, draw_end) : draw_end;
        i = next;
    }
    return t->count;
}

int utext_index_at_point(struct utext *t, int x, int y, int w, int h, int px, int py) {
    return hit(t, x, y, w, h, px, py, 0);
}

int utext_char_at_point(struct utext *t, int x, int y, int w, int h, int px, int py) {
    return hit(t, x, y, w, h, px, py, 1);
}

int utext_widest_line(struct utext *t, int w, int h) {
    int max_cols, visible_rows, x = 0, y = 0;
    text_box(t, &x, &y, &w, &h);
    grid(t, w, h, &max_cols, &visible_rows);
    wrap_ensure(t, max_cols);
    // While wrapping there is nothing to the right of the view by
    // construction, so the honest answer is the view's own width.
    if (t->wrap != UTEXT_WRAP_OFF) return max_cols;

    int widest = 0;
    for (int i = 0;;) {
        int draw_end, next;
        line_span(t, max_cols, i, &draw_end, &next);
        int w2 = col_of(t, i, draw_end);
        if (w2 > widest) widest = w2;
        if (last_span(t, draw_end, next) || next <= i) break;
        i = next;
    }
    return widest;
}

void utext_set_wrap(struct utext *t, int mode) {
    if (t->wrap == mode) return;
    t->wrap = mode;
    // A DOCUMENT COMING BACK SIDEWAYS with no way to say so is what an
    // hscroll left set would look like: wrapping puts nothing to the
    // right of the view, so the scrollbar that moved it is gone too.
    if (mode != UTEXT_WRAP_OFF) t->hscroll = 0;
    t->wrap_cache.valid = 0;
}

int utext_get_wrap(const struct utext *t) { return t->wrap; }

// --- cursor movement ---------------------------------------------------

static int line_start(const struct utext *t, int pos) {
    int i = pos;
    while (i > 0 && utext_at(t, i - 1) != '\n') i--;
    return i;
}

static int line_end(const struct utext *t, int pos) {
    int i = pos;
    while (i < t->count && utext_at(t, i) != '\n') i++;
    return i;
}

void utext_cursor_left(struct utext *t)  { t->ed.cursor = char_before(t, t->ed.cursor); }
void utext_cursor_right(struct utext *t) {
    uint32_t cp;
    if (t->ed.cursor < t->count) t->ed.cursor = char_at(t, t->ed.cursor, &cp);
}
void utext_cursor_home(struct utext *t)  { t->ed.cursor = line_start(t, t->ed.cursor); }
void utext_cursor_end(struct utext *t)   { t->ed.cursor = line_end(t, t->ed.cursor); }

static int line_up_from(const struct utext *t, int pos);
static int line_down_from(const struct utext *t, int pos);
void utext_cursor_up(struct utext *t)   { t->ed.cursor = line_up_from(t, t->ed.cursor); }
void utext_cursor_down(struct utext *t) { t->ed.cursor = line_down_from(t, t->ed.cursor); }

// --- editing -----------------------------------------------------------

static int raw_insert(struct utext *t, int at, char c) {
    if (t->count >= t->cap) return 0;
    for (int i = t->count; i > at; i--) t->buf[i] = t->buf[i - 1];
    t->buf[at] = c;
    t->count++;
    changed(t, at);
    return 1;
}

// A run at once: ONE move of the tail, not one per character.
static int raw_insert_n(struct utext *t, int at, const char *s, int n) {
    if (at < 0 || at > t->count) return 0;
    if (n > t->cap - t->count) n = t->cap - t->count;
    if (n <= 0) return 0;
    for (int i = t->count - 1; i >= at; i--) t->buf[i + n] = t->buf[i];
    for (int i = 0; i < n; i++) t->buf[at + i] = s[i];
    t->count += n;
    changed(t, at);
    return n;
}

static void raw_erase(struct utext *t, int start, int end) {
    if (start < 0) start = 0;
    if (end > t->count) end = t->count;
    if (start >= end) return;
    int n = end - start;
    for (int i = start; i < t->count - n; i++) t->buf[i] = t->buf[i + n];
    t->count -= n;
    changed(t, start);
}

// **AN INSERT LEAVES NOTHING SELECTED**, and that is not cosmetic. A
// CLICK arms a selection (utext_sel_start) whose anchor is the caret,
// which is invisible only while the two are equal -- so anything that
// then moves the caret without clearing turns the text it passed over
// into a selection. Pasting after a click drew the pasted text
// highlighted; pressing Enter after one highlighted the newline. The
// shared keymap already clears on an ordinary keystroke
// (uui_edit.c's insert path), so this is that same rule for the two
// entry points that do not go through it.
static const struct uui_edit_ops UTEXT_EDIT_OPS;

void utext_insert(struct utext *t, char c) {
    if (uui_edit_insert(&t->ed, &UTEXT_EDIT_OPS, t, t->ed.cursor, c)) t->ed.cursor++;
    utext_sel_clear(t);
}

void utext_delete(struct utext *t) {
    uint32_t cp;
    uui_edit_erase(&t->ed, &UTEXT_EDIT_OPS, t, t->ed.cursor, char_at(t, t->ed.cursor, &cp));
}

void utext_backspace(struct utext *t) {
    if (t->ed.cursor <= 0) return;
    int at = ugfx_text_backspace(t->buf, t->ed.cursor < t->count ? t->ed.cursor : t->count);
    uui_edit_erase(&t->ed, &UTEXT_EDIT_OPS, t, at, t->ed.cursor);
    t->ed.cursor = at;
}

// --- the shared edit core's view of this buffer ------------------------

static int ed_len(void *text) { return ((struct utext *)text)->count; }
static char ed_at(void *text, int i) { return utext_at((struct utext *)text, i); }
static int ed_insert(void *text, int i, char c) { return raw_insert((struct utext *)text, i, c); }
static void ed_erase(void *text, int s, int e) { raw_erase((struct utext *)text, s, e); }
static int ed_insert_text(void *text, int i, const char *s, int n) {
    return raw_insert_n((struct utext *)text, i, s, n);
}

// The four that make this MULTI-LINE. A single-line field leaves these
// NULL and the core declines Up/Down instead of pretending.
static int ed_line_start(void *text, int i) { return line_start((struct utext *)text, i); }
static int ed_line_end(void *text, int i)   { return line_end((struct utext *)text, i); }

// The same COLUMN on the line above or below, counted in cells, so a
// caret after `żółw` lands four characters in on the next line -- not
// seven bytes in, inside a character.
static int line_up_from(const struct utext *t, int pos) {
    int start = line_start(t, pos);
    if (start == 0) return pos;               // already on the first line
    int prev_start = line_start(t, start - 1);
    return index_at_col(t, prev_start, start - 1, col_of(t, start, pos));
}

static int line_down_from(const struct utext *t, int pos) {
    int start = line_start(t, pos);
    int end = line_end(t, pos);
    if (end >= t->count) return pos;          // already on the last line
    int next_start = end + 1;
    return index_at_col(t, next_start, line_end(t, next_start), col_of(t, start, pos));
}

static int ed_line_up(void *text, int pos)   { return line_up_from((struct utext *)text, pos); }
static int ed_line_down(void *text, int pos) { return line_down_from((struct utext *)text, pos); }

static const struct uui_edit_ops UTEXT_EDIT_OPS = {
    .len = ed_len,
    .at = ed_at,
    .insert = ed_insert,
    .erase = ed_erase,
    .line_start = ed_line_start,
    .line_end = ed_line_end,
    .line_up = ed_line_up,
    .line_down = ed_line_down,
    .insert_text = ed_insert_text,
};

// --- selection ---------------------------------------------------------

void utext_sel_start(struct utext *t) {
    t->ed.sel_anchor = t->ed.cursor;
    t->ed.sel_active = 1;
}

void utext_sel_clear(struct utext *t) { uui_edit_clear_selection(&t->ed); }

int utext_sel_present(const struct utext *t) { return uui_edit_has_selection(&t->ed); }

void utext_sel_range(const struct utext *t, int *out_start, int *out_end) {
    uui_edit_range(&t->ed, out_start, out_end);
}

void utext_sel_delete(struct utext *t) {
    uui_edit_delete_selection(&t->ed, &UTEXT_EDIT_OPS, t);
}

void utext_sel_all(struct utext *t) {
    t->ed.sel_anchor = 0;
    t->ed.sel_active = 1;
    t->ed.cursor = t->count;
}

void utext_sel_word(struct utext *t, int i) { uui_edit_select_word(&t->ed, &UTEXT_EDIT_OPS, t, i); }
void utext_sel_line(struct utext *t, int i) { uui_edit_select_line(&t->ed, &UTEXT_EDIT_OPS, t, i); }

int utext_sel_text(const struct utext *t, char *out, int cap) {
    int s, e;
    if (!utext_sel_present(t)) { if (cap > 0) out[0] = '\0'; return 0; }
    utext_sel_range(t, &s, &e);
    int n = e - s;
    for (int i = 0; i < n && i < cap; i++) out[i] = t->buf[s + i];
    if (cap > n) out[n] = '\0';
    return n; // the TRUE length, so an oversized selection can be refused
}

int utext_insert_text(struct utext *t, const char *s, int n) {
    // A paste over a selection is ONE step of the history.
    if (t->ed.undo) uui_undo_begin(t->ed.undo);
    utext_sel_delete(t);
    int put = 0;
    for (int i = 0; i < n;) {
        if (s[i] == '\r') { i++; continue; } // CRLF arrives as this buffer's own '\n'
        int j = i;
        while (j < n && s[j] != '\r') j++;
        int got = uui_edit_insert_text(&t->ed, &UTEXT_EDIT_OPS, t, t->ed.cursor, s + i, j - i);
        t->ed.cursor += got;
        put += got;
        if (got < j - i) break;   // full
        i = j;
    }
    if (t->ed.undo) uui_undo_end(t->ed.undo);
    utext_sel_clear(t);   // see utext_insert(): a paste selects nothing
    return put;
}

int utext_undo(struct utext *t) { return uui_edit_undo(&t->ed, &UTEXT_EDIT_OPS, t); }
int utext_redo(struct utext *t) { return uui_edit_redo(&t->ed, &UTEXT_EDIT_OPS, t); }
const struct uui_edit_ops *utext_edit_ops(void) { return &UTEXT_EDIT_OPS; }

int utext_key(struct utext *t, int key, unsigned mods) {
    if (key == '\t' && (mods & KEY_MOD_CTRL)) return 0;   // the app's: the next tab (ui/uui_tabs.h)
    if (!uui_key_is_shortcut(key, mods) && key == '\t' && t->tab_spaces && t->tab_width > 1) {
        // To the next stop, measured on the caret's logical line: what a
        // Tab would have filled, typed as spaces.
        int ls = line_start(t, t->ed.cursor);
        int n = t->tab_width - col_of(t, ls, t->ed.cursor) % t->tab_width;
        char sp[16];
        for (int i = 0; i < n && i < (int)sizeof sp; i++) sp[i] = ' ';
        utext_insert_text(t, sp, n < (int)sizeof sp ? n : (int)sizeof sp);
        return 1;
    }
    if (!uui_key_is_shortcut(key, mods) && (key == '\n' || key == '\r') && t->auto_indent) {
        // THE INDENT OF THE LINE ABOVE, up to the caret: Enter in the
        // middle of the indent does not invent more of it.
        int ls = line_start(t, t->ed.cursor);
        char ind[1 + 64];
        int n = 0;
        ind[n++] = '\n';
        for (int i = ls; i < t->ed.cursor && n < (int)sizeof ind; i++) {
            char c = t->buf[i];
            if (c != ' ' && c != '\t') break;
            ind[n++] = c;
        }
        utext_insert_text(t, ind, n);
        return 1;
    }
    return uui_edit_key(&t->ed, &UTEXT_EDIT_OPS, t, key, mods);
}
