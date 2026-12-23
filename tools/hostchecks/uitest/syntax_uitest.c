// COLOURED TEXT (base/usyntax.h) over the two shipped definitions: each
// line's styles written out by hand beside it, a letter a byte, so what a
// reader would call a string or a heading is the oracle. Then what a
// scanner gets wrong: a state carried over lines, a definition with a
// mistake in it, and the text widget's index of states after an edit
// against a scan from the top.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uitest.h"
#include "base/usyntax.h"
#include "ui/utext.h"

static struct usyntax *load(const char *path) {
    static char buf[8192], err[64];
    int got = uitest_read_file(path, buf, sizeof buf);
    struct usyntax *s = got ? usyntax_parse(buf, (int)strlen(buf), err, sizeof err) : NULL;
    utest_checkf(s != NULL, "%s is read (%s)", path, got ? err : "no file");
    return s;
}

// text keyword string comment number preproc heading bold italic code link bullet quote mark
static const char LETTER[] = ".ksc#phbi`lo>m";

static int line_is(const struct usyntax *s, const char *text, const char *want, int state) {
    char got[256];
    int n = (int)strlen(text), i = 0;
    struct usyn_scan sc;
    usyntax_begin(&sc, 0, n, state);
    while (sc.pos < sc.end) {
        int from = sc.pos, style = usyntax_next(s, text, &sc);
        if (sc.pos <= from) break;   // no progress
        for (; i < sc.pos; i++) got[i] = text[i] == ' ' ? ' ' : LETTER[style];
    }
    got[i] = '\0';
    utest_checkf(!strcmp(got, want), "%s: |%s|\n        want |%s|\n        got  |%s|", usyntax_name(s), text, want, got);
    return sc.state;
}

static void c_lines(const struct usyntax *c) {
    line_is(c, "static int o_append, n = 0x1F;", "kkkkkk kkk ......... . . ####.", 0);
    line_is(c, "#include \"base/uargs.h\"",        "pppppppp ssssssssssssss", 0);
    line_is(c, "  #  define X 1 // one",          "  p  pppppp . # cc ccc", 0);
    line_is(c, "s = \"a \\\" b\"; // \"no\"",      ". . ss ss ss. cc cccc", 0);
    line_is(c, "c = '\\'';",                       ". . ssss.", 0);
    line_is(c, "a / b * int_t(3.5f)",              ". . . . ......####.", 0);
    line_is(c, "x = \"open",                       ". . sssss", 0);
    line_is(c, "f(/* a */ if)",                    "..cc c cc kk.", 0);
    line_is(c, "\xc3\xa4int int",                  "..... kkk", 0);
    int st = line_is(c, "a; /* int",               ".. cc ccc", 0);
    utest_check(st != 0, "a comment left open is a state");
    utest_check(line_is(c, "still \"int\" //",     "ccccc ccccc cc", st) == st, "...that lasts over a whole line");
    utest_check(line_is(c, "end */ int",           "ccc cc kkk", st) == 0, "...and ends where it closes");
}

static void md_lines(const struct usyntax *m) {
    line_is(m, "## The shape",            "mm hhh hhhhh", 0);
    line_is(m, "#hash is no heading",     "..... .. .. .......", 0);
    line_is(m, "**Category:** Getting",   "bbbbbbbbbbbbb .......", 0);
    line_is(m, "- `kernel` -- what",      "o ```````` .. ....", 0);
    line_is(m, "a *word* and _one_",      ". iiiiii ... iiiii", 0);
    line_is(m, "SYS_NET_X and 2 * 3 * 4", "......... ... . . . . .", 0);
    line_is(m, "* item *x*",              "o .... iii", 0);
    line_is(m, "**open and [t](u)",       "...... ... llll..", 0);
    line_is(m, "\\*not\\* *a\\*b*",    "....... iiiiii", 0);
    line_is(m, "> said",                  "> >>>>", 0);
    int st = line_is(m, "```c",           "````", 0);
    utest_check(line_is(m, "# not a heading", "` ``` ` ```````", st) == st, "a fence runs on, whatever is in it");
    utest_check(line_is(m, "```",         "```", st) == 0, "...and closes on a line of its own");
}

