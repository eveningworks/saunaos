// The strip's buttons, pins and Start button, drawn -- see taskbar.h. Moved
// from toywm's draw_taskbar() pixel for pixel: the ground under them is
// still toywm's, and what is drawn here goes over it as ARGB. The tray last
// (tray.c), as toywm drew it over the buttons' end.
#include "taskbar.h"
#include "tray.h"
#include "winlist.h"
#include "base/uappreg.h"
#include "media/icon_cache.h"
#include "media/uimg.h"
#include "ui/uui_primitives.h"
#include "ui/utheme.h"
#include "win_proto.h"
#include <stdlib.h>
#include <string.h>

// The `bg` to hand a text call: nothing (the letter's edge blends with the
// glass itself, through the unmix) where it sits straight on a glass ground.
static uint32_t ink_bg(uint32_t bg) {
    return (tb_told.strip & WIN_STRIP_GLASS) && bg == tb_palette()->bar ? UGFX_TRANSPARENT : bg;
}

// One control's ground on the strip: rounded, and ringed by a 1px `edge`
// when `ringed` (the light theme's focused button, which is white on a
// near-white strip and needs the line to exist at all).
static void tb_ground(struct ugfx_surface *s, int x, int y, int w, int h, int r, uint32_t fill, int ringed,
                      uint32_t edge) {
    if (!ringed) { uui_fill_round_rect(s, x, y, w, h, r, fill); return; }
    uui_fill_round_rect(s, x, y, w, h, r, edge);
    uui_fill_round_rect(s, x + 1, y + 1, w - 2, h - 2, r > 1 ? r - 1 : 0, fill);
}

// Half-fades a drawn icon toward the ground under it -- a MINIMIZED window's,
// as Plasma and Windows 10 show one: there, but not in front.
static void tb_fade(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t ground) {
    for (int r = 0; r < h; r++) ugfx_blend_hspan(s, x, y + r, w, ground, 0, 128);
}

// A DRAGGED BUTTON'S SHADOW, a popup's: soft, a third of its reach below,
// never above its top edge (a menu's hangs from what opened it). Drawn in
// black at the coverage the distance gives, so the unmix makes it a shadow
// over whatever the ground is.
static void drag_shadow(struct ugfx_surface *s, int x, int y, int w, int h, int cr) {
    int lh = ugfx_char_h() > 0 ? ugfx_char_h() : 14;
    int r = lh * 3 / 4, a = 96;
    if (r < 4) r = 4;
    int oy = r / 3, sy = y + oy;
    int x0 = x - r, x1 = x + w + r, y0 = y, y1 = sy + h + r;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s->w) x1 = s->w;
    if (y1 > s->h) y1 = s->h;
    static uint8_t *cov;
    static int cov_w;
    if (x1 - x0 > cov_w) {
        uint8_t *c = realloc(cov, (size_t)(x1 - x0));
        if (!c) return;
        cov = c;
        cov_w = x1 - x0;
    }
    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            // Distance outside the casting rect, its corners rounded by cr.
            int dx = px < x + cr ? x + cr - px : px > x + w - 1 - cr ? px - (x + w - 1 - cr) : 0;
            int dy = py < sy + cr ? sy + cr - py : py > sy + h - 1 - cr ? py - (sy + h - 1 - cr) : 0;
            int d2 = dx * dx + dy * dy;
            int in = cr > 0 ? cr : 0;
            int d = 0;
            while ((d + in + 1) * (d + in + 1) <= d2) d++;
            int f = d >= r ? 0 : (r - d) * 255 / r;
            cov[px - x0] = (uint8_t)(f * f / 255 * a / 255);
        }
        ugfx_blend_hspan(s, x0, py, x1 - x0, ugfx_rgb(0, 0, 0), cov, 255);
    }
}

