// uitest-app: userland/apps/apps/themeedit
//
// The Theme Editor's own main, headless on the host: its three pages, and
// the Parts page's edits followed into the FILE it saves -- what the window
// shows proves only that it can draw what it was just told.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uitest_app.h"
#include "keyboard.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/utheme_file.h"
#include "ui/uui_msgbox.h"

static size_t g_mark;
static char g_file[32768], g_path[UTHEME_PATH_MAX];

static int said(const char *what) {
    char line[256], needle[128];
    snprintf(needle, sizeof needle, "themeedit: %s", what);
    return uitest_log_find(g_mark, needle, line, sizeof line) && !strcmp(strstr(line, needle), needle);
}

// Row `i` of the list, from its top.
static void click_row(int i) {
    int x, y, w, h;
    if (!uitest_app_widget("roles", &x, &y, &w, &h)) return;
    int rh = ugfx_char_h() + utheme_pad();
    uitest_app_click_at(x + w / 3, y + i * rh + rh / 2);
}

// Up the page's list from its last row to the one called `text`.
static int select_row(const char *text) {
    char want[96];
    snprintf(want, sizeof want, "selected %s", text);
    click_row(2);                                // the keys are the list's, not a field's
    for (int i = 0; i < 80; i++) uitest_app_key(KEY_ARROW_DOWN, 0);
    for (int i = 0; i < 80; i++) {
        g_mark = uitest_log_mark();
        uitest_app_key(KEY_ARROW_UP, 0);
        if (said(want)) return 1;
    }
    utest_checkf(0, "the list has a row called %s", text);
    return 0;
}

static void page(int i) {
    int x, y, w, h;
    if (uitest_app_widget("page", &x, &y, &w, &h)) uitest_app_click_at(x + w * (2 * i + 1) / 6, y + h / 2);
}

// The colour window's: the widget map is the main window's alone.
static void click_ask(const char *name) {
    char line[256], needle[64];
    int x, y, w, h;
    snprintf(needle, sizeof needle, "colourask: layout %s ", name);
    if (uitest_log_find(0, needle, line, sizeof line) &&
        sscanf(strstr(line, needle) + strlen(needle), "%d %d %d %d", &x, &y, &w, &h) == 4)
        uitest_app_click_at(x + w / 2, y + h / 2);
    else utest_checkf(0, "the colour window has %s", name);
}

// Its colour by name: item `i` of the list, by the keys.
static void choose(int i) {
    click_ask("colourask_from");
    uitest_app_key(KEY_HOME, 0);
    while (i-- > 0) uitest_app_key(KEY_ARROW_DOWN, 0);
    uitest_app_key('\n', 0);
}

static void number(const char *name, const char *digits) {
    int x, y, w, h;
    if (!uitest_app_widget(name, &x, &y, &w, &h)) return;
    uitest_app_click_at(x + 6, y + h / 2);
    uitest_app_key('a' & 0x1F, KEY_MOD_CTRL);
    uitest_app_type(digits);
}

static const char *saved(void) {
    if (!uitest_read_file(g_path, g_file, sizeof g_file)) g_file[0] = '\0';
    return g_file;
}
static void save(void) { uitest_app_key('s' & 0x1F, KEY_MOD_CTRL); }
static int changed(void) { return strchr(uitest_app_title(), '*') != NULL; }

static void line(const char *text) {
    uitest_app_click("line");
    uitest_app_key('a' & 0x1F, KEY_MOD_CTRL);
    uitest_app_type(text);
}

// Card `i` of a row of `n`.
static void card(int i, int n) {
    int x, y, w, h;
    if (uitest_app_widget("states", &x, &y, &w, &h)) uitest_app_click_at(x + w * (2 * i + 1) / (2 * n), y + 20);
}

static int g_asked;
static int answer_save(void *ctx, const struct uui_msgbox *m) { (void)ctx; g_asked++; return m->buttons[0].code; }

static void revert(void) {      // on the toolbar, past the three wider ones
    int x, y, w, h;
    g_mark = uitest_log_mark();
    if (uitest_app_widget("toolbar", &x, &y, &w, &h))
        uitest_app_click_at(x + ugfx_text_width("Save Save as... Apply to the desktop Revert") + ugfx_char_h() * 5, y + h / 2);
    utest_check(said("editing mine (Mine)"), "Revert is clicked");
}