static void py_lines(const struct usyntax *p) {
    line_is(p, "def f(x): return None  # why",  "kkk ..... kkkkkk kkkk  c ccc", 0);
    line_is(p, "@wraps(f)",                     "pppppp...", 0);
    line_is(p, "a = b @ c",                     ". . . . .", 0);
    line_is(p, "s = 'it\\'s' + \"#\" + 1.5",  ". . sssssss . sss . ###", 0);
    int st = line_is(p, "x = \"\"\"doc 'n",     ". . ssssss ss", 0);
    utest_check(st && line_is(p, "class \"a\" # b", "sssss sss s s", st) == st, "a docstring runs on over lines");
    utest_check(line_is(p, "end\"\"\" if",      "ssssss kk", st) == 0, "...and ends at its three quotes");
    line_is(p, "\"\"\"one\"\"\" or \"\"",     "sssssssss kk ss", 0);
}

static void sh_lines(const struct usyntax *s) {
    line_is(s, "if [ $# -gt 0 ]; then",         "kk . pp ... # .. kkkk", 0);
    line_is(s, "a#b $x ${y#z}w # note",         "... pp pppppp. c cccc", 0);
    line_is(s, "do-it --if \"$HOME\" 'a b'",    "..... .... sssssss ss ss", 0);
    line_is(s, "echo it\\'s \\\"x",             "kkkk ..... ...", 0);
    int st = line_is(s, "awk '{ print",         "... ss sssss", 0);
    utest_check(st && line_is(s, "}' if",       "ss kk", st) == 0, "a quoted awk program runs on over lines and ends");
}

static void json_lines(const struct usyntax *j) {
    line_is(j, "{\"a b\": \"x\", \"c\": -1.5}",  ".kk kkk sss. kkkk .###.", 0);
    line_is(j, "[\"x\", \"y\", true, null]",     ".sss. sss. ####. ####.", 0);
    line_is(j, "\"k\\\":\": \"v: w\"",           "kkkkkkk sss ss", 0);
    line_is(j, "\"https://a.b\": 0",             "kkkkkkkkkkkkkk #", 0);
}

static void conf_lines(const struct usyntax *c) {
    line_is(c, "# Name=x",                      "c cccccc", 0);
    line_is(c, "[animation_speed]",             "hhhhhhhhhhhhhhhhh", 0);
    line_is(c, "Name=A [b] = \"c\" # d 12",     "kkkk.. ... . ... . . ##", 0);
    line_is(c, "  File =/etc/x.conf",           "  kkkk ............", 0);
    line_is(c, "no equals here",                ".. ...... ....", 0);
    line_is(c, "=x",                            "..", 0);
}

static const struct { const char *file, *name, *path; void (*lines)(const struct usyntax *); } MORE[] = {
    { "/usr/share/syntax/python.syntax",   "Python",   "/a/tool.py",       py_lines },
    { "/usr/share/syntax/shell.syntax",    "Shell",    "/home/u/.profile", sh_lines },
    { "/usr/share/syntax/json.syntax",     "JSON",     "x.json",           json_lines },
    { "/usr/share/syntax/settings.syntax", "Settings", "/etc/login.conf",  conf_lines },
};

static void more_languages(void) {
    for (int i = 0; i < (int)(sizeof MORE / sizeof MORE[0]); i++) {
        struct usyntax *s = load(MORE[i].file);
        if (!s) continue;
        MORE[i].lines(s);
        const struct usyntax *got = usyntax_for(MORE[i].path);
        utest_checkf(got && !strcmp(usyntax_name(got), MORE[i].name), "%s is %s", MORE[i].path, MORE[i].name);
        usyntax_free(s);
    }
}

static void refused(const char *text, const char *why) {
    char err[64] = "";
    struct usyntax *s = usyntax_parse(text, (int)strlen(text), err, sizeof err);
    utest_checkf(!s && !strcmp(err, why), "refused: \"%s\" (want \"%s\", got \"%s\")", text, why, s ? "read" : err);
    usyntax_free(s);
}

