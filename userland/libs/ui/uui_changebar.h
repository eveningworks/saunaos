#ifndef UUI_CHANGEBAR_H
#define UUI_CHANGEBAR_H

#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_widget.h"

#ifdef __cplusplus
extern "C" {
#endif

// A FLOATING BAR FOR STAGED CHANGES: a rounded card with a soft shadow,
// an accent dot and a line ("2 changes not applied") on the left, the
// caller's two buttons -- Reset and Apply -- on the right. Shown only
// while something is staged, over the bottom of the content it belongs
// to: KDE System Settings' Apply bar, GNOME's "unsaved changes" banner,
// lifted off the window edge the way Windows 11 floats its own.
//
// A CONTAINER whose children are the two buttons, so each reports its
// own action and takes focus as anywhere else. The caller places it
// (its natural size, centred over the content's foot) and hides its item
// while nothing is staged; a press on the card between the buttons is
// taken, so it never reaches what is drawn under it. The rect includes
// the shadow's margin; the card is inside it.
struct uui_changebar {
    int x, y, w, h;
    const char *text;           // caller-owned
    struct uui_item kids[2];    // the caller's buttons, left to right
};

void uui_changebar_init(struct uui_changebar *b, const char *text,
                        struct uui_item first, struct uui_item second);
// The card's rect inside the widget's -- where a test aims.
void uui_changebar_card(const struct uui_changebar *b, int *x, int *y, int *w, int *h);

extern const struct uui_widget_ops uui_changebar_ops;

#ifdef __cplusplus
}
#endif

#endif
