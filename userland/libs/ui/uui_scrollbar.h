#ifndef UUI_SCROLLBAR_H
#define UUI_SCROLLBAR_H

#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_primitives.h"

#ifdef __cplusplus
extern "C" {
#endif


// Split out of the single uwidgets.c/.h this used to be, one file per
// widget -- the same shape as apps/ui/, so a widget's kernel-side and
// ring-3 versions live at matching paths. See ui/uui.h.

// --- scrollbar --------------------------------------------------------

// As drawn: the overlay bar's slot for it is an inset longer at each end.
#define UUI_SCROLLBAR_MIN_THUMB_H 16

// Optional stepper arrows at each end, as Vivaldi and the older
// toolkits draw them. OFF by default, so nothing changes for a caller
// that does not ask -- and off is the modern default (neither macOS nor
// GNOME draws them any more). An app that wants them says so; the
// widget stays stateless either way, since an arrow is hit-tested from
// geometry and the scroll position still belongs to whatever is being
// scrolled.
#define UUI_SCROLLBAR_ARROWS 0x01

// A HORIZONTAL bar. Every function below then reads `y`/`h` as the
// cross axis and `x`/`w` as the one being scrolled, and `total_lines`/
// `visible_rows` as COLUMNS -- so one implementation serves both and a
// thumb cannot be drawn in one place and hit-tested in another.
//
// **THE OFFSET RUNS THE OTHER WAY, and that is not an accident of the
// implementation.** A vertical bar here is a SCROLLBACK: 0 is pinned to
// the newest text at the bottom, because that is what a terminal and an
// editor's view want. Horizontally there is no "newest" -- 0 is the
// LEFT MARGIN, as it is in every toolkit -- so a horizontal bar
// measures its offset from the start. Passing a vertical offset to a
// horizontal bar therefore draws the thumb at the wrong end rather than
// merely sideways.
#define UUI_SCROLLBAR_HORIZ  0x02

// The zones keep their vertical names on a horizontal bar: UUI_SB_UP is
// the LEFT arrow and UUI_SB_ABOVE the track left of the thumb. Renaming
// them would have meant two enums for one set of answers.

enum uui_scrollbar_zone {
    UUI_SB_NONE = 0,
    UUI_SB_ABOVE,  // the track above the thumb -- page up
    UUI_SB_THUMB,  // the thumb itself -- start a drag
    UUI_SB_BELOW,  // the track below the thumb -- page down
    UUI_SB_UP,     // the top arrow -- step one line back
    UUI_SB_DOWN,   // the bottom arrow -- step one line forward
};

// How tall each arrow button is, when UUI_SCROLLBAR_ARROWS is set:
// square, so it follows the bar's thickness and stays proportional to
// the font like everything else.
#define uui_scrollbar_arrow_h(w) (w)

// --- the SHAPE --------------------------------------------------------
//
// A radius per part, because the shape of a scrollbar is the APP's
// decision and not this widget's: it is `border-radius` on
// `::-webkit-scrollbar-thumb` in CSS, and the radius a Qt style hands
// `drawRoundedRect()`. UUI_SB_CAPSULE is uui_primitives.h's UUI_CAPSULE,
// half the short axis -- Plasma passes exactly `0.5 * width` for its
// groove and its handle -- and any radius is clamped to that, since a
// corner larger than the rect is not a shape.
#define UUI_SB_CAPSULE UUI_CAPSULE   // ui/uui_primitives.h

struct uui_scrollbar_style {
    int track_radius;   // the groove
    int thumb_radius;   // the handle
};

// What a bar looks like when the app does not say: Plasma's capsule at
// both ends of both parts. A caller wanting something squarer passes
// its own style rather than opting in to this one.
extern const struct uui_scrollbar_style uui_scrollbar_style_default;

// Preferred minimum: the strip's width; no height preference -- a
// scrollbar is as tall as whatever it scrolls. See uui_primitives.h.
//
// The WIDTH IS A PARAMETER of every function below, so an app that wants
// a wider or narrower bar simply passes one -- but it should get its
// default from HERE rather than picking a pixel count, or the bar stops
// tracking the font size (CLAUDE.md's font-derived layout rule) and the
// toolkit's bars quietly stop matching each other. Notepad hardcoding 8
// is what made this worth spelling out.
void uui_scrollbar_natural_size(int *out_w, int *out_h);

// How far the thumb is inset from each side of a `w`-wide strip. Exposed
// because a caller that wants to know where the thumb's PIXELS are (a
// test, mainly) would otherwise re-derive it and drift.
int uui_scrollbar_thumb_inset(int w);

// Draws in uui_scrollbar_style_default. This is the whole API for a
// caller with no opinion about the shape, which is most of them.
void uui_scrollbar_draw(struct ugfx_surface *s, int x, int y, int w, int h,
                         int total_lines, int visible_rows, int scroll_offset,
                         uint32_t track_bg, uint32_t thumb_bg, unsigned flags);

// The same, with the shape named. `style` NULL is the default one, so
// the call above is this one with nothing to say.
void uui_scrollbar_draw_styled(struct ugfx_surface *s, int x, int y, int w, int h,
                                int total_lines, int visible_rows, int scroll_offset,
                                uint32_t track_bg, uint32_t thumb_bg, unsigned flags,
                                const struct uui_scrollbar_style *style);

// The thumb is held by a drag: the overlay bar draws it in the accent.
#define UUI_SCROLLBAR_HELD   0x04
// The bar floats OVER content it does not reserve (the Terminal's last
// column): it stays thin at rest even under desktop.scrollbars=always,
// or the groove would hide that content for good.
#define UUI_SCROLLBAR_FLOATS 0x08

// THE OVERLAY BAR, Windows 11's and Plasma's -- the Start menu's, which
// draws through this:
// a thin thumb on the strip's far edge at rest, and a round groove with a
// handle its width, clear of the strip's edges, while the pointer is on the
// strip or a drag holds it.
// `wide` is how far between the two, 0..255, so a caller may ease it;
// 255 on hover and 0 off is the plain version. Nothing at all is drawn
// when everything fits. Drawn over `ground` in greys toward the theme's
// outline (`ink` where the two are too near), so it follows a dark
// document as well as a light one. Hit-testing and
// dragging are the functions below, unchanged: the strip is the target
// whatever its look.
void uui_scrollbar_draw_overlay(struct ugfx_surface *s, int x, int y, int w, int h,
                                int total_lines, int visible_rows, int scroll_offset,
                                uint32_t ground, uint32_t ink, int wide, unsigned flags);
// THE PAINTER AND THE HIT TESTS COUNT A VERTICAL BAR'S OFFSET FROM THE BOTTOM, as a terminal's scrollback does
// (0 is the newest line, the thumb at the foot). A view whose position counts from the TOP -- every list,
// grid and document -- must convert before it draws or tests a hit, and convert again the offset a drag
// returns; passing its own top draws the thumb MIRRORED and runs the track clicks and the drag backwards.
// Embed uui_sbar, which does this inside, or call this: it is its own inverse, and clamps.
int uui_scrollbar_flip(int total, int visible, int offset);
// The theme draws the bar: across the whole strip, trough and all, at every
// moment -- so it covers what is under it, and a widget that lets the thin
// bar float over its rows gives this one a strip of its own.
int uui_scrollbar_themed(void);

// --- an arrow held down (uapp's; the host harness calls them as it does) -----
//
// ONE POINTER, SO ONE ARROW: a press that a bar answers with UUI_SB_UP/DOWN
// is remembered here, by the bar's rect, and every painter above draws that
// arrow `pressed` until the button comes up -- no widget keeps it, and none
// can leave it stuck down. As Windows does, it comes up while the pointer is
// off it and goes down again on the way back.
//
// Around a primary press being handed out: begin forgets the last one, end
// says whether an arrow went down. The other two say whether it looks
// different now -- each 1 is a frame owed.
void uui_scrollbar_press_begin(void);
int  uui_scrollbar_press_end(void);
int  uui_scrollbar_press_motion(int px, int py, int held);
int  uui_scrollbar_press_over(void);

// The overlay strip's width: four fifths of a line, in the face
// selected -- measure it in the interface face.
int uui_scrollbar_overlay_width(void);

enum uui_scrollbar_zone uui_scrollbar_hit(int x, int y, int w, int h,
                                           int total_lines, int visible_rows,
                                           int scroll_offset, int px, int py,
                                           unsigned flags);

// The thumb's extent ALONG THE SCROLLED AXIS: (y, h) vertically, and
// (x, w) horizontally when UUI_SCROLLBAR_HORIZ is set.
void uui_scrollbar_thumb_rect(int y, int h, int total_lines, int visible_rows,
                               int scroll_offset, int *out_thumb_y, int *out_thumb_h,
                               int bar_w, unsigned flags);

// The scroll offset a thumb drag to `py` implies. `grab_offset_in_thumb`
// is how far down the thumb the drag started, so the thumb doesn't jump
// under the cursor on the first pixel of movement.
int uui_scrollbar_offset_for_drag(int y, int h, int total_lines, int visible_rows,
                                   int py, int grab_offset_in_thumb,
                                   int bar_w, unsigned flags);

// --- where the thumbs are, for a test (uapp's, behind the layout log) --
//
// EVERY BAR IS DRAWN BY THE PAINTERS ABOVE, so while a frame is recorded
// each thumb drawn onto the surface whose pixels are `pixels` is kept:
// its GRAB rect -- the whole strip across, the thumb along -- clipped to
// the surface's clip, in that surface's coordinates. A popup drawn during
// the same frame is another surface and is not kept. A test drags these
// without pressing any other control (tools/tests/gui/drag_sweep_test.py).
// `track`/`track_len` are the track along the scrolled axis, unclipped.
struct uui_thumb_rec { int x, y, w, h, track, track_len, horiz; };
void uui_scrollbar_record_begin(const void *pixels);
// Stops recording: the thumbs drawn since the begin, and how many.
int  uui_scrollbar_record_end(const struct uui_thumb_rec **out);

#ifdef __cplusplus
}
#endif

#endif
