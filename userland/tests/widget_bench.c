// A BENCHMARK, not a test: what the common controls cost to draw, in the
// theme a person has or in the one a file holds -- many of each into a
// buffer, the best of 40 rounds, in ns each. A list, a table and a menu are
// timed whole, with their rows. Not in the gate: a timing
// varies with the machine. Run it on the slowest one there is.
//
//     /tests/widget_bench [FILE.theme]
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "rt/sys.h"
#include "ui/utheme.h"
#include "ui/utheme_file.h"
#include "ui/uui_button.h"
#include "ui/uui_checkbox.h"
#include "ui/uui_listbox.h"
#include "ui/uui_menubar.h"
#include "ui/uui_progress.h"
#include "ui/uui_scrollbar.h"
#include "ui/uui_segmented.h"
#include "ui/uui_slider.h"
#include "ui/uui_switch.h"
#include "ui/uui_table.h"
#include "ui/uui_tabs.h"
#include "ui/uui_textbox.h"
#include "ui/uui_toolbar.h"

#define say(...) fprintf(stderr, __VA_ARGS__)
enum { W = 1280, H = 720, EACH = 200, ROUNDS = 40 };

static struct uui_button g_button;
static struct uui_checkbox g_check;
static struct uui_textbox g_field;

static void at(int i, int *x, int *y) { *x = 10 + i % 7 * 150; *y = 10 + i % 11 * 40; }

static void button(struct ugfx_surface *s, int i) {
    at(i, &g_button.x, &g_button.y);
    uui_button_draw_one(s, &g_button);
}
static void check(struct ugfx_surface *s, int i) {
    at(i, &g_check.x, &g_check.y);
    uui_checkbox_draw(s, &g_check);
}
static void field(struct ugfx_surface *s, int i) {
    at(i, &g_field.x, &g_field.y);
    uui_textbox_draw(s, &g_field);
}
static void bar(struct ugfx_surface *s, int i) {
    int x, y;
    at(i, &x, &y);
    uui_scrollbar_draw(s, x, 10, 16, 600, 100, 20, i % 60, UUI_COLOR_UNSET, UUI_COLOR_UNSET, 0);
}

static const char *const NAMES[] = { "report.txt", "pictures", "notes.md", "music", "archive.zip", "letters",
                                     "holiday.png", "backup", "todo.txt", "projects" };
static const char *const OPTS[] = { "Small", "Medium", "Large" };
static struct uui_listbox g_list;
static struct uui_table g_table;
static struct uui_tabs g_tabs;
static struct uui_progress g_progress;
static struct uui_menubar g_menu;
static struct uui_switch g_switch;
static struct uui_slider g_slider;
static struct uui_segmented g_segmented;
static struct uui_toolbar g_toolbar;

static void cell(void *ctx, int row, int col, char *out, int cap) {
    (void)ctx;
    snprintf(out, (size_t)cap, "%s", col ? "12 KiB" : NAMES[row % 10]);
}
static void list(struct ugfx_surface *s, int i) { g_list.selected = i % 10; uui_listbox_ops.draw(s, &g_list); }
static void table(struct ugfx_surface *s, int i) { g_table.selected = i % 10; uui_table_ops.draw(s, &g_table); }
static void tabs(struct ugfx_surface *s, int i) { g_tabs.selected = i % 3; uui_tabs_ops.draw(s, &g_tabs); }
static void progress(struct ugfx_surface *s, int i) { uui_progress_set(&g_progress, i % 1000); uui_progress_ops.draw(s, &g_progress); }
static void menu(struct ugfx_surface *s, int i) { (void)i; uui_menubar_draw_popup(s, &g_menu); }
static void onoff(struct ugfx_surface *s, int i) { (void)i; uui_switch_ops.draw(s, &g_switch); }
static void slider(struct ugfx_surface *s, int i) { g_slider.selected = i % 3; uui_slider_ops.draw(s, &g_slider); }
static void segmented(struct ugfx_surface *s, int i) { (void)i; uui_segmented_draw(s, &g_segmented); }
static void toolbar(struct ugfx_surface *s, int i) { (void)i; uui_toolbar_ops.draw(s, &g_toolbar); }

