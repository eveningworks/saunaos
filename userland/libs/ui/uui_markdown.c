// A Markdown document, drawn as a document -- see ui/uui_markdown.h for
// the split with base/umd.h, which owns what Markdown MEANS.
#include "ui/uui_markdown.h"
#include "ui/uui_widget.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "ui/uui_route.h"     // UUI_NOWHERE
#include "base/umd.h"
#include "base/udclick.h"
#include "base/ugrow.h"
#include "keyboard.h"
#include <stdlib.h>
#include <string.h>

// The faces this loads for itself. The session fonts cover body text and
// bold; what they cannot give is a bigger heading or a real monospace.
enum { F_H1, F_H2, F_MONO, F_ITALIC };

#define HEAD_FONT "/usr/share/fonts/liberation-sans-bold.ttf"
#define MONO_FONT "/usr/share/fonts/dejavu-sans-mono.ttf"
#define ITALIC_FONT "/usr/share/fonts/liberation-sans-italic.ttf"

// A word being built. Long enough for any word in prose and for a URL;
// an overlong token is flushed early rather than truncated, so it runs
// on instead of losing its tail -- base/umd.c's e_ch makes the same call.
#define WORD_CAP 128

// One walk over the document does BOTH jobs: it always measures, and it
// draws only when it has a surface. Two walks would be two ideas of how
// tall a heading is, and the scrollbar would disagree with the page.
struct md_ctx {
    struct uui_markdown *m;
    struct ugfx_surface *s;   // NULL while measuring

    int left, right;          // the text column, in document coordinates
    int pen_x, pen_y;         // pen_y is DOCUMENT space
    int ox, oy;               // added at the moment of drawing, so one
                              // walk can measure (offset irrelevant) and
                              // draw (offset by the scroll)
    int hang;                 // continuation indent for the current block
    int open;                 // a line has been started and not yet ended

    char w[WORD_CAP];
    unsigned st[WORD_CAP];
    int wn;
    int w_px;                 // the pending word's width
    int w_last, w_last_px;    // where its last character starts, and that character's width

    // The heading level being flowed, 0 for body text. IN THE CONTEXT
    // rather than a file static: two of these widgets in one app would
    // otherwise share it, and a static that is only safe because two
    // walks never interleave is a trap waiting for the day one does.
    int level;
    unsigned istyle;          // the inline walk's style across a block's lines
    int struck;               // the last word placed ended struck through
    int joined;               // the next piece runs on from a cut word: no space

    // The shown text (uui_markdown.h's "the selection"), when `track`.
    int track;
    int pos;                  // the index of the next character
    int nl;                   // line breaks owed before it, none at the page's end
    int live;                 // something shown since the last break
    int no_space;             // the space before the next word is only a gap
    int lo, hi;               // the selected part, for a draw
    int collect;              // into m->plain
    int hit, hx, hy;          // looking for the character nearest a point...
    int best_dx, best_dy;
    int hit_at, hit_char;     // ...the caret's index there, and the character's
};

// --- the shown text ---------------------------------------------------

static void put_plain(struct md_ctx *c, const char *s, int n) {
    struct uui_markdown *m = c->m;
    if (c->collect && UGROW(m->plain, m->plain_cap, c->pos + n + 1)) memcpy(m->plain + c->pos, s, (size_t)n);
    else c->collect = 0;
    c->pos += n;
}

static int away(int p, int from, int size) { return p < from ? from - p : p >= from + size ? p - from - size + 1 : 0; }

// THE ONE PLACE A SHOWN CHARACTER IS COUNTED: its bytes, and where it is in
// document pixels (w 0 for one with no place, a wrapped line's space). 1
// when it is selected.
static int shown(struct md_ctx *c, const char *s, int n, int x, int y, int w, int h) {
    if (!c->track) return 0;
    if (!c->pos) c->nl = 0;
    for (; c->nl > 0; c->nl--) put_plain(c, "\n", 1);
    int at = c->pos;
    put_plain(c, s, n);
    c->live = 1;
    if (c->hit && w > 0) {
        int dx = away(c->hx, x, w), dy = away(c->hy, y, h);
        if (dy < c->best_dy || (dy == c->best_dy && dx < c->best_dx)) {
            c->best_dx = dx;
            c->best_dy = dy;
            c->hit_char = at;
            c->hit_at = c->hx >= x + w / 2 ? c->pos : at;
        }
    }
    return at >= c->lo && at < c->hi;
}

// --- fonts ------------------------------------------------------------

static void load_face(struct uui_markdown_face *f, const char *path, int px, int bold) {
    unsigned long need = ugfx_font_arena_size(px);
    f->arena = malloc(need);
    if (!f->arena) return;
    f->ok = ugfx_font_load(path, px, bold, &f->font, f->arena, need);
    if (!f->ok) { free(f->arena); f->arena = 0; }
}

// ONCE, and lazily: the faces need ugfx_font_init() to have run, which
// uapp does at startup but a widget cannot assume at init() time.
static void ensure_faces(struct uui_markdown *m) {
    if (m->faces_tried) return;
    m->faces_tried = 1;
    int base = ugfx_char_h();
    if (base < 8) return;                  // no font yet; try again never
    // HEAD_FONT is the bold FILE: asked to embolden it too, every stroke doubled.
    load_face(&m->face[F_H1], HEAD_FONT, base * 9 / 5, 0);
    load_face(&m->face[F_H2], HEAD_FONT, base * 7 / 5, 0);
    load_face(&m->face[F_MONO], MONO_FONT, ugfx_font_session_px(), 0);   // the text's own size
    load_face(&m->face[F_ITALIC], ITALIC_FONT, ugfx_font_session_px(), 0);
}

static const struct ugfx_font *face_or(struct uui_markdown *m, int i,
                                        const struct ugfx_font *fallback) {
    return m->face[i].ok ? &m->face[i].font : fallback;
}

