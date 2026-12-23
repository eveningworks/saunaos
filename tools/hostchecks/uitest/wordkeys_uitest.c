// Ctrl+Backspace and Ctrl+Delete delete a word (ui/uui_edit.c's word_edge()),
// Ctrl+Left and Ctrl+Right move by one -- in a field and in the multi-line
// text -- and the keys every window with tabs takes (uui_tabs_key_step()).
//
// What a broken version would still pass, and what stops it: one that deletes
// to the line's end passes on one word, so every line has text past the word;
// one that eats a line break with the word passes on one line, so a break is
// beside the caret; one that deletes by word in a password shows where its
// words are, so a masked field must lose the whole side; one that is several
// steps of the history passes every text check, so one undo must bring it back;
// a Ctrl+Right that stops at the word's END passes on a word with no blank
// after it, so every one has two; one that collapses a selection as a plain
// arrow does passes with none, so one is standing.
#include <stdlib.h>
#include <string.h>
#include "keyboard.h"
#include "ui/uui_tabs.h"
#include "ui/uui_textbox.h"
#include "ui/utext.h"
#include "uitest.h"

// `text` with the caret where its '|' is, after `key` with Ctrl: `want`, caret and all.
static void in_text(const char *text, int key, const char *want) {
    static char buf[256];
    static struct utext t;
    memset(&t, 0, sizeof t);
    utext_init_buf(&t, buf, sizeof buf);
    const char *bar = strchr(text, '|');
    int at = (int)(bar - text);
    utext_insert_text(&t, text, at);
    utext_insert_text(&t, bar + 1, (int)strlen(bar + 1));
    t.ed.cursor = at;
    int took = utext_key(&t, key, KEY_MOD_CTRL);
    char got[256];
    memcpy(got, t.buf, (size_t)t.ed.cursor);
    got[t.ed.cursor] = '|';
    memcpy(got + t.ed.cursor + 1, t.buf + t.ed.cursor, (size_t)(t.count - t.ed.cursor));
    got[t.count + 1] = '\0';
    utest_checkf(took && !strcmp(got, want), "Ctrl+%s in \"%s\": \"%s\" (want \"%s\")",
                 key == '\b' ? "Backspace" : "Delete", text, got, want);
}

static void in_field(void) {
    static struct uui_textbox f;
    uui_textbox_init(&f, "");
    f.active = 1;
    uui_textbox_insert(&f, "make iso now");
    uui_textbox_key_mods(&f, '\b', KEY_MOD_CTRL);
    utest_checkf(!strcmp(uui_textbox_text(&f), "make iso "), "a field loses its last word (\"%s\")", uui_textbox_text(&f));
    uui_textbox_key_mods(&f, 0x1A, KEY_MOD_CTRL);
    utest_checkf(!strcmp(uui_textbox_text(&f), "make iso now"), "...and one undo brings all of it back (\"%s\")",
                 uui_textbox_text(&f));
    uui_textbox_key_mods(&f, 'h', KEY_MOD_CTRL);
    utest_checkf(!strcmp(uui_textbox_text(&f), "make iso now"), "Ctrl+H neither types nor deletes (\"%s\")",
                 uui_textbox_text(&f));
    f.masked = 1;
    uui_textbox_key_mods(&f, '\b', KEY_MOD_CTRL);
    utest_checkf(!uui_textbox_text(&f)[0], "a masked field shows no words: all of it goes (\"%s\")", uui_textbox_text(&f));
}

// The caret after `key` with Ctrl, and with Shift the selection's anchor too ('^').
static void moves(const char *text, int key, unsigned shift, const char *want) {
    static char buf[256];
    static struct utext t;
    memset(&t, 0, sizeof t);
    utext_init_buf(&t, buf, sizeof buf);
    int at = -1, anchor = -1;
    for (const char *p = text; *p; p++) {
        if (*p == '|') at = t.count;
        else if (*p == '^') anchor = t.count;
        else utext_insert_text(&t, p, 1);
    }
    t.ed.cursor = at;
    t.ed.sel_active = anchor >= 0;
    t.ed.sel_anchor = anchor >= 0 ? anchor : at;
    int took = utext_key(&t, key, KEY_MOD_CTRL | shift);
    char got[256];
    int n = 0;
    for (int i = 0; i <= t.count; i++) {
        if (uui_edit_has_selection(&t.ed) && i == t.ed.sel_anchor) got[n++] = '^';
        if (i == t.ed.cursor) got[n++] = '|';
        if (i < t.count) got[n++] = t.buf[i];
    }
    got[n] = '\0';
    utest_checkf(took && !strcmp(got, want), "Ctrl+%s%s in \"%s\": \"%s\" (want \"%s\")", shift ? "Shift+" : "",
                 key == KEY_CTRL_ARROW_LEFT ? "Left" : "Right", text, got, want);
}

