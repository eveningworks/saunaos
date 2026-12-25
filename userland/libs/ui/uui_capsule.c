// See ui/uui_capsule.h.
#include "ui/uui_capsule.h"
#include "ui/uui_primitives.h"
#include "ui/uui_widget.h"
#include "ui/utheme.h"
#include "ui/ustyle.h"
#include "media/icon_cache.h"

// Everything is measured from the two lines of text it holds, so a capsule
// scales with the font: the height is the title, the status and a third
// line's worth of air; the icon cell is that height square.
static int title_h(void) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
    int h = ugfx_char_h();
    ugfx_set_font(was);
    return h;
}
static int status_h(void) {
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_caption());
    int h = ugfx_char_h();
    ugfx_set_font(was);
    return h;
}
static int capsule_h(void) { return title_h() * 2 + status_h(); }
static int icon_cell(int h) { return h * 7 / 8; }
static int chevron_w(int h) { return h * 3 / 4; }

void uui_capsule_init(struct uui_capsule *p, const char *title, const char *icon) {
    *p = (struct uui_capsule){ .title = title, .icon = icon };
}

void uui_capsule_natural_size(const struct uui_capsule *p, int *out_w, int *out_h) {
    int h = capsule_h();
    int tw = 0;
    if (p->title) {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
        tw = ugfx_text_width(p->title);
        ugfx_set_font(was);
    }
    if (p->status) {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_caption());
        int sw = ugfx_text_width(p->status);
        ugfx_set_font(was);
        if (sw > tw) tw = sw;
    }
    // The draw's own margins: text from `cell + h/8`, 4 short of the end
    // (the chevron's split, or h/3 in from a plain capsule's end).
    *out_w = icon_cell(h) + h / 8 + tw + 4 + (p->chevron ? chevron_w(h) : h / 3);
    *out_h = h;
}

void uui_capsule_set_geometry(struct uui_capsule *p, int x, int y, int w) {
    int nw, nh;
    uui_capsule_natural_size(p, &nw, &nh);
    p->x = x;
    p->y = y;
    p->w = w > 0 ? w : nw;
    p->h = nh;
}

void uui_capsule_chevron_rect(const struct uui_capsule *p, int *x, int *w) {
    *w = p->chevron ? chevron_w(p->h) : 0;
    *x = p->x + p->w - *w;
}

static void fill_part(struct ugfx_surface *s, const struct uui_capsule *p, int px, int pw, int r, uint32_t c) {
    struct ugfx_clip was;
    ugfx_clip_save(s, &was);
    ugfx_clip_intersect(s, px, p->y, pw, p->h);
    uui_fill_round_rect(s, p->x, p->y, p->w, p->h, r, c);
    ugfx_clip_restore(s, &was);
}

static void chevron(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t ink) {
    int cx = x + w / 2, cy = y + h / 2, a = h / 8 > 2 ? h / 8 : 2;
    ugfx_draw_line(s, cx - a / 2, cy - a, cx + a / 2, cy, ink, GEOM_AA);
    ugfx_draw_line(s, cx + a / 2, cy, cx - a / 2, cy + a, ink, GEOM_AA);
}

void uui_capsule_draw(struct ugfx_surface *s, const struct uui_capsule *p) {
    // A theme's segment button, held down while it is on, in ordinary ink.
    const struct ustyle_face *f = !ustyle_face(USTYLE_SEGMENT, USTYLE_CHECKED) ? 0
        : ustyle_face(USTYLE_SEGMENT, (p->on ? USTYLE_CHECKED : 0u) | (unsigned)
                      (p->disabled ? UUI_STATE_DISABLED : p->hovered ? UUI_STATE_HOVER : UUI_STATE_REST));
    int lit = p->on && !p->disabled && !f;
    uint32_t face = lit ? UTHEME_ACCENT : UTHEME_BUTTON_BG;
    uint32_t ink = lit ? UTHEME_ACCENT_TEXT : UTHEME_TEXT;
    uint32_t dim = lit ? ugfx_blend(UTHEME_ACCENT_TEXT, UTHEME_ACCENT, 60)
                                         : utheme_current()->text_muted;
    uint32_t chev_ink = ink;   // the chevron stays live on a disabled capsule
    if (p->disabled) ink = dim = uui_state_bg(UTHEME_TEXT, UUI_STATE_DISABLED);
    // A capsule, except under Square corners, where it keeps the
    // controls' own radius -- as uui_switch does.
    int r = uui_control_radius(0) ? UUI_CAPSULE : 2;
    int cx, cw;
    uui_capsule_chevron_rect(p, &cx, &cw);

    if (f) ustyle_draw(s, f, p->x, p->y, p->w, p->h, face);
    else   uui_fill_round_rect(s, p->x, p->y, p->w, p->h, r, face);
    if (!f && !p->disabled && p->hovered == UUI_CAPSULE_BODY)
        fill_part(s, p, p->x, p->w - cw, r, uui_state_bg(face, UUI_STATE_HOVER));
    if (cw) {
        if (!f && p->hovered == UUI_CAPSULE_CHEVRON)
            fill_part(s, p, cx, cw, r, uui_state_bg(face, UUI_STATE_HOVER));
        // The split is a hairline, a third of the height in from each end.
        ugfx_fill_rect(s, cx, p->y + p->h / 3, 1, p->h - 2 * (p->h / 3),
                       lit ? ugfx_blend(UTHEME_ACCENT_TEXT, UTHEME_ACCENT, 110)
                                             : UTHEME_OUTLINE);
        chevron(s, cx, p->y, cw, p->h, chev_ink);
    }

    // The icon, centred in a square cell at the left end.
    int cell = icon_cell(p->h);
    int isz = title_h() * 5 / 4;
    int ix = p->x + (cell - isz) / 2 + p->h / 8, iy = p->y + (p->h - isz) / 2;
    if (p->draw_icon) {
        p->draw_icon(s, ix, iy, isz, ink, p->icon_ctx);
    } else if (p->glyph) {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
        ugfx_draw_string(s, ix + (isz - ugfx_text_width(p->glyph)) / 2, p->y + (p->h - ugfx_char_h()) / 2,
                         p->glyph, ink, UGFX_TRANSPARENT);
        ugfx_set_font(was);
    } else if (p->icon) {
        const struct uimg *ico = icon_get(p->icon, isz);
        if (ico) ugfx_blit_tinted(s, ix + (isz - ico->w) / 2, iy + (isz - ico->h) / 2,
                                  ico->w, ico->h, ico->px, ico->w, ink);
    }

    // The title, and the status under it; one line centred when there is no status.
    int tx = p->x + cell + p->h / 8;
    int room = (cw ? cx : p->x + p->w - p->h / 3) - tx - 4;
    int th = title_h(), sh = p->status ? status_h() : 0;
    int ty = p->y + (p->h - th - sh) / 2;
    if (p->title && room > 0) {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_session(UGFX_FONT_BOLD));
        ugfx_draw_string_clipped(s, tx, ty, room, p->title, ink, UGFX_TRANSPARENT);
        ugfx_set_font(was);
    }
    if (p->status && room > 0) {
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_caption());
        ugfx_draw_string_clipped(s, tx, ty + th, room, p->status, dim, UGFX_TRANSPARENT);
        ugfx_set_font(was);
    }
    if (p->focused && !p->disabled)
        uui_focus_ring(s, p->x - 2, p->y - 2, p->w + 4, p->h + 4);
}

