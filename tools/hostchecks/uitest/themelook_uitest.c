// Every shipped theme draws every common widget: one frame a theme, kept with `--keep DIR` to be LOOKED at
// (and to be compared with another build's, which is how a change to the drawing shows it left a theme alone).
// What is checked here is what no theme may get wrong: a selected row, menu row and run of selected text
// have their own ink on their own ground and nothing of a resting row's; and an accent wash still carries
// ordinary text.
//
// Prints one line per check and exits with the number of failures.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "uitest.h"
#include "ui/ustyle.h"
#include "ui/utheme.h"
#include "ui/utheme_file.h"
#include "ui/uui_button.h"
#include "ui/uui_capsule.h"
#include "ui/uui_card.h"
#include "ui/uui_checkbox.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_grid.h"
#include "ui/uui_label.h"
#include "ui/uui_listbox.h"
#include "ui/uui_menubar.h"
#include "ui/uui_para.h"
#include "ui/uui_pathbar.h"
#include "ui/uui_progress.h"
#include "ui/uui_scale.h"
#include "ui/uui_section.h"
#include "ui/uui_segmented.h"
#include "ui/uui_sidebar.h"
#include "ui/uui_slider.h"
#include "ui/uui_statusbar.h"
#include "ui/uui_switch.h"
#include "ui/uui_table.h"
#include "ui/uui_tabs.h"
#include "ui/uui_textbox.h"
#include "ui/uui_tip.h"
#include "ui/uui_togglebar.h"
#include "ui/uui_toolbar.h"
#include "ui/uui_tree.h"

#define SW 980
#define SH 700
static uint32_t g_px[SW * SH];
static struct ugfx_surface g_s = { .pixels = g_px, .w = SW, .h = SH };

static const char *const NAMES[] = { "report.txt", "pictures", "notes.md", "music", "archive.zip" };
static void cell(void *ctx, int row, int col, char *out, int cap) {
    (void)ctx;
    snprintf(out, (size_t)cap, "%s", col ? "12 KiB" : NAMES[row % 5]);
}
static uint32_t mark(void *ctx, int row) { (void)ctx; return row == 3 ? UTHEME_SELECTION : 0; }
static void grid_cell(struct ugfx_surface *s, void *ctx, int i, int x, int y, int w, int h, int st) {
    (void)ctx; (void)st;
    ugfx_draw_string_clipped(s, x + 8, y + (h - ugfx_char_h()) / 2, w - 16, NAMES[i % 5], UTHEME_TEXT, UGFX_TRANSPARENT);
}
static unsigned flags(int code) { return code == 3 ? UUI_MI_CHECKED : code == 4 ? UUI_MI_DISABLED : 0; }
static unsigned tb_flags(int code) { return code == 2 ? UUI_MI_CHECKED : code == 3 ? UUI_MI_DISABLED : 0; }

static void place(const struct uui_widget_ops *ops, void *w, int x, int y, int ww, int h) {
    int nw = 0, nh = 0;
    if (ops->natural_size) ops->natural_size(w, &nw, &nh);
    ops->set_geometry(w, x, y, ww ? ww : nw, h ? h : nh);
    ops->draw(&g_s, w);
}

// How many pixels of the rect are `c`.
static int count(int x, int y, int w, int h, uint32_t c) {
    int n = 0;
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) n += (g_px[j * SW + i] & 0xFFFFFF) == (c & 0xFFFFFF);
    return n;
}

static char g_what[160];
static const char *say(const char *theme, const char *what) {
    snprintf(g_what, sizeof g_what, "%s: %s", theme, what);
    return g_what;
}

// A selected thing's rect holds its ground and its ink, and -- when the two inks are far apart -- none of
// the ordinary one.
static void selected(const char *theme, const char *what, int x, int y, int w, int h, uint32_t ground, uint32_t ink,
                     uint32_t not_ink) {
    char d[96];
    int g = count(x, y, w, h, ground), i = count(x, y, w, h, ink), o = not_ink == ink ? 0 : count(x, y, w, h, not_ink);
    snprintf(d, sizeof d, "ground %d, ink %d, the ordinary ink %d", g, i, o);
    utest_check_detail(g > 60 && i > 5 && !o, say(theme, what), d);
}

