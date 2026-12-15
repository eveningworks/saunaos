#ifndef UUI_LINK_H
#define UUI_LINK_H

#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_widget.h"

#ifdef __cplusplus
extern "C" {
#endif

// A LINE OF TEXT THAT IS A LINK: a breadcrumb's parent ("Appearance" in
// "Appearance > Effects", Windows 11 Settings' BreadcrumbBar), a "See
// also" line. Muted text at rest, the theme's text colour and an
// underline under the pointer, the hand pointer over it.
//
// It ACTS like a button: a press arms it and the RELEASE over it sets
// `activated` (docs/gui-guidelines.md), as Enter and Space with the focus
// do. The router names the link to the app on EVERY release, a press
// dragged off included, so the app acts only when `activated` is set,
// and clears it. Text that only reads is a uui_label, which takes no input.
// The text is pointed at, not copied, and `font` measures as it draws
// (uui_label.h's reason).
struct uui_link {
    int x, y, w, h;
    const char *text;               // caller-owned; NULL or "" draws nothing
    const struct ugfx_font *font;   // NULL = the session's regular face
    int hovered, armed, focused;    // OWNED
    int activated;                  // OWNED, the app's to read and clear: it was clicked
};

void uui_link_init(struct uui_link *l, const char *text);

extern const struct uui_widget_ops uui_link_ops;

#ifdef __cplusplus
}
#endif

#endif