static void setup(void) {
    static const struct uui_table_column COLS[] = { { .title = "Name" }, { .title = "Size", .width_chars = 10 } };
    static struct uui_tab TABS[] = { { "Colours", 0, 0, 0 }, { "Window frame", 0, 0, 0 }, { "Desktop", 0, 0, 0 } };
    static const struct uui_menu_item VIEW[] = { UUI_MENU("Open", 1, "Ctrl+O"), UUI_MENU("Details", 3, 0), { 0 },
        UUI_MENU("Paste", 4, "Ctrl+V"), UUI_MENU("Rename", 5, "F2"), UUI_MENU("Properties", 6, "Alt+Enter") };
    static const struct uui_menu_item BAR[] = { UUI_SUBMENU("View", VIEW) };
    static const struct uui_toolbar_item TB[] = { { "tb-back", 0, 1, "Back", 0, 0, 0 },
        { "tb-view-list", 0, 2, "List", 0, 0, 0 }, { 0, 0, 0, 0, 0, 0, 0 }, { "tb-delete", 0, 3, "Delete", 0, 0, 0 } };
    int w = 0, h = 0, x, y;
    uui_listbox_init(&g_list, 0, 0, 0, 0, NAMES, 10);
    // A theme's list frame comes on top: taken out of the same rect it would
    // cost a row, and the number would be a scroll bar's.
    int well = 2 * uui_well();
    uui_listbox_ops.set_geometry(&g_list, 10, 10, 300 + well, 10 * uui_listbox_row_h(&g_list) + 4 + well);
    uui_table_init(&g_table, 0, 0, 0, 0, COLS, 2, cell, 0);
    uui_table_set_rows(&g_table, 10);
    uui_table_ops.set_geometry(&g_table, 10, 10, 400 + well, 300 + well);
    uui_tabs_init(&g_tabs, TABS, 3, 0);
    uui_tabs_ops.set_geometry(&g_tabs, 10, 10, 400, uui_tabs_height());
    uui_progress_init(&g_progress);
    uui_progress_ops.natural_size(&g_progress, &w, &h);
    uui_progress_ops.set_geometry(&g_progress, 10, 10, 300, h);
    uui_menubar_init(&g_menu, BAR, 1);
    uui_menubar_set_geometry(&g_menu, 10, 10, 600, uui_menubar_height(&g_menu));
    uui_menubar_set_bounds(&g_menu, 0, 0, W, H);
    uui_menubar_title_rect(&g_menu, 0, &x, &y, &w, &h);
    uui_menubar_press(&g_menu, x + 4, y + 4);
    uui_menubar_release(&g_menu, x + 4, y + 4);
    uui_menubar_item_rect(&g_menu, 0, 1, &x, &y, &w, &h);
    uui_menubar_motion(&g_menu, x + 20, y + h / 2);
    uui_switch_init(&g_switch, 1);
    uui_switch_set_geometry(&g_switch, 10, 10);
    uui_slider_init(&g_slider, OPTS, 3);
    uui_slider_ops.natural_size(&g_slider, &w, &h);
    uui_slider_ops.set_geometry(&g_slider, 10, 10, 200, h);
    uui_segmented_init(&g_segmented, OPTS, 3, 1);
    uui_segmented_set_geometry(&g_segmented, 10, 10);
    uui_toolbar_init(&g_toolbar, TB, 4);
    uui_toolbar_ops.natural_size(&g_toolbar, &w, &h);
    uui_toolbar_ops.set_geometry(&g_toolbar, 10, 10, 500, h);
}

int main(int argc, char **argv) {
    static struct utheme t;
    ugfx_font_init();
    utheme_settings_reload();
    if (argc > 1) {
        if (!utheme_load_path(argv[1], &t, 0, 0)) { say("widget_bench: cannot read %s\n", argv[1]); return 1; }
        utheme_set(&t);
    }
    struct ugfx_surface s = { .pixels = calloc((size_t)W * H, 4), .w = W, .h = H };
    if (!s.pixels) return 1;
    uui_button_init(&g_button, 0, 0, 100, 28, "Apply", UUI_COLOR_UNSET, UUI_COLOR_UNSET, 1);
    uui_checkbox_init(&g_check, 0, 0, 0, "Show hidden files", UUI_COLOR_UNSET, UUI_COLOR_UNSET);
    g_check.checked = 1;
    uui_textbox_init(&g_field, "/usr/share/themes");
    g_field.w = 140;
    g_field.h = 28;

    setup();

    static const struct { const char *name; void (*draw)(struct ugfx_surface *, int); int each; } WHAT[] = {
        { "button", button, EACH }, { "checkbox", check, EACH }, { "field", field, EACH }, { "scrollbar", bar, EACH },
        { "list", list, 40 }, { "table", table, 40 }, { "menu", menu, 40 }, { "tabs", tabs, 100 },
        { "progress", progress, EACH }, { "switch", onoff, EACH }, { "slider", slider, 100 },
        { "segmented", segmented, 100 }, { "toolbar", toolbar, 100 },
    };
    say("widget_bench: %s:", utheme_current()->name);
    for (unsigned k = 0; k < sizeof WHAT / sizeof WHAT[0]; k++) {
        unsigned long long best = ~0ull;
        for (int r = 0; r < ROUNDS; r++) {
            unsigned long long t0 = sys_monotonic_ns();
            for (int i = 0; i < WHAT[k].each; i++) WHAT[k].draw(&s, i);
            unsigned long long dt = sys_monotonic_ns() - t0;
            if (dt < best) best = dt;
        }
        say(" %s %llu ns", WHAT[k].name, best / (unsigned)WHAT[k].each);
    }
    say("\n");
    free(s.pixels);
    return 0;
}