// The face a style asks for. A failed load falls back to the session
// bold, so a machine with no fonts on disk still renders a document
// whose headings are at least distinguishable.
static const struct ugfx_font *style_font(struct uui_markdown *m, unsigned style, int level) {
    const struct ugfx_font *bold = ugfx_font_session(UGFX_FONT_BOLD);
    if (level == 1) return face_or(m, F_H1, bold);
    if (level == 2) return face_or(m, F_H2, bold);
    if (level >= 3) return bold;
    if (style & UMD_STYLE_CODE) return face_or(m, F_MONO, ugfx_font_session(UGFX_FONT_REGULAR));
    if (style & UMD_STYLE_BOLD) return bold;
    if (style & UMD_STYLE_ITALIC) return face_or(m, F_ITALIC, ugfx_font_session(UGFX_FONT_REGULAR));
    return ugfx_font_session(UGFX_FONT_REGULAR);
}

static int font_h(const struct ugfx_font *f) {
    const struct ugfx_font *was = ugfx_set_font(f);
    int h = ugfx_char_h();
    ugfx_set_font(was);
    return h;
}

static int char_px(const struct ugfx_font *f, uint32_t cp) {
    const struct ugfx_font *was = ugfx_set_font(f);
    int a = ugfx_cp_advance(cp);
    ugfx_set_font(was);
    return a;
}

// The character starting at txt[i] of a run of `n`: its codepoint, and
// the index after it. Decoded in the CHARACTER'S OWN FONT's mode, so a
// code span in a code-page font would still read a byte at a time.
static int run_char(const struct ugfx_font *f, const char *txt, int i, int n, uint32_t *cp) {
    const struct ugfx_font *was = ugfx_set_font(f);
    int nx = ugfx_text_decode(txt, i, n, cp);
    ugfx_set_font(was);
    return nx > i ? nx : i + 1;
}

// --- drawing primitives ----------------------------------------------

// Code is drawn on a tinted ground, the way every Markdown renderer
// marks it -- derived from the theme's panel colour rather than picked,
// so it follows a theme change (docs/gui-guidelines.md).
static uint32_t code_bg(void) { return UTHEME_PANEL_BG; }

// The word's one run of inline code, as [*a, *b), if the APP calls it a
// link: `ping`, and `ping`, with the comma outside the code. 0 if not.
static int link_span(struct md_ctx *c, const char *txt, const unsigned *st, int n,
                     int *a, int *b, char *out, int cap) {
    if (!c->m->is_link) return 0;
    int i = 0;
    while (i < n && !(st[i] & UMD_STYLE_CODE)) i++;
    int j = i;
    while (j < n && (st[j] & UMD_STYLE_CODE)) j++;
    if (i == j || j - i >= cap) return 0;
    for (int k = j; k < n; k++) if (st[k] & UMD_STYLE_CODE) return 0;  // two runs: not one name
    for (int k = i; k < j; k++) out[k - i] = txt[k];
    out[j - i] = '\0';
    if (!c->m->is_link(c->m->link_ctx, out)) return 0;
    *a = i;
    *b = j;
    return 1;
}

// *Emphasis* and ~~strikes~~, and the text's own letters: this has the faces.
#define PAGE_WALK (UMD_WALK_EMPHASIS | UMD_WALK_UTF8)

// ONE BASELINE A LINE, whatever faces are on it: each cell is placed by its
// baseline against the text face's, and the line is as tall as all of them so
// placed -- a code span's ground and its underscores reach the mono face's full
// height, and a pitch from the text face alone let the next line's ground paint
// over them. `*lead` is how far under the line's top the text face starts.
static int line_box(struct md_ctx *c, int *lead) {
    static const unsigned FACES[] = { 0, UMD_STYLE_BOLD, UMD_STYLE_ITALIC, UMD_STYLE_CODE };
    const struct ugfx_font *text = style_font(c->m, 0, c->level);
    int top = 0, bottom = 0;
    for (int i = 0; i < (int)(sizeof FACES / sizeof FACES[0]); i++) {
        const struct ugfx_font *f = style_font(c->m, FACES[i], c->level);
        int at = ugfx_baseline_shift(f, text), end = at + font_h(f);
        if (at < top) top = at;
        if (end > bottom) bottom = end;
    }
    if (lead) *lead = -top;
    return bottom - top + (c->level ? 2 : 1);
}

static int line_height(struct md_ctx *c) { return line_box(c, 0); }

static void put_run(struct md_ctx *c, int x, int y, const char *txt,
                     const unsigned *st, int n, int level) {
    if (!c->s && !c->track) return;
    int pitch = c->track ? line_height(c) : 0;
    if (!c->s) {
        for (int i = 0, nx; i < n; i = nx) {
            const struct ugfx_font *f = style_font(c->m, st[i], level);
            uint32_t cp;
            nx = run_char(f, txt, i, n, &cp);
            int adv = c->hit ? char_px(f, cp) : 0;
            shown(c, txt + i, nx - i, x, y, adv, pitch);
            x += adv;
        }
        return;
    }
    x += c->ox;
    y += c->oy;
    char target[UUI_MD_LINK_MAX];
    int la = -1, lb = -1, lx = 0, lh = 0, li = -1, lead;
    line_box(c, &lead);
    const struct ugfx_font *text = style_font(c->m, 0, level);
    if (!level && link_span(c, txt, st, n, &la, &lb, target, sizeof target) &&
        c->m->link_n < UUI_MD_LINKS) {
        li = c->m->link_n++;
        strlcpy(c->m->link[li].target, target, sizeof c->m->link[li].target);
    }
    for (int i = 0, nx; i < n; i = nx) {
        // A CHARACTER at a time, styled by its first byte: a UTF-8
        // sequence is one glyph, never two Latin-1 ones.
        const struct ugfx_font *f = style_font(c->m, st[i], level);
        uint32_t cp;
        nx = run_char(f, txt, i, n, &cp);
        int adv = char_px(f, cp);
        int line_h = font_h(f), fy = y + lead + ugfx_baseline_shift(f, text);
        int in_link = li >= 0 && i >= la && i < lb;
        int sel = shown(c, txt + i, nx - i, x - c->ox, y - c->oy, adv, pitch);
        uint32_t fg = UTHEME_TEXT;
        if (in_link) {
            // A link is the accent on the page's own ground -- no code tint,
            // which would read as "a name to type" rather than "go there".
            fg = li == c->m->hover_link ? uui_state_bg(UTHEME_ACCENT, UUI_STATE_PRESSED)
                                        : UTHEME_ACCENT;
            if (i == la) lx = x;
            lh = line_h;
        } else if (st[i] & UMD_STYLE_CODE) {
            ugfx_fill_rect(c->s, x, fy, adv, line_h, code_bg());
        }
        if (sel) { ugfx_fill_rect(c->s, x, y, adv, pitch, UTHEME_SELECTION); fg = utheme_on_selection(fg); }
        const struct ugfx_font *was = ugfx_set_font(f);
        ugfx_draw_cp(c->s, x, fy, cp, fg,
                     sel ? UTHEME_SELECTION
                         : (st[i] & UMD_STYLE_CODE) && !in_link ? code_bg() : UTHEME_WHITE);
        ugfx_set_font(was);
        if (st[i] & UMD_STYLE_STRIKE) ugfx_fill_rect(c->s, x, fy + line_h * 5 / 9, adv, ugfx_px(1), fg);
        x += adv;
        if (in_link && nx >= lb && i < lb) {
            ugfx_fill_rect(c->s, lx, fy + line_h - 1, x - lx, 1, fg);   // the underline
            c->m->link[li].x = lx;
            c->m->link[li].y = fy;
            c->m->link[li].w = x - lx;
            c->m->link[li].h = lh;
        }
    }
}

