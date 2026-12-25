#ifndef USTRIP_H
#define USTRIP_H

// ustrip -- the taskbar's colours, and where its buttons sit across it. TWO
// PROGRAMS DRAW ONE STRIP: the compositor its ground, the desktop shell the
// buttons and the tray on it (docs/design/deskshell-design.md). A button at
// rest is that ground showing, so both ask here.
//
// A theme that draws the strip (`taskbar`, ui/ustyle.h) has its colours too:
// `desktop.taskbar.theme`'s dark and light are for the themes that do not.
#include <stdint.h>
#include "ui/ugfx.h"

#ifdef __cplusplus
extern "C" {
#endif

struct ustrip_palette {
    uint32_t bar, edge, hover, focus, focus_edge, text, dim, accent, running;
    // The same as 0xRRGGBB, for the reports: a test comparing screenshot
    // pixels cannot know the surface's format.
    uint32_t bar_rgb, edge_rgb, text_rgb;
};

// Whether the theme draws the strip.
int ustrip_themed(void);
// Whether the strip is dark: as the setting says, unless the theme draws it.
int ustrip_dark(int setting);
// `dark` is ustrip_dark()'s answer. Good until the next call.
const struct ustrip_palette *ustrip_palette(int dark);

// A labelled button's padding either side, and the gap between its icon and
// its label. A theme's own buttons have an edge to say where they end, and
// need less.
#define USTRIP_PAD      ugfx_px(ustrip_themed() ? 6 : 12)
#define USTRIP_ICON_GAP ugfx_px(ustrip_themed() ? 5 : 8)

// The screen edge it is on, WIN_BAR_EDGE()'s numbers.
enum { USTRIP_BOTTOM, USTRIP_TOP, USTRIP_LEFT, USTRIP_RIGHT };

struct ustrip_buttons {
    int x, w;    // across a column; on a row, w is a button's square
    int y, h;    // across a row; on a column, h is a button's length along it
    int r;       // their corners
};
// `bar_h` is the bar's thickness, (px, py, pw, ph) the panel in the caller's
// coordinates and `radius` its corners, 0 when it fills the band. The theme's
// `taskbar_frame` is kept clear on the side facing the desktop.
void ustrip_buttons(int bar_h, int edge, int px, int py, int pw, int ph, int radius, struct ustrip_buttons *b);

#ifdef __cplusplus
}
#endif

#endif
