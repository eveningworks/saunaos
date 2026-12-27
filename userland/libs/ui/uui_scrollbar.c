// scrollbar. Split out of uwidgets.c -- see ui/uui_scrollbar.h.
#include "ui/uui_scrollbar.h"
#include "ui/utheme.h"
#include "ui/ustyle.h"
#include "ui/uui_primitives.h"
#include "base/ugrow.h"

// ---------------------------------------------------------------------
// scrollbar
// ---------------------------------------------------------------------

// The theme draws the bar (ui/ustyle.h), and its arrows.
static int themed(void) { return ustyle_face(USTYLE_SCROLL_THUMB, UUI_STATE_REST) != 0; }
static int themed_arrows(void) { return themed() && ustyle_face(USTYLE_SCROLL_UP, UUI_STATE_REST); }

int uui_scrollbar_themed(void) { return themed(); }

static struct {
    int listening;             // a press is being handed out: a hit test now is that press's
    enum uui_scrollbar_zone zone;   // UUI_SB_UP or _DOWN while an arrow is held, else NONE
    int horiz, x, y, w, h;     // the bar's strip
    int off;                   // the pointer has left the arrow
} g_arrow;

void uui_scrollbar_press_begin(void) {
    g_arrow.zone = UUI_SB_NONE;
    g_arrow.listening = 1;
}

int uui_scrollbar_press_end(void) {
    g_arrow.listening = 0;
    return g_arrow.zone != UUI_SB_NONE;
}

int uui_scrollbar_press_over(void) {
    int was = g_arrow.zone != UUI_SB_NONE && !g_arrow.off;
    g_arrow.zone = UUI_SB_NONE;
    return was;
}

int uui_scrollbar_press_motion(int px, int py, int held) {
    if (g_arrow.zone == UUI_SB_NONE) return 0;
    if (!held) return uui_scrollbar_press_over();   // the release was never heard
    int a = uui_scrollbar_arrow_h(g_arrow.horiz ? g_arrow.h : g_arrow.w), x = g_arrow.x, y = g_arrow.y;
    if (g_arrow.zone == UUI_SB_DOWN) {
        if (g_arrow.horiz) x += g_arrow.w - a;
        else               y += g_arrow.h - a;
    }
    int off = !uui_hit(x, y, g_arrow.horiz ? a : g_arrow.w, g_arrow.horiz ? g_arrow.h : a, px, py);
    if (off == g_arrow.off) return 0;
    g_arrow.off = off;
    return 1;
}

static int arrow_down(int x, int y, int w, int h, int horiz, enum uui_scrollbar_zone zone) {
    return g_arrow.zone == zone && !g_arrow.off && g_arrow.horiz == horiz &&
           g_arrow.x == x && g_arrow.y == y && g_arrow.w == w && g_arrow.h == h;
}

// The TRACK -- the part of the bar the thumb can occupy. With arrows
// on, it is the strip between them. Everything below works in track
// coordinates, so the arrows cost one substitution rather than a
// special case in each function.
static void sb_track(int y, int h, int bar_w, unsigned flags, int *ty, int *th) {
    // A THEME THAT DRAWS ARROWS HAS THEM ON EVERY BAR, whatever the app asked
    // for -- decided HERE, where every hit test, drag and paint agrees on it.
    if ((flags & UUI_SCROLLBAR_ARROWS) || themed_arrows()) {
        int a = uui_scrollbar_arrow_h(bar_w);
        if (2 * a < h) { *ty = y + a; *th = h - 2 * a; return; }
        // Too short for arrows AND a track: the track wins, since a
        // scrollbar with no room to scroll in is useless.
    }
    *ty = y;
    *th = h;
}

