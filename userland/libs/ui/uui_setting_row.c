// See ui/uui_setting_row.h.
#include "ui/uui_setting_row.h"
#include "ui/uui_primitives.h"
#include "ui/uui_label.h"   // uui_label_wrap_next()
#include "ui/utheme.h"
#include "media/icon_cache.h"

#define ROW_DESC_MAX 4

static int pad_x(void) { return ugfx_char_w(); }
static int pad_y(void) { return ugfx_char_h() / 2 + 2; }
static int gap(void)   { return ugfx_char_w(); }
static int line_h(void) { return ugfx_char_h() + 2; }

static int is_stacked(const struct uui_setting_row *r) {
    return r->stacked || r->stacked_auto;
}

static void control_natural(const struct uui_setting_row *r, int *w, int *h) {
    *w = 0; *h = 0;
    if (r->control.ops && r->control.ops->natural_size)
        r->control.ops->natural_size(r->control.widget, w, h);
}

// The width the control gets beside the text. A FILL_W control (a field,
// a slider) has no width of its own worth keeping, so it gets two fifths.
static int control_w(const struct uui_setting_row *r, int avail) {
    int cw, ch;
    control_natural(r, &cw, &ch);
    if (r->control.flags & UUI_FILL_W) {
        int f = avail * 2 / 5;
        if (cw < f) cw = f;
    }
    return cw;
}

static int text_w(const struct uui_setting_row *r) {
    int inner = r->w - 2 * pad_x();
    if (is_stacked(r)) return inner;
    return inner - control_w(r, inner) - gap();
}

int uui_setting_row_text_w(const struct uui_setting_row *r) { return text_w(r); }

static int has_desc(const struct uui_setting_row *r) { return r->desc && r->desc[0]; }
static int has_title(const struct uui_setting_row *r) { return r->title && r->title[0]; }
// NO TITLE AND NO DESCRIPTION: the control alone, which the caller has
// already named (a section heading over a gallery says what it picks).
static int bare(const struct uui_setting_row *r) { return !has_title(r) && !has_desc(r); }

void uui_setting_row_init(struct uui_setting_row *r, const char *title,
                          const char *desc, struct uui_item control) {
    *r = (struct uui_setting_row){ .title = title, .desc = desc, .control = control,
                                   .desc_rows = 1 };
}

int uui_setting_row_fit(struct uui_setting_row *r) {
    if (r->w <= 0) return 0;
    int inner = r->w - 2 * pad_x();
    int was_auto = r->stacked_auto, was_rows = r->desc_rows;
    // Beside the text only while the text keeps at least a third of the
    // card -- Windows 11 keeps a five-way choice beside its name.
    r->stacked_auto = control_w(r, inner) + gap() > inner * 2 / 3;
    int rows = 1;
    if (has_desc(r)) {
        int tw = text_w(r);
        char line[160];
        const char *p = r->desc;
        rows = 0;
        while (*p && rows < ROW_DESC_MAX && tw > 0) {
            p = uui_label_wrap_next(p, tw, line, (int)sizeof line);
            rows++;
        }
        if (rows < 1) rows = 1;
    }
    r->desc_rows = rows;
    return r->stacked_auto != was_auto || r->desc_rows != was_rows;
}

static int text_h(const struct uui_setting_row *r) {
    return (has_title(r) ? line_h() : 0) + (has_desc(r) ? r->desc_rows * line_h() : 0);
}

// The gap between the text and a control under it -- none with no text.
static int under_gap(const struct uui_setting_row *r) { return bare(r) ? 0 : pad_y(); }

static void natural(const void *w, int *ow, int *oh) {
    const struct uui_setting_row *r = w;
    int cw, ch;
    control_natural(r, &cw, &ch);
    int th = text_h(r);
    *ow = 2 * pad_x() + cw;       // the text wraps, so it asks no width
    *oh = 2 * pad_y() + (is_stacked(r) ? th + under_gap(r) + ch : (th > ch ? th : ch));
}

static void geometry(void *w, int x, int y, int width, int height) {
    struct uui_setting_row *r = w;
    r->x = x; r->y = y; r->w = width; r->h = height;
    const struct uui_item *c = &r->control;
    if (!c->ops || !c->ops->set_geometry) return;
    int cw, ch;
    control_natural(r, &cw, &ch);
    int inner = width - 2 * pad_x();
    if (is_stacked(r)) {
        int ww = (c->flags & UUI_FILL_W) ? inner : (cw < inner ? cw : inner);
        c->ops->set_geometry(c->widget, x + pad_x(), y + pad_y() + text_h(r) + under_gap(r), ww, ch);
    } else {
        int ww = control_w(r, inner);
        c->ops->set_geometry(c->widget, x + width - pad_x() - ww,
                             y + (height - ch) / 2, ww, ch);
    }
}

