// uui_scalesample.h: a window at a display scale.
#include "ui/uui_scalesample.h"
#include "base/udisplaysize.h"
#include "base/ufontface.h"
#include "ui/utheme.h"
#include "ui/uui_primitives.h"
#include <string.h>

int uui_scalesample_open(struct uui_scalesample *ss) {
    memset(ss, 0, sizeof *ss);
    ss->base_px = UDISPLAYSIZE_TEXT_PX;
    ss->have_face = ufont_ui_face(ss->base, sizeof ss->base, &ss->base_px) && strcmp(ss->base, "builtin") &&
                    uui_fontface_open(&ss->face, UUI_FONT_DIR, ss->base);
    ss->strike = ss->have_face ? ss->face.reg.f.strike : 0;
    ss->have_mono = uui_fontface_open(&ss->mono, UUI_FONT_DIR, "dejavu-sans-mono");
    return ss->have_face;
}

void uui_scalesample_close(struct uui_scalesample *ss) {
    if (ss->have_face) uui_fontface_close(&ss->face);
    if (ss->have_mono) uui_fontface_close(&ss->mono);
    ss->have_face = ss->have_mono = 0;
}

// The file a pixel font is drawn from at `px`, open.
static void take_strike(struct uui_scalesample *ss, int px) {
    if (!ss->have_face || !ss->strike) return;
    char stem[SETTING_ABI_VALUE_MAX + 16];
    strlcpy(stem, ss->base, sizeof stem);
    ufont_strike(ss->base, ss->strike, px, stem, sizeof stem);
    if (!strcmp(stem, ss->face.stem)) return;
    uui_fontface_close(&ss->face);
    ss->have_face = uui_fontface_open(&ss->face, UUI_FONT_DIR, stem);
}

// One run of text, its baseline at `base`, cut at the box's right edge.
static void text(struct ugfx_surface *s, struct uui_scalesample *ss, int mono, const char *t, int px,
                 int x, int base, int right, uint32_t fg, uint32_t bg) {
    if (x >= right) return;
    struct uui_fontface *f = mono && ss->have_mono ? &ss->mono : ss->have_face ? &ss->face : 0;
    if (!f) {
        ugfx_draw_string_clipped(s, x, base - ugfx_char_h() * 3 / 4, right - x, t, fg, bg);
        return;
    }
    char fit[64];
    size_t n = strlen(t);
    if (n >= sizeof fit) n = sizeof fit - 1;
    memcpy(fit, t, n);
    fit[n] = 0;
    while (n && x + uglyph_text_width(&f->reg, fit, px) > right) fit[--n] = 0;
    uglyph_text(s, &f->reg, fit, px, x, base, fg);
}

void uui_scalesample_draw(struct ugfx_surface *s, struct uui_scalesample *ss,
                          int x, int y, int w, int h, int scale_pct, int text_pct) {
    if (w <= 0 || h <= 0) return;
    // Every measure below is the desktop's at 100%, times the scale --
    // the same numbers ugfx_px() multiplies, so the sample is the result.
#define K(n) (((n) * scale_pct + 50) / 100)
    // Text as fontd sizes it; a theme's own font has its own base.
    int ui_px = udisplaysize_px(ss->base_px, scale_pct, text_pct);
    int px = udisplaysize_px(UDISPLAYSIZE_TEXT_PX, scale_pct, text_pct), line = px * 6 / 5;
    take_strike(ss, ui_px);
    struct ugfx_clip was;
    ugfx_clip_save(s, &was);
    ugfx_clip_intersect(s, x, y, w, h);
    uui_fill_round_rect(s, x, y, w, h, utheme_radius(UTHEME_R_CONTROL), ugfx_rgb(47, 110, 134));

    // The window: a title bar, two lines of a text editor, a button and a
    // ticked box. CUT by the box where it is larger, never shrunk into it.
    int pad = K(12), tb = line + K(14), edit = 2 * line + K(16), bh = line + K(12), row = bh + K(20);
    int ww = w - 2 * pad, wh = tb + edit + row, wx = x + pad, wy = y + pad, right = wx + ww;
    uint32_t title = ugfx_rgb(47, 92, 160), white = ugfx_rgb(255, 255, 255), ink = ugfx_rgb(20, 20, 24);
    uint32_t page = ugfx_rgb(236, 236, 236), accent = ugfx_rgb(70, 113, 168);
    ugfx_fill_rect(s, wx, wy, ww, wh, page);
    ugfx_fill_rect(s, wx, wy, ww, tb, title);
    text(s, ss, 0, "Notepad", ui_px, wx + K(10), wy + (tb + ui_px * 7 / 10) / 2, right, white, title);
    int c = K(10), cx = right - K(12) - c, cy = wy + (tb - c) / 2;
    for (int i = 0; i < K(1); i++) {
        ugfx_draw_line(s, cx + i, cy, cx + c + i, cy + c, white, GEOM_AA);
        ugfx_draw_line(s, cx + i, cy + c, cx + c + i, cy, white, GEOM_AA);
    }
    int ey = wy + tb;
    ugfx_fill_rect(s, wx, ey, ww, edit, white);
    text(s, ss, 1, "1  Sauna at seven, bring towels", px, wx + K(10), ey + K(8) + px, right, ink, white);
    text(s, ss, 1, "2  Text in Notepad and Terminal", px, wx + K(10), ey + K(8) + line + px, right, ink, white);
    int save_w = ss->have_face ? uglyph_text_width(&ss->face.reg, "Save", ui_px) : ugfx_text_width("Save");
    int by = ey + edit + K(10), bw = save_w + K(24) > K(80) ? save_w + K(24) : K(80), base = by + (bh + ui_px * 7 / 10) / 2;
    uui_fill_round_rect(s, wx + K(10), by, bw, bh, K(4), accent);
    text(s, ss, 0, "Save", ui_px, wx + K(10) + (bw - save_w) / 2, base, right, white, accent);
    int box = K(16), bx = wx + K(10) + bw + K(14), ty = by + (bh - box) / 2;
    uui_fill_round_rect(s, bx, ty, box, box, K(3), accent);
    for (int i = 0; i < K(2); i++) {
        ugfx_draw_line(s, bx + box / 4, ty + box / 2 + i, bx + box * 7 / 16, ty + box * 11 / 16 + i, white, GEOM_AA);
        ugfx_draw_line(s, bx + box * 7 / 16, ty + box * 11 / 16 + i, bx + box * 3 / 4, ty + box * 5 / 16 + i, white, GEOM_AA);
    }
    text(s, ss, 0, "Wrap long lines", ui_px, bx + box + K(8), base, right, ink, page);
#undef K
    ugfx_clip_restore(s, &was);
}