// How far the thumb is inset from each side of the strip. Derived from
// the bar's width rather than fixed at 1px: the gutter is what reads as
// "a capsule in a groove" instead of "a block filling it", and a single
// pixel of it disappears as the bar gets wider. Kept to whole pixels and
// never more than 2, so a narrow bar still has a thumb worth grabbing.
int uui_scrollbar_thumb_inset(int w) {
    int inset = 1 + w / 12;
    if (inset > 2) inset = 2;
    if (w <= 4) inset = 0;
    return inset;
}

// THE SHAPE lives in ui/uui_primitives.h now (uui_fill_round_rect) --
// the taskbar's tray pill is its second caller. Its arcs BLEND against
// the surface, so the caller must have painted under the bar in this
// same pass; every one does today (uapp.c clears the window, and each
// container fills its own rect first).

// A small solid triangle, for a stepper arrow. `dir` is -1 for up.
static void fill_arrow(struct ugfx_surface *s, int x, int y, int w, int h,
                        int dir, uint32_t c) {
    int cx = x + w / 2;
    int rows = h / 2;
    if (rows < 2) rows = 2;
    int top = y + (h - rows) / 2;
    for (int i = 0; i < rows; i++) {
        int half = (dir < 0) ? i : rows - 1 - i;
        ugfx_fill_rect(s, cx - half, top + i, 2 * half + 1, 1, c);
    }
}

// The same triangle pointing left or right: columns instead of rows.
static void fill_arrow_h(struct ugfx_surface *s, int x, int y, int w, int h,
                          int dir, uint32_t c) {
    int cy = y + h / 2;
    int cols = w / 2;
    if (cols < 2) cols = 2;
    int left = x + (w - cols) / 2;
    for (int i = 0; i < cols; i++) {
        int half = (dir < 0) ? i : cols - 1 - i;
        ugfx_fill_rect(s, left + i, cy - half, 1, 2 * half + 1, c);
    }
}

// THE shared geometry. Thumb size and position depend only on the line
// counts, never on x -- computing it once here is what stops draw(),
// hit() and the drag maths disagreeing about where the thumb is.
static void sb_geometry(int y, int h, int total_lines, int visible_rows, int scroll_offset,
                         int *out_thumb_y, int *out_thumb_h, int *out_max_scroll,
                         int bar_w, unsigned flags) {
    int max_scroll = total_lines > visible_rows ? total_lines - visible_rows : 0;

    int thumb_h = (total_lines > 0) ? h * visible_rows / total_lines : h;
    // The overlay bar draws its handle an inset short at each end; a
    // theme's fills its slot.
    int least = UUI_SCROLLBAR_MIN_THUMB_H + (themed() ? 0 : 2 * uui_scrollbar_thumb_inset(bar_w));
    if (thumb_h < least) thumb_h = least;
    if (thumb_h > h) thumb_h = h;

    int track_range = h - thumb_h;
    int thumb_y = y;
    if (max_scroll > 0 && track_range > 0) {
        // THE TWO AXES MEASURE FROM OPPOSITE ENDS (ui/uui_scrollbar.h).
        // Vertically, offset 0 is pinned to the NEWEST text, so the
        // thumb sits at the bottom; horizontally, 0 is the left margin.
        thumb_y = (flags & UUI_SCROLLBAR_HORIZ)
                    ? y + track_range * scroll_offset / max_scroll
                    : y + track_range - track_range * scroll_offset / max_scroll;
    }

    *out_thumb_y = thumb_y;
    *out_thumb_h = thumb_h;
    *out_max_scroll = max_scroll;
}

void uui_scrollbar_natural_size(int *out_w, int *out_h) {
    // char_w + 6, not + 4: the narrower strip left a 6px thumb that was
    // genuinely hard to hit with a mouse, which is what raised this.
    // Still font-derived, so the bar stays proportional at every font
    // size -- a fixed pixel width would be right at exactly one of them.
    // **THE FONT MAY NOT BE UP YET.** A widget builds its parts in its
    // constructor, which can run before ugfx_font_init(), and then
    // ugfx_char_w() is 0 -- so a bar that asked for char_w + 6 got SIX
    // PIXELS, narrower than the hardcoded 8 it was meant to improve on,
    // with nothing to say so. That is CLAUDE.md's "the font is not
    // free" arriving in the toolkit rather than in a fresh app.
    int cw = ugfx_char_w();
    if (cw <= 0) cw = 8;   // a plausible cell, so the floor is 14 not 6
    if (out_w) *out_w = ustyle_metric(USTYLE_M_SCROLLBAR, cw + 6);
    if (out_h) *out_h = 0; // no preference: as tall as its content area
}