// --- the paragraph flow ------------------------------------------------
//
// The pixel twin of base/umd.c's e_word: a word is buffered, measured,
// and placed -- wrapping when it does not fit. Kept here rather than in
// umd because WHERE a line breaks is a property of the renderer's
// medium, and umd's is columns.

static void flush_word(struct md_ctx *c) {
    if (c->wn == 0) return;
    int space = 0, spaced = c->open && !c->joined;
    if (spaced) space = char_px(style_font(c->m, 0, c->level), ' ');
    if (c->open && c->pen_x + space + c->w_px > c->right) {
        c->pen_y += line_height(c);
        c->pen_x = c->hang;
        space = 0;
    } else if (!c->open) {
        c->open = 1;
        space = 0;
    }
    if (spaced && !c->no_space && shown(c, " ", 1, c->pen_x, c->pen_y, space, c->track ? line_height(c) : 0) && c->s)
        ugfx_fill_rect(c->s, c->ox + c->pen_x, c->oy + c->pen_y, space, line_height(c), UTHEME_SELECTION);
    c->no_space = c->joined = 0;
    // A line through two words runs on through the space between them.
    int lead;
    line_box(c, &lead);
    if (c->s && space && c->struck && (c->st[0] & UMD_STYLE_STRIKE))
        ugfx_fill_rect(c->s, c->ox + c->pen_x, c->oy + c->pen_y + lead + font_h(style_font(c->m, 0, c->level)) * 5 / 9,
                       space, ugfx_px(1), UTHEME_TEXT);
    c->struck = (c->st[c->wn - 1] & UMD_STYLE_STRIKE) != 0;
    put_run(c, c->pen_x + space, c->pen_y, c->w, c->st, c->wn, c->level);
    c->pen_x += space + c->w_px;
    c->wn = 0;
    c->w_px = 0;
    c->w_last = c->w_last_px = 0;
}

static void md_sink(void *ctx, char ch, unsigned style) {
    struct md_ctx *c = (struct md_ctx *)ctx;
    if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
        flush_word(c);
        return;
    }
    // An overlong token is placed as a CONTINUATION rather than dropped
    // -- and cut BETWEEN characters: a continuation byte stays with its
    // lead while there is room for a whole sequence (4 bytes).
    int cont = ((unsigned char)ch & 0xC0) == 0x80;
    if (c->wn >= WORD_CAP - 1 || (c->wn >= WORD_CAP - 4 && !cont)) { flush_word(c); c->joined = 1; }
    // A continuation byte extends the LAST character, which is measured
    // again from its lead byte; any other byte starts a new one. A byte's
    // own advance means nothing until its sequence is complete.
    if (!cont || c->wn == 0) {
        c->w_last = c->wn;
        c->w_last_px = 0;
    }
    c->w[c->wn] = ch;
    c->st[c->wn] = style;
    c->wn++;
    c->w_px -= c->w_last_px;
    c->w_last_px = 0;
    for (int i = c->w_last, nx; i < c->wn; i = nx) {   // one character, or a stray byte or two
        const struct ugfx_font *f = style_font(c->m, c->st[i], c->level);
        uint32_t cp;
        nx = run_char(f, c->w, i, c->wn, &cp);
        c->w_last_px += char_px(f, cp);
    }
    c->w_px += c->w_last_px;
}

// Ends the current flowed block and leaves the pen on a fresh line.
static void end_block(struct md_ctx *c) {
    flush_word(c);
    c->joined = c->no_space = 0;
    if (c->live && !c->nl) c->nl = 1;
    c->live = 0;
    if (c->open) c->pen_y += line_height(c);
    c->open = 0;
    c->istyle = PAGE_WALK;
    c->pen_x = c->left;
    c->hang = c->left;
}

static void feed(struct md_ctx *c, const char *s, int n) {
    umd_inline_walk_from(s, n, &c->istyle, md_sink, c);
    flush_word(c);   // the LINE BREAK IS WHITESPACE (base/umd.c says why)
}

// --- the document walk -------------------------------------------------

static void hrule(struct md_ctx *c, int strong) {
    if (!c->s) return;
    ugfx_fill_rect(c->s, c->ox + c->left, c->oy + c->pen_y, c->right - c->left,
                    strong ? 2 : 1, UTHEME_BORDER);
}