// A WINDOW'S PROGRESS where its pill or underline would be: a track in the
// running ink, the fraction over it -- the accent, amber when paused, red on
// an error -- or a third of it sweeping across while busy. 0 when it has none.
static int draw_progress(struct ugfx_surface *s, const struct tb_button *tb, int pos, uint32_t ground,
                         const struct ustrip_palette *p, uint64_t now) {
    int px, py, pw, ph;
    if (!tb_progress_rect(tb, pos, &px, &py, &pw, &ph)) return 0;
    int dark = tb_conf.dark;
    uint32_t ink = p->accent;
    if (tb->progress == WIN_PROGRESS_PAUSED) ink = dark ? ugfx_rgb(0xE8, 0xB4, 0x5A) : ugfx_rgb(0xA0, 0x5C, 0x00);
    else if (tb->progress == WIN_PROGRESS_ERROR) ink = dark ? ugfx_rgb(0xEC, 0x7B, 0x70) : ugfx_rgb(0xB2, 0x3A, 0x32);
    uui_fill_round_rect(s, px, py, pw, ph, UUI_CAPSULE, ugfx_blend(ground, p->running, 90));
    if (tb->progress == WIN_PROGRESS_BUSY) {
        int sx, sw;
        tb_busy_segment(px, pw, now, &sx, &sw);
        if (sx < px) { sw -= px - sx; sx = px; }
        if (sx + sw > px + pw) sw = px + pw - sx;
        if (sw > 0) uui_fill_round_rect(s, sx, py, sw, ph, UUI_CAPSULE, ink);
    } else {
        int fw = (int)((long)pw * tb->permille / 1000);
        if (tb->progress == WIN_PROGRESS_ERROR && fw < ph) fw = pw;   // a failure reads whole
        if (fw > 0) uui_fill_round_rect(s, px, py, fw < ph ? ph : fw, ph, UUI_CAPSULE, ink);
    }
    return 1;
}

// A count on a button: the group's in the strip's ink, an APP's in the accent
// so the two never read as one -- cut out of the icon by a ring of its ground.
static void draw_badge(struct ugfx_surface *s, const struct tb_button *tb, int pos, uint32_t under,
                       const struct ustrip_palette *p) {
    char num[4];
    int bx, by, bw, bh;
    int kind = tb_badge_rect(tb, pos, &bx, &by, &bw, &bh, num, sizeof num);
    if (!kind) return;
    uint32_t fill = kind == 2 ? p->accent : p->text;
    int ring = tb_bar_h() >= 40 ? 2 : 1;
    uui_fill_round_rect(s, bx - ring, by - ring, bw + 2 * ring, bh + 2 * ring, UUI_CAPSULE, under);
    uui_fill_round_rect(s, bx, by, bw, bh, UUI_CAPSULE, fill);
    const struct ugfx_font *was = ugfx_set_font(ugfx_font_caption());
    int tw = ugfx_text_width(num);
    ugfx_draw_string_clipped(s, bx + (bw - tw) / 2, by + (bh - ugfx_char_h()) / 2, bw, num, under, fill);
    ugfx_set_font(was);
}

// THE PILL: short and grey for an open window, long and in the accent for the
// focused one -- Windows 11's running indicator. On a column it stands on the
// screen-edge side, as Windows 10's vertical taskbar's line does.
static void pill_ink(struct ugfx_surface *s, int x, int y, int w, int h, int len, uint32_t c) {
    int ph = tb_pill_h();
    if (tb_edge() == 2)      uui_fill_round_rect(s, x + 1, y + (h - len) / 2, ph, len, UUI_CAPSULE, c);
    else if (tb_edge() == 3) uui_fill_round_rect(s, x + w - ph - 1, y + (h - len) / 2, ph, len, UUI_CAPSULE, c);
    else                     uui_fill_round_rect(s, x + (w - len) / 2, y + h - ph - 2, len, ph, UUI_CAPSULE, c);
}

static void pill(struct ugfx_surface *s, int x, int y, int w, int h, int focused, const struct ustrip_palette *p) {
    pill_ink(s, x, y, w, h, focused ? 16 : 6, focused ? p->accent : p->running);
}

