#ifndef UUI_CAPTION_H
#define UUI_CAPTION_H

// uui_caption -- a title bar's minimize, maximize and close buttons: where
// they sit and how they look, in each of the theme's styles
// (UTHEME_CAPTION_*, ui/utheme.h). The compositor draws a window's through
// it, and Settings' title bar cards and the theme preview theirs, so a
// picture of a style is that style.
//
// It draws a BUTTON, not a widget: who is hovered, armed or hit is the
// caller's.
#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_primitives.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { UUI_CAPTION_MIN = 0, UUI_CAPTION_MAX, UUI_CAPTION_CLOSE, UUI_CAPTION_RESTORE };

struct uui_caption {
    int w, h;       // one button
    int y;          // its top, below the top of the bar
    int gap;        // between two
    int close_gap;  // before the close button, when it is not `gap`
    int margin;     // after the last, to the bar's end
    int size;       // the square its glyph is drawn in, centred
    int scale;      // a theme's own buttons: the scale they are drawn for, else 0
};

// The geometry for a bar `bar_h` tall.
void uui_caption_layout(int style, int bar_h, struct uui_caption *c);
// Button `kind`'s left edge on a bar whose right end is `right`.
int  uui_caption_x(const struct uui_caption *c, int right, int kind);
// One button at (x, y), over a bar already painted `bar` in this pass (the
// faces' edges blend against it). `ink` is the title's colour; `t` names the
// style, the disc's face and the close button's red.
void uui_caption_draw(struct ugfx_surface *s, const struct utheme *t, const struct uui_caption *c, int kind,
                      int x, int y, uint32_t bar, uint32_t ink, enum uui_state state, int disabled);

#ifdef __cplusplus
}
#endif

#endif
