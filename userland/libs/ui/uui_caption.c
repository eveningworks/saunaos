// The caption buttons (ui/uui_caption.h).
#include "ui/uui_caption.h"
#include "ui/ustyle.h"

void uui_caption_layout(int style, int bar_h, struct uui_caption *c) {
    c->size = bar_h * 5 / 8;
    c->margin = 1;
    c->gap = c->close_gap = c->scale = 0;
    // Named and not given by the theme: buttons all the same.
    if (style == UTHEME_CAPTION_PARTS && !ustyle_face(USTYLE_CAPTION_CLOSE, UUI_STATE_REST)) style = UTHEME_CAPTION_QUIET;
    switch (style) {
    case UTHEME_CAPTION_RECT:
        // The bar's height and touching, flush to the corner: Windows 11's,
        // a wide target.
        c->w = (bar_h - 6) * 7 / 4;
        if (c->w < bar_h * 5 / 4) c->w = bar_h * 5 / 4;   // a preview's low bar
        c->h = bar_h;
        break;
    case UTHEME_CAPTION_QUIET:
        // Clear of the bar's edges. Odd, as the glyphs are about their centre.
        c->h = (bar_h - ugfx_px(8)) | 1;
        if (c->h < c->size) c->h = c->size | 1;
        c->w = (c->h * 17 / 12) | 1;
        c->gap = ugfx_px(2);
        c->margin = (bar_h - c->h) / 2 + 1;
        break;
    case UTHEME_CAPTION_ROUND:
        c->h = (bar_h - ugfx_px(10)) | 1;
        if (c->h < c->size) c->h = c->size | 1;
        c->w = c->h;
        c->gap = ugfx_px(7);
        c->margin = (bar_h - c->h) / 2 + 2;
        break;
    case UTHEME_CAPTION_PARTS:
        // The theme's own sizes, or a preview's low bar's share of them. A bar
        // made taller by its text has the buttons of the scale it is tall enough for.
        c->scale = ustyle_fit(USTYLE_M_TITLEBAR, bar_h);
        ustyle_scale(c->scale);
        c->h = ustyle_metric(USTYLE_M_CAPTION_H, bar_h * 3 / 4);
        c->w = ustyle_metric(USTYLE_M_CAPTION_W, c->h);
        if (c->h > bar_h - 2) { c->w = c->w * (bar_h - 2) / c->h; c->h = bar_h - 2; }
        c->close_gap = ustyle_metric(USTYLE_M_CAPTION_GAP, 0);
        ustyle_scale(0);
        c->margin = (bar_h - c->h) / 2;
        break;
    default:   // a disc each; a preview's bar may be lower than a window's ever is
        c->size = bar_h - 6;
        if (c->size < 14) c->size = bar_h < 16 ? bar_h - 2 : 14;
        c->w = c->h = c->size;
        c->gap = bar_h < 16 ? 2 : 4;
        c->margin = bar_h < 16 ? 2 : 6;
        break;
    }
    if (style != UTHEME_CAPTION_PARTS) c->close_gap = c->gap;
    c->y = (bar_h - c->h) / 2;
}

int uui_caption_x(const struct uui_caption *c, int right, int kind) {
    int x = right - c->margin - c->w;
    if (kind != UUI_CAPTION_CLOSE) x -= c->w + c->close_gap;
    if (kind == UUI_CAPTION_MIN) x -= c->w + c->gap;
    return x;
}

// --- title-bar buttons ------------------------------------------------
//
// A DISC PER BUTTON, with the glyph on top. Adwaita's shape, and the
// reason it survives at this size is that a circle has no corners to
// alias -- a small filled rectangle with a 1px outline reads as a
// smudge, which is what the old square buttons did.
//
// The colours are DERIVED, not picked: the disc is the same `btnbg` the
// square used, and hover and pressed come from uui_state_bg() shifting
// it. That is what let the close button lose its permanent red without
// anybody choosing a new palette -- it is a grey disc like the others
// until you hover it, which is where the red belongs. A button that is
// red before you touch it spends the whole session shouting about the
// one action you least want to take by accident.