// Walks every block, measuring always, drawing when `cx->s` is set and
// counting the shown text when `cx->track` is. Returns the document's
// height in pixels -- the part walked, for a point found before the end.
static int walk_as(struct md_ctx *cx, int text_w)
{
    struct md_ctx c = *cx;
    struct uui_markdown *m = c.m;
    struct ugfx_surface *s = c.s;
    c.istyle = PAGE_WALK;
    c.left = 0;
    c.right = text_w;
    c.pen_x = 0;
    c.hang = 0;

    int body_h = font_h(ugfx_font_session(UGFX_FONT_REGULAR));
    int gap = body_h / 2;
    int fence = 0;
    int table_row = 0;
    m->fold_n = 0;       // re-recorded by every walk, measuring or drawing
    int folds = 0;       // <details> seen so far: the next one's number
    int fold = -1;       // the fold whose summary comes next
    int hiding = 0;      // >0: inside a closed fold, this deep

    int i = 0;
    while (i < m->len) {
        if (m->find_at && i >= m->find_at - 1 && m->found_y < 0) m->found_y = c.pen_y;
        if (c.hit && !c.best_dy && c.pen_y > c.hy) break;   // the rest is further away
        const char *ln;
        int n = umd_next_line(m->src, m->len, &i, &ln);

        int arg = 0;
        const char *txt = ln;
        int tn = n;
        enum umd_block kind = umd_classify(ln, n, &arg, &txt, &tn);

        // INSIDE A CLOSED FOLD only the folds are counted -- so every
        // fold keeps its number whichever are open -- and the end that
        // matches is waited for; nothing is drawn or measured.
        if (hiding) {
            if (kind == UMD_DETAILS) { hiding++; folds++; }
            else if (kind == UMD_DETAILS_END) hiding--;
            continue;
        }
        if (!fence && kind == UMD_DETAILS) {
            end_block(&c);
            fold = folds++;
            if (fold < UUI_MD_FOLDS && !(m->fold_known & (1u << fold))) {
                m->fold_known |= 1u << fold;
                if (arg) m->fold_open |= 1u << fold;
            }
            continue;
        }
        if (!fence && kind == UMD_DETAILS_END) { end_block(&c); continue; }
        if (!fence && kind == UMD_SUMMARY) {
            // THE ROW THAT OPENS IT: a chevron and the summary in bold on
            // the panel tint, the width of the text. A summary with no
            // <details> above it is drawn the same, and opens nothing.
            end_block(&c);
            int k = fold;
            fold = -1;
            int open = k < 0 || k >= UUI_MD_FOLDS || (m->fold_open & (1u << k));
            c.pen_y += gap / 2;
            int lh = line_height(&c) + body_h / 2;
            int y0 = c.pen_y;
            if (s) {
                uint32_t bg = (k >= 0 && k == m->hover_fold)
                              ? uui_state_bg(UTHEME_PANEL_BG, UUI_STATE_HOVER) : UTHEME_PANEL_BG;
                int rx = c.ox + c.left, ry = c.oy + y0, rw = c.right - c.left;
                ugfx_fill_rect(s, rx, ry, rw, lh, bg);
                ugfx_fill_rect(s, rx, ry, rw, 1, UTHEME_BORDER);
                ugfx_fill_rect(s, rx, ry + lh - 1, rw, 1, UTHEME_BORDER);
                // The chevron points at what a click does: right while
                // shut, down while open -- every tree and disclosure row.
                int cx = rx + body_h / 2, cy = ry + lh / 2, a = body_h / 4;
                if (open) {
                    ugfx_draw_line(s, cx - a, cy - a / 2, cx, cy + a / 2, UTHEME_TEXT, GEOM_AA);
                    ugfx_draw_line(s, cx, cy + a / 2, cx + a, cy - a / 2, UTHEME_TEXT, GEOM_AA);
                } else {
                    ugfx_draw_line(s, cx - a / 2, cy - a, cx + a / 2, cy, UTHEME_TEXT, GEOM_AA);
                    ugfx_draw_line(s, cx + a / 2, cy, cx - a / 2, cy + a, UTHEME_TEXT, GEOM_AA);
                }
            }
            // Recorded in DOCUMENT coordinates, by the measuring walk too:
            // the layout log is taken before a frame is drawn, and a row
            // known only from drawing was always a frame late.
            if (k >= 0 && k < UUI_MD_FOLDS && m->fold_n < UUI_MD_FOLDS) {
                struct uui_md_fold *r = &m->fold_row[m->fold_n++];
                r->x = c.left; r->y = y0; r->w = c.right - c.left; r->h = lh; r->k = k;
            }
            c.pen_y = y0 + body_h / 4;
            c.left += body_h + body_h / 2;   // the text clears the chevron
            c.level = 3;                     // bold, at body size
            c.pen_x = c.left;
            c.hang = c.left;
            c.open = 1;
            c.no_space = 1;
            feed(&c, txt, tn);
            if (c.live) c.nl = 1;
            c.live = c.no_space = 0;
            c.level = 0;
            c.left = 0;
            c.open = 0;
            c.pen_x = c.hang = 0;
            c.pen_y = y0 + lh + gap / 2;
            if (!open) hiding = 1;
            continue;
        }

        if (kind == UMD_FENCE) { end_block(&c); fence = !fence; continue; }

        if (fence || kind == UMD_PRE) {
            // VERBATIM: no wrapping and no markup, on a tinted ground
            // that runs the full width so a block reads as one slab
            // rather than as ragged lines.
            end_block(&c);
            const struct ugfx_font *f = face_or(m, F_MONO,
                                                 ugfx_font_session(UGFX_FONT_REGULAR));
            int lh = font_h(f);
            if (s)
                ugfx_fill_rect(s, c.ox + c.left, c.oy + c.pen_y,
                                c.right - c.left, lh, code_bg());
            if (s || c.track) {
                const struct ugfx_font *was = ugfx_set_font(f);
                int x = c.left + body_h / 2;
                const char *v = fence ? ln : txt;
                int vn = fence ? n : tn;
                uint32_t cp;
                for (int k = 0, nx; (nx = ugfx_text_decode(v, k, vn, &cp)) > k; k = nx) {
                    int adv = ugfx_cp_advance(cp);
                    int sel = shown(&c, v + k, nx - k, x, c.pen_y, adv, lh);
                    if (s && sel) ugfx_fill_rect(s, c.ox + x, c.oy + c.pen_y, adv, lh, UTHEME_SELECTION);
                    if (s)
                        ugfx_draw_cp(s, c.ox + x, c.oy + c.pen_y, cp, sel ? utheme_on_selection(UTHEME_TEXT) : UTHEME_TEXT,
                                     sel ? UTHEME_SELECTION : code_bg());
                    x += adv;
                }
                ugfx_set_font(was);
                c.nl++;   // a blank line of code is a line
                c.live = 0;
            }
            c.pen_y += lh;
            continue;
        }

        switch (kind) {
        case UMD_BLANK:
            end_block(&c);
            table_row = 0;
            c.pen_y += gap;
            if (c.nl < 2) c.nl = 2;
            break;

        case UMD_HEADING: {
            end_block(&c);
            c.pen_y += gap;
            c.level = arg;
            feed(&c, txt, tn);
            end_block(&c);
            c.level = 0;
            // A RULE UNDER THE TOP TWO LEVELS, which is what makes a
            // long page scannable -- GitHub, and every Markdown style
            // sheet since, draws one.
            if (arg <= 2) {
                c.pen_y += 2;
                hrule(&c, arg == 1);
                c.pen_y += gap;
            }
            break;
        }

        case UMD_RULE:
            end_block(&c);
            c.pen_y += gap;
            hrule(&c, 0);
            c.pen_y += gap;
            break;

        case UMD_BULLET:
        case UMD_NUMBERED: {
            end_block(&c);
            // A HANGING INDENT: the marker sits at the margin and the
            // text wraps under the text, not under the bullet. That one
            // detail is most of what makes a list look like a list.
            int marker_px = char_px(ugfx_font_session(UGFX_FONT_REGULAR), 'M') * 2;
            if (s || c.track) {
                int lead, box = line_box(&c, &lead), pitch = c.track ? box : 0;
                const struct ugfx_font *bold = ugfx_font_session(UGFX_FONT_BOLD), *was = ugfx_set_font(bold);
                lead += ugfx_baseline_shift(bold, style_font(m, 0, 0));
                int x = c.left;
                const char *mk = kind == UMD_BULLET ? "-" : ln;
                int mn = kind == UMD_BULLET ? 1 : arg;
                uint32_t cp;
                for (int k = 0, nx; (nx = ugfx_text_decode(mk, k, mn, &cp)) > k && (cp & UGFX_CP_VALUE) != ' '; k = nx) {
                    int adv = ugfx_cp_advance(cp);
                    int sel = shown(&c, mk + k, nx - k, x, c.pen_y, adv, pitch);
                    if (s && sel) ugfx_fill_rect(s, c.ox + x, c.oy + c.pen_y, adv, pitch, UTHEME_SELECTION);
                    if (s)
                        ugfx_draw_cp(s, c.ox + x, c.oy + c.pen_y + lead, cp, sel ? utheme_on_selection(UTHEME_ACCENT) : UTHEME_ACCENT,
                                     sel ? UTHEME_SELECTION : UTHEME_WHITE);
                    x += adv;
                }
                ugfx_set_font(was);
            }
            c.pen_x = c.left + marker_px;
            c.hang = c.left + marker_px;
            c.open = 1;
            feed(&c, txt, tn);
            break;
        }

        case UMD_TABLE: {
            end_block(&c);
            if (arg) break;   // the ---|--- rule row draws nothing
            // Even columns: the widths a terminal derives from the
            // header do not survive a proportional font, and an even
            // split reads correctly for the tables these pages carry.
            int cols = 0;
            for (int k = 0; k < n; k++) if (ln[k] == '|') cols++;
            if (cols < 2) break;
            cols -= 1;
            int cw = (c.right - c.left) / (cols > 0 ? cols : 1);
            int col = 0, k = 1;
            c.level = table_row == 0 ? 3 : 0;   // the header row is bold
            while (k <= n && col < cols) {
                int start = k;
                while (k < n && ln[k] != '|') k++;
                c.pen_x = c.left + col * cw;
                c.hang = c.pen_x;
                c.right = c.left + (col + 1) * cw - 4;
                c.open = 1;
                if (col) shown(&c, "\t", 1, 0, 0, 0, 0);
                c.no_space = 1;
                feed(&c, ln + start, k - start);
                c.right = text_w;
                col++;
                k++;
            }
            c.level = 0;
            c.open = 1;
            end_block(&c);
            table_row++;
            break;
        }

        default:
            // A paragraph, fed one source line at a time -- the wrap is
            // this renderer's, not the author's.
            if (!c.open) { c.pen_x = c.left; c.hang = c.left; }
            feed(&c, txt, tn);
            break;
        }
    }
    end_block(&c);
    *cx = c;
    return c.pen_y;
}