static void bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_setting_row *r = w;
    *x = r->x; *y = r->y; *ow = r->w; *oh = r->h;
}

static struct uui_item *children(void *w, int *n) {
    struct uui_setting_row *r = w;
    *n = r->control.ops ? 1 : 0;
    return &r->control;
}

// The card, then its words -- under the control, which the router paints
// next. Beside the control the text block is centred on the card's height.
static void paint(struct ugfx_surface *s, void *w) {
    const struct uui_setting_row *r = w;
    uint32_t card = UTHEME_WHITE, fg = UTHEME_TEXT;
    uint32_t dim = uui_state_bg(fg, UUI_STATE_DISABLED);
    if (!r->flat) {
        int rad = 2 * uui_control_radius(0);   // a card: Windows 11's 8 over a control's 4
        uui_fill_round_rect(s, r->x, r->y, r->w, r->h, rad, UTHEME_SEPARATOR);
        uui_fill_round_rect(s, r->x + 1, r->y + 1, r->w - 2, r->h - 2, rad > 1 ? rad - 1 : 0, card);
    }
    if (bare(r)) {
        // A BARE ROW'S EDIT MARK has no title to follow: the same dot, in
        // the top padding at the card's right, clear of the control.
        if (r->changed) {
            int d = ugfx_char_h() / 3 + 2;
            uui_fill_round_rect(s, r->x + r->w - pad_x() - d, r->y + pad_y() - d - 1, d, d,
                                UUI_CAPSULE, UTHEME_ACCENT);
        }
        return;
    }

    int tx = r->x + pad_x(), tw = text_w(r);
    int ty = is_stacked(r) ? r->y + pad_y() : r->y + (r->h - text_h(r)) / 2;
    if (tw <= 0) return;
    // CHANGING IT ASKS FOR ADMINISTRATOR RIGHTS: Windows' shield, before
    // the name, so the title moves over and the description does not.
    int sx = 0;
    // A third over the text height: the outline set draws inside a margin.
    const struct uimg *sh = r->shield && has_title(r) ? icon_get("tb-shield", ugfx_char_h() * 4 / 3) : 0;
    if (sh && sh->w + 2 < tw) {
        ugfx_blit_tinted(s, tx - sh->w / 6, ty + (ugfx_char_h() - sh->h) / 2, sh->w, sh->h, sh->px, sh->w,
                         r->disabled ? dim : UTHEME_ACCENT);
        sx = sh->w * 5 / 6 + ugfx_px(4);
    }
    // THE TAG GOES WHERE IT FITS WHOLE, or not at all: a clipped pill reads
    // as a broken control. The title keeps the room it needs first.
    int tag_w = r->tag && r->tag[0] ? ugfx_text_width(r->tag) + ugfx_char_w() * 3 / 2 : 0;
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int title_w = ugfx_text_width(r->title ? r->title : "") + sx;
    ugfx_draw_string_clipped(s, tx + sx, ty, tw - sx, r->title ? r->title : "",
                             r->disabled ? dim : fg, card);
    ugfx_set_font(was);
    if (tag_w && has_title(r) && title_w + gap() + tag_w <= tw) {
        int px = tx + title_w + gap(), ph = ugfx_char_h() + 2;
        uint32_t pill = ugfx_blend(card, UTHEME_ACCENT, 32);
        uui_fill_round_rect(s, px, ty - 1, tag_w, ph, UUI_CAPSULE, pill);
        ugfx_draw_string_clipped(s, px + ugfx_char_w() * 3 / 4, ty, tag_w, r->tag,
                                 r->disabled ? dim : UTHEME_ACCENT, pill);
        title_w += gap() + tag_w;
    }
    // EDITED, NOT APPLIED: an accent dot after the name.
    if (r->changed && has_title(r)) {
        int d = ugfx_char_h() / 3 + 2;
        int dx = tx + (title_w < tw - d - 4 ? title_w : tw - d - 4) + 6;
        uui_fill_round_rect(s, dx, ty + (ugfx_char_h() - d) / 2, d, d, UUI_CAPSULE,
                            UTHEME_ACCENT);
    }
    if (!has_desc(r)) return;
    char line[160];
    const char *p = r->desc;
    int dy = ty + (has_title(r) ? line_h() : 0);
    for (int i = 0; i < r->desc_rows && *p; i++) {
        p = uui_label_wrap_next(p, tw, line, (int)sizeof line);
        ugfx_draw_string_clipped(s, tx, dy + line_h() * i, tw, line, dim, card);
    }
}

const struct uui_widget_ops uui_setting_row_ops = {
    .natural_size   = natural,
    .set_geometry   = geometry,
    .bounds         = bounds,
    .children       = children,
    .children_begin = paint,
};