// One stroke weight for all three glyphs, derived from the button so it
// tracks the font. They were 2px, 1px and hand-drawn before, which is
// the sort of thing that reads as "unfinished" without being nameable.
// A disc's button is small and its glyph sits on a face of its own; the
// styles whose glyph is bare on the bar are thinner for their size, as
// Windows 11's and Breeze's are.
static int btn_stroke(int size, int disc) {
    int t = size / (disc ? 12 : 16);
    return t < 1 ? 1 : t;
}

// **ONE CENTRE FOR THE DISC AND EVERY GLYPH, AND ODD EXTENTS AROUND
// IT.** This is the fix for glyphs that looked a shade off inside their
// buttons, and the cause is worth stating because it is easy to
// reintroduce: a filled circle centres on a PIXEL (cx, cy), while a
// rectangle placed at `(size - w) / 2` centres on a SPAN -- and those
// two agree only when the span is even. At an 18px button the glyphs
// sat half a pixel left of the disc, and the minimize bar sat a whole
// row above it at every size, because `(size - t) / 2` with t = 1 is
// always short of the middle.
//
// So every glyph below is drawn from cx - h to cx + h INCLUSIVE, which
// is 2h+1 pixels wide and cannot be off-centre at any size or any font.
static int btn_cx(int x, int size) { return x + size / 2; }
static int btn_cy(int y, int size) { return y + size / 2; }

// A bar of `thick` pixels centred on `cy`, spanning cx-h..cx+h.
static void bar_h(struct ugfx_surface *s, int cx, int cy, int h, int thick, uint32_t color) {
    ugfx_fill_rect(s, cx - h, cy - thick / 2, 2 * h + 1, thick, color);
}

// The disc. Inset by a pixel so neighbouring buttons never touch, which
// at this spacing is what makes three of them read as three.
static void draw_btn_disc(struct ugfx_surface *s, int x, int y, int size, uint32_t bg) {
    int r = size / 2 - 1;
    if (r < 3) r = 3;
    ugfx_fill_circle(s, btn_cx(x, size), btn_cy(y, size), r, bg);
    // AND AN ANTI-ALIASED OUTLINE OVER THE SAME CIRCLE. The fill's edge
    // is a midpoint rasteriser's, which leaves a single-pixel spur at
    // each of the four cardinal points -- at this size that does not
    // read as a rough circle, it reads as a COG. Stroking the same
    // radius with aa smooths those away, and it is one call rather than
    // a second rasteriser.
    ugfx_draw_circle(s, btn_cx(x, size), btn_cy(y, size), r, bg, GEOM_AA);
}

// How far a glyph reaches from the centre. A quarter of the button, so
// the glyph is about half its width and clears the disc's edge with the
// stroke counted.
static int glyph_h(int size) {
    int h = size / 4;
    return h < 2 ? 2 : h;
}

// A SQUARE'S CORNERS REACH sqrt(2) FURTHER than a bar's or a cross's ends, so glyph_h() put them at the
// disc's edge from a 24px button on (a 14px square in a 23px disc). The maximize and restore squares get
// their own reach on a `disc`: the largest whose corner clears it by size/8 -- never more than glyph_h(),
// and the same as glyph_h() at 14 and 18px. A rectangle button has no edge to clear.
static int square_h(int size, int disc) {
    if (!disc) return glyph_h(size);
    int r = size / 2 - 1;
    if (r < 3) r = 3;
    int m = size / 8;
    if (m < 1) m = 1;
    int h = glyph_h(size);
    while (h > 2 && 2 * h * h > (r - m) * (r - m)) h--;
    return h;
}

// A square outline whose OUTER edge is cx-h..cx+h, cy-h..cy+h, the stroke drawn inward: centred on the
// disc at any stroke width -- a 2px stroke straddling the edge line put the square half a pixel off.
static void square_outline(struct ugfx_surface *s, int cx, int cy, int h, int t, uint32_t color) {
    ugfx_fill_rect(s, cx - h, cy - h, 2 * h + 1, t, color);
    ugfx_fill_rect(s, cx - h, cy + h - t + 1, 2 * h + 1, t, color);
    ugfx_fill_rect(s, cx - h, cy - h, t, 2 * h + 1, color);
    ugfx_fill_rect(s, cx + h - t + 1, cy - h, t, 2 * h + 1, color);
}