// A walk that draws when `s` is set, with the selection in it.
static int walk(struct uui_markdown *m, struct ugfx_surface *s, int text_w, int origin_x, int origin_y) {
    struct md_ctx c = { .m = m, .s = s, .ox = origin_x, .oy = origin_y };
    if (s && uui_edit_has_selection(&m->ed)) {
        c.track = 1;
        uui_edit_range(&m->ed, &c.lo, &c.hi);
    }
    return walk_as(&c, text_w);
}

// --- the widget --------------------------------------------------------

static int bar_width(struct uui_markdown *m) {
    if (m->bar_w > 0) return m->bar_w;
    return uui_scrollbar_overlay_width();   // the overlay bar's strip
}

void uui_markdown_init(struct uui_markdown *m) {
    for (unsigned i = 0; i < sizeof *m; i++) ((char *)m)[i] = 0;
    m->thumb_grab = -1;
    m->armed_link = m->hover_link = -1;
    m->armed_fold = m->hover_fold = -1;
    uui_edit_init(&m->ed);
    m->ed.flags = UUI_EDIT_READONLY;
}

// The shown text is another one: nothing in it is selected.
static void forget_plain(struct uui_markdown *m) {
    m->plain_ok = m->plain_len = m->selecting = 0;
    uui_edit_init(&m->ed);
    m->ed.flags = UUI_EDIT_READONLY;
}

// A fold row where it sits now, in widget coordinates: 0 when scrolled
// out of the band, which is then neither clickable nor reported.
static int text_x(struct uui_markdown *m);

static int fold_rect(const struct uui_markdown *m, int i, int *x, int *y, int *w, int *h) {
    const struct uui_md_fold *r = &m->fold_row[i];
    *x = text_x((struct uui_markdown *)m) + r->x;
    *y = m->y - m->scroll + r->y;
    *w = r->w;
    *h = r->h;
    return *y + *h > m->y && *y < m->y + m->h;
}

// The fold whose row is under (cx, cy), or -1.
static int fold_at(const struct uui_markdown *m, int cx, int cy) {
    for (int i = 0; i < m->fold_n; i++) {
        int x, y, w, h;
        if (fold_rect(m, i, &x, &y, &w, &h) && uui_hit(x, y, w, h, cx, cy))
            return m->fold_row[i].k;
    }
    return -1;
}

