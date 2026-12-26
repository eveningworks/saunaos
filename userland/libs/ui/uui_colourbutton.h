#ifndef UUI_COLOURBUTTON_H
#define UUI_COLOURBUTTON_H

// uui_colourbutton -- A COLOUR AS A CONTROL: a button showing it with its
// name, and the window that changes it -- KDE's KColorButton, GTK's
// GtkColorDialogButton. The window holds the picker (ui/uui_colourpick.h)
// and, when the caller gives NAMED colours ("Accent", "The control's own"), a
// list of them above it, so a colour can follow a name and not only be one.
//
// THE CALLER HEARS EACH CHANGE AS IT IS MADE, so its page can show it, and
// the first colour again on Cancel. The button opens nothing by itself:
// uui_colourbutton_take() says it was clicked.

#include <stdint.h>
#include "ui/uapp.h"
#include "ui/uui_button.h"
#include "ui/uui_colourpick.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_focus.h"
#include "ui/uui_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

struct uui_colourbutton {
    struct uui_button b;       // its rect and states; the label is the colour's name, not owned
    uint32_t rgb;
    int clicked;               // OWNED
};

void uui_colourbutton_init(struct uui_colourbutton *c);
void uui_colourbutton_set(struct uui_colourbutton *c, const char *name, uint32_t rgb);
int  uui_colourbutton_take(struct uui_colourbutton *c);   // 1 once after a click
extern const struct uui_widget_ops uui_colourbutton_ops;

struct uui_colourname { const char *label; uint32_t rgb; };

struct uui_colourask {
    struct uapp_window *win;
    const struct uui_colourname *names;
    int count, first;          // `first`: the choice it opened on
    uint32_t first_rgb;
    const char **labels;
    struct uui_dropdown from;
    struct uui_colourpick pick;
    struct uui_button ok, cancel;
    struct uui_item items[3], btns[2];
    struct uui_layout layout, btn_row;
    struct uui_focusable focus_items[3 + UUI_COLOURPICK_FOCUSABLES];
    struct uui_focus focus;
    void (*change)(void *ctx, int name, uint32_t rgb);
    void *ctx;
};

// Opens it on names[name], or on the exact colour `rgb` when `name` is -1.
// `change` hears the same two. `q` and `names` outlive the window (file
// scope, as every widget here is). Nothing happens while it is open.
void uui_colourask_open(struct uui_colourask *q, struct uapp *a, const char *title,
                        const struct uui_colourname *names, int count, int name, uint32_t rgb,
                        void (*change)(void *ctx, int name, uint32_t rgb), void *ctx);
int  uui_colourask_is_open(const struct uui_colourask *q);

#ifdef __cplusplus
}
#endif

#endif