static void draw_min_icon(struct ugfx_surface *s, int x, int y, int size, int disc, uint32_t color) {
    bar_h(s, btn_cx(x, size), btn_cy(y, size), glyph_h(size), btn_stroke(size, disc), color);
}

// Maximize: a square outline at the same stroke weight, drawn as four
// bars rather than with ugfx_draw_rect() -- that is 1px and would be
// thinner than the other glyphs on a large font.
static void draw_max_icon(struct ugfx_surface *s, int x, int y, int size, int disc, uint32_t color) {
    square_outline(s, btn_cx(x, size), btn_cy(y, size), square_h(size, disc), btn_stroke(size, disc), color);
}

// Restore, shown in the maximize button's place WHILE MAXIMIZED: two
// overlapping squares, Windows' and Plasma's glyph, so the button says
// what the next click does.
static void draw_restore_icon(struct ugfx_surface *s, int x, int y, int size, int disc, uint32_t color) {
    int cx = btn_cx(x, size), cy = btn_cy(y, size);
    int h = square_h(size, disc), t = btn_stroke(size, disc);
    int o = (h + 1) / 2;         // the two squares are offset by this
    int q = h - o / 2;           // each square's half-extent
    int fx = cx - o / 2, fy = cy + o / 2;   // front: down-left
    int bx = cx + o / 2, by = cy - o / 2;   // back: up-right
    // The back square shows only its top and right edges, inward from its outer edge as the front's
    // are; the rest is behind the front one.
    ugfx_fill_rect(s, bx - q, by - q, 2 * q + 1, t, color);
    ugfx_fill_rect(s, bx + q - t + 1, by - q, t, 2 * q + 1, color);
    square_outline(s, fx, fy, q, t, color);
}

static void draw_close_icon(struct ugfx_surface *s, int x, int y, int size, int disc, uint32_t color, uint32_t soft) {
    // TWO ANTI-ALIASED DIAGONALS about the same centre as everything
    // else. It was a hand-rolled loop plotting pixels along both
    // diagonals, which is a staircase -- and it sat next to a disc whose
    // edge IS anti-aliased, so the one jagged thing on the button was
    // the glyph. A stroke wider than a pixel is drawn as parallel lines,
    // because geom has no thick-line primitive and two calls are cheaper
    // than one.
    int cx = btn_cx(x, size), cy = btn_cy(y, size);
    int h = glyph_h(size), t = btn_stroke(size, disc);
    // A 45-degree line has no partial pixels to anti-alias: bare on the bar it
    // is a dotted staircase, fainter than the dash and the square beside it.
    // A `soft` line on either side fills the steps.
    for (int o = -(t / 2) - 1; !disc && o <= t / 2 + 1; o += 2 * (t / 2) + 2) {
        ugfx_draw_line(s, cx - h + o, cy - h, cx + h + o, cy + h, soft, 0);
        ugfx_draw_line(s, cx + h + o, cy - h, cx - h + o, cy + h, soft, 0);
    }
    for (int o = -(t / 2); o <= t / 2; o++) {
        ugfx_draw_line(s, cx - h + o, cy - h, cx + h + o, cy + h,
                        color, GEOM_AA);
        ugfx_draw_line(s, cx + h + o, cy - h, cx - h + o, cy + h,
                        color, GEOM_AA);
    }
}

// Breeze's minimize and maximize: an arrow down, an arrow up (`up`).
static void draw_arrow(struct ugfx_surface *s, int x, int y, int size, int up, uint32_t color) {
    int cx = btn_cx(x, size), cy = btn_cy(y, size), h = glyph_h(size), t = btn_stroke(size, 0) + 1;
    int tip = up ? -(h + 1) / 2 : (h + 1) / 2;
    for (int o = 0; o < t; o++) {
        int y0 = cy - tip + o - t / 2, y1 = cy + tip + o - t / 2;
        ugfx_draw_line(s, cx - h, y0, cx, y1, color, GEOM_AA);
        ugfx_draw_line(s, cx + h, y0, cx, y1, color, GEOM_AA);
    }
}