// A BUTTON ASKING FOR ATTENTION, in its setting's ink: amber by default --
// paused progress's -- deeper on a light strip.
static uint32_t attention_ink(void) {
    int dark = tb_conf.dark;
    switch (tb_conf.attn_colour) {
    case TB_ATTN_ACCENT: return tb_palette()->accent;
    case TB_ATTN_RED:    return dark ? ugfx_rgb(0xEC, 0x7B, 0x70) : ugfx_rgb(0xB2, 0x3A, 0x32);
    default:             return dark ? ugfx_rgb(0xE8, 0xB4, 0x5A) : ugfx_rgb(0xA0, 0x5C, 0x00);
    }
}
#define TB_ATTENTION_FILL 97   // of 255: the ink over the strip, a lit button's ground

// ALWAYS ON TOP's mark on a button: the pushpin, in amber -- a deeper one on a
// light strip.
static void draw_pin(struct ugfx_surface *s, int x, int y, int size) {
    const struct uimg *m = icon_get("tb-pin", size);
    if (!m) return;
    uint32_t ink = tb_conf.dark ? ugfx_rgb(0xFF, 0xD1, 0x66) : ugfx_rgb(0xB0, 0x78, 0x00);
    ugfx_blit_tinted(s, x, y, m->w, m->h, m->px, m->w, ink);
}

// A label on a theme's button, in the ink the theme gives it.
static uint32_t face_ink(const struct ustyle_face *f, uint32_t fg) { return f ? UUI_COLOR(f->text, fg) : fg; }
static void face_label(struct ugfx_surface *s, const struct ustyle_face *f, int x, int y, int w, const char *text,
                       uint32_t fg, uint32_t bg) {
    if (f) ustyle_draw_text(s, f, x, y, w, text, fg);
    else ugfx_draw_string_clipped(s, x, y, w, text, fg, bg);
}

static void draw_start(struct ugfx_surface *s, const struct tb_geom *g, const struct ustrip_palette *p, int light) {
    int sx, sy, sw, sh;
    tb_start_box(&sx, &sy, &sw, &sh);
    const struct ustyle_face *f = ustyle_face(USTYLE_START_BUTTON, tb_start_up ? USTYLE_CHECKED
                                              : tb_hover == TB_HOVER_START ? UUI_STATE_HOVER : UUI_STATE_REST);
    const struct ugfx_font *was = tb_face_font(f);
    // Lit while its menu is up, hovered otherwise.
    uint32_t bg = p->bar;
    if (tb_start_up) bg = p->focus;
    else if (tb_hover == TB_HOVER_START) bg = p->hover;
    int nudge = 0;
    if (f) { ustyle_draw(s, f, sx, sy, sw, sh, p->bar); bg = UGFX_TRANSPARENT; nudge = f->nudge; }
    else if (bg != p->bar) tb_ground(s, sx, sy, sw, sh, g->btn_r, bg, light && tb_start_up, p->focus_edge);
    int ty = sy + (sh - ugfx_char_h()) / 2 + nudge;
    int mx, my, msz;
    const struct uimg *m = tb_start_icon(&mx, &my, &msz);
    mx += nudge;
    my += nudge;
    if (m) {
        // SYMBOLIC, like the tray: the mark takes the strip's ink.
        ugfx_blit_tinted(s, mx, my, m->w, m->h, m->px, m->w, face_ink(f, p->text));
        if (tb_conf.start_mode == TB_START_BOTH && (!tb_vertical() || tb_rows())) {
            int lx = mx + msz + TB_ICON_GAP;
            face_label(s, f, lx, ty, sx + sw - TB_PAD + nudge - lx, TB_START_LABEL, p->text, ink_bg(bg));
        }
    } else {
        int lw = ugfx_text_width(TB_START_LABEL);
        int lx = (tb_rows() ? sx + TB_PAD : sx + (sw - lw) / 2) + nudge;
        face_label(s, f, lx, ty, sx + sw - lx, TB_START_LABEL, p->text, ink_bg(bg));
    }
    ugfx_set_font(was);
}

