// CONTROLS SIDE BY SIDE ARE ONE HEIGHT (docs/gui-guidelines.md): every
// one-line widget asks for utheme_control_h(), a theme's `control_height`
// is that, and the layout log says a row where they differ.
//
// What a broken version would still pass, and what stops it: a report that
// never fires passes "an even row is quiet", so an uneven one must be named;
// one that fires on every pair would name two controls under each other, and
// one waived, so both must be quiet.
#include <string.h>
#include "ui/uapp.h"
#include "ui/uapp_internal.h"
#include "ui/utheme.h"
#include "ui/uui_button.h"
#include "ui/uui_colourbutton.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_layout.h"
#include "ui/uui_segmented.h"
#include "ui/uui_spinbox.h"
#include "ui/uui_textbox.h"
#include "uitest.h"

static struct uui_textbox g_text;
static struct uui_button g_btn;

// Whether the log names a row of these two, placed at y and as high as h.
static int uneven(int ty, int th, int by, int bh, unsigned flags) {
    struct uui_item row[2] = { UUI_ITEM(textbox, g_text, "name", .id = 1), UUI_ITEM(button, g_btn, "ok", .id = 2) };
    row[1].flags = flags;
    uui_textbox_set_geometry(&g_text, 0, ty, 100, th);
    uui_button_set_geometry(&g_btn, 110, by, 60, bh);
    size_t m = uitest_log_mark();
    char line[200];
    log_items("t", row, 2);
    layout_log_flush(0);
    return uitest_log_find(m, "uneven row in t: name (id 1)", line, sizeof line);
}

int main(void) {
    uitest_begin("onerow", "every one-line control is one height, and a row that is not is reported");
    static const char *const MONTHS[] = { "May", "June" };
    static struct uui_spinbox spin;
    static struct uui_dropdown dd;
    static struct uui_colourbutton colour;
    uui_textbox_init(&g_text, "x");
    uui_button_set(&g_btn, "OK", 1);
    uui_spinbox_init(&spin, 1, 0, 9, 1, 0);
    uui_dropdown_init(&dd, 0, 0, 0, 0, MONTHS, 2);
    const struct { const char *what; const struct uui_widget_ops *ops; const void *w; } ALL[] = {
        { "text field", &uui_textbox_ops, &g_text }, { "button", &uui_button_ops, &g_btn },
        { "number box", &uui_spinbox_ops, &spin },   { "list", &uui_dropdown_ops, &dd },
        { "colour button", &uui_colourbutton_ops, &colour },
    };
    for (size_t i = 0; i < sizeof ALL / sizeof ALL[0]; i++) {
        int w = 0, h = 0;
        ALL[i].ops->natural_size(ALL[i].w, &w, &h);
        utest_checkf(h == utheme_control_h() && ALL[i].ops->one_line, "a %s is one control high (%d of %d)", ALL[i].what, h,
                     utheme_control_h());
    }

    uitest_setting("desktop.layout_log", "on");
    utest_check(uneven(10, 24, 10, 32, 0), "24 px beside 32 px, tops level: named");
    utest_check(uneven(14, 24, 10, 32, 0), "...centred on each other: named");
    utest_check(!uneven(10, 28, 10, 28, 0), "two of one height: quiet");
    utest_check(!uneven(10, 24, 50, 32, 0), "one under the other: quiet");
    utest_check(!uneven(10, 24, 10, 32, UUI_UNEVEN_OK), "one uneven on purpose: quiet");
    return uitest_end();
}
