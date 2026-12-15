#ifndef UUI_CAPSULE_H
#define UUI_CAPSULE_H

#include <stdint.h>
#include "ui/ugfx.h"

#ifdef __cplusplus
extern "C" {
#endif

// A CAPSULE -- a toggle shaped as one, holding an icon, a title and its
// state in words under it ("Wired" / "10.0.2.15"), filled in the accent
// while on, with an optional chevron at the right end that opens more.
// GNOME 43's quick toggles and Plasma 6's are this shape; Windows 11 puts the label
// under a square tile instead. For a STATE a person flips often from a
// panel; a uui_switch stays the control for a setting in a form.
//
// TWO TARGETS, ONE CAPSULE: the body toggles, the chevron (when
// `chevron` is set) does not -- uui_capsule_hit() says which was hit, and
// the ops' press toggles only on the body. Toggles on CONTACT and on
// Space, as uui_switch does.
//
// THE ICON is an icon_cache name tinted to the ink, or `glyph` text (a
// layout's "US"), or `draw_icon` for art no file holds; the first set
// wins in that order of `draw_icon`, `glyph`, `icon`.

enum { UUI_CAPSULE_NONE = 0, UUI_CAPSULE_BODY, UUI_CAPSULE_CHEVRON };

struct uui_capsule {
    // Content-relative. The caller's width is kept (a capsule fills its
    // column); the height is the natural one.
    int x, y, w, h;

    int on;              // the value
    int disabled;        // the BODY drawn dim and inert; a chevron stays live (its page still opens)
    int hovered;         // OWNED: UUI_CAPSULE_BODY or _CHEVRON, 0 for none
    int focused;         // OWNED -- the focus ring's set_focused
    int pressed;         // OWNED: the part the last press landed on, for the app's release
    int chevron;         // has a chevron part

    const char *title;   // bold, first line
    const char *status;  // the state in words, second line; NULL for none
    const char *icon;    // an icon_cache name
    const char *glyph;   // short text in place of an icon
    void (*draw_icon)(struct ugfx_surface *s, int x, int y, int size, uint32_t ink, void *ctx);
    void *icon_ctx;
};

void uui_capsule_init(struct uui_capsule *p, const char *title, const char *icon);
// The natural size for `title`/`status`; `w` is the narrowest that fits.
void uui_capsule_natural_size(const struct uui_capsule *p, int *out_w, int *out_h);
void uui_capsule_set_geometry(struct uui_capsule *p, int x, int y, int w);
void uui_capsule_draw(struct ugfx_surface *s, const struct uui_capsule *p);
// UUI_CAPSULE_BODY, UUI_CAPSULE_CHEVRON or UUI_CAPSULE_NONE.
int  uui_capsule_hit(const struct uui_capsule *p, int cx, int cy);
// The chevron part's left edge and width; 0 wide without one.
void uui_capsule_chevron_rect(const struct uui_capsule *p, int *x, int *w);
// Flips `on` and returns it; a disabled capsule stays put.
int  uui_capsule_toggle(struct uui_capsule *p);

struct uui_widget_ops;
extern const struct uui_widget_ops uui_capsule_ops;

#ifdef __cplusplus
}
#endif

#endif
