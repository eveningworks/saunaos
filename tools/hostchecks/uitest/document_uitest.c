// ui/uui_document.h, the document app's chores (docs/design/app-commands-
// design.md, stage 3): the title's spelling, and the close question's three
// answers -- one document's close and the window's, which asks about each
// unsaved document in turn.
//
// THE APP IS IN THIS FILE: two documents in memory, a key per change, and
// the window's close straight to uui_document_close_all(). The harness
// opens no dialog window, so the questions are answered by a script through
// uui_msgbox_answer_with() -- AT ONCE, which the helper is written to take
// as it takes an answer frames later.
#include <stdio.h>
#include <string.h>

#include "uitest_app.h"
#include "ui/uapp.h"
#include "ui/uui_label.h"
#include "ui/uui_msgbox.h"
#include "ui/uui_document.h"
#include "base/ulog.h"

enum { SAVE = 1, DISCARD, CANCEL };   // the question's buttons, left to right

static struct uui_document g_a, g_b;
static int g_fail;                     // the next saves fail
static struct uui_label g_text;
static struct uui_item g_items[1];
static struct uapp *g_app;

static int doc_save(struct uui_document *d, const char *path) {
    if (g_fail) {
        uui_document_set_error(d, "disk full");
        return UUI_DOC_FAILED;
    }
    ulogf("docs: wrote %s\n", path ? path : "(none)");
    return UUI_DOC_DONE;
}

// As a tab's removal: the document is gone, so clean.
static void doc_closed(struct uui_document *d) {
    ulogf("docs: closed %s\n", uui_document_name(d));
    uui_document_set_dirty(d, 0);
}

static const struct uui_document_desc DESC = {
    .app_name = "Docs",
    .save = doc_save,
    .closed = doc_closed,
};

static void on_key(struct uapp *a, int key, unsigned mods) {
    (void)mods;
    switch (key) {
    case '1': uui_document_show(a, &g_a); break;
    case '2': uui_document_show(a, &g_b); break;
    case 'a': uui_document_set_dirty(&g_a, 1); break;
    case 'b': uui_document_set_dirty(&g_b, 1); break;
    case 'f': g_fail = !g_fail; break;
    case 'n': uui_document_set_path(&g_b, "/tmp/docs/b.txt"); break;
    case 'w': uui_document_close(&g_a); break;
    default: break;
    }
}

static void on_open(struct uapp *a) {
    g_app = a;
    uui_document_show(a, &g_a);
}

int uitest_app_main(int argc, char **argv) {
    (void)argc; (void)argv;
    uui_document_init(&g_a, &DESC, NULL);
    uui_document_init(&g_b, &DESC, NULL);
    uui_document_set_path(&g_a, "/tmp/docs/notes.txt");
    uui_label_init(&g_text, "A document");
    g_items[0] = (struct uui_item){ .ops = &uui_label_ops, .widget = &g_text, .name = "text" };
    struct uapp_desc desc = {
        .title = "Docs", .app_id = "docs", .cells_w = 40, .cells_h = 10,
        .widgets = g_items, .widget_count = 1,
        .on_open = on_open, .on_key = on_key, .on_close = uui_document_close_all,
    };
    int r = uapp_run(&desc);
    uui_document_fini(&g_a);
    uui_document_fini(&g_b);
    return r;
}

// --- the script ---------------------------------------------------------------------

static int g_script[8], g_nscript, g_at;
static int g_asked;                    // boxes shown since the last script()
static char g_box[160], g_btns[96];    // the last one's title and message, its buttons

static int answer(void *ctx, const struct uui_msgbox *m) {
    (void)ctx;
    g_asked++;
    snprintf(g_box, sizeof g_box, "%s|%s", m->title ? m->title : "", m->message ? m->message : "");
    g_btns[0] = '\0';
    for (int i = 0; i < m->count; i++) {
        strncat(g_btns, m->buttons[i].label, sizeof g_btns - strlen(g_btns) - 2);
        strncat(g_btns, "|", sizeof g_btns - strlen(g_btns) - 1);
    }
    if (m->count == 1) return m->buttons[0].code;   // a message: OK
    return g_at < g_nscript ? g_script[g_at++] : CANCEL;
}

static void script(int n, const int *codes) {
    for (int i = 0; i < n; i++) g_script[i] = codes[i];
    g_nscript = n;
    g_at = 0;
    g_asked = 0;
}

static int logged(size_t mark, const char *what) {
    char line[160];
    return uitest_log_find(mark, what, line, sizeof line);
}

static void title_is(const char *what, const char *want) {
    const char *t = uitest_app_title();
    char d[160];
    snprintf(d, sizeof d, "title '%s', want '%s'", t ? t : "(none)", want);
    utest_check_detail(t && !strcmp(t, want), what, d);
}

