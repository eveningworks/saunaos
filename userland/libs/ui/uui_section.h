#ifndef UUI_SECTION_H
#define UUI_SECTION_H

#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_widget.h"
#include "ui/uui_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

// A SECTION OF A SETTINGS PAGE: a small bold heading, then ONE card
// holding a column of rows with an inset hairline between each two --
// libadwaita's PreferencesGroup over a boxed list, the grouped cards of
// Windows 11 Settings. The heading is OUTSIDE the card: it names the
// group, it is not one of its rows.
//
// A CONTAINER over the caller's items, which report their own ids and
// take focus as anywhere else. Rows that are uui_setting_rows should be
// `flat`, or each draws a card inside the card. A hidden item takes no
// room and no hairline. The rows bring their own padding; the card adds
// none, so a row's text lines up with a lone card's.
struct uui_section {
    int x, y, w, h;
    const char *title;          // caller-owned; NULL or "" for no heading
    struct uui_item kid;        // OWNED: the body
    struct uui_layout body;     // OWNED: a column over the caller's items
};

// `items` stays the caller's, `count` of them.
void uui_section_init(struct uui_section *sc, const char *title,
                      struct uui_item *items, int count);
// The card's top -- below the heading.
int uui_section_card_y(const struct uui_section *sc);

extern const struct uui_widget_ops uui_section_ops;

#ifdef __cplusplus
}
#endif

#endif