int main(void) {
    uitest_begin("themeedit_app", "the Theme Editor's own main, headless: three pages, layers and sizes into the file");
    uitest_setting("desktop.layout_log", "on");
    setenv("XDG_CONFIG_HOME", "/home/user/.config", 1);
    utest_check(utheme_own_path("mine", g_path, sizeof g_path), "a person has a folder for themes");
    uitest_file(g_path,
                "Name=Mine\n[parts]\nbutton=fill C0C0C0 + bevel FFFFFF 000000 + inset 1 line 808080\n"
                "button.pressed=fill 404040\nheader=fill 111111\nheader.hover=fill 222222\n[metrics]\nscrollbar=16\nscrollbar@125=20\n");
    uitest_app_dialogs(1);
    char *argv[] = { "themeedit", "mine", NULL };
    if (!uitest_app_start(2, argv)) return uitest_end();
    utest_checkf(!strcmp(uitest_app_title(), "Mine - Theme Editor"), "it opens the theme named (%s)", uitest_app_title());
    utest_checkf(uitest_app_h() <= 672, "the window is no taller than a 720-line screen has room for (%d)", uitest_app_h());
    uitest_app_keep("colours");

    page(1);
    click_row(1);
    uitest_app_keep("frame");
    utest_check(uitest_app_has_widget("caption_buttons"), "Frame has the frame's choices");
    page(2);
    click_row(1);
    uitest_app_keep("parts");
    utest_check(uitest_app_has_widget("layers") && uitest_app_has_widget("enlarged"), "Parts has a layer list and the part enlarged");
    utest_check(!changed(), "looking changes nothing");

    // --- a layer -------------------------------------------------------------
    select_row("Button");
    uitest_app_keep("button");
    number("inset", "3");
    save();
    utest_checkf(strstr(saved(), "button=fill C0C0C0 + bevel FFFFFF 000000 + inset 3 line 808080\n") != 0,
                 "a number still being typed is in the file Save writes");
    utest_check(!changed(), "...and the theme is as saved");
    uitest_app_click("addlayer");
    utest_check(changed(), "a layer added changes the theme");
    uitest_app_click("removelayer");
    utest_check(!changed(), "...and taken out again it is as it was");
    int x, y, w, h;
    g_mark = uitest_log_mark();
    if (uitest_app_widget("layers", &x, &y, &w, &h)) {
        uitest_app_click_at(x + w / 3, y + 8);
        uitest_app_key(KEY_ARROW_DOWN, KEY_MOD_ALT);
    }
    utest_check(!said("selected Default button"), "a key the layers used is not the list's as well");
    save();
    utest_check(strstr(saved(), "button=fill C0C0C0 + inset 3 line 808080 + bevel FFFFFF 000000\n") != 0,
                "Alt+Down puts the top layer under the next");
    uitest_app_click("line");
    uitest_app_key('a' & 0x1F, KEY_MOD_CTRL);
    uitest_app_type("fill 00FF00");
    save();
    utest_check(strstr(saved(), "button=fill 00FF00\n") != 0, "a line typed is the part's");
    uitest_app_type(" + nonsense");
    utest_check(!changed(), "...and one that is none is not taken");
    uitest_app_keep("typed");

    // --- a state ---------------------------------------------------------------
    if (uitest_app_widget("states", &x, &y, &w, &h)) uitest_app_click_at(x + 20, y + 20);
    uitest_app_key(KEY_ARROW_RIGHT, 0);          // the pointer over it
    uitest_app_click("given");
    save();
    utest_check(strstr(saved(), "button.hover=fill 00FF00\n") != 0, "a state given starts as the one that stood in for it");
    uitest_app_click("given");
    utest_check(changed(), "...and is taken away by the same box");
    uitest_app_click("given");
    utest_check(!changed(), "...which puts back what it was");

    // --- a colour ----------------------------------------------------------------
    uitest_app_click("c0");
    uitest_app_window(1);
    uitest_app_keep("colour");
    choose(1);
    click_ask("colourask_ok");
    uitest_app_window(0);
    save();
    utest_check(strstr(saved(), "button.hover=fill face\n") != 0, "a named colour is written by its name");
    uitest_app_click("c0");
    uitest_app_window(1);
    choose(3);
    uitest_app_window(0);
    utest_check(changed(), "a colour is shown before the window is answered");
    uitest_app_window(1);
    click_ask("colourask_cancel");
    uitest_app_window(0);
    utest_check(!changed(), "...and Cancel puts the first one back");

    // --- a size --------------------------------------------------------------------
    select_row("Scroll bar width");
    uitest_app_keep("size");
    uitest_app_click("own125");
    save();
    utest_check(strstr(saved(), "scrollbar=16\n") && !strstr(saved(), "scrollbar@125"), "a scale's own size is given up");
    number("px100", "18");
    uitest_app_key('\n', 0);
    save();
    utest_check(strstr(saved(), "scrollbar=18\n") != 0, "a size is changed");

    // --- what a page left behind is not written into what is loaded -------------------
    number("px100", "24");
    uitest_app_key('\n', 0);
    page(0);
    utest_check(changed(), "a size changed is a change on another page");
    revert();
    utest_check(!changed(), "Revert undoes it");
    click_row(3);
    save();
    utest_check(!changed() && strstr(saved(), "scrollbar=18\n") != 0, "...and the next row clicked does not bring it back");
    page(2);

    // --- revert, and a theme with no parts ---------------------------------------------
    uitest_app_click("own100");
    utest_check(changed(), "a size taken away is a change");
    page(0);
    page(2);
    utest_check(changed(), "...kept while another page is looked at");
    uitest_app_keep("end");
    revert();

    // --- a number typed, and a click that is not on its field ----------------------------
    select_row("Button");
    line("inset 1 line 808080");
    number("inset", "3");
    card(2, 4);
    uitest_app_click("given");
    save();
    utest_check(strstr(saved(), "button=inset 3 line 808080\n") != 0, "a number typed is taken by a click on a state's card");
    utest_check(!strstr(saved(), "button.pressed="), "...and the click is that card's still");

    // --- a list open has chosen nothing ----------------------------------------------------
    card(0, 4);
    line("inset 2 bevel FFFFFF 000000");
    save();
    uitest_app_click("kind");
    for (int i = 0; i < 9; i++) uitest_app_key(KEY_ARROW_DOWN, 0);
    utest_check(!changed(), "the arrows in the open list of layers change none");
    uitest_app_key(0x1B, 0);
    utest_check(!changed(), "...and Esc leaves the one there was");
    uitest_app_click("kind");
    uitest_app_key(KEY_HOME, 0);
    uitest_app_key('\n', 0);
    save();
    utest_check(strstr(saved(), "button=inset 2 fill FFFFFF\n") != 0, "one chosen with Enter is the layer's kind");

    // --- a colour left out --------------------------------------------------------------------
    select_row("Slider thumb");
    if (!strstr(saved(), "slider.thumb=")) uitest_app_click("given");
    line("pointer 111111 222222 333333 444444");
    save();
    utest_check(!changed() && strstr(saved(), "=pointer 111111 222222 333333 444444\n") != 0, "a pointer without its dots");
    uitest_app_click("c4");
    uitest_app_window(1);
    click_ask("colourask_cancel");
    uitest_app_window(0);
    utest_check(!changed(), "the colour it lacks, opened and cancelled, is still left out");
    uitest_app_click("c4");
    uitest_app_window(1);
    choose(1);
    click_ask("colourask_ok");
    uitest_app_window(0);
    save();
    utest_check(strstr(saved(), "444444 face\n") != 0, "...and one chosen is written");
    uitest_app_click("c4");
    uitest_app_window(1);
    choose(2);
    click_ask("colourask_ok");
    uitest_app_window(0);
    save();
    utest_check(strstr(saved(), "444444\n") != 0, "...and None takes it out");

    // --- a state its part does not list, taken away ------------------------------------------------
    select_row("Column title");
    card(1, 2);
    uitest_app_click("given");
    uitest_app_click("given");
    save();
    utest_check(!strstr(saved(), "header.hover=") && !strstr(saved(), "header="),
                "the box shows the state left once the other's card is gone");

    // --- closing on a number ---------------------------------------------------------------------------
    select_row("Button");
    line("inset 2 fill FFFFFF");
    save();
    number("inset", "5");
    uui_msgbox_answer_with(answer_save, NULL);
    int gone = uitest_app_ask_close();
    utest_check(gone && g_asked == 1 && strstr(saved(), "button=inset 5 fill FFFFFF\n") != 0,
                "Save, asked at the close, writes a number still being typed");
    return uitest_end();
}