void uui_markdown_set_links(struct uui_markdown *m,
                            int (*is_link)(void *ctx, const char *word), void *ctx) {
    m->is_link = is_link;
    m->link_ctx = ctx;
}

int uui_markdown_take_link(struct uui_markdown *m, char *out, int cap) {
    if (!m->taken[0]) return 0;
    strlcpy(out, m->taken, (size_t)cap);
    m->taken[0] = '\0';
    return 1;
}

// The link drawn under (cx, cy) in the LAST frame, or -1. Only what was
// drawn is recorded, so a link scrolled out of view cannot be clicked.
static int link_at(const struct uui_markdown *m, int cx, int cy) {
    for (int i = 0; i < m->link_n; i++)
        if (m->link[i].w > 0 && uui_hit(m->link[i].x, m->link[i].y, m->link[i].w,
                                         m->link[i].h, cx, cy))
            return i;
    return -1;
}

void uui_markdown_set_text(struct uui_markdown *m, const char *src, int len) {
    if (m->src == src && m->len == len) return;   // a redraw must not jump to the top
    forget_plain(m);
    m->src = src;
    m->len = len;
    m->scroll = 0;
    m->link_n = 0;                  // the old page's links are gone
    m->armed_link = m->hover_link = -1;
    m->fold_n = 0;                  // ...and its folds, open or shut
    m->fold_open = m->fold_known = 0;
    m->armed_fold = m->hover_fold = -1;
}

static int text_width(struct uui_markdown *m);
static int page_pad(void) { return ugfx_char_w(); }

void uui_markdown_set_text_live(struct uui_markdown *m, const char *src, int len) {
    if (m->src != src) m->link_n = 0;
    forget_plain(m);
    m->src = src;
    m->len = len;
    m->m_w = -1;                    // the measure no longer describes it
    m->armed_link = m->hover_link = -1;
}

int uui_markdown_y_of(struct uui_markdown *m, int pos) {
    if (!m->src || m->len <= 0 || m->w <= 0) return 0;
    ensure_faces(m);
    m->find_at = pos + 1;
    m->found_y = -1;
    int h = walk(m, 0, text_width(m), 0, 0);
    int y = m->found_y < 0 ? h : m->found_y;
    m->find_at = 0;
    return y;
}

void uui_markdown_set_geometry(struct uui_markdown *m, int x, int y, int w, int h) {
    m->x = x; m->y = y; m->w = w; m->h = h;
}

void uui_markdown_natural_size(const struct uui_markdown *m, int *out_w, int *out_h) {
    (void)m;
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
}

static int text_room(struct uui_markdown *m) { return m->w - bar_width(m) - 2 * page_pad(); }

static int text_width(struct uui_markdown *m) {
    int w = text_room(m);
    if (m->column && w > m->column) w = m->column;
    return w > 16 ? w : 16;
}

static int text_x(struct uui_markdown *m) {
    int spare = text_room(m) - text_width(m);
    return m->x + page_pad() + (spare > 0 ? spare / 2 : 0);
}

static void clamp_scroll(struct uui_markdown *m) {
    int max = m->doc_h - m->h;
    if (max < 0) max = 0;
    if (m->scroll > max) m->scroll = max;
    if (m->scroll < 0) m->scroll = 0;
}

void uui_markdown_draw(struct ugfx_surface *s, struct uui_markdown *m) {
    ensure_faces(m);
    ugfx_fill_rect(s, m->x, m->y, m->w, m->h, UTHEME_WHITE);
    if (!m->src || m->len <= 0) return;

    int tw = text_width(m);

    // MEASURED FIRST, with no surface: the scrollbar and the clamp both
    // need the document's height before a single glyph is placed -- and
    // only when something it depends on has changed, since the measure
    // is a whole walk of the document and most frames change neither
    // the text nor the width.
    if (m->m_src != m->src || m->m_len != m->len || m->m_w != tw ||
        m->m_folds != m->fold_open) {
        m->doc_h = walk(m, 0, tw, 0, 0);
        m->m_src = m->src;
        m->m_len = m->len;
        m->m_w = tw;
        m->m_folds = m->fold_open;
    }
    clamp_scroll(m);

    // The document is drawn into a CLIPPED band, so a block that
    // straddles the edge is cut rather than spilling over the chrome --
    // the widget draws whole blocks and lets the clip do the rest.
    ugfx_set_clip_rect(s, m->x, m->y, m->w - bar_width(m), m->h);
    m->link_n = 0;   // re-recorded as they are drawn
    walk(m, s, tw, text_x(m), m->y - m->scroll);
    // A link whose word is under the clip still recorded its full rect;
    // the part outside the band is not clickable.
    for (int i = 0; i < m->link_n; i++)
        if (m->link[i].y + m->link[i].h <= m->y || m->link[i].y >= m->y + m->h)
            m->link[i].w = 0;
    ugfx_clear_clip_rect(s);

    // THE OVERLAY BAR, the same as every editor's beside it.
    int bw = bar_width(m);
    uui_scrollbar_draw_overlay(s, m->x + m->w - bw, m->y, bw, m->h,
                               m->doc_h, m->h, m->doc_h - m->h - m->scroll,
                               UTHEME_WHITE, UTHEME_TEXT,
                               (m->bar_hot || m->thumb_grab >= 0) ? 255 : 0,
                               m->thumb_grab >= 0 ? UUI_SCROLLBAR_HELD : 0);
}

// --- selecting --------------------------------------------------------

static int plain_len(void *t) { return ((struct uui_markdown *)t)->plain_len; }
static char plain_at(void *t, int i) {
    const struct uui_markdown *m = t;
    return i >= 0 && i < m->plain_len ? m->plain[i] : '\0';
}
static int plain_insert(void *t, int i, char ch) { (void)t; (void)i; (void)ch; return 0; }
static void plain_erase(void *t, int a, int b) { (void)t; (void)a; (void)b; }
static int plain_line_start(void *t, int i) {
    while (i > 0 && plain_at(t, i - 1) != '\n') i--;
    return i;
}
static int plain_line_end(void *t, int i) {
    while (i < plain_len(t) && plain_at(t, i) != '\n') i++;
    return i;
}
static const struct uui_edit_ops PLAIN_OPS = {
    .len = plain_len, .at = plain_at, .insert = plain_insert, .erase = plain_erase,
    .line_start = plain_line_start, .line_end = plain_line_end,
};