const struct uui_scrollbar_style uui_scrollbar_style_default = {
    .track_radius = UUI_SB_CAPSULE,
    .thumb_radius = UUI_SB_CAPSULE,
};

// --- the thumbs a frame drew (ui/uui_scrollbar.h) ----------------------

static const void *g_rec_px;           // the surface recorded; 0 = off
static struct uui_thumb_rec *g_rec;
static int g_rec_n, g_rec_cap;

void uui_scrollbar_record_begin(const void *pixels) { g_rec_px = pixels; g_rec_n = 0; }

int uui_scrollbar_record_end(const struct uui_thumb_rec **out) {
    g_rec_px = 0;
    if (out) *out = g_rec;
    return g_rec_n;
}

// The strip (x, y, w, h), the thumb along it (`tp`, `tl`) and the track
// it moves in (`kp`, `kl`).
static void record(const struct ugfx_surface *s, int x, int y, int w, int h,
                   int tp, int tl, int kp, int kl, int horiz) {
    if (!g_rec_px || s->pixels != g_rec_px) return;
    int x0 = horiz ? tp : x, y0 = horiz ? y : tp;
    int x1 = horiz ? tp + tl : x + w, y1 = horiz ? y + h : tp + tl;
    if (s->clip_active) {
        if (x0 < s->clip_x0) x0 = s->clip_x0;
        if (y0 < s->clip_y0) y0 = s->clip_y0;
        if (x1 > s->clip_x1) x1 = s->clip_x1;
        if (y1 > s->clip_y1) y1 = s->clip_y1;
    }
    if (x1 <= x0 || y1 <= y0) return;   // scrolled or clipped out of sight
    if (!UGROW(g_rec, g_rec_cap, g_rec_n + 1)) return;
    g_rec[g_rec_n++] = (struct uui_thumb_rec){ x0, y0, x1 - x0, y1 - y0, kp, kl, horiz };
}

void uui_scrollbar_draw(struct ugfx_surface *s, int x, int y, int w, int h,
                         int total_lines, int visible_rows, int scroll_offset,
                         uint32_t track_bg, uint32_t thumb_bg, unsigned flags) {
    uui_scrollbar_draw_styled(s, x, y, w, h, total_lines, visible_rows,
                               scroll_offset, track_bg, thumb_bg, flags, 0);
}