int main(void) {
    uitest_begin("document", "uui_document: the title, and the close question's Save, Don't save and Cancel");
    uui_msgbox_answer_with(answer, NULL);
    char *argv[] = { "docs", NULL };
    if (!uitest_app_start(1, argv)) return uitest_end();

    // --- the title ------------------------------------------------------------------
    title_is("a clean document's title is its name, then the app's", "notes.txt - Docs");
    uitest_app_key('a', 0);
    title_is("unsaved, a * right after the name", "notes.txt* - Docs");
    uitest_app_key('2', 0);
    title_is("the title follows the active document; an unnamed one is Untitled", "Untitled - Docs");
    uitest_app_key('b', 0);
    title_is("...with its own *", "Untitled* - Docs");
    uitest_app_key('n', 0);
    title_is("named, it takes the path's last part", "b.txt* - Docs");
    uitest_app_key('1', 0);

    // --- one document's close: the three answers --------------------------------------
    size_t m = uitest_log_mark();
    script(1, (int[]){ CANCEL });
    uitest_app_key('w', 0);
    uitest_check_int("closing an unsaved document asks once", g_asked, 1);
    utest_check_detail(!strcmp(g_box, "Docs|Save changes to notes.txt?"),
                       "...\"Save changes to notes.txt?\" in a box titled by the app", g_box);
    utest_check_detail(!strcmp(g_btns, "Save|Don't save|Cancel|"), "...with Save, Don't save and Cancel", g_btns);
    utest_check(!logged(m, "docs: closed") && !logged(m, "docs: wrote") && uui_document_dirty(&g_a),
                "Cancel: not closed, not saved, still unsaved");

    m = uitest_log_mark();
    script(1, (int[]){ SAVE });
    uitest_app_key('w', 0);
    utest_check(logged(m, "docs: wrote /tmp/docs/notes.txt") && logged(m, "docs: closed notes.txt"),
                "Save: written to its path, then closed");
    title_is("...and clean", "notes.txt - Docs");

    uitest_app_key('a', 0);
    m = uitest_log_mark();
    script(1, (int[]){ DISCARD });
    uitest_app_key('w', 0);
    utest_check(!logged(m, "docs: wrote") && logged(m, "docs: closed notes.txt"),
                "Don't save: closed without saving");

    // --- the window's close ---------------------------------------------------------------
    // Both unsaved: asked about in turn; Cancel on the SECOND stops the close.
    uitest_app_key('a', 0);
    m = uitest_log_mark();
    script(2, (int[]){ SAVE, CANCEL });
    int gone = uitest_app_ask_close();
    utest_check(!gone, "the window's close with Cancel on the second question keeps the app");
    if (gone) return uitest_end();
    uitest_check_int("...after asking about each unsaved document in turn", g_asked, 2);
    utest_check_detail(!strcmp(g_box, "Docs|Save changes to b.txt?"), "...the second about b.txt", g_box);
    utest_check(logged(m, "docs: wrote /tmp/docs/notes.txt") && !logged(m, "docs: wrote /tmp/docs/b.txt"),
                "...the first answer (Save) carried out, the second document not saved");
    utest_check(uui_document_dirty(&g_b), "...and the cancelled one still unsaved");

    // A save that fails: said in an error box, still unsaved, the close stopped.
    uitest_app_key('a', 0);
    uitest_app_key('f', 0);
    m = uitest_log_mark();
    script(1, (int[]){ SAVE });
    gone = uitest_app_ask_close();
    utest_check(!gone, "a save that fails stops the window's close");
    if (gone) return uitest_end();
    uitest_check_int("...one question, then the failure's box", g_asked, 2);
    utest_check_detail(!strcmp(g_box, "Docs|Could not save notes.txt: disk full."),
                       "...\"Could not save notes.txt: disk full.\"", g_box);
    utest_check(uui_document_dirty(&g_a) && uui_document_dirty(&g_b), "...both documents still unsaved");
    title_is("...and the title still says so", "notes.txt* - Docs");

    // Saved and discarded: the window closes.
    uitest_app_key('f', 0);
    m = uitest_log_mark();
    script(2, (int[]){ SAVE, DISCARD });
    gone = uitest_app_ask_close();
    utest_check(gone, "Save, then Don't save: the window closes");
    utest_check(logged(m, "docs: wrote /tmp/docs/notes.txt") && !logged(m, "docs: wrote /tmp/docs/b.txt"),
                "...the first written, the second not");
    uitest_check_int("...after two questions", g_asked, 2);
    return uitest_end();
}
