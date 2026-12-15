// System Settings' redesign, the toolkit half (2026-12-15): the sidebar's
// navigation look and chevrons, a section card of rows, the floating
// Apply bar, the Advanced expander and a segmented control whose segments
// are their own widths. What the APP does with them -- which category is
// open, what staging shows the bar -- is settings_test.py's; this is each
// widget's own behaviour, asserted in state and in pixels.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uitest.h"
#include "keyboard.h"
#include "ui/utheme.h"
#include "ui/uui_button.h"
#include "ui/uui_changebar.h"
#include "ui/uui_expander.h"
#include "ui/uui_link.h"
#include "ui/uui_section.h"
#include "ui/uui_segmented.h"
#include "ui/uui_setting_row.h"
#include "ui/uui_sidebar.h"
#include "ui/uui_switch.h"

#define W 640
#define H 420

static int dist(uint32_t a, uint32_t b) {
    int d = 0;
    for (int s = 0; s <= 16; s += 8) d += abs((int)((a >> s) & 0xFF) - (int)((b >> s) & 0xFF));
    return d;
}

// How many pixels of the rect are within 24 of colour `c`.
static int count_near(struct uitest_win *win, int x, int y, int w, int h, uint32_t c) {
    int n = 0;
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++)
            n += dist(uitest_pixel_at(win, xx, yy), c) < 24;
    return n;
}

// --- the sidebar: two categories, the first open with two pages ------------
static struct uui_sidebar_row g_rows[] = {
    { .label = "Display", .kind = UUI_SIDEBAR_TOP, .id = 10 },
    { .label = "Appearance", .kind = UUI_SIDEBAR_TOP, .id = 1000, .expander = UUI_SIDEBAR_EXPANDED },
    { .label = "Theme", .kind = UUI_SIDEBAR_ITEM, .id = 20 },
    { .label = "Effects", .kind = UUI_SIDEBAR_ITEM, .id = 21 },
    { .label = "Desktop", .kind = UUI_SIDEBAR_TOP, .id = 1001, .expander = UUI_SIDEBAR_COLLAPSED },
};
static struct uui_sidebar g_side;

// --- a section of two flat rows, and a lone card after it -------------------
static struct uui_switch g_sw[3];
static struct uui_setting_row g_row[3];
static struct uui_item g_sec_items[2];
static struct uui_section g_sec;

// --- the segmented control, snug ---------------------------------------------
static const char *const SPEED[] = { "Instant", "Fast", "Normal", "Slow", "Very slow" };
static struct uui_segmented g_seg;

// --- the expander and the bar -------------------------------------------------
static struct uui_expander g_exp;
static struct uui_switch g_adv_sw;
static struct uui_setting_row g_adv_row;
static struct uui_item g_adv_items[1];

// Where the chevron's ink sits: the mean row of TEXT-coloured pixels in
// the centre column, minus that of the two side columns. An up chevron's
// apex is its top (negative), a down chevron's its bottom (positive).
static int chevron_lean(struct uitest_win *win, int cx, int cy, int half) {
    long sum[2] = { 0, 0 }, cnt[2] = { 0, 0 };
    for (int dx = -half; dx <= half; dx++) {
        int side = dx < -half / 2 || dx > half / 2;
        if (!side && (dx < -1 || dx > 1)) continue;
        for (int dy = -half; dy <= half; dy++)
            if (dist(uitest_pixel_at(win, cx + dx, cy + dy), UTHEME_TEXT) < 160) {
                sum[side] += dy; cnt[side]++;
            }
    }
    if (!cnt[0] || !cnt[1]) return 0;
    return (int)(sum[0] / cnt[0] - sum[1] / cnt[1]);
}
static struct uui_button g_reset, g_apply;
static struct uui_changebar g_bar;

static struct uui_link g_link;
static struct uui_item g_col_items[5];
static struct uui_layout g_col;
static struct uui_item g_items[3];