// `plain`, built if it is not: 0 with no text or no memory for it.
static int ensure_plain(struct uui_markdown *m) {
    if (m->plain_ok) return 1;
    if (!m->src || m->len <= 0 || m->w <= 0) return 0;
    ensure_faces(m);
    struct md_ctx c = { .m = m, .track = 1, .collect = 1 };
    walk_as(&c, text_width(m));
    if (!c.collect) return 0;
    m->plain_len = c.pos;
    m->plain_ok = 1;
    return 1;
}

// The place nearest (cx, cy): the caret's index, or with `on_char` the
// character's own. A walk of the page down to there.
static int plain_index(struct uui_markdown *m, int cx, int cy, int on_char) {
    struct md_ctx c = { .m = m, .track = 1, .hit = 1, .hx = cx - text_x(m), .hy = cy - m->y + m->scroll,
                        .best_dx = 1 << 30, .best_dy = 1 << 30 };
    int folds = m->fold_n;
    walk_as(&c, text_width(m));
    m->fold_n = folds;   // it may have stopped above some: their rows stand
    return on_char ? c.hit_char : c.hit_at;
}

static void select_press(struct uui_markdown *m, int cx, int cy, unsigned mods) {
    static struct udclick_run clicks;
    if (!ensure_plain(m)) return;
    int n = udclick_count(&clicks, cx, cy);
    m->press_x = cx;
    m->press_y = cy;
    if (n == 2) uui_edit_select_word(&m->ed, &PLAIN_OPS, m, plain_index(m, cx, cy, 1));
    else if (n == 3) uui_edit_select_line(&m->ed, &PLAIN_OPS, m, plain_index(m, cx, cy, 1));
    else uui_edit_place(&m->ed, &PLAIN_OPS, m, plain_index(m, cx, cy, 0), (mods & KEY_MOD_SHIFT) != 0);
    m->selecting = n == 1;   // a drag from a word or line would undo it
}

// Past the top or bottom edge the page comes along, as far as the pointer is out.
static int select_drag(struct uui_markdown *m, int cx, int cy) {
    int was = m->ed.cursor, was_scroll = m->scroll;
    // A click's own tremble selects nothing, or no link would be followed.
    if (!m->ed.sel_active && abs(cx - m->press_x) < ugfx_px(4) && abs(cy - m->press_y) < ugfx_px(4)) return 0;
    int in = cy < m->y ? m->y : cy >= m->y + m->h ? m->y + m->h - 1 : cy;
    m->scroll += cy - in;
    clamp_scroll(m);
    if (!m->ed.sel_active) {
        m->ed.sel_anchor = m->ed.cursor;
        m->ed.sel_active = 1;
    }
    uui_edit_place(&m->ed, &PLAIN_OPS, m, plain_index(m, cx, in, 0), 1);
    return m->ed.cursor != was || m->scroll != was_scroll;
}

int uui_markdown_has_selection(const struct uui_markdown *m) { return uui_edit_has_selection(&m->ed); }

void uui_markdown_select_all(struct uui_markdown *m) {
    if (ensure_plain(m)) uui_edit_select_all(&m->ed, &PLAIN_OPS, m);
}

int uui_markdown_copy(struct uui_markdown *m) {
    if (!uui_markdown_has_selection(m) || !uui_edit_copy(&m->ed, &PLAIN_OPS, m)) return 0;
    int a, b;
    uui_edit_range(&m->ed, &a, &b);
    return b - a;
}

int uui_markdown_key(struct uui_markdown *m, int key, unsigned mods) {
    if (key == 0x01) { uui_markdown_select_all(m); return 1; }
    if (key != 0x03 && !(key == KEY_INSERT && (mods & KEY_MOD_CTRL))) return 0;
    if (!uui_markdown_has_selection(m)) return 0;
    uui_markdown_copy(m);
    return 1;
}

int uui_markdown_wheel(struct uui_markdown *m, int notches) {
    m->scroll -= notches * ugfx_char_h() * 3;
    clamp_scroll(m);
    return 1;
}

int uui_markdown_hit(const struct uui_markdown *m, int cx, int cy) {
    // THE WHOLE RECT, because this widget draws a scrollbar: answering
    // with the text area alone refuses press and wheel on the bar
    // column, and the thumb cannot be dragged (CLAUDE.md).
    return uui_hit(m->x, m->y, m->w, m->h, cx, cy);
}

static int press(struct uui_markdown *m, int cx, int cy, unsigned mods) {
    int bw = bar_width(m);
    int bx = m->x + m->w - bw;
    m->on_text = 0;
    if (cx < bx) {
        // Armed on press, followed on release over the same link -- the
        // commit-on-release rule, so a press dragged off follows nothing.
        // A fold's row works the same way.
        m->armed_fold = fold_at(m, cx, cy);
        if (m->armed_fold >= 0) return 1;
        m->armed_link = link_at(m, cx, cy);
        m->on_text = 1;
        select_press(m, cx, cy, mods);   // on a link too: its word can be copied
        return 1;
    }

    int off = m->doc_h - m->h - m->scroll;
    enum uui_scrollbar_zone z =
        uui_scrollbar_hit(bx, m->y, bw, m->h, m->doc_h, m->h, off, cx, cy, 0);
    switch (z) {
    case UUI_SB_NONE:  return 0;
    case UUI_SB_ABOVE: m->scroll -= m->h; break;
    case UUI_SB_BELOW: m->scroll += m->h; break;
    case UUI_SB_UP:    m->scroll -= ugfx_char_h() * 2; break;
    case UUI_SB_DOWN:  m->scroll += ugfx_char_h() * 2; break;
    case UUI_SB_THUMB: {
        int ty, th;
        uui_scrollbar_thumb_rect(m->y, m->h, m->doc_h, m->h, off, &ty, &th, bw, 0);
        m->thumb_grab = cy - ty;
        return 1;
    }
    default: return 1;
    }
    clamp_scroll(m);
    return 1;
}

static void drag_thumb(struct uui_markdown *m, int cx, int cy) {
    (void)cx;
    int off = uui_scrollbar_offset_for_drag(m->y, m->h, m->doc_h, m->h,
                                             cy, m->thumb_grab, bar_width(m), 0);
    m->scroll = m->doc_h - m->h - off;
    clamp_scroll(m);
}

