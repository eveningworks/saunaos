#ifndef UUI_TOAST_H
#define UUI_TOAST_H

#include <stdint.h>
#include "ui/ugfx.h"
#include "base/unotifyview.h"

#ifdef __cplusplus
extern "C" {
#endif

// A POP-UP IN THE CORNER, drawn from its description (base/unotifyview.h's
// struct notify_view_toast): the desktop shell draws each on a surface of its
// own and toywm measures with the same rules -- a sentence that fits, the
// width a picture is fitted to -- so the two cannot disagree about a card.
//
// The card is drawn SQUARE AND OPAQUE at (0, 0) with its hairline; the
// compositor rounds it and puts the popups' shadow round it.

// The card's size, and its close box and buttons as {x, y, w, h} in it --
// r[0] the close box, r[1..4] the buttons; w 0 for one it does not have.
void utoast_size(const struct notify_view_toast *t, int *w, int *h);
void utoast_layout(const struct notify_view_toast *t, int r[5][4]);

// Draws it at `now_ns` (monotonic). `thumb` is a picture card's picture,
// thumb_w x thumb_h, or NULL for none yet.
void utoast_draw(struct ugfx_surface *s, const struct notify_view_toast *t, const uint32_t *thumb,
                 int64_t now_ns);
// How long until what it shows changes by itself -- its timeout line, its
// countdown; -1 when nothing moves.
int  utoast_next_ms(const struct notify_view_toast *t);

// What the compositor measures with: whether `sub` shows whole in the two
// lines of sentence, and the width a picture is fitted to.
int  utoast_sub_fits(const char *sub);
int  utoast_picture_w(void);

#ifdef __cplusplus
}
#endif

#endif