int main(void) {
    uitest_begin("settings_nav", "System Settings' navigation, section card, Apply bar and expander");

    uui_sidebar_init(&g_side, 0, 0, 0, 0, g_rows, 5);
    g_side.navview = 1;
    g_side.enter_activates = 1;
    uui_sidebar_select_id(&g_side, 21);

    for (int i = 0; i < 3; i++) uui_switch_init(&g_sw[i], 0);
    static const char *const T[] = { "Window animations", "Smooth scrolling", "Window shadows" };
    static const char *const N[] = { "anim", "smooth", "shadows" };
    for (int i = 0; i < 3; i++)
        uui_setting_row_init(&g_row[i], T[i], "A line of description",
                             (struct uui_item){ .ops = &uui_switch_ops, .widget = &g_sw[i],
                                                .id = 30 + i, .name = N[i] });
    g_row[0].flat = g_row[1].flat = 1;
    g_sec_items[0] = (struct uui_item){ .ops = &uui_setting_row_ops, .widget = &g_row[0],
                                        .flags = UUI_FILL_W, .name = "row0" };
    g_sec_items[1] = (struct uui_item){ .ops = &uui_setting_row_ops, .widget = &g_row[1],
                                        .flags = UUI_FILL_W, .name = "row1" };
    uui_section_init(&g_sec, "Motion", g_sec_items, 2);

    uui_segmented_init(&g_seg, SPEED, 5, 2);
    g_seg.snug = 1;
    uui_expander_init(&g_exp, "Advanced", "2 more settings", 0);
    uui_switch_init(&g_adv_sw, 0);
    uui_setting_row_init(&g_adv_row, "Update channel", "Where new builds come from",
                         (struct uui_item){ .ops = &uui_switch_ops, .widget = &g_adv_sw,
                                            .id = 42, .name = "advsw" });
    g_adv_row.flat = 1;
    g_adv_items[0] = (struct uui_item){ .ops = &uui_setting_row_ops, .widget = &g_adv_row,
                                        .flags = UUI_FILL_W, .name = "advrow" };
    uui_expander_set_body(&g_exp, g_adv_items, 1);

    g_col_items[0] = (struct uui_item){ .ops = &uui_section_ops, .widget = &g_sec,
                                        .flags = UUI_FILL_W, .name = "section" };
    g_col_items[1] = (struct uui_item){ .ops = &uui_setting_row_ops, .widget = &g_row[2],
                                        .flags = UUI_FILL_W, .name = "row2" };
    g_col_items[2] = (struct uui_item){ .ops = &uui_segmented_ops, .widget = &g_seg, .id = 40,
                                        .name = "seg" };
    g_col_items[3] = (struct uui_item){ .ops = &uui_expander_ops, .widget = &g_exp, .id = 41,
                                        .flags = UUI_FILL_W, .name = "exp" };
    uui_link_init(&g_link, "Appearance");
    g_col_items[4] = (struct uui_item){ .ops = &uui_link_ops, .widget = &g_link, .id = 43,
                                        .name = "link" };
    g_col = (struct uui_layout){ .dir = UUI_COLUMN, .items = g_col_items, .count = 5 };

    uui_button_init(&g_reset, 0, 0, 0, 0, "Reset", UUI_ROLE(control_bg), UUI_ROLE(text), 50);
    uui_button_init(&g_apply, 0, 0, 0, 0, "Apply", UUI_ROLE(accent), UUI_ROLE(accent_text), 51);
    uui_changebar_init(&g_bar, "1 change not applied",
                       (struct uui_item){ .ops = &uui_button_ops, .widget = &g_reset, .id = 50, .name = "reset" },
                       (struct uui_item){ .ops = &uui_button_ops, .widget = &g_apply, .id = 51, .name = "apply" });

    g_items[0] = (struct uui_item){ .ops = &uui_sidebar_ops, .widget = &g_side, .id = 1, .name = "side" };
    g_items[1] = (struct uui_item){ .ops = &uui_layout_ops, .widget = &g_col, .name = "col" };
    g_items[2] = (struct uui_item){ .ops = &uui_changebar_ops, .widget = &g_bar, .name = "bar" };

    struct uitest_win win;
    uitest_window(&win, g_items, 3, NULL, W, H);
    uui_sidebar_ops.set_geometry(&g_side, 0, 0, 200, H);
    uui_layout_run(&g_col, 210, 0, W - 210, H - 80);
    int bw, bh;
    uui_changebar_ops.natural_size(&g_bar, &bw, &bh);
    uui_changebar_ops.set_geometry(&g_bar, 210 + (W - 210 - bw) / 2, H - bh, bw, bh);
    uitest_settle(&win);

    int x, y, w, h;
    int cx0, cy0, cw0, ch0;
    char what[200];
    int rh = uui_sidebar_row_h(&g_side);

    // --- the sidebar ------------------------------------------------------------
    // THE SELECTED PAGE: a soft fill with the accent PILL at its left edge --
    // the pill a few pixels wide, the fill across the row.
    int ry = 3 * rh;   // Effects, row 3
    int pill = count_near(&win, 0, ry, 8, rh, UTHEME_ACCENT);
    int fill = count_near(&win, 20, ry + 2, 150, rh - 4, UTHEME_SELECTION);
    snprintf(what, sizeof what, "the selected row: an accent pill at its edge (%d px) on a soft fill (%d px)",
             pill, fill);
    utest_check(pill >= 6 && pill < 8 * rh / 2 && fill > 150 * (rh - 4) / 3, what);
    utest_check(count_near(&win, 0, 2 * rh, 8, rh, UTHEME_ACCENT) == 0,
                "...and an unselected row has no pill");
    // THE CHEVRONS: ink at the right of the two rows with an expander, none
    // at the right of a page row or a category of one page.
    uint32_t bg = uitest_pixel_at(&win, 100, 4 * rh + 2);
    int ch_open = 0, ch_closed = 0, ch_none = 0;
    for (int yy = 0; yy < rh; yy++)
        for (int xx = 200 - 30; xx < 200 - 2; xx++) {
            ch_open += dist(uitest_pixel_at(&win, xx, rh + yy), bg) > 60;
            ch_closed += dist(uitest_pixel_at(&win, xx, 4 * rh + yy), bg) > 60;
            ch_none += dist(uitest_pixel_at(&win, xx, yy), bg) > 60 ||
                       dist(uitest_pixel_at(&win, xx, 2 * rh + yy), bg) > 60;
        }
    snprintf(what, sizeof what, "chevrons on the open (%d) and the collapsed (%d) category, none elsewhere (%d)",
             ch_open, ch_closed, ch_none);
    utest_check(ch_open > 4 && ch_closed > 4 && ch_none == 0, what);
    // ENTER ACTIVATES, an arrow only arrives.
    uui_sidebar_key(&g_side, KEY_ARROW_UP, 0);
    uitest_check_int("Up from the first page arrives at its category", uui_sidebar_selected_id(&g_side), 20);
    uui_sidebar_key(&g_side, KEY_ARROW_UP, 0);
    uitest_check_int("...and again at the category's row", uui_sidebar_selected_id(&g_side), 1000);
    uitest_check_int("...arriving is not activating", g_side.activated, 0);
    g_side.enter_activates = 0;
    uitest_check_int("Enter is not taken unless the app opted in", uui_sidebar_key(&g_side, '\n', 0), 0);
    uitest_check_int("...and nothing is marked activated", g_side.activated, 0);
    g_side.enter_activates = 1;
    uitest_check_int("Enter on it reports a change", uui_sidebar_key(&g_side, '\n', 0), 1);
    uitest_check_int("...and marks it activated for the app", g_side.activated, 1);
    // A REBUILD KEEPS THE SCROLL POSITION, clamped -- with the selection
    // (Theme, row 2) inside the kept view, so revealing it moves nothing.
    uui_sidebar_ops.set_geometry(&g_side, 0, 0, 200, 2 * rh);
    uui_sidebar_select_id(&g_side, 20);
    g_side.top = 2;
    uui_sidebar_set_rows(&g_side, g_rows, 5);
    uitest_check_int("a rebuild keeps where the list was scrolled to", g_side.top, 2);
    uui_sidebar_ops.set_geometry(&g_side, 0, 0, 200, H);
    uui_sidebar_set_rows(&g_side, g_rows, 5);
    uitest_check_int("...clamped when every row now fits", g_side.top, 0);

    // --- the section: one card, a hairline between its rows -----------------------
    int ax, ay, aw, ah, bx2, by2, bw2, bh2;
    uitest_rect(&win, "row0", &ax, &ay, &aw, &ah);
    uitest_rect(&win, "row1", &bx2, &by2, &bw2, &bh2);
    uitest_rect(&win, "section", &x, &y, &w, &h);
    snprintf(what, sizeof what, "both rows lie inside the section (%d,%d %dx%d)", x, y, w, h);
    utest_check(ax >= x && ay > y && ay + ah <= by2 && by2 + bh2 <= y + h, what);
    utest_check(uui_section_card_y(&g_sec) > y && uui_section_card_y(&g_sec) < ay,
                "...under its heading, which is outside the card");
    uitest_settle(&win);
    uint32_t gap = uitest_pixel_at(&win, ax + 2, by2 - 1);
    uint32_t line = uitest_pixel_at(&win, ax + aw / 2, by2 - 1);
    snprintf(what, sizeof what, "between the rows: the card's white at the edge (%06x), a hairline in the middle (%06x)",
             gap, line);
    utest_check(dist(gap, UTHEME_WHITE) < 12 && dist(line, UTHEME_SEPARATOR) < 24, what);
    uitest_rect(&win, "row2", &x, &y, &w, &h);
    uint32_t between = uitest_pixel_at(&win, x + w / 2, y - 2);
    utest_check(dist(between, UTHEME_WHITE) > 12,
                "a card on its own is apart from the section, the page's ground between them");
    // A FLAT row in it still routes its control.
    uitest_check_int("a click on a sectioned row's switch reaches it", uitest_click(&win, "smooth"), 31);
    uitest_check_int("...and flips it", g_sw[1].on, 1);

    // --- the segmented control: each segment its own width ---------------------------
    uitest_rect(&win, "seg", &x, &y, &w, &h);
    int narrow = 0;
    for (int i = 0; i < 5; i++) narrow += ugfx_text_width(SPEED[i]) + 2 * UUI_PAD_X;
    uitest_check_int("snug: the control is the labels' widths, not five of the widest", w, narrow);
    // "Fast" is the second and narrowest: its middle selects it.
    int fast_x = ugfx_text_width(SPEED[0]) + 2 * UUI_PAD_X + (ugfx_text_width("Fast") + 2 * UUI_PAD_X) / 2;
    uitest_click_in(&win, "seg", fast_x, h / 2);
    uitest_check_int("a click in a narrow segment selects that one", g_seg.selected, 1);
    uitest_click_in(&win, "seg", w - 4, h / 2);
    uitest_check_int("...and at the right end the last", g_seg.selected, 4);

    // --- the expander: toggles on release over it, and from the keyboard -----------
    uitest_rect(&win, "exp", &x, &y, &w, &h);
    int chx = x + w - ugfx_char_w() - ugfx_char_h() / 2, half = ugfx_char_h() / 4 + 1;
    int lean_closed = chevron_lean(&win, chx, y + h / 2, half);
    snprintf(what, sizeof what, "closed, its chevron points DOWN (lean %d)", lean_closed);
    utest_check(lean_closed > 0, what);
    int nkids = -1;
    uitest_check_int("closed, it offers the router no rows",
                     uui_expander_ops.children(&g_exp, &nkids) == NULL && nkids == 0, 1);
    uitest_press_at(&win, x + w / 2, y + h / 2);
    uitest_check_int("a press alone does not open it", g_exp.open, 0);
    uitest_release_at(&win, x + w / 2, y + h / 2);
    uitest_check_int("...the release over it does", g_exp.open, 1);
    // The app lays out again on the change, as Settings does.
    uui_layout_run(&g_col, 210, 0, W - 210, H - 80);
    uitest_settle(&win);
    int head = g_exp.head_h;
    uitest_rect(&win, "exp", &x, &y, &w, &h);
    int lean_open = chevron_lean(&win, chx, y + head / 2, half);
    snprintf(what, sizeof what, "open, its chevron points UP (lean %d)", lean_open);
    utest_check(lean_open < 0, what);
    uitest_check_int("open, its row is laid out", uitest_rect(&win, "advrow", &cx0, &cy0, &cw0, &ch0), 1);
    snprintf(what, sizeof what, "the row is INSIDE the card, under the header (card %d+%d head %d, row %d+%d)",
             y, h, head, cy0, ch0);
    utest_check(head > 0 && cy0 > y + head - 1 && cy0 + ch0 <= y + h && cx0 > x && cx0 + cw0 < x + w, what);
    uitest_check_int("a click on the row's switch is the switch's", uitest_click(&win, "advsw"), 42);
    uitest_check_int("...and it switched", g_adv_sw.on, 1);
    uitest_check_int("...and the card stays open", g_exp.open, 1);
    uitest_press_at(&win, x + w / 2, y + head / 2);
    uitest_motion_at(&win, x + w / 2, cy0 + ch0 / 2, 1);
    uitest_release_at(&win, x + w / 2, cy0 + ch0 / 2);
    uitest_check_int("a press on the header released on a row changes nothing", g_exp.open, 1);
    struct uui_expander *e = &g_exp;
    uitest_check_int("Space closes it", uui_expander_ops.key(e, ' ', 0), 1);
    uitest_check_int("...closed", g_exp.open, 0);
    uui_layout_run(&g_col, 210, 0, W - 210, H - 80);
    uitest_settle(&win);

    // --- the breadcrumb's link: a click over it activates, muted until pointed at ----
    uitest_rect(&win, "link", &x, &y, &w, &h);
    int ink_rest = count_near(&win, x, y, w, h, utheme_current()->text_muted);
    uitest_check_int("a click on the link reports its id", uitest_click(&win, "link"), 43);
    uitest_check_int("...and marks it activated for the app", g_link.activated, 1);
    g_link.activated = 0;
    uitest_press_at(&win, x + w / 2, y + h / 2);
    uitest_motion_at(&win, x + w / 2, y + h + 30, 1);
    uitest_release_at(&win, x + w / 2, y + h + 30);
    uitest_check_int("a press dragged off it activates nothing", g_link.activated, 0);
    uitest_check_int("the hand pointer over it", uui_link_ops.cursor(&g_link, x + 2, y + h / 2), WIN_CURSOR_HAND);
    uitest_motion_at(&win, x + w / 2, y + h / 2, 0);
    uitest_settle(&win);
    int under = count_near(&win, x, y + h - h / 4, w, h / 4, UTHEME_TEXT);
    snprintf(what, sizeof what, "muted at rest (%d px), the text colour and an underline when pointed at (%d px)",
             ink_rest, under);
    utest_check(ink_rest > 10 && under > w / 2, what);
    uitest_motion_at(&win, x + w / 2, y + h + 30, 0);
    uitest_settle(&win);

    // --- the Apply bar: its buttons route, its card swallows the rest --------------
    uitest_check_int("the bar's Apply reports its own id", uitest_click(&win, "apply"), 51);
    uitest_check_int("...and Reset its own", uitest_click(&win, "reset"), 50);
    int cx, cy, cw, chh;
    uui_changebar_card(&g_bar, &cx, &cy, &cw, &chh);
    uitest_click_at(&win, cx + 6, cy + chh / 2);
    uitest_check_int("a click on the card beside the text is the bar's, naming nothing", win.last_id, 0);
    snprintf(what, sizeof what, "the card is white with the accent dot (%d px)",
             count_near(&win, cx, cy, cw / 6, chh, UTHEME_ACCENT));
    utest_check(count_near(&win, cx, cy, cw / 6, chh, UTHEME_ACCENT) > 4 &&
                dist(uitest_pixel_at(&win, cx + cw / 3, cy + 3), UTHEME_WHITE) < 12, what);

    uitest_keep(&win, "settings_nav");
    return uitest_end();
}