int uui_capsule_hit(const struct uui_capsule *p, int cx, int cy) {
    if (!uui_hit(p->x, p->y, p->w, p->h, cx, cy)) return UUI_CAPSULE_NONE;
    int x, w;
    uui_capsule_chevron_rect(p, &x, &w);
    return w && cx >= x ? UUI_CAPSULE_CHEVRON : UUI_CAPSULE_BODY;
}

int uui_capsule_toggle(struct uui_capsule *p) {
    if (!p->disabled) p->on = !p->on;
    return p->on;
}

// --- ops ----------------------------------------------------------------

static void op_natural(const void *w, int *ow, int *oh) { uui_capsule_natural_size(w, ow, oh); }
static void op_geometry(void *w, int x, int y, int width, int height) {
    (void)height;   // its height is its own; its width the column's
    uui_capsule_set_geometry(w, x, y, width);
}
static void op_bounds(const void *w, int *x, int *y, int *ow, int *oh) {
    const struct uui_capsule *p = w;
    *x = p->x; *y = p->y; *ow = p->w; *oh = p->h;
}
static void op_draw(struct ugfx_surface *s, const void *w) { uui_capsule_draw(s, w); }
static int op_hit(const void *w, int cx, int cy) { return uui_capsule_hit(w, cx, cy) != UUI_CAPSULE_NONE; }
static int op_press(void *w, int cx, int cy, unsigned mods) {
    (void)mods;
    struct uui_capsule *p = w;
    int part = uui_capsule_hit(p, cx, cy);
    if (p->disabled && part != UUI_CAPSULE_CHEVRON) return 0;
    p->pressed = part;
    if (part == UUI_CAPSULE_BODY) uui_capsule_toggle(p);
    return 1;
}
static int op_motion(void *w, int cx, int cy, unsigned buttons) {
    (void)buttons;
    struct uui_capsule *p = w;
    int h = uui_capsule_hit(p, cx, cy);
    if (p->disabled && h == UUI_CAPSULE_BODY) h = UUI_CAPSULE_NONE;
    if (h == p->hovered) return 0;
    p->hovered = h;
    return 1;
}
// Present so the router names the capsule to its app (uui_route.c), which
// reads `pressed` to tell a toggle from a chevron.
static int op_release(void *w, int cx, int cy) { (void)w; (void)cx; (void)cy; return 1; }
static int op_key(void *w, int key, unsigned mods) {
    (void)mods;
    struct uui_capsule *p = w;
    if (p->disabled || key != ' ') return 0;
    p->pressed = UUI_CAPSULE_BODY;
    uui_capsule_toggle(p);
    return 1;
}
static void op_set_focused(void *w, int f) { ((struct uui_capsule *)w)->focused = f; }
static int op_accepts_focus(const void *w) { return !((const struct uui_capsule *)w)->disabled; }

const struct uui_widget_ops uui_capsule_ops = {
    .natural_size = op_natural,
    .set_geometry = op_geometry,
    .bounds       = op_bounds,
    .draw         = op_draw,
    .hit          = op_hit,
    .press        = op_press,
    .motion       = op_motion,
    .release      = op_release,
    .key          = op_key,
    .set_focused  = op_set_focused,
    .accepts_focus = op_accepts_focus,
};