// A release over the link that was pressed records it for the app, unless
// the press selected something.
static void release_at(struct uui_markdown *m, int cx, int cy) {
    m->selecting = 0;
    if (m->armed_link >= 0 && link_at(m, cx, cy) == m->armed_link && !uui_markdown_has_selection(m))
        strlcpy(m->taken, m->link[m->armed_link].target, sizeof m->taken);
    if (m->armed_fold >= 0 && fold_at(m, cx, cy) == m->armed_fold) {
        m->fold_open ^= 1u << m->armed_fold;   // the measure follows (m_folds)
        forget_plain(m);
    }
    m->armed_link = -1;
    m->armed_fold = -1;
    m->thumb_grab = -1;
}

void uui_markdown_free(struct uui_markdown *m) {
    for (int i = 0; i < UUI_MD_FACES; i++) {
        free(m->face[i].arena);
        m->face[i].arena = 0;
        m->face[i].ok = 0;
    }
    m->faces_tried = 0;
    free(m->plain);
    m->plain = 0;
    m->plain_cap = 0;
    forget_plain(m);
}

// --- the ops table -----------------------------------------------------

static void op_draw(struct ugfx_surface *s, const void *w) {
    uui_markdown_draw(s, (struct uui_markdown *)(void *)(const void *)w);
}
static void op_natural(const void *w, int *ow, int *oh) {
    uui_markdown_natural_size((const struct uui_markdown *)w, ow, oh);
}
static void op_geom(void *w, int x, int y, int cw, int ch) {
    uui_markdown_set_geometry((struct uui_markdown *)w, x, y, cw, ch);
}
static void op_bounds(const void *w, int *x, int *y, int *cw, int *ch) {
    const struct uui_markdown *m = (const struct uui_markdown *)w;
    if (x) *x = m->x;
    if (y) *y = m->y;
    if (cw) *cw = m->w;
    if (ch) *ch = m->h;
}
static int op_hit(const void *w, int x, int y) {
    return uui_markdown_hit((const struct uui_markdown *)w, x, y);
}
static int op_press(void *w, int x, int y, unsigned mods) {
    return press((struct uui_markdown *)w, x, y, mods);
}
static int op_motion(void *w, int x, int y, unsigned buttons) {
    struct uui_markdown *m = (struct uui_markdown *)w;
    if (!buttons) {
        int bw = bar_width(m);
        int hot = uui_hit(m->x + m->w - bw, m->y, bw, m->h, x, y);
        int h = link_at(m, x, y);          // a hovered link darkens
        int f = fold_at(m, x, y);          // ...and so does a fold's row
        if (h == m->hover_link && f == m->hover_fold && hot == m->bar_hot) return 0;
        m->hover_link = h;
        m->hover_fold = f;
        m->bar_hot = hot;
        return 1;
    }
    if (m->selecting) return select_drag(m, x, y);
    if (m->thumb_grab < 0) return 0;
    drag_thumb(m, x, y);
    return 1;
}
static int op_release(void *w, int x, int y) {
    release_at((struct uui_markdown *)w, x, y);
    return 1;
}
static int op_wheel(void *w, int notches) {
    return uui_markdown_wheel((struct uui_markdown *)w, notches);
}
// A link wants the hand, as one does in every browser and help viewer, and
// text that can be selected the I-beam.
static int op_cursor(const void *w, int x, int y) {
    const struct uui_markdown *m = (const struct uui_markdown *)w;
    if (link_at(m, x, y) >= 0 || fold_at(m, x, y) >= 0) return WIN_CURSOR_HAND;
    int tx = text_x((struct uui_markdown *)(uintptr_t)w);
    return m->len > 0 && x >= tx && x < tx + text_width((struct uui_markdown *)(uintptr_t)w) ? WIN_CURSOR_TEXT
                                                                                             : WIN_CURSOR_DEFAULT;
}

static int op_edit_target(void *w, int x, int y, struct uui_edit_target *out) {
    struct uui_markdown *m = w;
    if (x == UUI_NOWHERE || !uui_markdown_hit(m, x, y) || x >= m->x + m->w - bar_width(m) || !ensure_plain(m)) return 0;
    *out = (struct uui_edit_target){ .ed = &m->ed, .ops = &PLAIN_OPS, .text = m, .x = x, .y = y };
    return 1;
}

// Each fold's row as last drawn, and whether it is open -- what a test
// clicks and checks, in the layout log (ui/uui_describe.h).
static void describe(const void *w, const struct uui_describe *d) {
    // MEASURED HERE IF IT HAS NOT BEEN: the report is taken before the
    // frame that would measure it, and an idle window draws no second one.
    struct uui_markdown *m = (struct uui_markdown *)(void *)(uintptr_t)w;
    if (m->src && m->len > 0 && m->w > 0) {
        ensure_faces(m);
        int tw = text_width(m);
        if (m->m_src != m->src || m->m_len != m->len || m->m_w != tw ||
            m->m_folds != m->fold_open) {
            m->doc_h = walk(m, 0, tw, 0, 0);
            m->m_src = m->src;
            m->m_len = m->len;
            m->m_w = tw;
            m->m_folds = m->fold_open;
        }
    }
    uui_describe_int(d, "folds_open", (int)m->fold_open);
    int a = 0, b = 0;
    if (uui_edit_has_selection(&m->ed)) uui_edit_range(&m->ed, &a, &b);
    uui_describe_int(d, "selected", b - a);
    for (int i = 0; i < m->fold_n; i++) {
        int x, y, fw, fh;
        if (fold_rect(m, i, &x, &y, &fw, &fh))
            uui_describe_rect_i(d, "fold", m->fold_row[i].k, x, y, fw, fh);
    }
}

const struct uui_widget_ops uui_markdown_ops = {
    .draw = op_draw,
    .natural_size = op_natural,
    .set_geometry = op_geom,
    .bounds = op_bounds,
    .hit = op_hit,
    .press = op_press,
    .motion = op_motion,
    .release = op_release,
    .wheel = op_wheel,
    .cursor = op_cursor,
    .edit_target = op_edit_target,
    .describe = describe,
};
