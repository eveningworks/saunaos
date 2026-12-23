// uitest-app: userland/apps/apps/notepad
//
// NOTEPAD'S MARKDOWN BUTTONS (apps/notepad/np_format.h), each as text in and
// text out: `|` is the caret, `[` and `]` in angle brackets the selection.
// Every edit is also undone, and must give back exactly what was there in
// ONE step -- a button that takes two presses of Ctrl+Z is the usual fault.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "uitest.h"
#include "ui/utext.h"
#include "ui/uui_undo.h"
#include "apps/apps/notepad/np_format.h"

static char g_buf[512];
static unsigned char g_mem[4096];
static struct utext t;
static struct uui_undo u;

// "a <b> c" selects b; "a| b" puts the caret after a.
static void set(const char *s) {
    int from = -1, at = -1;
    utext_init_buf(&t, g_buf, sizeof g_buf);
    for (; *s; s++) {
        if (*s == '<') from = t.count;
        else if (*s == '|' || *s == '>') at = t.count;
        else utext_putc(&t, *s);
    }
    uui_undo_init(&u, g_mem, sizeof g_mem);
    t.ed.undo = &u;
    t.ed.cursor = at < 0 ? t.count : at;
    if (from >= 0) { t.ed.sel_anchor = from; t.ed.sel_active = 1; }
}

static const char *show(void) {
    static char out[600];
    int s = -1, e = -1, n = 0;
    if (utext_sel_present(&t)) utext_sel_range(&t, &s, &e);
    for (int i = 0; i <= t.count; i++) {
        if (i == s) out[n++] = '<';
        if (i == e) out[n++] = '>';
        if (s < 0 && i == t.ed.cursor) out[n++] = '|';
        if (i < t.count) out[n++] = t.buf[i];
    }
    out[n] = '\0';
    return out;
}

static void does(int what, const char *before, const char *after) {
    static const char *const NAME[NP_FMT_COUNT] = { "text", "h1", "h2", "h3", "list", "bold", "italic", "strike", "code", "link" };
    char was[512];
    set(before);
    int n = t.count, room = np_format_room(&t);
    memcpy(was, t.buf, (size_t)n);
    np_format(&t, what);
    utest_checkf(!strcmp(show(), after), "%s: \"%s\" -> \"%s\" (got \"%s\")", NAME[what], before, after, show());
    utest_checkf(t.count - n <= room, "...in the room it asked for (%d of %d)", t.count - n, room);
    utext_undo(&t);
    utest_checkf(t.count == n && !memcmp(t.buf, was, (size_t)n), "...and one undo takes it back (\"%.*s\")", t.count, t.buf);
}

int main(void) {
    uitest_begin("npformat", "Notepad's Markdown buttons");
    does(NP_FMT_BOLD, "a <big> c", "a **<big>** c");
    does(NP_FMT_BOLD, "a **<big>** c", "a <big> c");
    does(NP_FMT_BOLD, "a <**big**> c", "a <big> c");
    does(NP_FMT_BOLD, "a< big >c", "a **<big>** c");
    does(NP_FMT_BOLD, "rye br|ead", "rye **br|ead**");
    does(NP_FMT_BOLD, "rye **br|ead**", "rye br|ead");
    does(NP_FMT_BOLD, "a | b", "a **|** b");
    does(NP_FMT_BOLD, "a **|** b", "a | b");
    does(NP_FMT_ITALIC, "a **<b>** c", "a ***<b>*** c");
    does(NP_FMT_ITALIC, "a ***<b>*** c", "a **<b>** c");
    does(NP_FMT_ITALIC, "a *<b>* c", "a <b> c");
    does(NP_FMT_ITALIC, "a <**big**> c", "a *<**big**>* c");
    does(NP_FMT_ITALIC, "a <*big*> c", "a <big> c");
    does(NP_FMT_ITALIC, "a <***big***> c", "a <**big**> c");
    does(NP_FMT_STRIKE, "<old> new", "~~<old>~~ new");
    does(NP_FMT_CODE, "run l|s now", "run `l|s` now");
    does(NP_FMT_CODE, "run `l|s` now", "run l|s now");
    does(NP_FMT_LINK, "see <the page>.", "see [the page](<url>).");
    does(NP_FMT_LINK, "see |", "see [text](<url>)");
    does(NP_FMT_H1, "one\nt|wo\nthree", "one\n# t|wo\nthree");
    does(NP_FMT_H2, "# t|wo", "## t|wo");
    does(NP_FMT_H2, "## t|wo", "t|wo");
    does(NP_FMT_TEXT, "### t|wo", "t|wo");
    does(NP_FMT_TEXT, "#tag| x", "#tag| x");
    does(NP_FMT_H3, "|", "### |");
    does(NP_FMT_LIST, "a\n<milk\n\nbread\n>b", "a\n<- milk\n\n- bread>\nb");
    does(NP_FMT_LIST, "a\n<- milk\n\n- bread>\nb", "a\n<milk\n\nbread>\nb");
    does(NP_FMT_LIST, "<- milk\nbread>", "<- milk\n- bread>");
    does(NP_FMT_LIST, "|", "- |");
    // A CRLF file: its blank line holds a '\r' and is blank all the same.
    does(NP_FMT_LIST, "<milk\r\n\r\nbread>", "<- milk\r\n\r\n- bread>");
    does(NP_FMT_LIST, "<- milk\r\n\r\n- bread>", "<milk\r\n\r\nbread>");
    does(NP_FMT_H1, "<a\r\n\r\nb>", "<# a\r\n\r\n# b>");

    set("x\n### y|\nz");
    uitest_check_int("the caret's line is a level 3 heading", np_heading(&t), 3);
    set("####### y|");
    uitest_check_int("seven marks are no heading", np_heading(&t), 0);
    return uitest_end();
}