// Every line's state asked after an edit, against a scan from the top. The
// index is asked for by drawing, so a one-row view is drawn at each line.
static void index_after_edits(const struct usyntax *c) {
    enum { CAP = 400000 };
    char *buf = malloc(CAP);
    static struct utext t;
    struct uitest_win win;
    static struct uui_item none[1];
    uitest_window(&win, none, 0, 0, 200, 60);
    utext_init_buf(&t, buf, CAP);
    t.syntax = c;
    char line[64];
    for (int i = 0; i < 6000; i++) {
        int n = snprintf(line, sizeof line, i % 97 == 5 ? "/* note %d\n" : i % 97 == 9 ? "end */ int a%d;\n" : "int v%d = \"s\";\n", i);
        utext_insert_text(&t, line, n);
    }
    int wrong = 0;
    unsigned seed = 7;
    for (int round = 0; round < 40; round++) {
        seed = seed * 1103515245u + 12345u;
        int at = utext_line_index(&t, (int)((seed >> 8) % 6000));
        t.ed.cursor = at;
        utext_sel_clear(&t);
        if (round % 3 == 2) { t.ed.sel_anchor = at; t.ed.cursor = at + 40; t.ed.sel_active = 1; utext_sel_delete(&t); }
        else utext_insert_text(&t, round % 3 ? "*/" : "/*", 2);
        for (int k = 0; k < 6; k++) {
            seed = seed * 1103515245u + 12345u;
            int ls = utext_line_index(&t, (int)((seed >> 8) % 5900)), state = 0;
            for (int i = 0; i < ls;) {
                int e = i;
                while (e < t.count && t.buf[e] != '\n') e++;
                state = usyntax_line_state(c, t.buf, i, e, state);
                i = e + 1;
            }
            utext_scroll_index_to_top(&t, 200, 60, ls);
            utext_draw(&t, &win.surface, 0, 0, 200, 60, 0, 0xFFFFFF, 0xCCCCCC, 0);
            for (int j = 0; j < t.syn.n; j++) {   // whatever the index now holds is right
                if (t.syn.idx[j] != ls) continue;
                if (t.syn.state[j] != state) wrong++;
            }
            // ...and the last entry at or before it leads here.
            int j = t.syn.n - 1;
            while (j > 0 && t.syn.idx[j] > ls) j--;
            int st = t.syn.state[j];
            for (int i = t.syn.idx[j]; i < ls;) {
                int e = i;
                while (e < t.count && t.buf[e] != '\n') e++;
                st = usyntax_line_state(c, t.buf, i, e, st);
                i = e + 1;
            }
            wrong += st != state;
        }
    }
    uitest_check_int("240 lines after 40 edits: the index agrees with a scan from the top", wrong, 0);
    utest_checkf(t.syn.n > 10, "...and it did hold states (%d)", t.syn.n);
    uitest_window_free(&win);
    free(buf);
}

int main(void) {
    uitest_begin("syntax", "coloured text: the shipped languages, line by line");
    struct usyntax *c = load("/usr/share/syntax/c.syntax"), *m = load("/usr/share/syntax/markdown.syntax");
    if (c && m) {
        c_lines(c);
        md_lines(m);
        const struct usyntax *h = usyntax_for("/a/b.c/x.H"), *r = usyntax_for("README.md");
        utest_check(h && !strcmp(usyntax_name(h), "C"), "x.H is C, by its ending and in any case");
        utest_check(r && !strcmp(usyntax_name(r), "Markdown"), "README.md is Markdown");
        utest_check(!usyntax_for("/a.c/notes") && !usyntax_for("x.xyz") && !usyntax_for(""), "notes, x.xyz and no name are nothing");
        index_after_edits(c);
    }
    more_languages();
    refused("name X\nline shout \"//\"\n", "line 2: no such style");
    refused("name X\nspan string \"a\n", "line 2: a token is missing");
    refused("name X\nspan string \"a\" \"b\" sideways\n", "line 2: no such word after the tokens");
    refused("files .x\n", "line 0: it has no name");
    refused("name X\ncolour red\n", "line 2: no such line");
    usyntax_free(c);
    usyntax_free(m);
    return uitest_end();
}
