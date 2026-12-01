// uui_filterbar: Process Monitor's filter pills, driven through the real
// router -- "+ Add" and its editor, a pill clicked to change it, its x,
// the right-click menu's Disable -- and the match helper's rule.
//
// THE LOAD-BEARING CHECKS are the match table's rows a plausible slip
// still passes: two positives on ONE field must OR (Process is notepad OR
// fontd) while two NEGATIVES on one field must AND, and a positive on
// another field ANDs in. A bar that ANDed everything, or ORed everything
// per field, passes the single-filter rows and fails one of those. And
// the x versus the body: a press on the x removes, a press beside it edits.
#include <string.h>
#include <stdio.h>
#include "ui/uui_filterbar.h"
#include "ui/uui_ctxmenu.h"
#include "keyboard.h"
#include "uitest.h"

enum { F_PROCESS, F_PATH, F_RESULT };
static const char *const RESULTS[] = { "SUCCESS", "NAME NOT FOUND", "ACCESS DENIED" };
static const struct uui_filter_field FIELDS[] = {
    { "Process", UUI_FILTER_TEXT, NULL, 0 },
    { "Path", UUI_FILTER_TEXT, NULL, 0 },
    { "Result", UUI_FILTER_ENUM, RESULTS, 3 },
};

static struct uui_filterbar bar;
static struct uitest_win win;
static struct uui_item items[1];

struct row { const char *v[3]; };

static const char *value_of(int field, void *ctx) {
    const struct row *r = ctx;
    return field >= 0 && field < 3 ? r->v[field] : NULL;
}

static int passes(const char *process, const char *path, const char *result) {
    struct row r = { { process, path, result } };
    return uui_filterbar_match(&bar, value_of, &r);
}

static void relayout(void) {
    int w, h;
    uui_filterbar_set_geometry(&bar, 10, 10, 600, 0);
    uui_filterbar_natural_size(&bar, &w, &h);
    uui_filterbar_set_geometry(&bar, 10, 10, 600, h);
    uitest_frame(&win);
}

static void click_elem(int i, int dx_from_left) {
    int x, y, w, h;
    if (!uui_filterbar_rect(&bar, i, &x, &y, &w, &h)) { utest_check(0, "the element is there"); return; }
    uitest_click_at(&win, dx_from_left >= 0 ? x + dx_from_left : x + w + dx_from_left, y + h / 2);
}

static void click_centre(int x, int y, int w, int h) { uitest_click_at(&win, x + w / 2, y + h / 2); }

static void type(const char *s) {
    for (; *s; s++) uitest_key(&win, (unsigned char)*s, 0);
}

static int filter_is(int i, int field, int rel, const char *value, int enabled) {
    const struct uui_filter *f = uui_filterbar_get(&bar, i);
    return f && f->field == field && f->rel == rel && !strcmp(f->value, value) && f->enabled == enabled;
}

// The lowest channel sum (0..765) inside element i: its darkest ink.
static int darkest_in_pill(int i) {
    int x, y, w, h, best = 765;
    if (!uui_filterbar_rect(&bar, i, &x, &y, &w, &h)) return best;
    for (int yy = y + 2; yy < y + h - 2; yy++)
        for (int xx = x + 2; xx < x + w - 2; xx++) {
            uint32_t p = uitest_pixel_at(&win, xx, yy);
            int v = (int)((p >> 16) & 0xFF) + (int)((p >> 8) & 0xFF) + (int)(p & 0xFF);
            if (v < best) best = v;
        }
    return best;
}

