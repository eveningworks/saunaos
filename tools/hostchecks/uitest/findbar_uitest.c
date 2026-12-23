// THE FIND BAR'S REPLACE (ui/uui_findbar.h, can_replace), by its buttons and
// its keys -- and a bar that did not ask for it, which must have none of it:
// the Terminal, the Browser and the Hex Viewer use the same widget.
#include <stdint.h>
#include <string.h>

#include "uitest.h"
#include "keyboard.h"
#include "ui/uui_findbar.h"
#include "ui/uui_widget.h"

static struct uui_findbar f;
static struct uui_item g_items[] = { { .ops = &uui_findbar_ops, .widget = &f, .id = 1, .name = "find" } };
static struct uitest_win win;

static void lay(void) {
    int w, h;
    uui_findbar_natural_size(&f, &w, &h);
    uui_findbar_set_geometry(&f, 10, 10, 440, h);
    uitest_frame(&win);
}

static int press(int which) {
    int x, y, w, h;
    if (!uui_findbar_button_rect(&f, which, &x, &y, &w, &h)) return -1;
    uitest_click_at(&win, x + w / 2, y + h / 2);
    int e = uui_findbar_take(&f);
    lay();
    return e;
}

static void type(const char *s) { for (; *s; s++) uui_findbar_key(&f, *s, 0); }

int main(void) {
    uitest_begin("findbar", "the find bar's Replace");
    uitest_window(&win, g_items, 1, 0, 460, 140);
    int x, y, w, h, h1, h2;

    uui_findbar_init(&f);
    lay();
    h1 = f.h;
    int none = 0;
    for (int i = UUI_FB_CASE; i < UUI_FB_BUTTONS; i++) none += uui_findbar_button_rect(&f, i, &x, &y, &w, &h);
    uitest_check_int("a bar that did not ask has none of Replace's buttons", none, 0);
    uui_findbar_show_replace(&f, 1);
    uitest_check_int("...and cannot be opened to them", f.replacing, 0);

    uui_findbar_init(&f);
    f.can_replace = 1;
    lay();
    uitest_check_int("asked for, it is as tall as before until opened", f.h, h1);
    uitest_check_int("the chevron opens the second row", press(UUI_FB_MORE), UUI_FIND_LAID_OUT);
    h2 = f.h;
    utest_checkf(f.replacing && h2 > h1 + 10, "...and the bar grows for it (%d -> %d)", h1, h2);

    // Nothing drawn or clickable overlaps or leaves the bar.
    int bad = 0, r[UUI_FB_BUTTONS + 2][4];
    for (int i = 0; i < UUI_FB_BUTTONS; i++) uui_findbar_button_rect(&f, i, &r[i][0], &r[i][1], &r[i][2], &r[i][3]);
    int *a = r[UUI_FB_BUTTONS], *b = r[UUI_FB_BUTTONS + 1];
    a[0] = f.field.x; a[1] = f.field.y; a[2] = f.field.w; a[3] = f.field.h;
    b[0] = f.with.x; b[1] = f.with.y; b[2] = f.with.w; b[3] = f.with.h;
    for (int i = 0; i < UUI_FB_BUTTONS + 2; i++) {
        bad += r[i][0] < f.x || r[i][1] < f.y || r[i][0] + r[i][2] > f.x + f.w || r[i][1] + r[i][3] > f.y + f.h;
        for (int j = 0; j < i; j++)
            bad += r[i][0] < r[j][0] + r[j][2] && r[j][0] < r[i][0] + r[i][2] &&
                   r[i][1] < r[j][1] + r[j][3] && r[j][1] < r[i][1] + r[i][3];
    }
    uitest_check_int("nine parts, none over another or past the edge", bad, 0);
    uitest_check_int("the two fields start on one line", f.with.x, f.field.x);

    uui_findbar_activate(&f);
    type("old");
    uitest_check_int("typing in the first field asks for a search", uui_findbar_take(&f), UUI_FIND_CHANGED);
    uitest_check_int("with no match Replace is dead", press(UUI_FB_ONE), UUI_FIND_NONE);
    f.matches = 3;
    f.current = 1;
    uui_findbar_key(&f, '\t', 0);
    utest_check(f.with.active && !f.field.active && uui_findbar_active(&f), "Tab goes to the replacement");
    type("new");
    uitest_check_int("typing there asks for nothing", uui_findbar_take(&f), UUI_FIND_NONE);
    utest_check(!strcmp(uui_findbar_with(&f), "new") && !strcmp(uui_findbar_query(&f), "old"), "...and each field has its own text");
    uui_findbar_key(&f, '\n', 0);
    uitest_check_int("Enter there replaces", uui_findbar_take(&f), UUI_FIND_REPLACE);
    uui_findbar_key(&f, '\n', KEY_MOD_ALT);
    uitest_check_int("Alt+Enter replaces all", uui_findbar_take(&f), UUI_FIND_REPLACE_ALL);
    uitest_check_int("Replace, clicked", press(UUI_FB_ONE), UUI_FIND_REPLACE);
    uitest_check_int("Replace all, clicked", press(UUI_FB_ALL), UUI_FIND_REPLACE_ALL);
    uitest_check_int("Aa asks for the search again", press(UUI_FB_CASE), UUI_FIND_CHANGED);
    uitest_check_int("...with the case counting", f.match_case, 1);
    uui_findbar_key(&f, '\t', 0);
    uui_findbar_key(&f, '\n', KEY_MOD_SHIFT);
    uitest_check_int("back in the first field Shift+Enter is still previous", uui_findbar_take(&f), UUI_FIND_PREV);

    uui_findbar_key(&f, '\t', 0);
    press(UUI_FB_MORE);
    utest_check(!f.replacing && f.field.active && !f.with.active, "closed, the keys go back to the first field");
    uitest_check_int("...and the bar to its height", f.h, h1);
    uitest_window_free(&win);
    return uitest_end();
}