// A bar out of the theme's parts: the trough, its two arrow buttons, the
// thumb -- across the whole strip, no inset. 0 when the theme gives none.
static int draw_themed(struct ugfx_surface *s, int x, int y, int w, int h,
                       int total, int visible, int offset, unsigned flags) {
    if (!themed()) return 0;
    int horiz = (flags & UUI_SCROLLBAR_HORIZ) != 0, fits = total <= visible;
    int pos = horiz ? x : y, len = horiz ? w : h, thick = horiz ? h : w, tky, tkh;
    uint32_t face = UTHEME_BUTTON_BG;
    sb_track(pos, len, thick, flags, &tky, &tkh);
    const struct ustyle_face *f = ustyle_face(USTYLE_SCROLL_TRACK, UUI_STATE_REST);
    if (f) ustyle_draw(s, f, horiz ? tky : x, horiz ? y : tky, horiz ? tkh : w, horiz ? h : tkh, face);
    if (tkh < len) {
        int a = uui_scrollbar_arrow_h(thick);
        unsigned st = fits ? UUI_STATE_DISABLED : UUI_STATE_REST;
        unsigned up = !fits && arrow_down(x, y, w, h, horiz, UUI_SB_UP) ? UUI_STATE_PRESSED : st;
        unsigned dn = !fits && arrow_down(x, y, w, h, horiz, UUI_SB_DOWN) ? UUI_STATE_PRESSED : st;
        const struct ustyle_face *lo = ustyle_face(horiz ? USTYLE_SCROLL_LEFT : USTYLE_SCROLL_UP, up);
        const struct ustyle_face *hi = ustyle_face(horiz ? USTYLE_SCROLL_RIGHT : USTYLE_SCROLL_DOWN, dn);
        if (lo) ustyle_draw(s, lo, x, y, horiz ? a : w, horiz ? h : a, face);
        if (hi) ustyle_draw(s, hi, horiz ? x + w - a : x, horiz ? y : y + h - a, horiz ? a : w, horiz ? h : a, face);
    }
    if (fits) return 1;
    int tp, tl, ms;
    sb_geometry(tky, tkh, total, visible, offset, &tp, &tl, &ms, thick, flags);
    record(s, x, y, w, h, tp, tl, tky, tkh, horiz);
    f = ustyle_face(USTYLE_SCROLL_THUMB, (flags & UUI_SCROLLBAR_HELD) ? UUI_STATE_PRESSED : UUI_STATE_REST);
    ustyle_draw(s, f, horiz ? tp : x, horiz ? y : tp, horiz ? tl : w, horiz ? h : tl, face);
    return 1;
}

void uui_scrollbar_draw_styled(struct ugfx_surface *s, int x, int y, int w, int h,
                                int total_lines, int visible_rows, int scroll_offset,
                                uint32_t track_bg, uint32_t thumb_bg, unsigned flags,
                                const struct uui_scrollbar_style *style) {
    if (draw_themed(s, x, y, w, h, total_lines, visible_rows, scroll_offset, flags)) return;
    if (!style) style = &uui_scrollbar_style_default;

    // The track is drawn whether or not there is anything to scroll: a
    // visible groove tells you the scrollbar is THERE before you go
    // looking for it, which matters at this font size. (The quieter
    // near-invisible style needs hover-to-expand to compensate, and
    // this widget deliberately keeps no hover state of its own.)
    uui_fill_round_rect(s, x, y, w, h, style->track_radius, track_bg);

    // ONE implementation, two axes: `pos`/`len` are the scrolled axis
    // and `thick` the other, so everything below is written once.
    int horiz = (flags & UUI_SCROLLBAR_HORIZ) != 0;
    int pos = horiz ? x : y, len = horiz ? w : h, thick = horiz ? h : w;

    int tky, tkh;
    sb_track(pos, len, thick, flags, &tky, &tkh);

    if (flags & UUI_SCROLLBAR_ARROWS) {
        int a = uui_scrollbar_arrow_h(thick);
        if (tkh < len) { // arrows actually fitted
            if (horiz) {
                fill_arrow_h(s, x, y, a, h, -1, thumb_bg);
                fill_arrow_h(s, x + w - a, y, a, h, +1, thumb_bg);
            } else {
                fill_arrow(s, x, y, w, a, -1, thumb_bg);
                fill_arrow(s, x, y + h - a, w, a, +1, thumb_bg);
            }
        }
    }

    if (total_lines <= visible_rows) return; // it all fits -- no thumb

    int ty, th, ms;
    sb_geometry(tky, tkh, total_lines, visible_rows, scroll_offset, &ty, &th, &ms, thick, flags);
    // Inset each side so the track shows around the thumb -- that gap
    // is most of what reads as "modern" rather than "a grey block
    // filling a groove". Width-derived, so a wider bar gets a wider
    // gutter instead of a fatter block; see uui_scrollbar_thumb_inset().
    int in = uui_scrollbar_thumb_inset(thick);
    record(s, x, y, w, h, ty, th, tky, tkh, horiz);
    if (horiz) uui_fill_round_rect(s, ty, y + in, th, h - 2 * in, style->thumb_radius, thumb_bg);
    else       uui_fill_round_rect(s, x + in, ty, w - 2 * in, th, style->thumb_radius, thumb_bg);
}