static void editing_flow(void) {
    // "+ Add": the editor opens with the first field; the value is clicked and typed.
    click_elem(uui_filterbar_count(&bar), 2);
    utest_check(uui_filterbar_editing(&bar) && bar.ed_index == -1, "+ Add opens the editor for a new filter");
    utest_check(bar.ok.disabled, "Add is greyed while the value is empty");
    click_centre(bar.value.x, bar.value.y, bar.value.w, bar.value.h);
    type("notepad");
    uitest_frame(&win);
    uitest_keep(&win, "editor");
    utest_check(!bar.ok.disabled, "Add is live once there is a value");
    uitest_key(&win, '\n', 0);
    utest_check(!uui_filterbar_editing(&bar) && uui_filterbar_count(&bar) == 1, "Enter adds and closes");
    utest_check(filter_is(0, F_PROCESS, UUI_FILTER_IS, "notepad", 1), "the pill says Process is notepad");
    utest_check(uui_filterbar_take(&bar) == 1, "the change is parked for the app");
    utest_check(uui_filterbar_take(&bar) == 0, "and taken once");
    relayout();

    // A click on the pill's body opens it for a change; the value is selected, so typing replaces it.
    click_elem(0, 4);
    utest_check(uui_filterbar_editing(&bar) && bar.ed_index == 0, "a click on the pill edits it");
    utest_check(!strcmp(bar.ok.label, "Apply"), "changing one says Apply");
    type("fontd");
    uitest_key(&win, '\n', 0);
    utest_check(uui_filterbar_count(&bar) == 1 && filter_is(0, F_PROCESS, UUI_FILTER_IS, "fontd", 1),
                "the edit replaced the value, no second pill");
    utest_check(uui_filterbar_take(&bar) == 1, "an edit is a change");

    // An ENUM field by keyboard: its relations shrink to two, its value is a dropdown.
    uui_filterbar_edit(&bar, -1);
    uitest_key(&win, KEY_ARROW_DOWN, 0);   // open the field list
    uitest_key(&win, KEY_ARROW_DOWN, 0);
    uitest_key(&win, KEY_ARROW_DOWN, 0);
    uitest_key(&win, '\n', 0);             // Result
    utest_check(uui_dropdown_selected(&bar.dd_field) == F_RESULT, "the arrows chose Result");
    utest_check(bar.dd_rel.list.count == 2, "an ENUM field offers is and is not only");
    utest_check(uui_filterbar_editing(&bar), "Enter in an open list chose a row, not the filter");
    uitest_key(&win, '\t', 0);
    uitest_key(&win, KEY_ARROW_DOWN, 0);
    uitest_key(&win, KEY_ARROW_DOWN, 0);
    uitest_key(&win, '\n', 0);             // is not
    uitest_key(&win, '\t', 0);
    uitest_key(&win, KEY_ARROW_DOWN, 0);
    uitest_key(&win, KEY_ARROW_DOWN, 0);
    uitest_key(&win, '\n', 0);             // NAME NOT FOUND
    uitest_key(&win, '\n', 0);             // add
    utest_check(filter_is(1, F_RESULT, UUI_FILTER_IS_NOT, "NAME NOT FOUND", 1),
                "Result is not NAME NOT FOUND, chosen from the lists");
    uui_filterbar_take(&bar);

    // Esc cancels; a press outside the editor dismisses it and adds nothing.
    uui_filterbar_edit(&bar, -1);
    click_centre(bar.value.x, bar.value.y, bar.value.w, bar.value.h);
    type("logd");
    uitest_key(&win, 0x1B, 0);
    utest_check(!uui_filterbar_editing(&bar) && uui_filterbar_count(&bar) == 2 && !uui_filterbar_take(&bar),
                "Esc cancels and changes nothing");
    uui_filterbar_edit(&bar, -1);
    uitest_click_at(&win, 600, 390);
    utest_check(!uui_filterbar_editing(&bar) && uui_filterbar_count(&bar) == 2,
                "a click outside the editor dismisses it");
    relayout();
}

static void remove_vs_body(void) {
    int x, y, w, h, part = -1;
    uui_filterbar_rect(&bar, 0, &x, &y, &w, &h);
    int rx = x + w - ugfx_char_h() / 2 - ugfx_px(3);   // the x's centre
    utest_check(uui_filterbar_at(&bar, rx, y + h / 2, &part) == 0 && part == UUI_FB_REMOVE,
                "the x's centre is the x");
    utest_check(uui_filterbar_at(&bar, x + 4, y + h / 2, &part) == 0 && part == UUI_FB_BODY,
                "the pill's left end is its body");
    uitest_click_at(&win, x + w / 3, y + h / 2);
    utest_check(uui_filterbar_editing(&bar) && uui_filterbar_count(&bar) == 2,
                "a click on the body edits, never removes");
    uui_filterbar_cancel_edit(&bar);
    // Pressed on the x, released on the body: nothing.
    uitest_drag_at(&win, rx, y + h / 2, x + 4, y + h / 2, 3);
    utest_check(uui_filterbar_count(&bar) == 2 && !uui_filterbar_editing(&bar),
                "a press dragged off the x removes nothing");
    uitest_click_at(&win, rx, y + h / 2);
    utest_check(uui_filterbar_count(&bar) == 1 && !uui_filterbar_editing(&bar) &&
                filter_is(0, F_RESULT, UUI_FILTER_IS_NOT, "NAME NOT FOUND", 1),
                "a click on the x removes that pill, and opens nothing");
    utest_check(uui_filterbar_take(&bar) == 1, "a removal is a change");
}

