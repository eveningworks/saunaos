// The shared Options window (ui/uui_prefs.h) is wide enough for its widest
// page WITH THE SCROLL BAR SHOWING: a segmented row stacked under its name is
// as wide as its labels, and a window that did not count the bar's strip and
// the sidebar's gap let it run past the card's padding. THE APP IS IN THIS FILE.
//
// THE CARD'S INNER EDGE IS A FIELD'S: a textbox that fills an unnamed row is
// given exactly the inner width, so its right edge is what the segments are
// held against -- at the size the window opens at and at its smallest.
#include <stdio.h>
#include <string.h>

#include "uitest_app.h"
#include "win_proto.h"
#include "ui/uapp.h"
#include "ui/uui_label.h"
#include "ui/uui_prefs.h"
#include "ui/uui_segmented.h"
#include "ui/uui_sidebar.h"
#include "ui/uui_textbox.h"

#define ROWS 30   // more than the window shows: the page scrolls

static const char *const LABELS[] = { "Taskbar, when not looking at the window at all", "Taskbar and a flash of the window", "Off" };
static const struct uui_sidebar_row PAGES[] = { { .label = "Shell and tabs", .kind = UUI_SIDEBAR_ITEM, .id = 0 },
                                                { .label = "Window", .kind = UUI_SIDEBAR_ITEM, .id = 1 } };

static struct uui_segmented g_seg;
static struct uui_textbox g_field;
static struct uui_label g_text, g_fill[ROWS];
static struct uui_item g_main[1];

static void on_open(struct uapp *a) {
    static const struct uui_prefs_desc d = { .title = "Options", .pages = PAGES, .page_count = 2 };
    uui_prefs_begin(&d);
    uui_segmented_init(&g_seg, LABELS, 3, 0);
    uui_textbox_init(&g_field, "");
    uui_prefs_row(0, "Bell", &uui_segmented_ops, &g_seg, 1, "seg", 0);
    uui_prefs_row(0, "", &uui_textbox_ops, &g_field, 2, "field", UUI_FILL_W);
    for (int i = 0; i < ROWS; i++) {
        uui_label_init(&g_fill[i], "x");
        uui_prefs_row(0, "A row", &uui_label_ops, &g_fill[i], 10 + i, 0, 0);
    }
    uui_prefs_open(a);
}

int uitest_app_main(int argc, char **argv) {
    (void)argc; (void)argv;
    uui_label_init(&g_text, "Main");
    g_main[0] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_text, .name = "text" };
    struct uapp_desc desc = { .title = "Main", .app_id = "prefswidth", .cells_w = 30, .cells_h = 5,
                              .widgets = g_main, .widget_count = 1, .on_open = on_open };
    return uapp_run(&desc);
}

static void inside(void) {
    int seg = g_seg.x + g_seg.w, edge = g_field.x + g_field.w;
    utest_checkf(g_seg.w > 0 && g_field.w > 0 && g_seg.x == g_field.x && seg <= edge,
                 "the segments fill the card's inner width and no more (x %d..%d, the field %d..%d)", g_seg.x, seg, g_field.x, edge);
}

int main(void) {
    uitest_begin("prefswidth", "the Options window is wide enough for its widest row beside a scroll bar");
    uitest_app_dialogs(1);
    char *argv[] = { "prefswidth", NULL };
    if (!uitest_app_start(1, argv)) return uitest_end();
    uitest_app_window(1);
    // A page that did not scroll would have no strip to forget.
    utest_checkf(g_field.x + g_field.w + 40 < uitest_app_w(), "the page has its scroll bar (the window %d wide, the field to %d)",
                 uitest_app_w(), g_field.x + g_field.w);
    inside();
    uitest_app_keep("open");
    return uitest_end();
}
