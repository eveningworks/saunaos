#ifndef UUI_PRIMITIVES_H
#define UUI_PRIMITIVES_H

#include <stdint.h>
#include "ui/ugfx.h"
// Every widget reaches its default colours through the theme (UUI_COLOR
// / UTHEME_*), so the one header they all include carries it.
#include "ui/utheme.h"

#ifdef __cplusplus
extern "C" {
#endif

// Split out of the single uwidgets.c/.h this used to be, one file per
// widget -- the same shape as apps/ui/, so a widget's kernel-side and
// ring-3 versions live at matching paths. See ui/uui.h.

// uui -- the ring-3 port of apps/ui/'s widget primitives, drawn with
// ugfx into a client's own window buffer.
//
// WHAT MOVED, AND WHAT DELIBERATELY DIDN'T
// ----------------------------------------
// This is a port of `ui_primitives` + `ui_button` + `ui_button_group`,
// which is exactly the set apps/calculator.c is built from -- not the
// whole of apps/ui/. The rest (scrollback, listbox, dropdown, textview,
// the focus ring) follows when a client needs it, which is the same
// "second real caller" bar apps/ui/ itself is held to (CLAUDE.md).
// Porting the lot up front would be inventing an API for nobody.
//
// The BEHAVIOUR is carried over verbatim, because it is the part worth
// keeping. In particular:
//
//   * The four interaction states and their derivation from the
//     control's own colour, NOT a fixed palette (see uui_state_bg).
//     The kernel version's comment records why: an early version always
//     LIGHTENED for hover, which on this near-white theme moved the
//     pixels by two out of 255 -- a hover nobody could see. The shift
//     direction has to follow the base colour's luminance.
//
//   * A press commits on RELEASE, and a press dragged off its button
//     does not commit (uui_button_group_release returns -1). That is
//     the rule every control in this GUI follows
//     (docs/gui-guidelines.md), and a ring-3 client is not exempt just
//     because its event source is a message queue rather than a
//     callback.
//
// What is NOT carried over is the coupling to the window manager: these
// take a ugfx_surface and content-relative coordinates, so they have no
// idea a window exists. That is what makes them usable from a process
// that genuinely cannot see the WM.

// --- interaction states ----------------------------------------------

enum uui_state {
    UUI_STATE_REST = 0, // idle -- the control's own colours
    UUI_STATE_HOVER,    // cursor over it, no button held
    UUI_STATE_PRESSED,  // held down AND cursor still over it
    UUI_STATE_DISABLED, // visible, does nothing
};

// `base` shifted for `state` -- a wash toward black for a light control
// and toward white for a dark one, decided from `base`'s own luminance
// rather than assumed. See the header comment for why that matters.
uint32_t uui_state_bg(uint32_t base, enum uui_state state);

// AN ICON THAT CANNOT ACT, standing alone: fainter than a disabled word,
// which has to stay readable. A disabled word's grey is as dark as the
// action tints, so on thin lines only the hue told live from dead.
uint32_t uui_icon_off(uint32_t ink);

// THE INK FOR A MONOCHROME GLYPH ICON -- the "tb-*" set, drawn in one
// dark ink for light chrome (tools/gen/gen_icons.py's TB_INK) -- that has no
// tint of its own, on a DARK ground: the text colour a step toward the
// ground, so it turns light instead of vanishing. Returns 0 -- draw the
// icon as it is -- on a light ground, which the ink was drawn for, and
// for full-colour artwork; else 1 with the ink in *ink.
int uui_glyph_ink(const char *icon, uint32_t fg, uint32_t bg, uint32_t *ink);
// Is it one of those monochrome glyphs (a "tb-*" name)? A glyph on an
// ACCENT fill takes UTHEME_ACCENT_TEXT whatever the chrome's ground.
int uui_icon_is_glyph(const char *icon);

// 1 if (px, py) is inside the rect. Coordinate space is the caller's --
// this is a bounds check and nothing more.
int uui_hit(int x, int y, int w, int h, int px, int py);

// --- the rounded rect --------------------------------------------------

// Half the SHORT axis -- a capsule. Any radius larger than that is
// clamped to it, since a corner bigger than the rect is not a shape.
#define UUI_CAPSULE (-1)

// A filled rect with `radius` corners, antialiased 16 sub-samples to
// the pixel. **The arcs BLEND against what is already on the surface,
// so the caller must have painted under the rect in this same pass** --
// blending against a stale back buffer darkens the corner a little
// every frame.
// A CONTROL'S BODY: `fill` inside a 1px `border`, at the Controls corner
// radius (desktop.corners, ui/utheme.h) -- a text field's, a dropdown's.
void uui_control_frame(struct ugfx_surface *s, int x, int y, int w, int h,
                       uint32_t fill, uint32_t border);
// A FIELD'S: that frame, or the theme's `field` part -- a text field's, a
// spinbox's, a dropdown's. uui_field_bg() is the ground the text in it is
// drawn on, `bg` being the field's own.
void uui_field_frame(struct ugfx_surface *s, int x, int y, int w, int h,
                     uint32_t fill, uint32_t border, int disabled);
uint32_t uui_field_bg(uint32_t bg, int disabled);
// The Controls radius less `in` pixels, for a face drawn `in` inside an
// edge -- never below 0.
int uui_control_radius(int in);
// The same for a SELECTION fill -- a selected row, card or icon (the
// Selection group).
int uui_select_radius(int in);

// Its one-pixel outline, on the same edge.
void uui_stroke_round_rect(struct ugfx_surface *s, int x, int y, int w, int h,
                           int radius, uint32_t c);
void uui_fill_round_rect(struct ugfx_surface *s, int x, int y, int w, int h,
                         int radius, uint32_t c);

// How much of pixel (px, py) -- counted inward from a corner's outermost
// row and column -- an `r` px corner covers, 0..255; from a table kept per
// radius. For a shape these calls do not draw (ui/ustyle.c's gradients).
uint8_t uui_arc_coverage(int r, int px, int py);
// The same by a disc of radius `rad` round the arc's centre (r, r) -- r - 1 is
// the inner edge of a 1px frame. Worked out each time: keep what a frame reuses.
uint8_t uui_disc_coverage(int r, int rad, int px, int py);

// A SELECTED ITEM'S GROUND (docs/gui-guidelines.md): the soft fill inside
// a 1px edge, the full accent while the keyboard is on it -- the edge IS
// the focus ring. What is drawn on it blends against UTHEME_SELECTION.
void uui_select_fill(struct ugfx_surface *s, int x, int y, int w, int h, int focused);

// A LIST'S ROW as the theme draws it (its `row` part), over the row's WHOLE
// rect: 1 when it did, and the widget draws no selection or hover of its own;
// 0, nothing drawn, when the theme has no such part or the row is neither.
// `selected` is UUI_CHOSEN_FOCUSED while the keyboard is on the row: a theme's
// row has no edge to brighten, so it gets the ring instead.
#define UUI_CHOSEN_FOCUSED 2
int uui_row_draw(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t ground, int selected, int hovered);
// ...and the colour under a hovered row's text: the list's own ground when
// the theme draws the row, else the usual step darker.
uint32_t uui_row_hover_bg(uint32_t ground);
// The focus ring on a CHOSEN row, in the theme's `focus.checked`: a ring
// drawn for the page may not show on the selection's colour.
void uui_row_ring(struct ugfx_surface *s, int x, int y, int w, int h);

// A CARD on a page: a rounded fill in `ground` with a 1px `edge`, or the
// theme's `group` box. Text on it is drawn against `ground`, UTHEME_CARD
// for a plain one.
void uui_card_frame(struct ugfx_surface *s, int x, int y, int w, int h, int radius, uint32_t edge, uint32_t ground);

// A LIST'S FRAME, which only a theme gives (its `list` part): the widget's
// set_geometry shrinks its rect by it and keeps the width in `well`, so
// the rows, the bar and the hit tests know nothing of it; the draw paints it
// round that rect, `bounds` gives it back. uui_well() is what a natural size
// adds at each side. Inside one the ground is the field's, whatever column
// colour the app gave: a sunken grey box reads as a disabled one.
int  uui_well(void);
void uui_well_take(uint8_t *well, int *x, int *y, int *w, int *h);
void uui_well_draw(struct ugfx_surface *s, int well, int x, int y, int w, int h);

// A TOOLBAR'S BUTTON as the theme draws it (its `toolbar.button` part): 1 when
// it is the theme's to draw, and the widget paints no fill of its own; `ink`
// becomes its label's and `nudge` how far its face has moved. A latched one is
// `on`. Two dark lines in the accent's place, so an icon keeps its own ink.
int uui_tool_draw(struct ugfx_surface *s, int x, int y, int w, int h, enum uui_state st, int on, uint32_t ground,
                  uint32_t *ink, int *nudge);

// A slider's GROOVE and thumb as the theme draws them, 1 when it does: the
// groove from x0 to x1, the thumb centred on `cx`, both in the box from `y`.
// uui_thumb_size() is the thumb's box, `sz` square unless the theme has one.
void uui_thumb_size(int sz, int *w, int *h);
int  uui_slide_draw(struct ugfx_surface *s, int x0, int x1, int cx, int y, enum uui_state st);

// A slider's THUMB, `sz` across and centred on (cx, cy): a light disc, a
// thin edge, and a core in `c` that grows under the pointer -- Windows
// 11's. Square when desktop.corners squares the controls.
void uui_knob(struct ugfx_surface *s, int cx, int cy, int sz, uint32_t c,
              enum uui_state state);

// A DARK BAND across a page's top, `a` at the left to `b` at the right: a picture, a name and what to do with it
// stand on it, in white whatever the theme (Retro Launcher's page, Properties).
void uui_band_fill(struct ugfx_surface *s, int x, int y, int w, int h, uint32_t a, uint32_t b);

// A PICTURE with rounded corners: ugfx_blit(), its arcs antialiased
// against the surface -- so the caller painted under it in this pass.
void uui_blit_round_rect(struct ugfx_surface *s, int x, int y, int w, int h,
                         int radius, const uint32_t *px, int stride);

// GLASS: `c` laid OVER what is already there, `fill_a` inside and
// `edge_a` on a 1px rounded edge -- Windows 11's desktop selection, and
// anything else that must tint a picture rather than hide it. Same
// rule as above: the caller painted under it in this pass.
void uui_glass_round_rect(struct ugfx_surface *s, int x, int y, int w, int h,
                          int radius, uint32_t c, uint8_t fill_a, uint8_t edge_a);

// A SOFT SHADOW round a card about to be drawn at that rect: `reach` rings of
// black, `drop` px lower than it, each laid over the last, from `outer_a` at
// the edge towards `inner_a` by the card. A window's own is the compositor's.
void uui_soft_shadow(struct ugfx_surface *s, int x, int y, int w, int h, int radius, int reach, int drop,
                     uint8_t outer_a, uint8_t inner_a);

// A PANE OF GLASS: inside the rounded rect, `c` laid at `tint_a` over
// `backdrop` (ugfx.h's: a surface-sized buffer in surface coordinates --
// a blur of the scene, a blurred wallpaper) or, when NULL, over what the
// surface holds. The arcs blend against the surface, as above.
void uui_backdrop_round_rect(struct ugfx_surface *s, int x, int y, int w, int h,
                             int radius, const uint32_t *backdrop, uint32_t c,
                             uint8_t tint_a);

// --- natural size ------------------------------------------------------
//
// The ring-3 half of apps/ui/ui_primitives.h's contract, same rule and
// same reasoning -- read that one for the full statement. In short:
//
//     void uui_<widget>_natural_size(const struct ..., int *w, int *h);
//
// is the PREFERRED MINIMUM, the smallest size at which the widget looks
// right; a layout may hand it more. **0 means NO PREFERENCE** and
// callers must handle it -- a text field has no intrinsic width, so it
// writes 0 for width and a real height that must be honoured. Padding
// is font-derived, never a pixel constant.
#define UUI_PAD_X (ugfx_char_w())
#define UUI_PAD_Y (ugfx_char_h() / 2)


// --- keyboard focus ----------------------------------------------------

// A 1px ring in the theme's ACCENT (utheme.h's focus role), around
// (x, y, w, h). Every widget that can hold keyboard focus draws its
// indicator through this one call, so focus looks like one thing --
// and NOT like hover, which is a wash of the control's own colour.
//
// THE CALLER PASSES THE RECT, because only the widget knows its own
// shape: a list rings the focused ROW and falls back to the box when
// nothing is selected, a slider rings its thumb. A ring around the
// whole widget would be a 300px box on a table.
//
// See docs/decisions.md for why the accent rather than a derived tint.
void uui_focus_ring(struct ugfx_surface *s, int x, int y, int w, int h);

// A CHEVRON, anti-aliased: pointing down when `open`, else right, `size`
// px along its long side, centred on (cx, cy), with a rounded stroke of
// about a sixth of that. A tree's expander; a caller passing a size from
// ugfx_px() follows display.scale.
void uui_draw_chevron(struct ugfx_surface *s, int cx, int cy, int size, int open, uint32_t c);
// The same chevron pointing UP: an open expander card's (WinUI, libadwaita).
void uui_draw_chevron_up(struct ugfx_surface *s, int cx, int cy, int size, uint32_t c);

// Fills the rect with `bg` shifted for `state` -- rounded at the
// control radius, as an outlined uui_button is -- then centres `label`
// (may be NULL) in `fg`. Pressed draws a darker fill plus a 1px
// down-right nudge of the label -- the darker fill alone reads as a
// colour change rather than a press.
//
// Or the theme's `button` part (ui/ustyle.h), `button.default` on the
// accent: uui_button_face() is the one it draws, NULL when it gives none.
struct ustyle_face;
const struct ustyle_face *uui_button_face(uint32_t bg, enum uui_state state);
void uui_button_draw(struct ugfx_surface *s, int x, int y, int w, int h,
                      const char *label, uint32_t bg, uint32_t fg,
                      enum uui_state state);
// Just the label, centred on a face the caller already painted in `fill`
// -- for a button drawn in another shape (uui_button's outlined style).
void uui_button_draw_label(struct ugfx_surface *s, int x, int y, int w, int h,
                           const char *label, uint32_t fg, uint32_t fill,
                           enum uui_state state);

#ifdef __cplusplus
}
#endif

#endif