static void menu(void) {
    int x, y, w, h;
    uui_filterbar_rect(&bar, 0, &x, &y, &w, &h);
    struct uui_ctxmenu_src src;
    int got = uui_filterbar_ops.context_menu(&bar, x + 4, y + h / 2, &src);
    utest_check(got && src.count == 3 && !strcmp(src.items[0].label, "Disable") &&
                !strcmp(src.items[2].label, "Remove"), "a pill's menu offers Disable and Remove");
    utest_check(src.run(src.w, src.items[0].code) == 1 && !bar.filters[0].enabled &&
                uui_filterbar_take(&bar) == 1, "Disable keeps the pill and turns it off");
    uui_filterbar_ops.context_menu(&bar, x + 4, y + h / 2, &src);
    utest_check(!strcmp(src.items[0].label, "Enable"), "a disabled pill's menu offers Enable");
    utest_check(!uui_filterbar_ops.context_menu(&bar, x + w + 400, y + h / 2, &src),
                "no menu off the pills");
}

static void wrap(void) {
    uui_filterbar_clear(&bar);
    int w, one, many;
    uui_filterbar_set_geometry(&bar, 10, 10, 300, 0);
    uui_filterbar_natural_size(&bar, &w, &one);
    int in_order = 1;
    for (int i = 0; i < 12; i++) {
        char v[32];
        snprintf(v, sizeof v, "process-%d", i);
        in_order &= uui_filterbar_add(&bar, F_PROCESS, UUI_FILTER_CONTAINS, v, 1) == i;
    }
    utest_check(in_order && uui_filterbar_count(&bar) == 12, "filters the app adds land at the end, in order");
    uitest_frame(&win);
    uitest_keep(&win, "wrap");
    uui_filterbar_natural_size(&bar, &w, &many);
    utest_check(many > 2 * one, "twelve pills in 300 px wrap onto several rows: the natural height grows");
    uitest_check_int("the height is what height_for says at that width", many,
                     uui_filterbar_height_for(&bar, 300));
    int x0, y0, x1, y1, ww, hh;
    uui_filterbar_rect(&bar, 0, &x0, &y0, &ww, &hh);
    uui_filterbar_rect(&bar, uui_filterbar_count(&bar), &x1, &y1, &ww, &hh);
    utest_check(y1 > y0 && x1 + ww <= 10 + 300, "+ Add sits on a later row, inside the width");
    utest_check(uui_filterbar_take(&bar) == 0, "the app's own adds park nothing");
    // Given one row's height, the rows past it are neither drawn nor hit.
    uui_filterbar_set_geometry(&bar, 10, 10, 300, one);
    utest_check(uui_filterbar_at(&bar, x1 + 2, y1 + hh / 2, NULL) < 0 &&
                !uui_filterbar_rect(&bar, uui_filterbar_count(&bar), &x1, &y1, &ww, &hh),
                "a row past the height the bar was given is not hit");
    uui_filterbar_set_geometry(&bar, 10, 10, 300, 0);
    utest_check(uui_filterbar_add(&bar, F_RESULT, UUI_FILTER_CONTAINS, "x", 1) < 0 &&
                uui_filterbar_add(&bar, 7, UUI_FILTER_IS, "x", 1) < 0 &&
                uui_filterbar_add(&bar, F_RESULT, UUI_FILTER_IS, "TIMEOUT", 1) < 0,
                "a relation an ENUM does not take, a value not among its choices, and a field "
                "that is not there, are refused");
    utest_check(uui_filterbar_add(&bar, F_RESULT, UUI_FILTER_IS, "access denied", 1) >= 0,
                "an ENUM choice in another case is taken");
    // Removing a pill before the hovered one: the hover follows its pill.
    bar.hovered = 5;
    bar.hover_part = UUI_FB_REMOVE;
    uui_filterbar_remove(&bar, 2);
    utest_check(bar.hovered == 4, "the hover moves down with its pill when one before it goes");
    uui_filterbar_remove(&bar, 4);
    utest_check(bar.hovered == -1, "the hovered pill removed, nothing is hot");
    uui_filterbar_clear(&bar);
    utest_check(uui_filterbar_count(&bar) == 0, "clear empties it");
}