static void gallery(const char *stem) {
    struct utheme t;
    if (!utheme_load(stem, &t, 0)) { utest_check(0, say(stem, "the theme loads")); return; }
    utheme_push(&t);
    ugfx_fill_rect(&g_s, 0, 0, SW, SH, UTHEME_PANEL_BG);
#ifdef UTHEME_SELECTION_TEXT
    uint32_t sel_ink = UTHEME_SELECTION_TEXT;
#else
    uint32_t sel_ink = UTHEME_TEXT;   // this file built against an older library, for its frames
#endif

    // The left column: the main navigation, a tree, a list.
    static const struct uui_sidebar_row ROWS[] = {
        { .label = "Personalisation", .kind = UUI_SIDEBAR_HEADING }, { .label = "Theme", .kind = UUI_SIDEBAR_ITEM, .id = 1 },
        { .label = "Wallpaper", .kind = UUI_SIDEBAR_ITEM, .id = 2 }, { .label = "Mouse", .kind = UUI_SIDEBAR_ITEM, .id = 3 } };
    struct uui_sidebar sb = { 0 };
    uui_sidebar_init(&sb, 0, 0, 0, 0, ROWS, 4);
    uui_sidebar_select_id(&sb, 2);
    place(&uui_sidebar_ops, &sb, 10, 34, 200, 130);
    static const struct uui_tree_node NODES[] = { { .label = "This computer", .id = 1 },
        { .label = "Disk", .depth = 1, .id = 2, .note = "8.7G free" }, { .label = "USB stick", .depth = 1, .id = 3 },
        { .label = "Network", .id = 4 } };
    struct uui_tree tree = { 0 };
    uui_tree_init(&tree, 0, 0, 0, 0, NODES, 4);
    tree.selected = 1;
    tree.hovered = 2;
    place(&uui_tree_ops, &tree, 10, 174, 200, 110);
    struct uui_listbox lb = { 0 };
    uui_listbox_init(&lb, 0, 0, 0, 0, NAMES, 5);
    lb.selected = 2;
    place(&uui_listbox_ops, &lb, 10, 294, 200, 110);

    // The table, one row chosen, one under the pointer, one marked.
    static const struct uui_table_column COLS[] = { { .title = "Name" }, { .title = "Size", .width_chars = 10 } };
    struct uui_table tab = { 0 };
    uui_table_init(&tab, 0, 0, 0, 0, COLS, 2, cell, 0);
    uui_table_set_rows(&tab, 5);
    uui_table_set_tint(&tab, mark);
    tab.selected = 1;
    tab.hovered = 2;
    place(&uui_table_ops, &tab, 230, 34, 330, 160);
    struct uui_grid grid = { 0 };
    uui_grid_init(&grid, 100, 40);
    uui_grid_set(&grid, 5, grid_cell, 0);
    grid.selected = 1;
    place(&uui_grid_ops, &grid, 230, 204, 330, 90);

    // Tabs, over their page.
    struct uui_tab TABS[] = { { "Colours", 1, 0, 0 }, { "Window frame", 1, 1, 0 }, { "Desktop", 0, 0, 0 } };
    struct uui_tabs tabs = { 0 };
    uui_tabs_init(&tabs, TABS, 3, 0);
    tabs.selected = 1;
    place(&uui_tabs_ops, &tabs, 230, 304, 330, uui_tabs_height());
    struct uui_tabs fl = { 0 };
    uui_tabs_init(&fl, TABS, 3, 0);
    fl.floating = 1;
    place(&uui_tabs_ops, &fl, 230, 334, 330, uui_tabs_height());

    struct uui_progress p1 = { 0 }, p2 = { 0 };
    uui_progress_init(&p1);
    uui_progress_set(&p1, 620);
    place(&uui_progress_ops, &p1, 230, 372, 330, 0);
    uui_progress_init(&p2);
    uui_progress_set_busy(&p2);
    p2.phase = 30;
    place(&uui_progress_ops, &p2, 230, 390, 330, 0);

    // Text, selected.
    struct uui_textbox f = { 0 };
    uui_textbox_init(&f, "some selected text");
    uui_textbox_set_active(&f, 1);
    f.ed.sel_active = 1;
    f.ed.sel_anchor = 5;
    f.ed.cursor = 13;
    uui_textbox_set_geometry(&f, 10, 414, 200, ugfx_char_h() + 10);
    uui_textbox_draw(&g_s, &f);
    struct uui_para para = { 0 };
    static char words[] = "A paragraph with some of its words selected.";
    uui_para_init(&para, words);
    para.ed.sel_active = 1;
    para.ed.sel_anchor = 2;
    para.ed.cursor = 16;
    place(&uui_para_ops, &para, 230, 414, 330, 24);

    // Controls.
    static const char *const OPTS[] = { "Small", "Medium", "Large" };
    struct uui_segmented seg = { 0 };
    uui_segmented_init(&seg, OPTS, 3, 1);
    uui_segmented_set_geometry(&seg, 10, 450);
    uui_segmented_draw(&g_s, &seg);
    struct uui_switch on = { 0 }, off = { 0 };
    uui_switch_init(&on, 1);
    uui_switch_set_geometry(&on, 270, 450);
    uui_switch_ops.draw(&g_s, &on);
    uui_switch_init(&off, 0);
    uui_switch_set_geometry(&off, 334, 450);
    uui_switch_ops.draw(&g_s, &off);
    off.disabled = 1;
    uui_switch_set_geometry(&off, 398, 450);
    uui_switch_ops.draw(&g_s, &off);
    struct uui_checkbox cb = { 0 };
    uui_checkbox_init(&cb, 462, 450, utheme_indicator(), "Check box", UUI_ROLE(panel_bg), UUI_ROLE(text));
    cb.checked = 1;
    uui_checkbox_draw(&g_s, &cb);
    struct uui_scale sc = { 0 };
    uui_scale_init(&sc, 0, 100, 40);
    uui_scale_set_geometry(&sc, 10, 490, 200, 0);
    uui_scale_ops.draw(&g_s, &sc);
    struct uui_slider sl = { 0 };
    uui_slider_init(&sl, OPTS, 3);
    sl.selected = 1;
    place(&uui_slider_ops, &sl, 230, 486, 200, 0);
    struct uui_button b1 = { 0 }, b2 = { 0 };
    uui_button_init(&b1, 450, 484, 100, 26, "Cancel", UUI_ROLE(control_bg), UUI_ROLE(text), 1);
    uui_button_draw_one(&g_s, &b1);
    uui_button_init(&b2, 450, 514, 100, 26, "Apply", UUI_ROLE(control_bg), UUI_ROLE(text), 2);
    uui_button_set_default(&b2, 1);
    uui_button_draw_one(&g_s, &b2);

    static const struct uui_toolbar_item TB[] = { { "tb-back", 0, 1, "Back", 0, 0, 0 }, { "tb-view-list", 0, 2, "List", 0, 0, 0 },
        { 0, 0, 0, 0, 0, 0, 0 }, { "tb-delete", 0, 3, "Delete", 0, 0, 0 }, { "tb-find", 0, 5, "Find", 0, 0, 0 } };
    struct uui_toolbar tb = { 0 };
    uui_toolbar_init(&tb, TB, 5);
    tb.item_flags = tb_flags;
    place(&uui_toolbar_ops, &tb, 10, 550, 550, 0);
    static const struct uui_toggle TG[] = { { "Error", 0, 0, 0 }, { "Warning", 0, 0, 0 }, { "Info", 0, 0, 0 } };
    struct uui_togglebar tg = { 0 };
    uui_togglebar_init(&tg, TG, 3);
    tg.on = 2;
    place(&uui_togglebar_ops, &tg, 10, 600, 260, 0);
    struct uui_pathbar pb = { 0 };
    uui_pathbar_init(&pb, "Computer", 0);
    uui_pathbar_set_path(&pb, "/home/guest/documents");
    place(&uui_pathbar_ops, &pb, 290, 600, 270, 0);
    uui_pathbar_free(&pb);
    struct uui_capsule cap = { 0 };
    uui_capsule_init(&cap, "Night light", 0);
    cap.status = "On until 7:00";
    cap.on = cap.chevron = 1;
    uui_capsule_set_geometry(&cap, 10, 636, 160);
    uui_capsule_draw(&g_s, &cap);
    cap.on = 0;
    uui_capsule_set_geometry(&cap, 180, 636, 160);
    uui_capsule_draw(&g_s, &cap);
    struct uui_statusbar st = { 0 };
    uui_statusbar_init(&st);
    st.count = 2;
    st.panes[0].text = "5 items";
    st.panes[1].text = "12 KiB";
    st.panes[1].chars = 10;
    place(&uui_statusbar_ops, &st, 360, 650, 200, 0);

    // Cards.
    struct uui_label l1 = { 0 }, l2 = { 0 };
    uui_label_init(&l1, "A line in the section");
    uui_label_init(&l2, "A line in the card");
    struct uui_item in1[] = { { .ops = &uui_label_ops, .widget = &l1 } }, in2[] = { { .ops = &uui_label_ops, .widget = &l2 } };
    struct uui_section sec = { 0 };
    uui_section_init(&sec, "A section", in1, 1);
    uui_section_ops.set_geometry(&sec, 580, 34, 390, 90);
    uui_section_ops.children_begin(&g_s, &sec);
    uui_label_ops.draw(&g_s, &l1);
    struct uui_card card = { 0 };
    uui_card_init(&card, "A card", "What it is for", (struct uui_item){ 0 }, in2, 1);
    card.badge = "1 connected";
    uui_card_ops.set_geometry(&card, 580, 134, 390, 110);
    uui_card_ops.children_begin(&g_s, &card);
    uui_label_ops.draw(&g_s, &l2);

    // A menu, open, one row lit; a drop-down; a tooltip.
    static const struct uui_menu_item SUB[] = { UUI_MENU("Small icons", 11, 0) };
    static const struct uui_menu_item VIEW[] = { UUI_MENU("Open", 1, "Ctrl+O"), UUI_MENU("Details", 3, 0), { 0 },
        UUI_MENU("Paste", 4, "Ctrl+V"), UUI_SUBMENU("Icons", SUB), UUI_MENU("Properties", 6, "Alt+Enter") };
    static const struct uui_menu_item BAR[] = { UUI_SUBMENU("View", VIEW), UUI_SUBMENU("Help", SUB) };
    struct uui_menubar m = { 0 };
    uui_menubar_init(&m, BAR, 2);
    m.item_flags = flags;
    uui_menubar_set_geometry(&m, 580, 260, 390, uui_menubar_height(&m));
    uui_menubar_set_bounds(&m, 580, 260, 390, 330);
    int x, y, w, h;
    uui_menubar_title_rect(&m, 0, &x, &y, &w, &h);
    uui_menubar_press(&m, x + 4, y + 4);
    uui_menubar_release(&m, x + 4, y + 4);
    uui_menubar_item_rect(&m, 0, 0, &x, &y, &w, &h);
    uui_menubar_motion(&m, x + 20, y + h / 2);
    uui_menubar_draw(&g_s, &m);
    uui_menubar_draw_popup(&g_s, &m);
    int mx = x, my = y, mw = w, mh = h;
    struct uui_dropdown dd = { 0 };
    uui_dropdown_init(&dd, 580, 560, 150, 0, OPTS, 3);
    uui_dropdown_set_geometry(&dd, 580, 560, 150, ugfx_char_h() + 10);
    uui_dropdown_draw(&g_s, &dd);
    uui_dropdown_click(&dd, 590, 566);
    uui_dropdown_draw_popup(&g_s, &dd);
    struct uui_tip tip = { 0 };
    uui_tip_init(&tip);
    tip.shown = 1;
    uui_tip_draw(&g_s, &tip, "A tooltip", 760, 560, 40, 20, 0, UTHEME_WHITE, UTHEME_TEXT, UTHEME_OUTLINE);

    struct uitest_win win = { .surface = g_s, .pixels = g_px };
    uitest_keep(&win, stem);

    int rh = uui_listbox_row_h(&lb);
    selected(stem, "a list's chosen row is in the selection's two colours", 14, lb.y + 2 * rh + 2, 180, rh - 4,
             UTHEME_SELECTION, sel_ink, UTHEME_TEXT);
    selected(stem, "...a table's", 234, tab.y + uui_table_header_h(&tab) + uui_table_row_h(&tab) + 2, 320,
             uui_table_row_h(&tab) - 4, UTHEME_SELECTION, sel_ink, UTHEME_TEXT);
    selected(stem, "...its marked row", 234, tab.y + uui_table_header_h(&tab) + 3 * uui_table_row_h(&tab) + 2, 320,
             uui_table_row_h(&tab) - 4, UTHEME_SELECTION, sel_ink, UTHEME_TEXT);
    uui_grid_cell_rect(&grid, 1, &x, &y, &w, &h);
    selected(stem, "...a grid's cell, whose painter reads the text role itself", x + 6, y + 6, w - 12, h - 12,
             UTHEME_SELECTION, sel_ink, UTHEME_TEXT);
    int from = 10 + ugfx_char_w() / 2 + ugfx_text_width_n("some selected text", 5);
    selected(stem, "...selected text in a field", from + 12, f.y + 5, 30, ugfx_char_h() - 2, UTHEME_SELECTION, sel_ink, UTHEME_TEXT);
#ifdef UTHEME_SELECTION_TEXT
    const struct ustyle_face *lit = ustyle_face(USTYLE_MENU, UUI_STATE_REST) ? ustyle_face(USTYLE_ROW, USTYLE_CHECKED) : 0;
    if (lit) selected(stem, "...a menu's lit row", mx + 4, my + 1, mw - 8, mh - 2, UTHEME_SELECTION, sel_ink, UTHEME_TEXT);
#else
    (void)mx; (void)my; (void)mw; (void)mh;
#endif
    utheme_pop();
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("themelook", "every shipped theme draws every common widget");
    static const char *const THEMES[] = { "light", "dark", "paper", "high-contrast", "classic-95" };
    for (int i = 0; i < 5; i++) gallery(THEMES[i]);
    return uitest_end();
}