static void word_motion(void) {
    const int L = KEY_CTRL_ARROW_LEFT, R = KEY_CTRL_ARROW_RIGHT;
    moves("|make  iso now", R, 0, "make  |iso now");
    moves("ma|ke  iso now", R, 0, "make  |iso now");
    moves("make|  iso now", R, 0, "make  |iso now");
    moves("make  iso |now", R, 0, "make  iso now|");
    moves("|a.b  c", R, 0, "a|.b  c");
    moves("|one  \n  two", R, 0, "one  |\n  two");
    moves("one|\n  two", R, 0, "one\n|  two");
    moves("make  iso now|", L, 0, "make  iso |now");
    moves("make  |iso now", L, 0, "|make  iso now");
    moves("make  is|o now", L, 0, "make  |iso now");
    moves("one\n|two", L, 0, "one|\ntwo");
    moves("|one", L, 0, "|one");
    moves("|p\xc3\xa4\xc3\xa4  y\xc3\xb6", R, 0, "p\xc3\xa4\xc3\xa4  |y\xc3\xb6");
    moves("|make  iso", R, KEY_MOD_SHIFT, "^make  |iso");
    moves("make  ^iso | now", R, KEY_MOD_SHIFT, "make  ^iso  |now");
    moves("one ^two| three", L, KEY_MOD_SHIFT, "one |two three");
    moves("^one two| three", L, 0, "one |two three");   // from the caret, not the selection's end
    static struct uui_textbox f;
    uui_textbox_init(&f, "");
    f.active = 1;
    uui_textbox_insert(&f, "make iso now");
    uui_textbox_key_mods(&f, L, KEY_MOD_CTRL);
    uui_textbox_key_mods(&f, 'x', 0);
    utest_checkf(!strcmp(uui_textbox_text(&f), "make iso xnow"), "a field's caret goes to its last word (\"%s\")",
                 uui_textbox_text(&f));
    f.masked = 1;
    uui_textbox_key_mods(&f, L, KEY_MOD_CTRL);
    uui_textbox_key_mods(&f, 'y', 0);
    utest_checkf(!strcmp(uui_textbox_text(&f), "ymake iso xnow"), "a masked field shows no words: to its start (\"%s\")",
                 uui_textbox_text(&f));
}

int main(void) {
    uitest_begin("wordkeys", "words deleted and moved by with Ctrl; the tab keys");
    in_text("one two| three", '\b', "one | three");
    in_text("one two  | three", '\b', "one | three");
    in_text("one tw|o three", '\b', "one |o three");
    in_text("a.b->c| d", '\b', "a.b->| d");
    in_text("a.b->| d", '\b', "a.b| d");
    in_text("one\n|two", '\b', "one|two");
    in_text("one\n  |two", '\b', "one\n|two");
    in_text("|two", '\b', "|two");
    in_text("p\xc3\xa4\xc3\xa4 y\xc3\xb6| x", '\b', "p\xc3\xa4\xc3\xa4 | x");
    in_text("one| two three", KEY_DELETE, "one| three");
    in_text("o|ne two", KEY_DELETE, "o| two");
    in_text("one|\ntwo", KEY_DELETE, "one|two");
    in_text("one|  \ntwo", KEY_DELETE, "one|\ntwo");
    in_field();
    word_motion();

    uitest_check_int("Ctrl+Tab is the next tab", uui_tabs_key_step('\t', KEY_MOD_CTRL), 1);
    uitest_check_int("Ctrl+Shift+Tab the one before", uui_tabs_key_step('\t', KEY_MOD_CTRL | KEY_MOD_SHIFT), -1);
    uitest_check_int("Ctrl+PgDn too", uui_tabs_key_step(KEY_PAGE_DOWN, KEY_MOD_CTRL), 1);
    uitest_check_int("Ctrl+PgUp too", uui_tabs_key_step(KEY_PAGE_UP, KEY_MOD_CTRL), -1);
    uitest_check_int("Tab alone is not", uui_tabs_key_step('\t', 0), 0);
    uitest_check_int("nor Ctrl+I", uui_tabs_key_step('i', KEY_MOD_CTRL), 0);
    return uitest_end();
}