static void semantics(void) {
    uui_filterbar_clear(&bar);
    utest_check(passes("logd", "/x", "SUCCESS"), "no filters: everything matches");

    uui_filterbar_add(&bar, F_PROCESS, UUI_FILTER_IS, "notepad", 1);
    uui_filterbar_add(&bar, F_PROCESS, UUI_FILTER_IS, "fontd", 1);
    utest_check(passes("notepad", "/x", "SUCCESS") && passes("fontd", "/x", "SUCCESS"),
                "two positives on one field: either matches (OR)");
    utest_check(!passes("logd", "/x", "SUCCESS"), "... and a third value matches neither");

    uui_filterbar_add(&bar, F_PATH, UUI_FILTER_BEGINS, "/home", 1);
    utest_check(passes("fontd", "/home/user/a", "SUCCESS") && !passes("fontd", "/etc/a", "SUCCESS"),
                "a positive on another field ANDs in");

    uui_filterbar_add(&bar, F_RESULT, UUI_FILTER_IS_NOT, "SUCCESS", 1);
    utest_check(!passes("fontd", "/home/a", "SUCCESS") && passes("fontd", "/home/a", "NAME NOT FOUND"),
                "a negative ANDs: Result is not SUCCESS");
    uui_filterbar_add(&bar, F_RESULT, UUI_FILTER_IS_NOT, "ACCESS DENIED", 1);
    utest_check(!passes("fontd", "/home/a", "ACCESS DENIED") && passes("fontd", "/home/a", "NAME NOT FOUND"),
                "two negatives on one field AND too -- neither may hold");

    uui_filterbar_clear(&bar);
    uui_filterbar_add(&bar, F_PROCESS, UUI_FILTER_IS, "NotePad", 1);
    uui_filterbar_add(&bar, F_PATH, UUI_FILTER_CONTAINS, "HOME", 1);
    uui_filterbar_add(&bar, F_PATH, UUI_FILTER_EXCLUDES, ".CONFIG", 1);
    utest_check(passes("notepad", "/home/user/todo.txt", "SUCCESS"), "ASCII case is ignored: is, contains");
    utest_check(!passes("notepad", "/Home/user/.config/x", "SUCCESS"), "... and excludes");

    uui_filterbar_clear(&bar);
    uui_filterbar_add(&bar, F_PATH, UUI_FILTER_ENDS, ".conf", 1);
    utest_check(passes("a", "/etc/NOTEPAD.CONF", "") && !passes("a", "/etc/notepad.conf.bak", "") &&
                !passes("a", "conf", ""), "ends with");
    uui_filterbar_add(&bar, F_PATH, UUI_FILTER_BEGINS, "/tmp", 1);
    utest_check(passes("a", "/tmp/x", "") && passes("a", "/etc/a.conf", "") && !passes("a", "/etc/x", ""),
                "begins with ORs with ends with on the same field");
    utest_check(passes("a", NULL, "") == 0, "a field the row has no value for is empty text");

    // Disabled filters are kept but not applied.
    uui_filterbar_clear(&bar);
    uui_filterbar_add(&bar, F_PROCESS, UUI_FILTER_IS, "notepad", 0);
    uui_filterbar_add(&bar, F_RESULT, UUI_FILTER_IS_NOT, "SUCCESS", 0);
    utest_check(passes("logd", "/x", "SUCCESS"), "disabled filters match everything");
    uui_filterbar_set_enabled(&bar, 0, 1);
    utest_check(!passes("logd", "/x", "SUCCESS") && passes("notepad", "/x", "SUCCESS"),
                "enabled again, it applies; the other stays off");
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    uitest_begin("filterbar", "uui_filterbar");

    utest_check(uui_filterbar_init(&bar, FIELDS, 3) == 0, "init");
    uui_filterbar_set_bounds(&bar, 640, 400);
    items[0] = (struct uui_item){ .ops = &uui_filterbar_ops, .widget = &bar, .id = 1, .name = "filters" };
    uui_filterbar_set_geometry(&bar, 10, 10, 600, 30);
    uitest_window(&win, items, 1, NULL, 640, 400);
    relayout();
    utest_check(uui_filterbar_count(&bar) == 0, "it starts with no filters");

    editing_flow();
    remove_vs_body();
    menu();
    wrap();
    semantics();

    // Drawn: a disabled pill's darkest ink is lighter than an enabled one's.
    uui_filterbar_clear(&bar);
    uui_filterbar_add(&bar, F_PROCESS, UUI_FILTER_IS, "notepad", 1);
    relayout();
    uitest_keep(&win, "pills");
    int on = darkest_in_pill(0);
    uui_filterbar_set_enabled(&bar, 0, 0);
    uitest_frame(&win);
    uitest_keep(&win, "disabled");
    int off = darkest_in_pill(0);
    char d[64];
    snprintf(d, sizeof d, "darkest %d enabled, %d disabled", on, off);
    utest_check_detail(on < 80 && off > on + 40, "a disabled pill is drawn muted", d);

    uui_filterbar_free(&bar);
    uitest_window_free(&win);
    return uitest_end();
}