static void draw_button(struct ugfx_surface *s, const struct tb_button *tb, const struct tb_geom *g,
                        const struct ustrip_palette *p, uint64_t now) {
    const struct win_view_list *l = winlist();
    int icons = tb_icons_only(), rows = tb_rows(), light = !tb_conf.dark;
    int i = tb->first;
    int pin_only = i < 0 || i >= l->count;   // a pinned app with no window: its icon alone
    int minimized = !pin_only && (l->r[i].flags & WIN_VIEW_MINIMIZED);
    int focused = !pin_only && (l->r[i].flags & WIN_VIEW_FOCUSED) && !minimized;
    int hovered = pin_only ? tb->pin_app && tb_hover == TB_HOVER_PIN((int)(tb->pin_app - gui_app_registry))
                           : tb_hover == i;
    int pos = tb_draw_x(tb, now);   // along the strip, what the sub-rects take
    int x, y, w, h;
    tb_button_box(tb, pos, &x, &y, &w, &h);

    uint32_t bg = p->bar, edge = p->focus_edge;
    int ringed = 0;
    // LIT FOR ATTENTION: flashing, then lit until its window is focused.
    int lit = !pin_only && tb->attention && tb_attention_lit(tb->attention_ns, now);
    if (tb->dragging) {
        // LIFTED: a raised ground and a popup's shadow -- the one button not
        // sitting in the row.
        if (tb_conf.shadows) drag_shadow(s, x, y, w, h, g->btn_r);
        bg = p->focus;
        ringed = light;
    } else if (tb_drag.armed && !tb_drag.dragging && tb->key == tb_drag.key) {
        // PRESSED, not yet a drag.
        bg = uui_state_bg(focused ? p->focus : p->bar, UUI_STATE_PRESSED);
    } else if (lit) {
        bg = ugfx_blend(p->bar, attention_ink(), hovered ? TB_ATTENTION_FILL + 30 : TB_ATTENTION_FILL);
    } else if (focused && (tb_told.strip & WIN_STRIP_FLOAT) && !icons) {
        // An accent-tinted frame rather than a grey fill, so the one lit
        // button on a panel reads from across the room.
        bg = ugfx_blend(p->bar, p->accent, hovered ? 77 : 56);
        edge = ugfx_blend(p->bar, p->accent, 153);
        ringed = 1;
    } else if (focused) {
        bg = hovered ? ugfx_blend(p->focus, p->text, 20) : p->focus;
        ringed = light;
    } else if (hovered) {
        bg = p->hover;
    }
    // A THEME'S BUTTON says focused by being held down, so it has no pill and
    // no underline; attention is its ground's colour.
    int held = tb_drag.armed && !tb_drag.dragging && tb->key == tb_drag.key;
    const struct ustyle_face *f = pin_only
        ? ustyle_face(USTYLE_TASK_PIN, held ? UUI_STATE_PRESSED : hovered || tb->dragging ? UUI_STATE_HOVER : UUI_STATE_REST)
        : tb_button_face(focused && !tb->dragging && !lit, hovered, held);
    int themed = pin_only ? ustyle_face(USTYLE_TASK_PIN, UUI_STATE_HOVER) != 0 : f != 0, nudge = 0;
    uint32_t mark_under = bg;   // what a badge or a faded icon blends with
    if (f) {
        ustyle_draw(s, f, x, y, w, h, mark_under = lit ? bg : p->bar);
        bg = UGFX_TRANSPARENT;
        nudge = f->nudge;
    } else if (!themed && (bg != p->bar || ringed)) {
        tb_ground(s, x, y, w, h, g->btn_r, bg, ringed, edge);
    }

    int isz = tb_icon_size();
    const struct uimg *ico = tb->icon && tb->icon[0] ? icon_get(tb->icon, isz) : 0;
    int ty = y + (h - ugfx_char_h()) / 2 + nudge;

    if (icons || (pin_only && !rows)) {
        // Icon-only; the title is the tooltip's.
        if (ico) {
            ugfx_blit_alpha(s, x + (w - ico->w) / 2 + nudge, y + (h - ico->h) / 2 + nudge, ico->w, ico->h, ico->px,
                            ico->w);
        } else {
            char two[3] = { tb->label[0], tb->label[1], 0 };
            int lw = ugfx_text_width(two);
            face_label(s, f, x + (w - lw) / 2, ty, w, two, p->text, ink_bg(bg));
        }
        // A pin with no window has no pill: nothing runs.
        if (pin_only) return;
        uint32_t under = ink_bg(mark_under);
        // A WINDOW'S PROGRESS takes the pill's place (Windows 11); attention takes both.
        if (lit && !themed) pill_ink(s, x, y, w, h, 16, attention_ink());
        else if (!draw_progress(s, tb, pos, under, p, now) && !themed) pill(s, x, y, w, h, focused, p);
        // THE PIN, on the icon's top-left corner -- the count has the other.
        int pin_x, pin_y, psz;
        if (tb_pin_rect(tb, pos, &pin_x, &pin_y, &psz)) draw_pin(s, pin_x, pin_y, psz);
        // THE COUNT BADGE, which steps aside while Super's numbers take its corner.
        if (!(tb_told.strip & WIN_STRIP_NUMBERS)) draw_badge(s, tb, pos, under, p);
        return;
    }

    // LABELLED: icon, then the title the layout already fitted.
    int lx = x + TB_PAD + nudge;
    if (ico) {
        int iy = y + (h - ico->h) / 2 + nudge;
        ugfx_blit_alpha(s, lx, iy, ico->w, ico->h, ico->px, ico->w);
        if (minimized) tb_fade(s, lx, iy, ico->w, ico->h, mark_under);
        lx += ico->w + TB_ICON_GAP;
    }
    int rx = x + w - TB_PAD + nudge;   // the label's right edge
    int px, py, psz;
    if (tb_pin_rect(tb, pos, &px, &py, &psz)) {
        draw_pin(s, px, py, psz);   // at the right end, in the room the layout left it
        rx = px - TB_ICON_GAP;
    }
    {
        char num[4];
        int bx, by, bw, bh;
        if (tb_badge_rect(tb, pos, &bx, &by, &bw, &bh, num, sizeof num)) {
            draw_badge(s, tb, pos, ink_bg(mark_under), p);   // an app's count left of the pin
            rx = bx - TB_ICON_GAP;
        }
    }
    const struct ugfx_font *was = tb_face_font(f);
    face_label(s, f, lx, ty, rx - lx, tb->label, minimized ? p->dim : p->text, ink_bg(bg));
    ugfx_set_font(was);
    // Windows 10's underline, inset from the corners; a floating panel's
    // focused button has its tinted frame instead; a row on a column has the
    // icon column's pill. Progress takes the underline's place; attention both.
    if (lit && !themed) {
        if (rows) pill_ink(s, x, y, w, h, 16, attention_ink());
        else ugfx_fill_rect(s, x + 8, y + h - 2, w - 16, 2, attention_ink());
        return;
    }
    if (draw_progress(s, tb, pos, ink_bg(mark_under), p, now) || pin_only || themed) return;
    if (rows) pill(s, x, y, w, h, focused, p);
    else if (focused && !(tb_told.strip & WIN_STRIP_FLOAT)) ugfx_fill_rect(s, x + 8, y + h - 2, w - 16, 2, p->accent);
}