enum uui_scrollbar_zone uui_scrollbar_hit(int x, int y, int w, int h,
                                           int total_lines, int visible_rows,
                                           int scroll_offset, int px, int py,
                                           unsigned flags) {
    if (!uui_hit(x, y, w, h, px, py)) return UUI_SB_NONE;

    int horiz = (flags & UUI_SCROLLBAR_HORIZ) != 0;
    int pos = horiz ? x : y, len = horiz ? w : h, thick = horiz ? h : w;
    int p = horiz ? px : py;

    int tky, tkh;
    sb_track(pos, len, thick, flags, &tky, &tkh);
    // Arrows answer even when everything fits, so a click on one is
    // never mistaken for a click on the track behind it.
    if (tkh < len) {
        enum uui_scrollbar_zone a = p < tky ? UUI_SB_UP : p >= tky + tkh ? UUI_SB_DOWN : UUI_SB_NONE;
        if (a != UUI_SB_NONE) {
            if (g_arrow.listening) {
                g_arrow.zone = a;
                g_arrow.horiz = horiz;
                g_arrow.x = x; g_arrow.y = y; g_arrow.w = w; g_arrow.h = h;
                g_arrow.off = 0;
            }
            return a;
        }
    }
    if (total_lines <= visible_rows) return UUI_SB_NONE;

    int ty, th, ms;
    sb_geometry(tky, tkh, total_lines, visible_rows, scroll_offset, &ty, &th, &ms, thick, flags);
    if (p < ty) return UUI_SB_ABOVE;
    if (p >= ty + th) return UUI_SB_BELOW;
    return UUI_SB_THUMB;
}

int uui_scrollbar_flip(int total, int visible, int offset) {
    int max = total - visible;
    if (max < 0) max = 0;
    if (offset < 0) offset = 0;
    if (offset > max) offset = max;
    return max - offset;
}

void uui_scrollbar_thumb_rect(int y, int h, int total_lines, int visible_rows,
                               int scroll_offset, int *out_thumb_y, int *out_thumb_h,
                               int bar_w, unsigned flags) {
    int tky, tkh, ms;
    sb_track(y, h, bar_w, flags, &tky, &tkh);
    sb_geometry(tky, tkh, total_lines, visible_rows, scroll_offset,
                 out_thumb_y, out_thumb_h, &ms, bar_w, flags);
}

int uui_scrollbar_offset_for_drag(int y, int h, int total_lines, int visible_rows,
                                   int py, int grab_offset_in_thumb,
                                   int bar_w, unsigned flags) {
    int ty, th, max_scroll;
    sb_track(y, h, bar_w, flags, &y, &h); // drag in TRACK coordinates
    // The 0 here is arbitrary: only thumb_h and max_scroll are used, and
    // the drag itself determines the new position.
    sb_geometry(y, h, total_lines, visible_rows, 0, &ty, &th, &max_scroll, bar_w, flags);
    if (max_scroll <= 0) return 0;

    int track_range = h - th;
    if (track_range <= 0) return 0;

    int new_y = py - grab_offset_in_thumb;
    if (new_y < y) new_y = y;
    if (new_y > y + track_range) new_y = y + track_range;

    // Mirrors sb_geometry's two directions: the drag must invert the
    // same mapping the thumb was drawn with, or it runs backwards.
    int offset = (flags & UUI_SCROLLBAR_HORIZ)
                   ? (new_y - y) * max_scroll / track_range
                   : max_scroll - (new_y - y) * max_scroll / track_range;
    if (offset < 0) offset = 0;
    if (offset > max_scroll) offset = max_scroll;
    return offset;
}

