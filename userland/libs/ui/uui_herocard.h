#ifndef UUI_HEROCARD_H
#define UUI_HEROCARD_H

#include "ui/uui_button.h"
#include "ui/uui_para.h"
#include "ui/uui_progress.h"
#include "ui/uui_widget.h"

#ifdef __cplusplus
extern "C" {
#endif

// uui_herocard -- A STATUS CARD at the top of a page: an icon, a bold
// title, a line or two under it (selectable), an optional progress bar
// under those, and up to two buttons at the right -- the head of KDE
// Discover's and GNOME Software's update page ("SaunaOS 0.7.0-dev",
// "14 files, 2.3 MiB", Files... and Install now). Software's Updates page.
//
// THE BUTTONS ARE THE CALLER'S: uui_button_init() them with their ids,
// and a click arrives as on_action(id) like any lone button's. A button
// whose label is NULL is not shown. The card is a CONTAINER of them and
// of the detail paragraph, so the router reaches all three itself.
//
// HOW TALL IT IS DEPENDS ON HOW WIDE, as uui_notelist's: say the width
// with uui_herocard_set_width() before the layout runs.

struct uui_herocard {
    int x, y, w, h;
    const char *icon;             // an icon name (icon_get()), or NULL
    const char *title;            // caller-owned, drawn bold on one line
    struct uui_button button[2];  // [1] is the right-hand one, usually the primary
    struct uui_progress bar;      // drawn while `show_bar`; busy ticks through uui_progress_tick()
    int show_bar;
    int wrap_w;                   // uui_herocard_set_width(); 0 = 72 average characters
    // --- OWNED ----------------------------------------------------------
    struct uui_para detail;
    struct uui_item items[3];     // the detail, then the shown buttons
    int nitems;
    int text_x, text_w, icon_y;   // from set_geometry
};

void uui_herocard_init(struct uui_herocard *c);
// The detail line is copied; the title is pointed at.
void uui_herocard_set(struct uui_herocard *c, const char *icon, const char *title, const char *detail);
void uui_herocard_set_width(struct uui_herocard *c, int w);
void uui_herocard_free(struct uui_herocard *c);
// Ctrl+C and Ctrl+Insert copy the detail's selection. 1 when it took the key.
int  uui_herocard_key(struct uui_herocard *c, int key, unsigned mods);

extern const struct uui_widget_ops uui_herocard_ops;

#ifdef __cplusplus
}
#endif

#endif
