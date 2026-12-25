#ifndef UUI_SCALESAMPLE_H
#define UUI_SCALESAMPLE_H
// A text editor's window drawn at a DISPLAY SCALE that is not the one in
// effect -- what System Settings' Display page shows over its Size slider.
// Drawn at the real size the desktop would have, cropped to the box, so
// 200% shows as big as it will be.
//
// THE TEXT IS THE INTERFACE'S FACE (and a monospace one for the editor's
// lines), rasterized here through uglyph -- the session atlas exists at one
// size only, today's -- and a pixel font from the file fontd would take at
// that size. A `builtin` face has no file and is drawn at its one size.
#include "ui/ugfx.h"
#include "ui/uui_fontsample.h"
#include "setting_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

struct uui_scalesample {
    struct uui_fontface face, mono;   // opened by _open()
    int have_face, have_mono;
    char base[SETTING_ABI_VALUE_MAX]; // the face's stem, its size at 100 %, and
    int base_px, strike;              // the size its dots are drawn at (0: an outline)
};

// Opens the interface's face (base/ufontface.h); 0 for `builtin`,
// which still draws. Close it with _close().
int  uui_scalesample_open(struct uui_scalesample *ss);
void uui_scalesample_close(struct uui_scalesample *ss);

// A height that shows the whole window up to 150 % at today's scale.
#define UUI_SCALESAMPLE_TALL (ugfx_char_h() * 14)

// The sample in the box at `scale_pct` (100..200), its text at `text_pct`
// of that.
void uui_scalesample_draw(struct ugfx_surface *s, struct uui_scalesample *ss,
                          int x, int y, int w, int h, int scale_pct, int text_pct);

#ifdef __cplusplus
}
#endif

#endif
