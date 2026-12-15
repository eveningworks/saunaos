#ifndef UUI_EXPANDER_H
#define UUI_EXPANDER_H

#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_widget.h"

#ifdef __cplusplus
extern "C" {
#endif

// AN EXPANDER ROW: a card-shaped row with a bold title, an optional line
// under it and a chevron at the right, which opens and closes what the
// caller shows beneath it -- WinUI's SettingsExpander header, GTK's
// GtkExpander, libadwaita's AdwExpanderRow. The widget keeps `open` and
// draws the chevron; what appears when it is open is the caller's, read
// from `open` when it lays out.
//
// A click arms on the press and toggles on the RELEASE over the row
// (docs/gui-guidelines.md), Space and Enter toggle it with the focus, and
// the router names it to the app on release and on a key.
struct uui_expander {
    int x, y, w, h;
    const char *title;          // caller-owned; bold
    const char *subtitle;       // caller-owned; may be NULL
    int open;                   // the value
    int hovered, armed;         // OWNED
    int focused;                // OWNED -- the focus ring's
    int disabled;
};

void uui_expander_init(struct uui_expander *e, const char *title, const char *subtitle,
                       int open);

extern const struct uui_widget_ops uui_expander_ops;

#ifdef __cplusplus
}
#endif

#endif
