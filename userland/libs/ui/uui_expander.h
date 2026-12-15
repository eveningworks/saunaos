#ifndef UUI_EXPANDER_H
#define UUI_EXPANDER_H

#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_widget.h"
#include "ui/uui_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

// AN EXPANDER CARD: a header row -- a bold title, an optional line under
// it, a chevron at the right -- and, while it is open, the caller's rows
// INSIDE the same card under a hairline: WinUI's SettingsExpander,
// libadwaita's AdwExpanderRow. The chevron points DOWN while closed and
// UP while open, as both do -- it says where the content goes, so the
// content must be under it, never elsewhere on the page.
//
// A CONTAINER while open: the rows report their own ids and take focus
// as anywhere else, and should be `flat` uui_setting_rows. Only the
// HEADER is the toggle: a click arms on the press and toggles on the
// RELEASE over the header (docs/gui-guidelines.md), Space and Enter
// toggle it with the focus, and the router names it to the app on
// release and on a key. The app reads `open` and lays out again.
struct uui_expander {
    int x, y, w, h;
    const char *title;          // caller-owned; bold
    const char *subtitle;       // caller-owned; may be NULL
    int open;                   // the value
    int hovered, armed;         // OWNED, the header's
    int focused;                // OWNED -- the focus ring's, drawn round the header
    int disabled;
    int head_h;                 // OWNED: the header's height, from the last layout
    struct uui_item kid;        // OWNED: the body
    struct uui_layout body;     // OWNED: a column over the caller's rows
};

void uui_expander_init(struct uui_expander *e, const char *title, const char *subtitle,
                       int open);
// The rows shown under the header while open; `items` stays the caller's.
// 0 rows: a header alone, open or not.
void uui_expander_set_body(struct uui_expander *e, struct uui_item *items, int count);

extern const struct uui_widget_ops uui_expander_ops;

#ifdef __cplusplus
}
#endif

#endif