// --- the overlay bar --------------------------------------------------

#define OVERLAY_THIN 3

// What the bar's greys lean toward: the theme's outline, or the ink where the
// ground is an app's own and the outline would vanish on it.
static uint32_t overlay_tone(uint32_t ground, uint32_t ink) {
    int d = ugfx_luminance(ground) - ugfx_luminance(UTHEME_OUTLINE);
    return d > -40 && d < 40 ? ugfx_blend(ground, ink, 130) : UTHEME_OUTLINE;
}

int uui_scrollbar_overlay_width(void) {
    int w = ugfx_char_h() * 4 / 5;
    return ustyle_metric(USTYLE_M_SCROLLBAR, w < 8 ? 8 : w);
}

void uui_scrollbar_draw_overlay(struct ugfx_surface *s, int x, int y, int w, int h,
                                int total_lines, int visible_rows, int scroll_offset,
                                uint32_t ground, uint32_t ink, int wide, unsigned flags) {
    if (total_lines <= visible_rows) return;
    if (draw_themed(s, x, y, w, h, total_lines, visible_rows, scroll_offset, flags)) return;
    if (wide < 0) wide = 0;
    if (wide > 255) wide = 255;
    int horiz = (flags & UUI_SCROLLBAR_HORIZ) != 0;
    int bw = horiz ? h : w;
    int tp, tl;   // the thumb along the scrolled axis -- the hit-test's own
    uui_scrollbar_thumb_rect(horiz ? x : y, horiz ? w : h, total_lines, visible_rows,
                             scroll_offset, &tp, &tl, bw, flags & UUI_SCROLLBAR_HORIZ);

    // Thin: a 3 px line on the strip's far edge. Wide: a pale groove and a
    // handle of exactly its width, clear of the edge and of the strip's two
    // ends by the inset. Every width between is the two blended, the groove
    // fading in as it widens.
    //
    // ALWAYS (desktop.scrollbars, the default) draws the wide SHAPE at rest
    // and lets `wide` -- the pointer's nearness -- only darken it.
    int always = utheme_scrollbars_always() && !(flags & UUI_SCROLLBAR_FLOATS);
    int geo = always ? 255 : wide;
    int r = utheme_radius(UTHEME_R_SCROLLBAR);
    int inset = uui_scrollbar_thumb_inset(bw);
    int tw = OVERLAY_THIN + (bw - 2 * inset - OVERLAY_THIN) * geo / 255;
    int in = inset * geo / 255;
    int across = (horiz ? y + h : x + w) - in - tw;
    // THE HANDLE IS DRAWN `in` SHORT OF ITS SLOT AT EACH END, and the slot is
    // what is pressed and dragged: a pointer thrown at the strip's very end
    // still takes it, and it moves by the pixels the pointer does.
    record(s, x, y, w, h, tp, tl, horiz ? x : y, horiz ? w : h, horiz);
    tp += in;
    tl -= 2 * in;
    uint32_t tone = overlay_tone(ground, ink);
    if (geo > 0) {
        uint32_t gc = ugfx_blend(ground, tone, (uint8_t)((38 + 21 * wide / 255) * geo / 255));
        if (horiz) uui_fill_round_rect(s, x + in, across, w - 2 * in, tw, r, gc);
        else       uui_fill_round_rect(s, across, y + in, tw, h - 2 * in, r, gc);
    }
    // The thin line rests at the full tone: 3 px of the paler grey is lost.
    uint32_t tc = (flags & UUI_SCROLLBAR_HELD) ? UTHEME_ACCENT
                : ugfx_blend(ground, tone, (uint8_t)(always ? 170 + 85 * wide / 255 : 255));
    if (horiz) uui_fill_round_rect(s, tp, across, tl, tw, r, tc);
    else       uui_fill_round_rect(s, across, tp, tw, tl, r, tc);
}
