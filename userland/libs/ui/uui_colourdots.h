#ifndef UUI_COLOURDOTS_H
#define UUI_COLOURDOTS_H

#include <stdint.h>
#include "ui/ugfx.h"

#ifdef __cplusplus
extern "C" {
#endif

// uui_colourdots -- A FEW NAMED COLOURS, ONE CHOSEN: a row of round dots,
// each with its name beside it, the chosen one ringed in the accent --
// Windows 11's accent colours and KDE's colour scheme dots. A CHOICE (an
// index out, as uui_segmented), not a colour picked from a palette, which
// is ui/uui_swatches.h's grid.
//
// Commits on RELEASE over the dot or name that was pressed, like a
// button; the arrows move the choice while it has focus. Its size is its own.

struct uui_colourdots {
    int x, y, w, h;                 // w/h are the natural size
    const char *const *labels;      // caller-owned, `count` of them
    const uint32_t *colours;        // caller-owned, 0xRRGGBB, `count` of them
    int count;
    int selected;                   // the value, or -1
    int hovered, armed;             // OWNED: indices, or -1
    int focused;                    // OWNED
    int disabled;
    uint32_t bg, fg;                // what it sits on and its text; UUI_COLOR_UNSET = the theme's
};

void uui_colourdots_init(struct uui_colourdots *cd, const char *const *labels,
                         const uint32_t *colours, int count, int selected);
void uui_colourdots_natural_size(const struct uui_colourdots *cd, int *out_w, int *out_h);
void uui_colourdots_set_geometry(struct uui_colourdots *cd, int x, int y);
void uui_colourdots_draw(struct ugfx_surface *s, const struct uui_colourdots *cd);
// The choice (dot and name) under (cx, cy), or -1.
int  uui_colourdots_at(const struct uui_colourdots *cd, int cx, int cy);

struct uui_widget_ops;
extern const struct uui_widget_ops uui_colourdots_ops;

#ifdef __cplusplus
}
#endif

#endif