// ...and its restore: the two arrows as one diamond.
static void draw_diamond(struct ugfx_surface *s, int x, int y, int size, uint32_t color) {
    int cx = btn_cx(x, size), cy = btn_cy(y, size), h = glyph_h(size);
    for (int o = 0; o <= btn_stroke(size, 0); o++) {
        ugfx_draw_line(s, cx - h + o, cy, cx, cy - h + o, color, GEOM_AA);
        ugfx_draw_line(s, cx, cy - h + o, cx + h - o, cy, color, GEOM_AA);
        ugfx_draw_line(s, cx + h - o, cy, cx, cy + h - o, color, GEOM_AA);
        ugfx_draw_line(s, cx, cy + h - o, cx - h + o, cy, color, GEOM_AA);
    }
}

void uui_caption_draw(struct ugfx_surface *s, const struct utheme *t, const struct uui_caption *c, int kind,
                      int x, int y, uint32_t bar, uint32_t ink, enum uui_state state, int disabled) {
    int style = t->caption_style, disc = style == UTHEME_CAPTION_DISC, round = style == UTHEME_CAPTION_ROUND;
    int hot = state == UUI_STATE_HOVER || state == UUI_STATE_PRESSED;
    if (style == UTHEME_CAPTION_PARTS) {
        static const enum ustyle_part PART[] = {
            [UUI_CAPTION_MIN] = USTYLE_CAPTION_MIN, [UUI_CAPTION_MAX] = USTYLE_CAPTION_MAX,
            [UUI_CAPTION_CLOSE] = USTYLE_CAPTION_CLOSE, [UUI_CAPTION_RESTORE] = USTYLE_CAPTION_RESTORE,
        };
        const struct ustyle_face *f = ustyle_face(PART[kind], disabled ? UUI_STATE_DISABLED : state);
        if (f) {
            int was = ustyle_scale(c->scale);
            ustyle_draw(s, f, x, y, c->w, c->h, t->control_bg);
            ustyle_scale(was);
            return;
        }
        style = UTHEME_CAPTION_QUIET;
    }
    // A disc's glyph contrasts with the disc; every other style's sits on the
    // bar in the title's colour. Derived, so a theme names one colour, not five.
    uint32_t face = disc ? t->caption_bg : bar, fg = ink;
    if (disc) fg = ugfx_luminance(face) < 128 ? ugfx_rgb(235, 235, 240) : ugfx_rgb(20, 20, 20);
    if (kind == UUI_CAPTION_CLOSE && hot) {
        // RED ONLY UNDER THE POINTER: it belongs on the moment you are about
        // to close, not on every bar for the whole session.
        face = uui_state_bg(t->danger_bg, state == UUI_STATE_PRESSED ? UUI_STATE_PRESSED : UUI_STATE_REST);
        fg = ugfx_rgb(255, 255, 255);
    } else if (round && (hot || kind == UUI_CAPTION_CLOSE)) {
        // The title's colour turned inside out: close at rest, any other hovered.
        face = ugfx_blend(bar, ink, hot ? 255 : 205);
        if (state == UUI_STATE_PRESSED) face = ugfx_blend(bar, ink, 170);
        fg = bar;
    } else {
        face = uui_state_bg(face, state);
    }
    if (disabled) fg = ugfx_blend(face, fg, 110);

    if (disc) draw_btn_disc(s, x, y, c->size, face);
    if (disc && c->size < 12) return;   // a preview's: too small for a glyph to be one
    if (!disc && face != bar)
        uui_fill_round_rect(s, x, y, c->w, c->h, round ? UUI_CAPSULE
                                               : style == UTHEME_CAPTION_QUIET ? uui_control_radius(0) : 0, face);
    int gx = x + (c->w - c->size) / 2, gy = y + (c->h - c->size) / 2;
    if (kind == UUI_CAPTION_CLOSE) draw_close_icon(s, gx, gy, c->size, disc, fg, ugfx_blend(face, fg, 80));
    else if (round && kind == UUI_CAPTION_RESTORE) draw_diamond(s, gx, gy, c->size, fg);
    else if (round) draw_arrow(s, gx, gy, c->size, kind == UUI_CAPTION_MAX, fg);
    else if (kind == UUI_CAPTION_MIN) draw_min_icon(s, gx, gy, c->size, disc, fg);
    else if (kind == UUI_CAPTION_RESTORE) draw_restore_icon(s, gx, gy, c->size, disc, fg);
    else draw_max_icon(s, gx, gy, c->size, disc, fg);
}