static void draw_overflow(struct ugfx_surface *s, const struct tb_geom *g, const struct ustrip_palette *p, int light) {
    int ox, ow, hidden = tb_overflow(&ox, &ow);
    if (!hidden) return;
    int bx, y, bw, h;
    tb_slice(ox, ow, &bx, &y, &bw, &h);
    if (tb_vertical()) { bx = g->btn_x; bw = g->btn_w; }
    else               { y = g->btn_y; h = g->btn_h; }
    // Lit while its list is open, as a button is while its window is.
    uint32_t bg = p->bar;
    if (tb_ovf_armed) bg = uui_state_bg(p->bar, UUI_STATE_PRESSED);
    else if (tb_told.strip & WIN_STRIP_OVERFLOW) bg = p->focus;
    else if (tb_hover == TB_HOVER_OVERFLOW) bg = p->hover;
    const struct ustyle_face *f = tb_button_face((tb_told.strip & WIN_STRIP_OVERFLOW) != 0, tb_hover == TB_HOVER_OVERFLOW,
                                                 tb_ovf_armed);
    if (f) { ustyle_draw(s, f, bx, y, bw, h, p->bar); bg = UGFX_TRANSPARENT; }
    else if (bg != p->bar) tb_ground(s, bx, y, bw, h, g->btn_r, bg, light && bg == p->focus, p->focus_edge);
    char num[8];
    tb_overflow_label(num, (int)sizeof num, hidden);
    struct tb_ovf_metrics om;   // the same metrics the layout sized it from
    tb_overflow_metrics(&om);
    int k = om.k, v = om.v, gap = om.gap, nw = ugfx_text_width(num);
    int cx = bx + (bw - (2 * k + gap + nw)) / 2 + k, cy = y + h / 2;
    for (int t = 0; t < 2; t++) {   // two rows: a 1.6 px stroke
        ugfx_draw_line(s, cx - k, cy + v + t, cx, cy - v + t, face_ink(f, p->text), GEOM_AA);
        ugfx_draw_line(s, cx, cy - v + t, cx + k, cy + v + t, face_ink(f, p->text), GEOM_AA);
    }
    face_label(s, f, cx + k + gap, y + (h - ugfx_char_h()) / 2, nw + 1, num, p->text, ink_bg(bg));
}

void tb_draw(struct ugfx_surface *s, uint64_t now) {
    if (!tb_told.ok || !tb_told.strip_ok) return;
    const struct ustrip_palette *p = tb_palette();
    struct tb_geom g;
    tb_geom(&g);
    int light = !tb_conf.dark;
    // Nothing of the buttons past the tray's start: the tray is drawn there.
    int tray = tray_left();
    if (tb_vertical()) ugfx_set_clip_rect(s, 0, 0, s->w, tray > 0 ? tray : 0);
    else               ugfx_set_clip_rect(s, 0, 0, tray > 0 ? tray : 0, s->h);
    draw_start(s, &g, p, light);
    static struct tb_button *b;
    static int cap;
    int n = tb_layout(&b, &cap);
    // Twice: the DRAGGED button last, so it rides over the ones it passes.
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < n; k++)
            if (b[k].dragging == pass) draw_button(s, &b[k], &g, p, now);
    // THE NUMBERS WHILE SUPER IS HELD: Super+1..9's on the first nine buttons,
    // on the icon's top-right corner, in the accent, cut out by a ring.
    for (int k = 0; k < n; k++) {
        int bx, by, bw, bh;
        if (!tb_number_rect(&b[k], k, tb_draw_x(&b[k], now), &bx, &by, &bw, &bh)) continue;
        char num[2] = { (char)('1' + k), 0 };
        uui_fill_round_rect(s, bx - 1, by - 1, bw + 2, bh + 2, UUI_CAPSULE, ink_bg(p->bar));
        uui_fill_round_rect(s, bx, by, bw, bh, UUI_CAPSULE, p->accent);
        const struct ugfx_font *was = ugfx_set_font(ugfx_font_caption());
        int tw = ugfx_text_width(num);
        ugfx_draw_string_clipped(s, bx + (bw - tw) / 2, by + (bh - ugfx_char_h()) / 2, bw, num, UTHEME_WHITE,
                                 p->accent);
        ugfx_set_font(was);
    }
    draw_overflow(s, &g, p, light);
    ugfx_clear_clip_rect(s);
    tray_draw(s);
}
