// Notepad -- a tabbed plain-text editor with a live Markdown preview,
// as a RING-3 PROCESS.
//
// Windows 11 Notepad's shape (mockup B, 2026-12-23): a tab per open document
// IN THE TITLE BAR -- or in a row under the toolbar, an option -- and one
// row of commands, the menus folded behind its ≡. The text has a line-number
// gutter, the caret's line tinted and its language coloured; Markdown adds
// formatting buttons and Edit / Split / Read; a status bar of readouts ends
// it. The editing itself is the toolkit's -- utext for the buffer, uui_edit
// for the keymap, uui_undo for the history -- so this file is documents,
// files and chrome.
//
// BLOCKING I/O IS ALLOWED HERE. This is a process of its own: a read
// blocks it and the desktop keeps running (the GUI-in-ring-3 milestone),
// so loading a file is an ordinary read into a buffer.
//
// THE FILE DIALOG IS THE TOOLKIT'S, IN A WINDOW OF ITS OWN
// (ui/uui_filedialog.h), shared with Image Viewer and Audio Player.
//
// EACH TAB IS A ui/uui_document.h DOCUMENT: the title, Open, Save, Save
// As, "Save changes to notes.txt?" and the window's close asking about
// each unsaved tab in turn are the toolkit's. This file says when a tab
// changed (refresh_tabs()) and reads and writes the bytes.
//
// WHAT IS STILL DRAWN BY HAND is the document and its two scrollbars:
// utext has no widget of its own. Everything else is a routed widget.
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "base/upath.h"
#include "base/ugrow.h"
#include "rt/sys.h"
#include "kpath.h"   // k_path_basename -- the kernel's, linked into ring 3
#include "ui/ugfx.h"
#include "ui/uui.h"
#include "ui/uui_recent.h"
#include "ui/uui_builder.h"
#include "ui/uui_ctxmenu.h"   // uui_ctxmenu_close(): the right-click menu, uapp_context_menu()'s
#include "ui/uui_edit.h"      // uui_edit_overrides()
#include "ui/uui_stdcmd.h"
#include "base/uopen.h"
#include "ui/uui_filedialog.h"
#include "ui/uui_document.h"
#include "ui/uui_msgbox.h"
#include "ui/uui_markdown.h"
#include "ui/uui_toolbar.h"
#include "ui/uui_tabs.h"
#include "ui/uui_segmented.h"
#include "base/usyntax.h"
#include "ui/uui_findbar.h"
#include "ui/uui_splitter.h"
#include "ui/uui_undo.h"
#include "ui/uapp.h"
#include "base/ulog.h"
#include "ui/utext.h"
#include "ui/utheme.h"
#include "base/ufile.h"
#include "media/uclip.h"
#include "keyboard.h" // KEY_* codes, the same ones the WM delivers
#include "ui/umonofont.h"
#include "base/uunicode.h"   // the character at the caret, named
#include "base/udclick.h"
#include "apps/apps/notepad/notepad.h"   // the options, their window, the kept state
#include "apps/apps/notepad/np_format.h" // the Markdown buttons

// A small inset so glyphs and the frame don't touch when there is no
// gutter -- not an outer moat. The edit surface fills the content area
// between the bars, flush, as a real editor's edit control does.
#define TEXT_PAD 3

#define UNDO_BYTES (256 * 1024)  // each document's edit history

// --- widget ids -------------------------------------------------------

#define ID_MENU     1
#define ID_STATUS   2
#define ID_TOOLBAR  3
#define ID_TABS     4
#define ID_FIND     5
#define ID_MD       7
#define ID_ASK      8
#define ID_SPLIT    9
#define ID_VIEW     10

// --- command codes ----------------------------------------------------
//
// One numbering for the menus, the command bar and the keys -- notepad.ui's
// command= words (NAMES below) and the toolkit's standard commands, which
// keep their UUI_CMD_* (ui/uui_stdcmd.h). All of them reach do_command(),
// uapp_desc.on_command. tools/tests/gui/menubar_test.py logs 13-15.
#define CMD_NEW        1
#define CMD_OPEN       UUI_CMD_OPEN
#define CMD_SAVE       UUI_CMD_SAVE
#define CMD_SAVE_AS    UUI_CMD_SAVE_AS
#define CMD_SELECT_ALL UUI_CMD_SELECT_ALL
#define CMD_DELETE     11
#define CMD_GOTO_TOP   13
#define CMD_GOTO_END   14
#define CMD_STATUSBAR  15
#define CMD_CUT        16
#define CMD_COPY       UUI_CMD_COPY
#define CMD_PASTE      18
#define CMD_WORDWRAP   19
#define CMD_MARKDOWN   20
#define CMD_UNDO       UUI_CMD_UNDO
#define CMD_REDO       UUI_CMD_REDO
#define CMD_FIND       UUI_CMD_FIND
#define CMD_LINENUMS   24
#define CMD_CLOSE_TAB  25
#define CMD_NEXT_TAB   26
#define CMD_PREV_TAB   27
#define CMD_FIND_NEXT  28
#define CMD_FIND_PREV  29
#define CMD_OPTIONS    UUI_CMD_OPTIONS
#define CMD_SHOWWS     31
#define CMD_REPLACE    32
#define CMD_READ       33
#define CMD_ZOOM_IN    34
#define CMD_ZOOM_OUT   35
#define CMD_ZOOM_RESET 36
#define CMD_PARAGRAPH  37   // the paragraph button: opens its menu
#define CMD_FORMAT     40   // + enum np_format


static struct uapp *g_app;   // for callbacks that carry no uapp

// --- documents --------------------------------------------------------
//
// THE STORAGE IS SIZED TO THE FILE, and it is this app's rather than
// utext's (utext.h). The ceiling is a REFUSAL, not a truncation: an edit
// costs two passes over the buffer (the move that makes room and the
// wrap index behind it), so past a few megabytes typing gets slow.
// pci.ids (1.6 MB) is the file this number was chosen against.
#define DOC_MAX_BYTES  (4 * 1024 * 1024)
#define DOC_EDIT_SLACK 8192   // room past the file's end to type into

// What a Markdown document shows: its text, the text with the finished page
// beside it, or that page alone.
enum { VIEW_EDIT = 0, VIEW_SPLIT, VIEW_READ };

struct doc {
    struct utext text;
    char *buf;
    int cap;
    struct uui_undo undo;
    unsigned char *undo_mem;   // NULL when it could not be had: see doc_dirty()
    unsigned saved_rev;        // the fallback's clean point
    struct uui_document ud;    // its name, title and questions; ud.user is this doc
    char label[40];            // the tab's text
    int view;                  // VIEW_*
    const struct usyntax *lang;   // the file's language, coloured or not; NULL plain text
    int crlf;                  // the file came with CRLF line endings
};

// The tabs' documents, grown on demand (base/ugrow.h) with g_tablist
// beside them; each holds its own capacity, since one may fail alone.
static struct doc **g_docs;
static int g_ndocs, g_docs_cap;
static int g_cur;

static struct doc *cur(void) { return g_docs[g_cur]; }
// "" until saved or opened, never NULL.
static const char *dpath(const struct doc *d) { return uui_document_path(&d->ud); }
#define T (&cur()->text)

// DIRTY IS A POSITION IN THE HISTORY (ui/uui_undo.h): undoing back to
// what was saved makes the document clean again, as in every editor.
// Without history memory, any change since the save counts.
static int doc_dirty(const struct doc *d) {
    if (d->undo_mem) return !uui_undo_is_clean(&d->undo);
    return d->text.rev != d->saved_rev;
}

static void doc_mark_clean(struct doc *d) {
    uui_undo_mark_clean(&d->undo);
    d->saved_rev = d->text.rev;
}

static int any_dirty(void) {
    for (int i = 0; i < g_ndocs; i++) if (doc_dirty(g_docs[i])) return 1;
    return 0;
}

// THE PREVIEW is a widget (ui/uui_markdown.h) beside the text, fed the
// buffer the editor holds and scrolled to follow it -- GNOME Text
// Editor's and Kate's live preview.
static struct uui_markdown g_md;
// The document each of these was last made from, by tab INDEX -- so
// doc_remove() resets all three when the indices shift.
static int g_md_doc = -1, g_find_doc = -1, g_view_doc = -1;
// The page was pressed last: Copy and Select All are its, until the text is
// pressed or typed into. Over the page alone they always are.
static int g_page_held;

// Grows `d`'s buffer to hold `bytes` plus room to type. 0 if it could
// not, leaving the old buffer intact and usable.
static int doc_reserve(struct doc *d, int bytes) {
    int want = bytes + DOC_EDIT_SLACK;
    if (want <= d->cap) return 1;
    // The page reads this buffer when it is pressed, not only when drawn.
    if (g_md.src == d->buf) { uui_markdown_set_text_live(&g_md, NULL, 0); g_md_doc = -1; }
    char *n = (char *)realloc(d->buf, (size_t)want);
    if (!n) return 0;
    d->buf = n;
    d->cap = want;
    // The buffer MOVED; the caret, selection and scroll all survive.
    d->text.buf = d->buf;
    d->text.cap = d->cap;
    return 1;
}

static char g_status[96];
// The options (np_conf.c), and the copy last written, so a change made
// from the menus saves only the key it moved.
static struct np_conf g_conf, g_conf_saved;
#define g_show_status (g_conf.statusbar)
#define g_linenums (g_conf.linenums)
static struct umonofont g_docfont; // the document's face at the chosen size
static struct umonofont g_boldfont, g_italicfont;   // and what coloured text adds
static int g_close_ok;             // "close several tabs" was answered

static struct uui_menubar g_menu;
// The text's right-click menu: notepad.ui's #ctx, opened by uapp_context_menu().
static const struct uui_menu_item *g_ctx_rows;
static int g_ctx_count;
static const struct uui_menu_item *g_para_rows;   // the paragraph button's
static int g_para_count;
static struct uui_toolbar g_tb;
static struct uui_segmented g_view;    // Edit | Split | Read, hosted by g_tb
static struct uui_tabs g_tabs;
static struct uui_tab *g_tablist;   // g_tabs.tabs: re-aimed when it moves
static int g_tablist_cap;
static struct uui_findbar g_find;
static int g_find_open;
static struct uui_splitter g_split;

static struct uui_statusbar g_statusbar;
static char g_lncol[24], g_words[24], g_chars[24];
static char g_kind[24], g_tabw[16], g_eol[16], g_zoom[8];
static char g_charinfo[160];   // the character at the caret, while invisibles are shown

// --- the menus --------------------------------------------------------
//
// notepad.ui's #bar and #ctx; each command= word is one of these.
static const struct uui_builder_name NAMES[] = {
    { "new", CMD_NEW },             { "close_tab", CMD_CLOSE_TAB }, { "cut", CMD_CUT },
    { "paste", CMD_PASTE },         { "find_next", CMD_FIND_NEXT }, { "find_prev", CMD_FIND_PREV },
    { "delete", CMD_DELETE },       { "markdown", CMD_MARKDOWN },   { "wordwrap", CMD_WORDWRAP },
    { "goto_top", CMD_GOTO_TOP },   { "goto_end", CMD_GOTO_END },   { "statusbar", CMD_STATUSBAR },
    { "linenums", CMD_LINENUMS },   { "showws", CMD_SHOWWS },       { "next_tab", CMD_NEXT_TAB },
    { "prev_tab", CMD_PREV_TAB },   { "clear", NP_OPT_CLEAR },
    { "replace", CMD_REPLACE },     { "read", CMD_READ },           { "zoom_in", CMD_ZOOM_IN },
    { "zoom_out", CMD_ZOOM_OUT },   { "zoom_reset", CMD_ZOOM_RESET },
    { "text", CMD_FORMAT + NP_FMT_TEXT },     { "h1", CMD_FORMAT + NP_FMT_H1 },
    { "h2", CMD_FORMAT + NP_FMT_H2 },         { "h3", CMD_FORMAT + NP_FMT_H3 },
    { "list", CMD_FORMAT + NP_FMT_LIST },     { "bold", CMD_FORMAT + NP_FMT_BOLD },
    { "italic", CMD_FORMAT + NP_FMT_ITALIC }, { "strike", CMD_FORMAT + NP_FMT_STRIKE },
    { "code", CMD_FORMAT + NP_FMT_CODE },     { "link", CMD_FORMAT + NP_FMT_LINK },
};

// --- the command bar --------------------------------------------------
//
// Coloured by what each command DOES (docs/gui-guidelines.md, the app
// design language). TWO ROWS OF ITEMS, one bar: Markdown's buttons and view
// switch are not offered over text they mean nothing in (md_tools()).
static char g_para[16] = "Text";   // the paragraph button's word: the caret's line

#define TB_FILE \
    { "tb-open",    "Open (Ctrl+O)",      CMD_OPEN,     0, 0,          "Ctrl-O", UTHEME_ACT_NAV },  \
    { "tb-save",    "Save (Ctrl+S)",      CMD_SAVE,     0, 0,          "Ctrl-S", UTHEME_ACT_EDIT }, \
    UUI_TOOLBAR_SEP,                                                                               \
    { "tb-undo",    "Undo (Ctrl+Z)",      CMD_UNDO,     0, 0,          "Ctrl-Z", UTHEME_ACT_EDIT }, \
    { "tb-redo",    "Redo (Ctrl+Y)",      CMD_REDO,     0, 0,          "Ctrl-Y", UTHEME_ACT_EDIT }
#define TB_FIND(end) \
    { "tb-find",    "Find (Ctrl+F)",      CMD_FIND,     0, end,        "Ctrl-F", UTHEME_ACT_VIEW }, \
    { "tb-menu",    "Menu",               UUI_CMD_MENU, 0, 0,          0,        0 }

static const struct uui_toolbar_item tb_plain[] = { TB_FILE, TB_FIND(UUI_TB_END) };
static const struct uui_toolbar_item tb_markdown[] = {
    TB_FILE,
    UUI_TOOLBAR_SEP,
    { 0,            "Paragraph style",    CMD_PARAGRAPH, g_para, UUI_TB_MENU, 0, 0 },
    { "tb-bold",    "Bold (Ctrl+B)",      CMD_FORMAT + NP_FMT_BOLD,   0, 0, "Ctrl-B", 0 },
    { "tb-italic",  "Italic (Ctrl+I)",    CMD_FORMAT + NP_FMT_ITALIC, 0, 0, "Ctrl+I", 0 },
    { "tb-strike",  "Strikethrough",      CMD_FORMAT + NP_FMT_STRIKE, 0, 0, 0,        0 },
    { "tb-link",    "Link (Ctrl+K)",      CMD_FORMAT + NP_FMT_LINK,   0, 0, "Ctrl-K", 0 },
    { "tb-list",    "List",               CMD_FORMAT + NP_FMT_LIST,   0, 0, 0,        0 },
    { "tb-code",    "Code",               CMD_FORMAT + NP_FMT_CODE,   0, 0, 0,        0 },
    { .code = 0, .flags = UUI_TB_CONTROL | UUI_TB_END },   // g_tb_controls[0]
    TB_FIND(0),
};
static const char *const VIEWS[] = { "Edit", "Split", "Read" };   // VIEW_*
static struct uui_item g_tb_controls[] = {
    { .ops = &uui_segmented_ops, .widget = &g_view, .id = ID_VIEW, .name = "view" },
};

// --- the file chooser and the close-several-tabs question -------------

// ~20 KB, so file-scope and never a local -- the ring-3 frame budget is
// 2 KiB. The documents' (ui/uui_document.h), which opens it.
static struct uui_filedialog g_fd;

// A window of the app's own over this one, taking the input: the chooser
// or the documents' question.
static int modal_up(void) { return uui_filedialog_is_open(&g_fd) || uui_msgbox_is_open(); }

// "Close all N tabs?", in the window. The unsaved-changes question is
// the documents' own box.
static struct uui_dialog g_ask;

enum { ASK_CANCEL = 1, ASK_CLOSE_ALL };
static void session_save(void);
static char g_ask_line[96];
static const char *g_ask_rows[1];

// --- the routed widgets ---------------------------------------------
//
// In DRAW order; input is offered in the reverse. `.name` is what the
// layout log reports (ui/uui_describe.h), and tests read "markdown".
static struct uui_item g_widgets[] = {
    { .ops = &uui_menubar_ops,   .widget = &g_menu,      .id = ID_MENU,    .name = "menu" },
    { .ops = &uui_toolbar_ops,   .widget = &g_tb,        .id = ID_TOOLBAR, .name = "toolbar" },
    { .ops = &uui_tabs_ops,      .widget = &g_tabs,      .id = ID_TABS,    .name = "tabs" },
    { .ops = &uui_statusbar_ops, .widget = &g_statusbar, .id = ID_STATUS,  .name = "status" },
    { .ops = &uui_markdown_ops,  .widget = &g_md,        .id = ID_MD,      .name = "markdown", .hidden = 1 },
    { .ops = &uui_splitter_ops,  .widget = &g_split,     .id = ID_SPLIT,   .name = "split",    .hidden = 1 },
    { .ops = &uui_findbar_ops,   .widget = &g_find,      .id = ID_FIND,    .name = "find",     .hidden = 1 },
    // LAST: an overlay is offered every press first.
    { .ops = &uui_dialog_ops,    .widget = &g_ask,       .id = ID_ASK,     .name = "ask-save" },
};

// By ID, never by index (docs/conventions/INDEX.md).
static struct uui_item *item_by_id(struct uui_item *items, int n, int id) {
    for (int i = 0; i < n; i++) if (items[i].id == id) return &items[i];
    return NULL;
}
#define WIDGET(id)   item_by_id(g_widgets, (int)(sizeof g_widgets / sizeof g_widgets[0]), (id))

static void set_status(const char *s) { strlcpy(g_status, s, sizeof g_status); }

// The document is `path` from here on. Out of memory leaves it UNNAMED,
// never under the previous file's name: Save then asks where, rather
// than writing one file's text over another.
static void doc_name_as(struct doc *d, const char *path) {
    if (uui_document_set_path(&d->ud, path)) return;
    uui_document_set_path(&d->ud, NULL);
    set_status("out of memory");
}

// **MARKDOWN OPENS WITH ITS PREVIEW, every other file as text** -- and
// the view is a choice either way. What is Markdown is the language's file
// (/usr/share/syntax), as every other language is.
static int is_markdown(const struct doc *d) { return d->lang && !strcmp(usyntax_name(d->lang), "Markdown"); }

static int has_preview(const struct doc *d) { return d->view != VIEW_EDIT; }
static int reading(void) { return cur()->view == VIEW_READ; }   // the text is not on screen
static int md_tools(void) { return is_markdown(cur()) || has_preview(cur()); }

// The document's language, from its name: when it gets one, and on a change
// of the option.
static void doc_language(struct doc *d) {
    d->lang = usyntax_for(dpath(d));
    d->text.syntax = g_conf.colours ? d->lang : NULL;
}

// File > Recent files: the system's list, this app's files -- uapp's, for
// notepad.ui's std=recent row (ui/uui_recent.h). NULL before the window.
static struct uui_recent *recent(void) { return uapp_recent(g_app); }
// Every open and save goes to the top of File > Recent files.
static void recent_push(const char *path) { if (recent()) uui_recent_add(recent(), path); }

// --- documents: made, switched, closed --------------------------------

static void find_run(int select);

// The options every document takes, applied at creation and again on OK.
static void doc_apply_conf(struct doc *d) {
    d->text.gutter = g_linenums;
    d->text.line_highlight = g_conf.line_highlight;
    d->text.tab_width = g_conf.tab_width;
    d->text.tab_spaces = g_conf.tab_spaces;
    d->text.auto_indent = g_conf.auto_indent;
    d->text.show_ws = g_conf.show_ws;
    d->text.scroll_margin = g_conf.scroll_margin ? 3 : 0;
    doc_language(d);
}

static int view_for(const struct doc *d) {
    if (g_conf.preview == NP_PREVIEW_ALWAYS) return VIEW_SPLIT;
    if (g_conf.preview == NP_PREVIEW_NEVER) return VIEW_EDIT;
    return is_markdown(d) ? VIEW_SPLIT : VIEW_EDIT;
}

static struct uui_document_desc g_doc_desc;   // below, with its callbacks
static void page_look(struct doc *d);
static void set_view(int view);
static void find_close(void);

static struct doc *doc_new(void) {
    if (!UGROW(g_docs, g_docs_cap, g_ndocs + 1) ||
        !UGROW(g_tablist, g_tablist_cap, g_ndocs + 1)) {
        ulogf("notepad: out of memory for tab %d\n", g_ndocs + 1);
        set_status("out of memory -- close a tab first");
        return NULL;
    }
    g_tabs.tabs = g_tablist;
    struct doc *d = (struct doc *)calloc(1, sizeof *d);
    if (!d) { set_status("out of memory"); return NULL; }
    if (!doc_reserve(d, 0)) {
        free(d);
        set_status("out of memory");
        return NULL;
    }
    uui_document_init(&d->ud, &g_doc_desc, d);
    utext_init_buf(&d->text, d->buf, d->cap);
    d->text.animate = 1;   // Toykit redraws per frame while a scroll glides
    d->text.gutter = g_linenums;
    d->text.line_highlight = 1;
    doc_apply_conf(d);
    utext_set_wrap(&d->text, g_conf.wrap ? UTEXT_WRAP_WORD : UTEXT_WRAP_OFF);
    d->crlf = g_conf.crlf_new;
    d->view = view_for(d);
    d->undo_mem = (unsigned char *)malloc(UNDO_BYTES);
    uui_undo_init(&d->undo, d->undo_mem, d->undo_mem ? UNDO_BYTES : 0);
    d->text.ed.undo = &d->undo;
    page_look(d);
    g_docs[g_ndocs++] = d;
    return d;
}

static void doc_free(struct doc *d) {
    free(d->buf);
    free(d->undo_mem);
    uui_document_fini(&d->ud);
    free(d);
}

// An empty, unnamed, untouched document: what Open replaces rather than
// opening a tab beside -- Windows 11 Notepad's rule.
static int doc_pristine(const struct doc *d) {
    return !dpath(d)[0] && d->text.count == 0 && !doc_dirty(d);
}

// The tab active before this one: closing a tab goes back to it, as
// Kate and every browser do, rather than to whichever is beside it.
static int g_prev = -1;

static void switch_to(int i) {
    if (i < 0 || i >= g_ndocs) return;
    if (g_find_open) T->marks = NULL, T->mark_count = 0;
    if (i != g_cur) g_prev = g_cur;
    g_cur = i;
    page_look(cur());
    g_tabs.selected = i;
    if (g_find_open && reading()) find_close();   // nothing there to search or replace in
    if (g_find_open) find_run(0);
}

// Removes tab `i` with no questions -- the asking is confirm_close().
static void doc_remove(int i) {
    if (i < 0 || i >= g_ndocs) return;
    // EVERYTHING KEYED BY A TAB INDEX FORGETS IT: the indices shift, and
    // the preview would otherwise keep reading the freed buffer.
    uui_markdown_set_text_live(&g_md, NULL, 0);
    g_md_doc = g_find_doc = g_view_doc = -1;
    doc_free(g_docs[i]);
    for (int k = i; k + 1 < g_ndocs; k++) g_docs[k] = g_docs[k + 1];
    g_ndocs--;
    if (g_prev > i) g_prev--;
    else if (g_prev == i) g_prev = -1;
    int next = g_cur;
    if (g_cur == i && g_prev >= 0) next = g_prev;
    else if (g_cur > i) next = g_cur - 1;
    if (g_ndocs == 0) {   // the window always has a document
        if (!doc_new()) { uapp_quit(g_app, 1); g_ndocs = 0; return; }
        next = 0;
    }
    if (next >= g_ndocs) next = g_ndocs - 1;
    g_cur = next;
    g_prev = -1;
    switch_to(g_cur);
}

static void refresh_tabs(void);

// Dragged to another place. EVERYTHING KEYED BY A TAB INDEX follows it; the
// documents, and so what is drawn, are the same.
static void doc_move(int from, int to) {
    uui_tabdrag_move(g_docs, sizeof g_docs[0], from, to);
    int *keyed[] = { &g_cur, &g_prev, &g_md_doc, &g_find_doc, &g_view_doc };
    for (unsigned k = 0; k < sizeof keyed / sizeof keyed[0]; k++)
        *keyed[k] = uui_tabdrag_moved_index(*keyed[k], from, to);
    refresh_tabs();
}

static void refresh_tabs(void) {
    for (int i = 0; i < g_ndocs; i++) {
        struct doc *d = g_docs[i];
        // The toolkit's word for it, as the title's: "Untitled".
        strlcpy(d->label, uui_document_name(&d->ud), sizeof d->label);
        g_tablist[i].label = d->label;
        g_tablist[i].closable = 1;
        g_tablist[i].modified = doc_dirty(d);
        uui_document_set_dirty(&d->ud, g_tablist[i].modified);
    }
    g_tabs.count = g_ndocs;
    g_tabs.selected = g_cur;
}

// --- file I/O ---------------------------------------------------------

static int load_into(struct uapp *a, struct doc *d, const char *path) {
    struct sys_stat st;
    if (sys_stat(path, &st) < 0) { set_status("open failed"); return 0; }
    if (st.size > (uint64_t)DOC_MAX_BYTES) {
        // REFUSED, and the document on screen is left alone -- a kept
        // tail with the path set would let Ctrl-S overwrite the file.
        snprintf(g_status, sizeof g_status, "too large: %u KB, limit %d KB",
                  (unsigned)(st.size / 1024), DOC_MAX_BYTES / 1024);
        return 0;
    }
    if (!doc_reserve(d, (int)st.size)) { set_status("out of memory"); return 0; }

    uapp_busy_begin(a);   // a whole file with the event loop stopped (ui/uapp.h)
    utext_clear(&d->text);
    size_t got = 0;
    enum ufile_result r = ufile_read_into(path, d->buf, (size_t)d->cap, &got);
    uapp_busy_end(a);

    if (r != UFILE_OK && r != UFILE_SHORT) { set_status("open failed"); return 0; }
    d->text.count = (int)got;
    d->text.rev++;   // the bytes arrived behind utext's back; see utext.h
    uui_undo_reset(&d->undo);   // a load, not an edit
    if (r == UFILE_SHORT) set_status("read ended early -- file changed?");
    else set_status("opened");

    d->crlf = 0;
    for (int i = 0; i + 1 < (int)got; i++)
        if (d->buf[i] == '\r' && d->buf[i + 1] == '\n') { d->crlf = 1; break; }
    d->text.ed.cursor = 0;
    utext_sel_clear(&d->text);
    utext_scroll_top(&d->text);   // 0 is the BOTTOM (utext.h)
    doc_name_as(d, path);
    doc_language(d);
    d->view = view_for(d);
    doc_mark_clean(d);
    recent_push(path);
    return 1;
}

// OPEN: a file already open is SWITCHED TO; a pristine tab is reused;
// anything else opens a tab beside it.
static int open_path(struct uapp *a, const char *path) {
    for (int i = 0; i < g_ndocs; i++)
        if (strcmp(dpath(g_docs[i]), path) == 0) { switch_to(i); set_status("already open"); return 1; }
    if (doc_pristine(cur())) return load_into(a, cur(), path);
    if (!doc_new()) return 0;
    int at = g_ndocs - 1;
    if (!load_into(a, g_docs[at], path)) {
        doc_free(g_docs[at]);
        g_ndocs--;
        return 0;
    }
    switch_to(at);
    return 1;
}

// THE SAVING OPTIONS EDIT THE DOCUMENT, as one step of its history --
// Kate's and gedit's choice -- so what is on screen is what was written
// and Undo puts the spaces back. The caret keeps its place in the text.
static void tidy_for_save(struct doc *d) {
    struct utext *t = &d->text;
    if (!g_conf.trim_trailing && !g_conf.final_newline) return;
    int caret = t->ed.cursor;
    uui_undo_begin(&d->undo);
    if (g_conf.trim_trailing) {
        for (int e = t->count; e >= 0;) {
            int ls = e;
            while (ls > 0 && t->buf[ls - 1] != '\n') ls--;
            int end = e;
            if (end > ls && t->buf[end - 1] == '\r') end--;   // a CRLF file's \r stays
            int st = end;
            while (st > ls && (t->buf[st - 1] == ' ' || t->buf[st - 1] == '\t')) st--;
            if (st < end) {
                t->ed.sel_anchor = st;
                t->ed.sel_active = 1;
                t->ed.cursor = end;
                utext_sel_delete(t);
                if (caret >= end) caret -= end - st;
                else if (caret > st) caret = st;
            }
            if (ls == 0) break;
            e = ls - 1;
        }
    }
    if (g_conf.final_newline && t->count > 0 && t->buf[t->count - 1] != '\n') {
        utext_sel_clear(t);
        t->ed.cursor = t->count;
        utext_insert(t, '\n');   // a CRLF document gets its \r on the way out
    }
    uui_undo_end(&d->undo);
    t->ed.cursor = caret > t->count ? t->count : caret;
    utext_sel_clear(t);
}

// The buffer holds '\n' for every line typed here, so a CRLF document
// is written with each bare '\n' as "\r\n" -- which also mends a file
// whose lines were mixed. An LF document goes out byte for byte.
static int write_doc(int fd, const struct doc *d) {
    static char out[16384];
    int n = 0;
    for (int i = 0; i < d->text.count; i++) {
        char c = d->buf[i];
        if (n + 2 > (int)sizeof out) {
            if (sys_write(fd, out, (size_t)n) < 0) return 0;
            n = 0;
        }
        if (c == '\n' && d->crlf && (i == 0 || d->buf[i - 1] != '\r')) out[n++] = '\r';
        out[n++] = c;
    }
    return n == 0 || sys_write(fd, out, (size_t)n) >= 0;
}

// The document's save (ui/uui_document.h): the toolkit names it `path`
// and says a failure in its message box.
static int save_file(struct uui_document *ud, const char *path) {
    struct doc *d = (struct doc *)ud->user;
    tidy_for_save(d);
    int fd = sys_open(path, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC);
    if (fd < 0) {
        set_status("save failed");
        uui_document_set_error(ud, "it could not be opened for writing");
        return UUI_DOC_FAILED;
    }
    uapp_busy_begin(g_app);
    int ok = write_doc(fd, d);
    sys_close(fd);
    uapp_busy_end(g_app);
    if (!ok) {
        set_status("write failed");
        uui_document_set_error(ud, "writing it failed");
        return UUI_DOC_FAILED;
    }
    doc_mark_clean(d);
    d->lang = usyntax_for(path);   // Save as may have given it a language
    d->text.syntax = g_conf.colours ? d->lang : NULL;
    recent_push(path);
    set_status("saved");
    return UUI_DOC_DONE;
}

// --- layout -----------------------------------------------------------
//
// Derived from the content SIZE rather than from a surface, because the
// event callbacks need it too. That is what makes the window resizable
// with no resize code.

// **THE CHROME IS MEASURED IN THE INTERFACE FACE, WHATEVER IS SELECTED.**
// Every size below derives from the current font, and the document's
// code runs inside doc_font() -- so measured there, the bars came out
// taller and the scrollbar narrower than the toolkit draws them: a grey
// slice above the text and a thumb cut down by the splitter.
static const struct ugfx_font *ui_font(void) {
    return ugfx_set_font(ugfx_font_session(UGFX_FONT_REGULAR));
}
#define IN_UI_FONT(expr) do { const struct ugfx_font *was_ = ui_font(); expr; ugfx_set_font(was_); } while (0)

static int menubar_h(void) { int h; IN_UI_FONT(h = uui_menubar_height(&g_menu)); return h; }   // 0 folded
static int toolbar_h(void) { int h; IN_UI_FONT(h = uui_toolbar_height(&g_tb)); return h; }
static int tabs_h(void) {
    int h = 0;
    if (g_conf.tabs == NP_TABS_TOOLBAR) IN_UI_FONT(h = uui_tabs_height());
    return h;
}
static int statusbar_h(void) {
    int h = 0;
    if (g_show_status) IN_UI_FONT(h = uui_statusbar_height(&g_statusbar));
    return h;
}
static int chrome_top(void) { return menubar_h() + toolbar_h() + tabs_h(); }

// The Start menu's overlay strip (ui/uui_scrollbar.h).
static int scrollbar_w(void) {
    int w;
    IN_UI_FONT(w = uui_scrollbar_overlay_width());
    return w;
}

// Only when the document is NOT wrapped: wrapping puts nothing to the
// right of the view (Windows Notepad hides it for the same reason).
static int hbar_h(void) {
    if (utext_get_wrap(T) != UTEXT_WRAP_OFF) return 0;
    return scrollbar_w();
}

// The editor's column: the whole width, or the splitter's first share
// when the preview is open.
static int editor_w(int cw) {
    if (cur()->view != VIEW_SPLIT || g_conf.preview_below) return cw;
    // ALL of it in the interface face: the splitter's own position
    // depends on its band, whose thickness is font-derived too.
    int ew;
    IN_UI_FONT(uui_splitter_set_track(&g_split, 0, cw, 12 * ugfx_char_w(), 12 * ugfx_char_w());
               ew = uui_splitter_before(&g_split));
    return ew;
}

// The editor's bottom: the window's, or the splitter's first share when
// the preview sits BELOW the text.
static int editor_bottom(int ch) {
    int bottom = ch - statusbar_h();
    if (cur()->view != VIEW_SPLIT || !g_conf.preview_below) return bottom;
    int eb;
    IN_UI_FONT(uui_splitter_set_track(&g_split, chrome_top(), bottom, 6 * ugfx_char_h(),
                                      6 * ugfx_char_h());
               eb = chrome_top() + uui_splitter_before(&g_split));
    return eb;
}

static void text_rect_for(int cw, int ch, int *x, int *y, int *w, int *h) {
    int ew = editor_w(cw);
    *x = g_linenums ? 0 : TEXT_PAD;
    *y = chrome_top();
    *w = ew - *x - scrollbar_w();
    *h = editor_bottom(ch) - *y - hbar_h();
    if (*w < 1) *w = 1;
    if (*h < 1) *h = 1;
}

// One derivation each for the two bars, used by draw and by hit-test --
// two copies is how a scrollbar draws in one place and answers in another.
static void scrollbar_rect(int tx, int ty, int tw, int th,
                            int *bx, int *by, int *bw, int *bh) {
    *bx = tx + tw;
    *by = ty;
    *bw = scrollbar_w();
    *bh = th;
}

static void hbar_rect(int tx, int ty, int tw, int th,
                       int *bx, int *by, int *bw, int *bh) {
    *bx = tx;
    *by = ty + th;
    *bw = tw;
    *bh = hbar_h();
}

// The command bar's items for the document shown, and the words on them.
static void toolbar_items(void) {
    int md = md_tools(), level = md ? np_heading(T) : 0;
    const struct uui_toolbar_item *want = md ? tb_markdown : tb_plain;
    if (level) snprintf(g_para, sizeof g_para, "Heading %d", level);
    else strlcpy(g_para, "Text", sizeof g_para);
    g_view.selected = cur()->view;
    if (g_tb.items == want) return;
    g_tb.items = want;
    g_tb.count = md ? (int)(sizeof tb_markdown / sizeof tb_markdown[0]) : (int)(sizeof tb_plain / sizeof tb_plain[0]);
    g_tb.hot = g_tb.armed = g_tb.tip_item = -1;   // indices into the other row
    g_tb.folded = 0;
    g_tb_controls[0].hidden = !md;
}

// Every widget placed against the CONTENT rect, every draw: the app is
// resizable and no `.layout` places these.
static void layout_chrome(int cw, int ch) {
    int y = 0;
    uui_menubar_set_geometry(&g_menu, 0, y, cw, menubar_h());
    uui_menubar_set_bounds(&g_menu, 0, 0, cw, ch);
    y += menubar_h();
    toolbar_items();
    uui_toolbar_ops.set_geometry(&g_tb, 0, y, cw, toolbar_h());
    uui_toolbar_set_bounds(&g_tb, 0, 0, cw, ch);
    y += toolbar_h();
    uui_tabs_set_geometry(&g_tabs, 0, y, cw, tabs_h());
    WIDGET(ID_TABS)->hidden = g_conf.tabs != NP_TABS_TOOLBAR;
    y += tabs_h();

    uui_statusbar_set_geometry(&g_statusbar, 0, ch - statusbar_h(), cw, statusbar_h());
    WIDGET(ID_STATUS)->hidden = !g_show_status;

    int body_h = ch - y - statusbar_h();
    if (body_h < 1) body_h = 1;
    int preview = has_preview(cur());
    int ew = editor_w(cw);
    WIDGET(ID_MD)->hidden = !preview;
    WIDGET(ID_SPLIT)->hidden = cur()->view != VIEW_SPLIT;
    // Read alone, a line runs no longer than is easy to follow.
    g_md.column = reading() ? 80 * ugfx_char_advance('n') : 0;
    if (reading()) {
        uui_markdown_set_geometry(&g_md, 0, y, cw, body_h);
    } else if (preview && g_conf.preview_below) {
        int sw = uui_splitter_thickness();
        int eb = editor_bottom(ch);
        uui_splitter_set_geometry(&g_split, 0, eb, cw, sw);
        uui_markdown_set_geometry(&g_md, 0, eb + sw, cw, y + body_h - eb - sw);
    } else if (preview) {
        int sw = uui_splitter_thickness();
        uui_splitter_set_geometry(&g_split, ew, y, sw, body_h);
        uui_markdown_set_geometry(&g_md, ew + sw, y, cw - ew - sw, body_h);
    }

    // Find floats at the editor's top right, clear of its scrollbar.
    WIDGET(ID_FIND)->hidden = !g_find_open;
    if (g_find_open) {
        int fw = 0, fh = 0;
        uui_findbar_natural_size(&g_find, &fw, &fh);
        int room = ew - scrollbar_w() - 16;
        int cap = 54 * ugfx_char_advance('n');   // a field, not a banner
        if (fw > cap) fw = cap;
        if (fw > room) fw = room;
        if (fw < 1) fw = 1;
        uui_findbar_set_geometry(&g_find, ew - scrollbar_w() - 8 - fw, y + 6, fw, fh);
    }

    uui_dialog_set_bounds(&g_ask, 0, 0, cw, ch);
}

// --- the status bar ---------------------------------------------------

// Thousands grouped with a thin space, as the mockup's "1 664 characters".
static void group(char *out, int cap, int n) {
    char raw[16];
    snprintf(raw, sizeof raw, "%d", n);
    int len = (int)strlen(raw), o = 0;
    for (int i = 0; i < len && o < cap - 2; i++) {
        if (i > 0 && (len - i) % 3 == 0) out[o++] = ' ';
        out[o++] = raw[i];
    }
    out[o] = '\0';
}

// One code point as the inspector names it: "U+2764 HEAVY BLACK HEART",
// a control by its abbreviation. PRINTABLE ASCII is itself, quoted --
// the names file (a third of a megabyte, kept once read) is read only
// when the caret first sits on something past ASCII.
static int name_cp(char *out, int cap, uint32_t v) {
    if (v >= 0x20 && v < 0x7F) return snprintf(out, (size_t)cap, "U+%04X '%c'", (unsigned)v, (char)v);
    const char *ab = uunicode_abbrev(v), *nm = ab && v < 0x80 ? NULL : uunicode_name(v);
    return snprintf(out, (size_t)cap, "U+%04X %s", (unsigned)v, nm ? nm : ab ? ab : "");
}

// THE CHARACTER AT THE CARET, while invisible characters are shown --
// what a label stands for, and the bytes it is: Emacs' `C-x =`, VS
// Code's Unicode highlight hover. The selector folded into it is named
// too, as utext steps over the two as one.
static void describe_caret(void) {
    uint32_t cp;
    int i = T->ed.cursor, nx = utext_char(T, i, &cp);
    uint32_t v = cp & UGFX_CP_VALUE;
    if (nx <= i) { g_charinfo[0] = '\0'; return; }
    if (v == '\n') { strlcpy(g_charinfo, "U+000A line end", sizeof g_charinfo); return; }
    // A STRAY BYTE is drawn as its Latin-1 letter (utext's rule), but it
    // is not that character's UTF-8 -- the inspector says so rather than
    // name an é the file does not hold.
    char want[5];
    int nb = nx - i - (cp & (UGFX_CP_EMOJI | UGFX_CP_TEXT) ? 3 : 0);
    if (nb != uunicode_utf8(v, want)) {
        snprintf(g_charinfo, sizeof g_charinfo, "not UTF-8: byte %02X", (unsigned)(unsigned char)utext_at(T, i));
        return;
    }
    int o = name_cp(g_charinfo, sizeof g_charinfo, v);
    // The selector by its label, as the text shows it: a status bar is
    // short, and "VARIATION SELECTOR-16" would push the bytes off it.
    if (cp & (UGFX_CP_EMOJI | UGFX_CP_TEXT) && o < (int)sizeof g_charinfo)
        o += snprintf(g_charinfo + o, sizeof g_charinfo - (size_t)o, " + %s",
                      cp & UGFX_CP_EMOJI ? "VS16" : "VS15");
    for (int k = i; k < nx && o < (int)sizeof g_charinfo; k++)
        o += snprintf(g_charinfo + o, sizeof g_charinfo - (size_t)o, k == i ? "   %02X" : " %02X",
                      (unsigned)(unsigned char)utext_at(T, k));
}

// Words as a count of runs between blanks, `wc -w`'s. The whole text, so
// only when it changed.
static int word_count(void) {
    static const struct doc *of;
    static unsigned rev;
    static int words;
    if (of == cur() && rev == T->rev) return words;
    int in = 0;
    words = 0;
    for (int i = 0; i < T->count; i++) {
        char c = T->buf[i];
        int b = c == ' ' || c == '\t' || c == '\n' || c == '\r';
        words += !b && !in;
        in = !b;
    }
    of = cur();
    rev = T->rev;
    return words;
}

static void pane(const char *text, int chars) {
    g_statusbar.panes[g_statusbar.count].text = text;
    g_statusbar.panes[g_statusbar.count++].chars = chars;
}

// The panes: where the caret is and how much there is, the message in the
// stretch, then what kind of text it is. A NARROW WINDOW DROPS the counts
// and the least asked first, rather than push the rest off its edge. While
// invisibles are shown the character at the caret takes the stretch, the
// message a pane as wide as it is (up to 32 characters).
static void status_panes(int cw) {
    int ins = g_conf.show_ws, mlen = (int)strlen(g_status);
    int wide;
    IN_UI_FONT(wide = cw / (ugfx_char_advance('0') > 0 ? ugfx_char_advance('0') : 8));
    g_statusbar.count = 0;
    pane(g_lncol, 14);
    if (!ins && wide >= 88) pane(g_words, 10);
    if (!ins && wide >= 78) pane(g_chars, 16);
    if (ins) {
        describe_caret();
        pane(g_status, mlen < 4 ? 4 : mlen > 32 ? 32 : mlen + 1);
        pane(g_charinfo, 0);
    } else {
        pane(g_status, 0);
        if (wide >= 48) pane(g_kind, 9);
        if (wide >= 82) pane(g_tabw, 6);
    }
    pane(g_eol, 5);
    if (wide >= 60) pane(g_zoom, 7);   // clear of the resize grip
}

static int font_px(void) { return g_conf.font_size ? g_conf.font_size : ugfx_font_session_px(); }

// LOGICAL lines, not wrapped rows: "Ln 12" in every editor counts
// newlines, and agrees with `sed -n 12p`.
static void update_indicators(int cw) {
    int line, col, words = word_count(), whole = ugfx_font_session_px();
    char n[16];
    utext_line_col(T, T->ed.cursor, &line, &col);
    snprintf(g_lncol, sizeof g_lncol, "Ln %d, Col %d", line + 1, col + 1);
    group(n, sizeof n, words);
    snprintf(g_words, sizeof g_words, "%s word%s", n, words == 1 ? "" : "s");
    group(n, sizeof n, T->count);
    snprintf(g_chars, sizeof g_chars, "%s character%s", n, T->count == 1 ? "" : "s");
    strlcpy(g_kind, cur()->lang ? usyntax_name(cur()->lang) : "Plain text", sizeof g_kind);
    snprintf(g_tabw, sizeof g_tabw, "Tab %d", g_conf.tab_width);
    strlcpy(g_eol, cur()->crlf ? "CRLF" : "LF", sizeof g_eol);
    snprintf(g_zoom, sizeof g_zoom, "%d%%", whole > 0 ? (font_px() * 100 + whole / 2) / whole : 100);
    status_panes(cw);
}

// --- the clipboard ----------------------------------------------------
//
// **THE KEYS ARE THIS APP'S, NOT THE WM's** (docs/decisions.md):
// Ctrl+C is INTR in a terminal, so a compositor that grabbed it would
// take interrupt away from the GUI Terminal.

static struct uclip g_clip;
// Kept current by on_clipboard(), because menu_item_flags() runs every
// draw and a syscall per row per frame to grey one item is absurd.
static int g_clip_has_text;

static void clip_refresh(void) {
    uclip_load(&g_clip);
    g_clip_has_text = uclip_text(&g_clip, NULL) != 0;
    uclip_free(&g_clip);
}

// 1 if the selection reached the clipboard -- what Cut must know before
// it deletes anything.
static int page_has_keys(void) { return reading() || (g_page_held && has_preview(cur())); }

static int do_copy(void) {
    if (page_has_keys()) {
        int n = uui_markdown_copy(&g_md);
        if (!n) { set_status(uui_markdown_has_selection(&g_md) ? "copy refused" : "nothing selected"); return 0; }
        snprintf(g_status, sizeof g_status, "copied %d character%s", n, n == 1 ? "" : "s");
        g_clip_has_text = 1;
        return 1;
    }
    if (!utext_sel_present(T)) { set_status("nothing selected"); return 0; }
    int n = utext_sel_text(T, 0, 0);   // the TRUE length first
    char *tmp = (char *)malloc((size_t)n + 1);
    if (!tmp) { set_status("out of memory"); return 0; }
    utext_sel_text(T, tmp, n + 1);
    int ok = uclip_set_text(tmp, n);
    free(tmp);
    // A REFUSAL SAID OUT LOUD: a silent one pastes an hour-old copy.
    if (!ok) { set_status("copy refused"); return 0; }
    snprintf(g_status, sizeof g_status, "copied %d character%s", n, n == 1 ? "" : "s");
    g_clip_has_text = 1;   // the broadcast confirms it; this is for THIS frame
    return 1;
}

// CUT IS COPY THEN DELETE, and the delete happens only if the copy
// landed -- a refused copy that still destroyed the selection loses it.
static void do_cut(void) {
    g_page_held = 0;   // the text's own
    if (!do_copy()) return;
    utext_sel_delete(T);
    set_status("cut");
}

// THE DOCUMENT GROWS AS IT IS WRITTEN, not only when a file is loaded:
// an untitled tab starts at the edit slack, and typing past it silently
// did nothing. Up to the ceiling; past that the insert refuses as before.
static void make_room(int more) {
    if (T->count + more < T->cap) return;
    int want = T->count + more;
    if (want > DOC_MAX_BYTES) want = DOC_MAX_BYTES;
    doc_reserve(cur(), want);
}

static void do_paste(void) {
    uclip_load(&g_clip);
    g_clip_has_text = uclip_text(&g_clip, NULL) != 0;
    int n = 0;
    const char *txt = uclip_text(&g_clip, &n);
    if (!txt || n == 0) { uclip_free(&g_clip); set_status("clipboard holds no text"); return; }
    make_room(n);
    int put = utext_insert_text(T, txt, n);
    int crs = 0;
    for (int i = 0; i < n; i++) crs += txt[i] == '\r';   // dropped, not refused
    n -= crs;
    uclip_free(&g_clip);
    if (put < n)
        snprintf(g_status, sizeof g_status, "pasted %d of %d -- document full", put, n);
    else
        snprintf(g_status, sizeof g_status, "pasted %d character%s", put, put == 1 ? "" : "s");
}

// --- find -------------------------------------------------------------
//
// The toolkit's find bar (ui/uui_findbar.h) over the editor; the hits
// are utext MARKS, so the text draws them behind itself. Case-blind until
// its Aa is on, and the hit at or after the caret is the current one -- an
// editor's search starts where you are.

// Grown to the hit count. Only the CURRENT document's text points at it
// (switch_to() takes it back), and find_paint() re-points after a grow.
static struct utext_mark *g_marks;
static int g_nhits, g_marks_cap, g_hit_cur = -1;
static unsigned g_find_rev;
static char g_find_q[UUI_TEXTBOX_MAX];

#define HIT_BG     UUI_ROLE(find_hit)           // roles: utext resolves them per paint
#define HIT_CUR_BG UUI_ROLE(find_hit_current)

static char fold(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static void find_paint(void) {
    for (int i = 0; i < g_nhits; i++) g_marks[i].bg = i == g_hit_cur ? HIT_CUR_BG : HIT_BG;
    T->marks = g_nhits ? g_marks : NULL;
    T->mark_count = g_nhits;
    g_find.matches = g_nhits;
    g_find.current = g_hit_cur + 1;
}

static void reveal_cursor(void);

static void find_select_current(void) {
    if (g_hit_cur < 0) return;
    T->ed.sel_anchor = g_marks[g_hit_cur].start;
    T->ed.cursor = g_marks[g_hit_cur].end;
    T->ed.sel_active = 1;
    reveal_cursor();
}

// Re-search the current document. `select` moves the selection to the
// current hit -- what typing in the field does, incrementally.
static void find_run(int select) {
    const char *q = uui_findbar_query(&g_find);
    int n = (int)strlen(q);
    strlcpy(g_find_q, q, sizeof g_find_q);
    g_nhits = 0;
    g_hit_cur = -1;
    int from = T->ed.cursor;
    if (utext_sel_present(T)) utext_sel_range(T, &from, 0);
    if (n > 0) {
        int exact = g_find.match_case;
        for (int i = 0; i + n <= T->count; i++) {
            int k = 0;
            while (k < n && (exact ? T->buf[i + k] == q[k] : fold(T->buf[i + k]) == fold(q[k]))) k++;
            if (k < n) continue;
            if (!UGROW(g_marks, g_marks_cap, g_nhits + 1)) {
                ulogf("notepad: out of memory at %d matches\n", g_nhits);
                break;
            }
            memset(&g_marks[g_nhits], 0, sizeof g_marks[0]);
            g_marks[g_nhits].start = i;
            g_marks[g_nhits].end = i + n;
            if (g_hit_cur < 0 && i >= from) g_hit_cur = g_nhits;
            g_nhits++;
            i += n - 1;
        }
        if (g_hit_cur < 0 && g_nhits) g_hit_cur = 0;   // wraps, as every find does
        ulogf("notepad: find \"%s\" %d matches\n", g_find_q, g_nhits);
    }
    g_find_rev = T->rev;
    g_find_doc = g_cur;
    find_paint();
    if (select) find_select_current();
}

static void find_step(int delta) {
    if (g_find_rev != T->rev || g_find_doc != g_cur) find_run(0);
    if (g_nhits <= 0) { set_status(g_find_q[0] ? "no matches" : "nothing to find"); return; }
    g_hit_cur = (g_hit_cur + delta + g_nhits) % g_nhits;
    find_paint();
    find_select_current();
}

// THE CURRENT MATCH BECOMES THE REPLACEMENT, and the next is chosen. With
// none selected yet -- the bar just opened, the caret moved -- it only
// chooses, so nothing changes that was not shown first.
static void replace_one(void) {
    if (g_find_rev != T->rev || g_find_doc != g_cur) find_run(0);
    if (g_hit_cur < 0) { set_status(g_find_q[0] ? "no matches" : "nothing to find"); return; }
    int s = 0, e = 0;
    if (utext_sel_present(T)) utext_sel_range(T, &s, &e);
    if (s != g_marks[g_hit_cur].start || e != g_marks[g_hit_cur].end) { find_select_current(); return; }
    const char *with = uui_findbar_with(&g_find);
    int n = (int)strlen(with);
    make_room(n);
    uui_undo_break(&cur()->undo);
    if (n) utext_insert_text(T, with, n);
    else utext_sel_delete(T);
    set_status("replaced 1");
    find_run(1);
}

// Room in the history for one edit of `bytes`, which would otherwise empty
// it: a change to the whole document is the one most wanted back.
static int undo_reserve(struct doc *d, int bytes) {
    if (!d->undo_mem || d->undo.used + bytes <= d->undo.cap) return 1;
    unsigned char *n = (unsigned char *)realloc(d->undo_mem, (size_t)d->undo.used + (size_t)bytes);
    if (!n) return 0;
    d->undo.cap = d->undo.used + bytes;
    d->undo.buf = d->undo_mem = n;
    return 1;
}

// EVERY MATCH AS ONE EDIT: the text from the first to the last, rewritten in
// one pass. An edit per match moves the rest of the document each time, and
// a history that filled half way would undo half of them.
static void replace_all(void) {
    find_run(0);
    const char *with = uui_findbar_with(&g_find);
    int n = (int)strlen(with), hits = g_nhits;
    if (!hits) { set_status(g_find_q[0] ? "no matches" : "nothing to find"); return; }
    int from = g_marks[0].start, to = g_marks[hits - 1].end, old = to - from;
    int64_t now = old + (int64_t)hits * (n - (int)strlen(g_find_q));
    if (T->count - old + now > DOC_MAX_BYTES) { set_status("the document would be too large"); return; }
    char *text = (char *)malloc((size_t)now + 1);
    if (now > old) make_room((int)now - old);
    if (!text || T->count - old + now > T->cap || !undo_reserve(cur(), old + (int)now + 64)) {
        free(text);
        set_status("out of memory");
        return;
    }
    int len = 0, at = from;
    for (int i = 0; i < hits; i++) {
        memcpy(text + len, T->buf + at, (size_t)(g_marks[i].start - at));
        len += g_marks[i].start - at;
        memcpy(text + len, with, (size_t)n);
        len += n;
        at = g_marks[i].end;
    }
    // The edit core's own calls, not a paste: a paste drops every '\r'.
    uui_undo_break(&cur()->undo);
    uui_undo_begin(&cur()->undo);
    T->ed.sel_anchor = from;
    T->ed.cursor = to;
    T->ed.sel_active = 1;
    utext_sel_delete(T);
    uui_edit_insert_text(&T->ed, utext_edit_ops(), T, from, text, len);
    uui_undo_end(&cur()->undo);
    free(text);
    utext_sel_clear(T);
    T->ed.cursor = from;
    find_run(0);
    reveal_cursor();
    snprintf(g_status, sizeof g_status, "replaced %d", hits);
    ulogf("notepad: replaced %d\n", hits);
}

// What the find bar asked, from its keys and its buttons alike.
static void find_event(int event) {
    switch (event) {
    case UUI_FIND_CHANGED:     find_run(1); break;
    case UUI_FIND_NEXT:        find_step(+1); break;
    case UUI_FIND_PREV:        find_step(-1); break;
    case UUI_FIND_REPLACE:     replace_one(); break;
    case UUI_FIND_REPLACE_ALL: replace_all(); break;
    case UUI_FIND_CLOSE:       find_close(); break;
    default: break;   // UUI_FIND_LAID_OUT: every draw lays the window out
    }
}

static void find_open(void) {
    if (reading()) set_view(VIEW_SPLIT);   // a match is shown in the text
    g_find_open = 1;
    // A selection on one line seeds the query, as in every editor.
    if (utext_sel_present(T)) {
        int s, e;
        utext_sel_range(T, &s, &e);
        if (e - s > 0 && e - s < UUI_TEXTBOX_MAX - 1) {
            char seed[UUI_TEXTBOX_MAX];
            int k = 0;
            for (int i = s; i < e && T->buf[i] != '\n'; i++) seed[k++] = T->buf[i];
            seed[k] = '\0';
            if (k == e - s) uui_textbox_set_text(&g_find.field, seed);
        }
    }
    uui_findbar_activate(&g_find);
    find_run(0);
}

static void find_close(void) {
    g_find_open = 0;
    uui_findbar_release_keys(&g_find);
    T->marks = NULL;
    T->mark_count = 0;
    g_nhits = 0;
    g_hit_cur = -1;
}

// --- item state -------------------------------------------------------
//
// Asked by the menu bar AND the command bar, per item, every draw: there
// is no "refresh the menu" step anywhere in this app.
static unsigned menu_item_flags(int code) {
    struct doc *d = cur();
    if (code >= CMD_FORMAT && code < CMD_FORMAT + NP_FMT_COUNT) {
        if (reading() || !md_tools()) return UUI_MI_DISABLED;
        return code <= CMD_FORMAT + NP_FMT_H3 && np_heading(T) == code - CMD_FORMAT ? UUI_MI_CHECKED : 0;
    }
    // Copy and Select All are the page's while it has the keys.
    if (page_has_keys() && code == CMD_COPY) return uui_markdown_has_selection(&g_md) ? 0 : UUI_MI_DISABLED;
    // Over the finished page alone nothing edits the text behind it.
    if (reading()) switch (code) {
    case CMD_UNDO: case CMD_REDO: case CMD_DELETE: case CMD_CUT: case CMD_PASTE:
    case CMD_PARAGRAPH: case CMD_FIND_NEXT: case CMD_FIND_PREV:
        return UUI_MI_DISABLED;
    default: break;
    }
    switch (code) {
    case CMD_SAVE:   // an unnamed document's Save is Save as -- Windows' and Kate's
        return doc_dirty(d) || !dpath(d)[0] ? 0 : UUI_MI_DISABLED;
    case CMD_UNDO:
        return uui_undo_can_undo(&d->undo) ? 0 : UUI_MI_DISABLED;
    case CMD_REDO:
        return uui_undo_can_redo(&d->undo) ? 0 : UUI_MI_DISABLED;
    case CMD_DELETE:
    case CMD_CUT:
    case CMD_COPY:
        return utext_sel_present(T) ? 0 : UUI_MI_DISABLED;
    case CMD_PASTE:
        return g_clip_has_text ? 0 : UUI_MI_DISABLED;
    case CMD_STATUSBAR:
        return g_show_status ? UUI_MI_CHECKED : 0;
    case CMD_LINENUMS:
        return g_linenums ? UUI_MI_CHECKED : 0;
    case CMD_SHOWWS:
        return g_conf.show_ws ? UUI_MI_CHECKED : 0;
    case CMD_WORDWRAP:
        return utext_get_wrap(T) != UTEXT_WRAP_OFF ? UUI_MI_CHECKED : 0;
    case CMD_MARKDOWN:
        return d->view == VIEW_SPLIT ? UUI_MI_CHECKED : 0;
    case CMD_READ:
        return reading() ? UUI_MI_CHECKED : 0;
    case CMD_FIND:
        return g_find_open ? UUI_MI_CHECKED : 0;
    case CMD_ZOOM_IN:
        return font_px() >= NP_FONT_MAX ? UUI_MI_DISABLED : 0;
    case CMD_ZOOM_OUT:
        return font_px() <= NP_FONT_MIN ? UUI_MI_DISABLED : 0;
    case CMD_ZOOM_RESET:
        return g_conf.font_size ? 0 : UUI_MI_DISABLED;
    case CMD_FIND_NEXT:
        return g_find_q[0] ? 0 : UUI_MI_DISABLED;
    default:
        return 0;
    }
}

// --- drawing ----------------------------------------------------------

// THE OVERLAY BAR (ui/uui_scrollbar.h): a thin thumb at rest, the groove
// and a full thumb under the pointer -- the preview's beside it and the
// Start menu's look. No arrows: neither Windows 11 nor Plasma draws them.
#define NP_SCROLLBAR_FLAGS 0
static int g_vbar_hot, g_hbar_hot;
static int g_scrollbar_drag, g_hbar_drag;

// **utext WRAPS BY DIVIDING A WIDTH BY A CELL** (ui/utext.c), which is
// only true of a fixed advance, so everything that MEASURES or DRAWS the
// document selects the monospace family and puts the previous one back.
// The chrome is drawn by the toolkit afterwards, in the interface face.
static const struct ugfx_font *doc_font(void) {
    return ugfx_set_font(umonofont_get(&g_docfont, g_conf.font_size, "notepad"));
}

// THE PAGE'S AIR AND FACES, in the face just selected: asked before anything
// measures, since a row's height is part of every answer.
static void page_look(struct doc *d) {
    const struct ugfx_font *was = doc_font();
    int airy = g_conf.spacing == NP_SPACING_AIRY;
    d->text.leading = airy ? (ugfx_char_h() + 2) / 4 : 0;
    d->text.pad_x = airy ? ugfx_px(12) : 0;
    d->text.pad_y = airy ? ugfx_px(6) : 0;
    d->text.bold = d->text.italic = NULL;
    if (d->text.syntax) {
        d->text.bold = umonofont_get_variant(&g_boldfont, g_conf.font_size, "bold");
        d->text.italic = umonofont_get_variant(&g_italicfont, g_conf.font_size, "italic");
    }
    ugfx_set_font(was);
}

static void draw_scrollbar(struct ugfx_surface *s, int tx, int ty, int tw, int th) {
    int total, visible;
    utext_metrics(T, tw, th, &total, &visible);
    int bx, by, bw, bh;
    scrollbar_rect(tx, ty, tw, th, &bx, &by, &bw, &bh);
    // In PIXELS with the glide folded in, so the thumb moves with the lines.
    int total_px, vis_px, off_px;
    utext_bar_units(T, total, visible, &total_px, &vis_px, &off_px);
    // An overlay draws only its thumb: the column is the page's white.
    ugfx_fill_rect(s, bx, by, bw, bh, UTHEME_WHITE);
    uui_scrollbar_draw_overlay(s, bx, by, bw, bh, total_px, vis_px, off_px,
                               UTHEME_WHITE, UTHEME_TEXT,
                               (g_vbar_hot || g_scrollbar_drag) ? 255 : 0,
                               NP_SCROLLBAR_FLAGS | (g_scrollbar_drag ? UUI_SCROLLBAR_HELD : 0));
}

// The text columns a box holds, past the gutter -- measured as the
// widget measures, so the horizontal bar agrees with it.
static int doc_cols(int tw) {
    // text-measure-ok: inside doc_font(), the mono family -- a fixed grid
    int cols = (tw - utext_gutter_width(T)) / ugfx_char_w();
    return cols < 1 ? 1 : cols;
}

static void draw_document(struct ugfx_surface *s, int focused) {
    if (reading()) return;   // the page covers it
    const struct ugfx_font *was_doc = doc_font();
    int tx, ty, tw, th;
    text_rect_for(s->w, s->h, &tx, &ty, &tw, &th);
    // The caret shows only with keyboard focus and nothing over the
    // text taking the keys: a modal, an open menu, the find field.
    int caret = focused && !modal_up() &&
                !uui_menubar_is_open(&g_menu) && !uapp_context_menu_is_open() &&
                !(g_find_open && uui_findbar_active(&g_find));
    utext_draw(T, s, tx, ty, tw, th, UTHEME_TEXT, UTHEME_WHITE, UTHEME_SELECTION, caret);
    draw_scrollbar(s, tx, ty, tw, th);

    if (hbar_h() > 0) {
        int bx, by, bw, bh;
        hbar_rect(tx, ty, tw, th, &bx, &by, &bw, &bh);
        ugfx_fill_rect(s, bx, by, bw + scrollbar_w(), bh, UTHEME_WHITE);   // and the corner
        uui_scrollbar_draw_overlay(s, bx, by, bw, bh,
                                   utext_widest_line(T, tw, th), doc_cols(tw), T->hscroll,
                                   UTHEME_WHITE, UTHEME_TEXT,
                                   (g_hbar_hot || g_hbar_drag) ? 255 : 0,
                                   NP_SCROLLBAR_FLAGS | UUI_SCROLLBAR_HORIZ);
    }
    // The splitter's band on the page's white rather than the window grey
    // -- it draws only its hairline at rest.
    if (cur()->view == VIEW_SPLIT)
        ugfx_fill_rect(s, g_split.x, g_split.y, g_split.w, g_split.h, UTHEME_WHITE);
    ugfx_set_font(was_doc);
}

// THE PREVIEW FOLLOWS THE EDITOR: fed the buffer again when it changed,
// and scrolled to the block holding the editor's top line whenever that
// line or the text moved. Both are a walk of the document, so neither
// happens on a frame where nothing did.
static unsigned g_md_rev;
static int g_md_top = -1;

// THE TOP STAYS PUT ACROSS A RESIZE. utext's scroll counts from the
// bottom (utext.h), so a window opened at one size and then given its
// remembered one showed a file from line 30. The first character on
// screen is remembered per frame and put back at the top after a resize.
static int g_view_w, g_view_h, g_view_top;

static void keep_top(int cw, int ch) {
    const struct ugfx_font *was_doc = doc_font();
    int tx, ty, tw, th;
    text_rect_for(cw, ch, &tx, &ty, &tw, &th);
    if (g_view_doc == g_cur && (tw != g_view_w || th != g_view_h))
        utext_scroll_index_to_top(T, tw, th, g_view_top);
    g_view_w = tw;
    g_view_h = th;
    g_view_doc = g_cur;
    g_view_top = utext_top_index(T, tw, th);
    ugfx_set_font(was_doc);
}

static void sync_preview(int cw, int ch) {
    if (!has_preview(cur())) { g_md_doc = -1; return; }
    int changed = 0;
    if (g_md_doc != g_cur || g_md_rev != T->rev) {
        uui_markdown_set_text_live(&g_md, T->buf, T->count);
        g_md_doc = g_cur;
        g_md_rev = T->rev;
        changed = 1;
    }
    const struct ugfx_font *was_doc = doc_font();
    int tx, ty, tw, th;
    text_rect_for(cw, ch, &tx, &ty, &tw, &th);
    int top = utext_top_line(T, tw, th);
    ugfx_set_font(was_doc);
    if (changed || top != g_md_top) {
        g_md.scroll = top == 0 ? 0 : uui_markdown_y_of(&g_md, utext_line_index(T, top));
        g_md_top = top;
    }
}

// The source index the page has at its top: the last line drawn at or above
// it. Each ask walks the document, so this is for a change of view alone.
static int page_top_index(void) {
    int lo = 0, hi = utext_line_count(T) - 1;
    while (lo < hi) {
        int m = (lo + hi + 1) / 2;
        if (uui_markdown_y_of(&g_md, utext_line_index(T, m)) <= g_md.scroll) lo = m;
        else hi = m - 1;
    }
    return utext_line_index(T, lo);
}

// THE PLACE BEING READ IS KEPT: into Read the page starts at the text's top
// line (sync_preview(), told by g_md_doc that the page is another one), and
// out of it the text starts at the page's.
static void set_view(int view) {
    if (view == cur()->view || !g_app) return;
    int top = reading() && g_md_doc == g_cur ? page_top_index() : -1;
    cur()->view = view;
    g_md_doc = -1;
    if (reading()) find_close();
    if (top < 0) return;
    const struct ugfx_font *was_doc = doc_font();
    int tx, ty, tw, th;
    text_rect_for(uapp_width(g_app), uapp_height(g_app), &tx, &ty, &tw, &th);
    utext_scroll_index_to_top(T, tw, th, top);
    g_view_w = tw;   // keep_top() has nothing to put back
    g_view_h = th;
    g_view_top = top;
    ugfx_set_font(was_doc);
}

static void reveal_cursor(void) {
    if (!g_app) return;
    const struct ugfx_font *was_doc = doc_font();
    int tx, ty, tw, th;
    text_rect_for(uapp_width(g_app), uapp_height(g_app), &tx, &ty, &tw, &th);
    utext_reveal_cursor(T, tw, th);
    ugfx_set_font(was_doc);
}

// --- the documents' callbacks (ui/uui_document.h) -------------------

static void open_requested(struct uapp *a, const char *path);

// WHAT AN EDITOR CALLS A TEXT FILE is a convention about the NAME, not a
// probe: any file at all opens in an editor, and "All files" is beside it.
#define TEXT_EXTS ".txt .md .conf .log .c .h .py .sh .cfg .ini .json " \
                  ".desktop .scheme .saver .ids .service"

static int keep_text(void *ctx, const char *dir, const struct ulist_entry *e) {
    (void)ctx; (void)dir;
    if (e->is_dir) return 0;
    const char *dot = strrchr(e->name, '.');
    return dot && uopen_ext_matches(TEXT_EXTS, dot);
}

static void doc_dialog(struct uui_document *ud, int saving, struct uui_filedialog_opts *o) {
    (void)ud; (void)saving;
    static const struct uui_filedialog_filter types[] = {
        { "Text files", keep_text, 0, 0 },
        UUI_FILEDIALOG_ALL_FILES,
    };
    o->filters = types;
    o->filter_count = (int)(sizeof types / sizeof types[0]);
    uui_menubar_close(&g_menu);   // a modal owns the input
}

// Open ADDS a tab (or reuses a pristine one, or opens a window).
static int doc_load(struct uui_document *ud, const char *path) {
    (void)ud;
    open_requested(g_app, path);
    return 1;
}

static int doc_index(const struct uui_document *ud) {
    for (int i = 0; i < g_ndocs; i++) if (&g_docs[i]->ud == ud) return i;
    return -1;
}

// Asked about: shown first, with nothing of the window's own open over it.
static void doc_show(struct uui_document *ud) {
    switch_to(doc_index(ud));
    uui_menubar_close(&g_menu);
    uui_ctxmenu_close();
    if (g_app) {
        // HERE as well as in on_motion: Alt+F4 and the X move no pointer, so
        // a gate that ran only on motion would leave the I-beam showing.
        uapp_set_cursor(g_app, WIN_CURSOR_DEFAULT);
        uapp_redraw(g_app);
    }
}

// Saved or discarded by a close: the tab goes.
static void doc_closed(struct uui_document *ud) {
    doc_remove(doc_index(ud));
    if (g_app) uapp_redraw(g_app);
}

// Not const: .recent is uapp's list, set once the window exists.
static struct uui_document_desc g_doc_desc = {
    .app_name = "Notepad",
    .chooser = &g_fd,
    .save = save_file,
    .load = doc_load,
    .dialog = doc_dialog,
    .show = doc_show,
    .closed = doc_closed,
};

// --- closing: tabs and the window -------------------------------------

static void close_tab(struct uapp *a, int i) {
    (void)a;
    if (i < 0 || i >= g_ndocs) return;
    switch_to(i);
    refresh_tabs();   // the dirty flags, as of now
    uui_document_close(&cur()->ud);
}

// --- commands ---------------------------------------------------------
//
// The ONE place a command happens: the menu, the command bar and the
// keys all route here.

// --- the options and what is kept between runs -------------------------

static void conf_store(void) {
    np_conf_save(&g_conf, &g_conf_saved);
    g_conf_saved = g_conf;
}

// A list of paths, one a line: ~/.local/state/notepad/session.
// Each path is handed to `fn` until it answers 0; the file is read whole,
// at its own size. How many were handed over.
static int paths_each(const char *file, int (*fn)(const char *path, void *ctx), void *ctx) {
    uint8_t *buf = NULL;
    size_t got = 0;
    if (ufile_slurp(file, 0, &buf, &got) != UFILE_OK) return 0;
    int n = 0;
    for (size_t i = 0; i < got; ) {
        size_t e = i;
        while (e < got && buf[e] != '\n') e++;
        size_t len = e - i;
        char *p = len > 0 ? strndup((const char *)buf + i, len) : NULL;
        if (p) {
            n++;
            int more = fn(p, ctx);
            free(p);
            if (!more) break;
        }
        i = e + 1;
    }
    free(buf);
    return n;
}

// The file a list is written to, emptied; -1 when it cannot be.
static int paths_create(const char *file) {
    return file ? sys_open(file, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC) : -1;
}

static void paths_line(int fd, const char *path) {
    sys_write(fd, path, strlen(path));
    sys_write(fd, "\n", 1);
}

static void recent_clear(void) {
    if (recent()) uui_recent_clear(recent());
    set_status("recent files cleared");
}

// THE TABS, written when the window starts closing -- before the asks
// for unsaved tabs remove them one by one. Unnamed tabs are not kept.
static void session_save(void) {
    int fd = paths_create(NOTEPAD_SESSION);
    if (fd < 0) return;
    for (int i = 0; i < g_ndocs; i++)
        if (dpath(g_docs[i])[0]) paths_line(fd, dpath(g_docs[i]));
    sys_close(fd);
}

static void session_written(void *ctx) { (void)ctx; session_save(); }

static int session_take(const char *path, void *ctx) {
    open_path((struct uapp *)ctx, path);
    return 1;
}

static void session_restore(struct uapp *a) {
    int n = paths_each(NOTEPAD_SESSION, session_take, a);
    if (n) ulogf("notepad: reopened %d tab(s)\n", n);
}

// OPEN, or open in a WINDOW of its own when the options say so -- unless
// this window holds nothing yet, which Open fills either way.
static void open_requested(struct uapp *a, const char *path) {
    int already = 0;
    for (int i = 0; i < g_ndocs; i++) if (strcmp(dpath(g_docs[i]), path) == 0) already = 1;
    if (g_conf.open_window && !already && !doc_pristine(cur())) {
        recent_push(path);
        uapp_spawn(a, "/bin/wm/apps/notepad", path);
        set_status("opened in a new window");
        return;
    }
    open_path(a, path);
}

static void on_prefs_commit(const struct np_conf *next) {
    struct np_conf was = g_conf;
    g_conf = *next;
    conf_store();
    for (int i = 0; i < g_ndocs; i++) {
        struct doc *d = g_docs[i];
        doc_apply_conf(d);
        page_look(d);
        if (g_conf.wrap != was.wrap)
            utext_set_wrap(&d->text, g_conf.wrap ? UTEXT_WRAP_WORD : UTEXT_WRAP_OFF);
        if (g_conf.preview != was.preview) d->view = view_for(d);
    }
    uui_menubar_set_folded(&g_menu, !g_conf.menubar);
    if (g_conf.preview_below != was.preview_below) g_split.horizontal = !g_conf.preview_below;
    // NONE KEPT MEANS NONE KEPT: Notepad's files off the system's list too,
    // or they stay in its jump list and come back with the option.
    if (recent()) {
        if (g_conf.recent_max == 0 && was.recent_max > 0) uui_recent_clear(recent());
        uui_recent_set_max(recent(), g_conf.recent_max);
    }
    ulogf("notepad: options applied tab %d wrap %d font %d\n", g_conf.tab_width, g_conf.wrap,
          g_conf.font_size);
    if (g_app) { reveal_cursor(); uapp_redraw(g_app); }
}

// The document's size, a step at a time; the option the Options window shows.
static void zoom(int code) {
    int px = font_px(), step = px >= 24 ? 4 : px >= 14 ? 2 : 1;
    if (code == CMD_ZOOM_RESET) px = 0;
    else px += code == CMD_ZOOM_IN ? step : -step;
    if (px && px < NP_FONT_MIN) px = NP_FONT_MIN;
    if (px > NP_FONT_MAX) px = NP_FONT_MAX;
    g_conf.font_size = px == ugfx_font_session_px() ? 0 : px;
    conf_store();
    page_look(cur());
    reveal_cursor();
}

// The paragraph button's menu, under it.
static void open_paragraph_menu(struct uapp *a) {
    for (int i = 0; i < g_tb.count; i++) {
        int x, y, w, h;
        if (g_tb.items[i].code != CMD_PARAGRAPH || !uui_toolbar_item_rect(&g_tb, i, &x, &y, &w, &h)) continue;
        uapp_context_menu(a, g_para_rows, g_para_count, x, y + h);
        return;
    }
}

// CLOSING SEVERAL TABS ASKS FIRST, when the options say to -- Windows
// Terminal's and every browser's question -- and then the unsaved ones
// are asked about one by one, as before.
static void ask_close_all(struct uapp *a) {
    if (uui_dialog_is_open(&g_ask)) return;
    static const struct uui_dialog_button btns[] = {
        { "Close tabs", ASK_CLOSE_ALL, 0 }, { "Cancel", ASK_CANCEL, 0 },
    };
    snprintf(g_ask_line, sizeof g_ask_line, "Close all %d tabs?", g_ndocs);
    g_ask_rows[0] = g_ask_line;
    uui_menubar_close(&g_menu);
    uui_ctxmenu_close();
    uui_dialog_set_bounds(&g_ask, 0, 0, uapp_width(a), uapp_height(a));
    uui_dialog_open(&g_ask, "Close Notepad", g_ask_rows, 1, btns, 2, 0, ASK_CANCEL);
    uapp_set_cursor(a, WIN_CURSOR_DEFAULT);
    uapp_redraw(a);
}

// Asked only when nothing ELSE would be: an unsaved tab's own question
// already stops the close, and two questions in a row is one too many.
static int must_confirm_close(void) {
    return g_conf.confirm_close && g_ndocs > 1 && !g_close_ok && !any_dirty();
}

static int on_close_cb(struct uapp *a);

static void do_command(struct uapp *a, int code) {
    // An ACTION is an event a test waits for exactly once, so it is
    // never a layout line (docs/conventions/INDEX.md).
    ulogf("notepad: action %d\n", code);
    // dispatch-ok: THE SET IS THE APP'S OWN CMD_* LIST, which the menu,
    // the command bar and the key table all name -- the File Manager's
    // do_command() case: entries that are not uniform, one line each.
    // A Recent files row, or its Clear list: the helper opens it as Open's
    // choice (doc_load), into a tab or a window of its own.
    if (uui_document_command(&cur()->ud, code)) return;
    if (code >= CMD_FORMAT && code < CMD_FORMAT + NP_FMT_COUNT) {
        make_room(np_format_room(T));
        np_format(T, code - CMD_FORMAT);
        reveal_cursor();
        return;
    }
    switch (code) {
    case CMD_NEW:
        if (doc_new()) { switch_to(g_ndocs - 1); set_status("new tab"); }
        break;
    case CMD_OPTIONS:
        // Ctrl+M and ≡ fold the menu bar without us, and write the same key.
        g_conf.menubar = g_conf_saved.menubar = !g_menu.folded;
        np_prefs_open(a, &g_conf, on_prefs_commit, recent_clear);
        break;
    case CMD_OPEN:
        uui_document_open(&cur()->ud);
        break;
    case CMD_SAVE:
        refresh_tabs();   // the dirty flags, as of now
        uui_document_save(&cur()->ud);
        break;
    case CMD_SAVE_AS:
        refresh_tabs();
        uui_document_save_as(&cur()->ud);
        break;
    case CMD_CLOSE_TAB:
        close_tab(a, g_cur);
        break;
    case CMD_NEXT_TAB:
        switch_to((g_cur + 1) % g_ndocs);
        break;
    case CMD_PREV_TAB:
        switch_to((g_cur + g_ndocs - 1) % g_ndocs);
        break;
    case CMD_UNDO:
        if (utext_undo(T)) { reveal_cursor(); set_status("undone"); }
        break;
    case CMD_REDO:
        if (utext_redo(T)) { reveal_cursor(); set_status("redone"); }
        break;
    case CMD_SELECT_ALL:
        if (page_has_keys()) uui_markdown_select_all(&g_md);
        else utext_sel_all(T);
        set_status("selected all");
        break;
    case CMD_DELETE:
        if (utext_sel_present(T)) utext_sel_delete(T);
        break;
    case CMD_GOTO_TOP:
        T->ed.cursor = 0;
        utext_sel_clear(T);
        utext_scroll_top(T);
        break;
    case CMD_GOTO_END:
        T->ed.cursor = T->count;
        utext_sel_clear(T);
        utext_scroll_bottom(T);
        break;
    // THE VIEW MENU'S TOGGLES ARE THE OPTIONS, and are remembered the
    // same way: Windows Notepad keeps Word wrap and the status bar.
    case CMD_STATUSBAR:
        g_show_status = !g_show_status;
        conf_store();
        break;
    case CMD_LINENUMS:
        g_linenums = !g_linenums;
        for (int i = 0; i < g_ndocs; i++) g_docs[i]->text.gutter = g_linenums;
        conf_store();
        break;
    case CMD_SHOWWS:
        g_conf.show_ws = !g_conf.show_ws;
        for (int i = 0; i < g_ndocs; i++) g_docs[i]->text.show_ws = g_conf.show_ws;
        conf_store();
        break;
    case CMD_MARKDOWN:
        set_view(cur()->view == VIEW_SPLIT ? VIEW_EDIT : VIEW_SPLIT);
        break;
    case CMD_READ:
        set_view(reading() ? VIEW_EDIT : VIEW_READ);
        break;
    case CMD_PARAGRAPH:
        open_paragraph_menu(a);
        break;
    case CMD_ZOOM_IN:
    case CMD_ZOOM_OUT:
    case CMD_ZOOM_RESET:
        zoom(code);
        break;
    case CMD_WORDWRAP: {
        int on = utext_get_wrap(T) != UTEXT_WRAP_OFF;
        utext_set_wrap(T, on ? UTEXT_WRAP_OFF : UTEXT_WRAP_WORD);
        set_status(on ? "word wrap off" : "word wrap on");
        g_conf.wrap = !on;   // what the next document gets
        conf_store();
        break;
    }
    case CMD_FIND:
        if (g_find_open && uui_findbar_active(&g_find)) find_close();
        else find_open();
        break;
    case CMD_REPLACE:
        uui_findbar_show_replace(&g_find, 1);
        find_open();
        break;
    case CMD_FIND_NEXT:
        find_step(+1);
        break;
    case CMD_FIND_PREV:
        find_step(-1);
        break;
    case CMD_CUT:
        do_cut();
        break;
    case CMD_COPY:
        do_copy();
        break;
    case CMD_PASTE:
        do_paste();
        break;
    default:
        break;
    }
}

// --- keys -------------------------------------------------------------

// THE KEYS ARE notepad.ui's accel= (uapp binds them); these are the CUA
// clipboard keys, the second key of Cut, Copy and Paste, which a row does
// not name -- KDE lists only the first.
static int cua_key(struct uapp *a, int key, unsigned mods) {
    int cmd = key == KEY_INSERT && (mods & KEY_MOD_CTRL)  ? CMD_COPY
            : key == KEY_INSERT && (mods & KEY_MOD_SHIFT) ? CMD_PASTE
            : key == KEY_DELETE && (mods & KEY_MOD_SHIFT) ? CMD_CUT : 0;
    if (!cmd) return 0;
    if (!(menu_item_flags(cmd) & UUI_MI_DISABLED)) do_command(a, cmd);
    return 1;
}

// notepad.ui's Format accelerators: over the find field they would mark up
// the match behind it.
static int format_key(int key, unsigned mods) {
    return (mods & KEY_MOD_CTRL) && !(mods & KEY_MOD_ALT) &&
           (key == 0x02 || key == 'i' || key == 0x0B || (key >= '1' && key <= '3'));   // Ctrl+B, Ctrl+K
}

// Qt's ShortcutOverride (uapp_desc.wants_key): keys the text or the find
// field takes before notepad.ui's accelerators. The text keeps Delete,
// which Edit > Delete selection's row names -- bound, it would be greyed
// with nothing selected and swallow the key; the find field, which uapp
// does not see as a focused widget, keeps its editing keys.
static int wants_key(struct uapp *a, int key, unsigned mods) {
    (void)a;
    if (g_find_open && uui_findbar_active(&g_find)) return uui_edit_overrides(key, mods) || format_key(key, mods);
    return key == KEY_DELETE && !(mods & (KEY_MOD_CTRL | KEY_MOD_SHIFT | KEY_MOD_ALT));
}

static void editor_key(int key, unsigned mods) {
    g_page_held = 0;
    // Paging is about the VIEW rather than the text, so it is this app's:
    // a page here scrolls without moving the caret.
    if (key == KEY_PAGE_UP)   { utext_scroll(T, 5);  return; }
    if (key == KEY_PAGE_DOWN) { utext_scroll(T, -5); return; }

    // Everything else is the SHARED keymap (ui/uui_edit.h).
    if (utext_key(T, key, mods)) return;

    // Enter is declined by the core: a field commits, a document inserts
    // a newline. Over a selection the two are one step of the history.
    if (key == '\n' || key == '\r') {
        uui_undo_begin(&cur()->undo);
        utext_sel_delete(T);
        utext_insert(T, '\n');
        uui_undo_end(&cur()->undo);
    }
}

// --- Toykit callbacks -------------------------------------------------

static int g_dragging;
static struct udclick_run g_clicks;   // a double click selects a word, a triple the line
static int g_scrollbar_grab; // how far down the thumb the drag started
static int g_hbar_grab;

// Set when the router named a widget for the press now being delivered
// (on_widget runs before on_press for the same event), so a click a
// menu swallowed to dismiss itself never also moves the caret.
static int g_press_taken;

// docs/gui-guidelines.md: a GUI test asks the app where things are.
// `layout scrollbar` LEADS every frame -- tests cut the log there.
static void log_layout(struct uapp *a) {
    int tx, ty, tw, th, x, y, w, h;
    text_rect_for(uapp_width(a), uapp_height(a), &tx, &ty, &tw, &th);
    scrollbar_rect(tx, ty, tw, th, &x, &y, &w, &h);
    uapp_logf_layout("notepad: layout scrollbar %d %d %d %d\n", x, y, w, h);
    uapp_logf_layout("notepad: layout text %d %d %d %d\n", tx, ty, tw, th);
    if (hbar_h() > 0) {
        hbar_rect(tx, ty, tw, th, &x, &y, &w, &h);
        uapp_logf_layout("notepad: layout hscrollbar %d %d %d %d\n", x, y, w, h);
    }
    uapp_logf_layout("notepad: layout tabcount %d current %d\n", g_ndocs, g_cur);
    uapp_logf_layout("notepad: layout mode %d\n", cur()->view);
    // THE GRID: where the first cell of text sits and how big a cell is,
    // in the document's mono face -- what notepad_client_test.py's UTF-8
    // checks count characters against (one cell each, two for a wide one).
    const struct ugfx_font *was = doc_font();
    uapp_logf_layout("notepad: layout grid %d %d %d %d\n", tx + utext_gutter_width(T), ty + T->pad_y,
                     ugfx_char_w(), utext_row_h(T));
    ugfx_set_font(was);
    uapp_log_layout(a, "notepad");
}

// THE TABS IN THE TITLE BAR, told to the compositor when they changed --
// asked every draw, so it is a sum over what they show and not a request.
static uint32_t g_tabs_told;
static void title_tabs(struct uapp *a) {
    static const char **labels;
    static int *icons;
    static int labels_cap, icons_cap;
    int n = g_conf.tabs == NP_TABS_TITLE ? g_ndocs : 0;
    uint32_t sum = 2166136261u ^ (uint32_t)n;
    if (!UGROW(labels, labels_cap, n + 1) || !UGROW(icons, icons_cap, n + 1)) return;
    for (int i = 0; i < n; i++) {
        labels[i] = g_tablist[i].label;
        icons[i] = WIN_TAB_ICON_PAGE | (g_tablist[i].modified ? WIN_TAB_F_MODIFIED : 0);
        for (const char *p = labels[i]; *p; p++) sum = (sum ^ (unsigned char)*p) * 16777619u;
        sum = (sum ^ (uint32_t)icons[i] ^ (i == g_cur ? 0x10000u : 0)) * 16777619u;
    }
    if (sum == g_tabs_told) return;
    uapp_set_tab_icons(a, icons, n);
    if (uapp_set_tabs(a, labels, n, g_cur)) g_tabs_told = sum;
}

static void on_tab(struct uapp *a, int tab, int action) {
    if (modal_up() || uui_dialog_is_open(&g_ask)) return;   // a question is up, over a strip or not
    if (action == WIN_TAB_SELECT) switch_to(tab);
    else if (action == WIN_TAB_CLOSE) close_tab(a, tab);
    else if (action == WIN_TAB_NEW) do_command(a, CMD_NEW);
    uapp_redraw(a);
}

static void on_tab_move(struct uapp *a, int from, int to) {
    if (modal_up() || uui_dialog_is_open(&g_ask)) return;
    doc_move(from, to);
    g_tabs_told = 0;
    title_tabs(a);
}

static void on_draw(struct uapp *a, struct uapp_draw *d) {
    struct ugfx_surface *s = uapp_surface(d);
    refresh_tabs();
    uui_document_show(NULL, &cur()->ud);   // the title follows the active tab
    title_tabs(a);
    page_look(cur());   // the desktop's font may have changed
    layout_chrome(s->w, s->h);
    if (g_show_status) update_indicators(s->w);
    if (g_find_open && (g_find_rev != T->rev || g_find_doc != g_cur)) find_run(0);
    keep_top(s->w, s->h);
    sync_preview(s->w, s->h);
    draw_document(s, uapp_focused(a));
    log_layout(a);
}

static void on_widget(struct uapp *a, int id, int reason) {
    if (reason == UUI_REASON_PRESS) g_press_taken = 1;
    // The menu bar's and the command bar's commits are uapp's to route:
    // they arrive at do_command(), never here.
    switch (id) {
    case ID_MD:
        if (reason != UUI_REASON_PRESS || !g_md.on_text) break;   // its bar and folds keep nobody's keys
        g_page_held = 1;
        if (g_find_open) uui_findbar_release_keys(&g_find);
        break;
    case ID_FIND:
        find_event(uui_findbar_take(&g_find));
        break;
    case ID_VIEW:
        if (g_view.selected >= 0) set_view(g_view.selected);
        break;
    case ID_ASK: {
        // **-1 IS "NOTHING WAS COMMITTED", AND IT ARRIVES EVERY PRESS** --
        // the dialog parks its code on the release.
        int code = uui_dialog_take_code(&g_ask);
        if (code < 0) break;
        if (code == ASK_CLOSE_ALL) {
            g_close_ok = 1;
            if (uui_document_close_all(a)) uapp_quit(a, 0);
        }
        break;
    }
    default:
        break;
    }
    uapp_redraw(a);
}

// The strip's own callbacks say what happened directly.
static void tab_selected(void *ctx, int i) { (void)ctx; switch_to(i); if (g_app) uapp_redraw(g_app); }
static void tab_closed(void *ctx, int i)   { (void)ctx; if (g_app) { close_tab(g_app, i); uapp_redraw(g_app); } }
static void tab_moved(void *ctx, int from, int to) { (void)ctx; doc_move(from, to); if (g_app) uapp_redraw(g_app); }
static void tab_new(void *ctx)             { (void)ctx; if (g_app) { do_command(g_app, CMD_NEW); uapp_redraw(g_app); } }

static void on_key(struct uapp *a, int key, unsigned mods) {
    int step = uui_tabs_key_step(key, mods);   // Ctrl+PgDn: the rows name Ctrl+Tab
    if (step) { do_command(a, step > 0 ? CMD_NEXT_TAB : CMD_PREV_TAB); uapp_redraw(a); return; }
    // THE FIND FIELD, while it has the keys: typing searches as it goes.
    if (g_find_open && uui_findbar_active(&g_find) && key != 0x06 &&
        uui_findbar_key(&g_find, key, mods)) {
        find_event(uui_findbar_take(&g_find));
        uapp_redraw(a);
        return;
    }

    if (cua_key(a, key, mods)) {
        uapp_redraw(a);
        return;
    }

    // Esc is NOT a quit key; Alt+F4 never reaches here (the WM asks
    // through on_close_cb). With find open, Esc closes it.
    if (key == 0x1B) {
        if (g_find_open) { find_close(); uapp_redraw(a); }
        return;
    }
    // Ctrl or Alt with a character is a shortcut, never typed.
    if (uui_key_is_shortcut(key, mods)) return;
    if (reading()) {   // the keys move the page; the text behind it is not typed into
        int line = ugfx_char_h() * 3, page = g_md.h - line;
        if (key == KEY_ARROW_UP || key == KEY_ARROW_DOWN) g_md.scroll += key == KEY_ARROW_DOWN ? line : -line;
        else if (key == KEY_PAGE_UP || key == KEY_PAGE_DOWN || key == ' ') g_md.scroll += key == KEY_PAGE_UP ? -page : page;
        else if (key == KEY_HOME) g_md.scroll = 0;
        else if (key == KEY_END) g_md.scroll = g_md.doc_h;
        uapp_redraw(a);   // the draw clamps it
        return;
    }

    make_room(1);
    unsigned rev = T->rev;
    editor_key(key, mods);
    if (T->rev != rev) g_status[0] = '\0';   // "opened" is old news once it is edited
    // THE CARET STAYS ON SCREEN: typing where the view is not looking has
    // to bring the view along.
    reveal_cursor();
    uapp_redraw(a);
}

// A click in the trough jumps there; on the thumb it starts a drag.
static int scrollbar_press(int px, int py, int tx, int ty, int tw, int th) {
    int bx, by, bw, bh;
    scrollbar_rect(tx, ty, tw, th, &bx, &by, &bw, &bh);
    int total, visible;
    utext_metrics(T, tw, th, &total, &visible);
    enum uui_scrollbar_zone z =
        uui_scrollbar_hit(bx, by, bw, bh, total, visible, T->scroll_offset,
                           px, py, NP_SCROLLBAR_FLAGS);
    switch (z) {
    case UUI_SB_NONE:  return 0;
    case UUI_SB_UP:    utext_scroll(T, 1); return 1;
    case UUI_SB_DOWN:  utext_scroll(T, -1); return 1;
    case UUI_SB_ABOVE: utext_scroll(T, visible); return 1;
    case UUI_SB_BELOW: utext_scroll(T, -visible); return 1;
    case UUI_SB_THUMB: {
        // WHERE on the thumb, or the thumb leaps by that much on the drag.
        int thumb_y, thumb_h;
        uui_scrollbar_thumb_rect(by, bh, total, visible, T->scroll_offset,
                                  &thumb_y, &thumb_h, bw, NP_SCROLLBAR_FLAGS);
        g_scrollbar_grab = py - thumb_y;
        g_scrollbar_drag = 1;
        return 1;
    }
    }
    return 1;
}

// hscroll is the app's to clamp: utext has no view to measure against
// outside a draw.
static void clamp_hscroll(int tw, int th) {
    int max = utext_widest_line(T, tw, th) - doc_cols(tw);
    if (max < 0) max = 0;
    if (T->hscroll > max) T->hscroll = max;
    if (T->hscroll < 0) T->hscroll = 0;
}

static int hbar_press(int px, int py, int tx, int ty, int tw, int th) {
    if (hbar_h() <= 0) return 0;
    int bx, by, bw, bh;
    hbar_rect(tx, ty, tw, th, &bx, &by, &bw, &bh);
    int cols = doc_cols(tw);
    int total = utext_widest_line(T, tw, th);
    unsigned flags = NP_SCROLLBAR_FLAGS | UUI_SCROLLBAR_HORIZ;
    enum uui_scrollbar_zone z =
        uui_scrollbar_hit(bx, by, bw, bh, total, cols, T->hscroll, px, py, flags);
    switch (z) {
    case UUI_SB_NONE:  return 0;
    case UUI_SB_UP:    T->hscroll -= 1;    break;   // the LEFT arrow
    case UUI_SB_DOWN:  T->hscroll += 1;    break;
    case UUI_SB_ABOVE: T->hscroll -= cols; break;
    case UUI_SB_BELOW: T->hscroll += cols; break;
    case UUI_SB_THUMB: {
        int thumb_x, thumb_w;
        uui_scrollbar_thumb_rect(bx, bw, total, cols, T->hscroll,
                                  &thumb_x, &thumb_w, bh, flags);
        g_hbar_grab = px - thumb_x;
        g_hbar_drag = 1;
        return 1;
    }
    }
    clamp_hscroll(tw, th);
    return 1;
}

static void on_wheel(struct uapp *a, int notches) {
    // Only reached when no widget took the wheel (the preview takes its
    // own). Three lines a notch.
    utext_scroll(T, notches * 3);
    uapp_redraw(a);
}

// A SECONDARY CLICK ARMS THE CONTEXT MENU; it opens on the RELEASE.
static int g_ctx_armed;
static int g_ctx_x, g_ctx_y;

static int in_editor(struct uapp *a, int x, int y) {
    if (reading()) return 0;
    int ew = editor_w(uapp_width(a));
    return x < ew && y >= chrome_top() && y < uapp_height(a) - statusbar_h();
}

static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    if (g_press_taken) { g_press_taken = 0; return; }
    if (modal_up()) return;   // the modal keeps it
    if (!in_editor(a, x, y)) return;
    g_page_held = 0;

    if (buttons & 0x2) {
        uui_menubar_close(&g_menu);  // one popup at a time
        g_ctx_armed = 1;
        g_ctx_x = x;
        g_ctx_y = y;
        uapp_redraw(a);
        return;   // NEVER moves the caret: it acts on the selection there
    }

    const struct ugfx_font *was_doc = doc_font();
    int tx, ty, tw, th;
    text_rect_for(uapp_width(a), uapp_height(a), &tx, &ty, &tw, &th);
    if (scrollbar_press(x, y, tx, ty, tw, th)) {
    } else if (hbar_press(x, y, tx, ty, tw, th)) {
    } else if (x < tx + tw && y >= ty && y < ty + th) {
        // A click in the text gives it the keys back from the find field.
        if (g_find_open) uui_findbar_release_keys(&g_find);
        int n = udclick_count(&g_clicks, x, y);
        if (n == 2) utext_sel_word(T, utext_char_at_point(T, tx, ty, tw, th, x, y));
        else if (n == 3) utext_sel_line(T, utext_char_at_point(T, tx, ty, tw, th, x, y));
        else {
            T->ed.cursor = utext_index_at_point(T, tx, ty, tw, th, x, y);
            utext_sel_start(T);
        }
        if (T->ed.undo) uui_undo_break(T->ed.undo);   // a moved caret ends a typing run
        g_dragging = n == 1;   // a drag from a word or line would undo it
    }
    uapp_redraw(a);
    ugfx_set_font(was_doc);
}

static void on_motion(struct uapp *a, int x, int y, unsigned buttons) {
    const struct ugfx_font *was_doc = doc_font();
    int tx, ty, tw, th;
    text_rect_for(uapp_width(a), uapp_height(a), &tx, &ty, &tw, &th);

    // The I-beam over the text and nothing else, set on EVERY motion --
    // it is a state. Not under a modal (the toolkit walks through an
    // overlay, docs/roadmap/bugs.md), and not over the splitter, whose own
    // resize cursor the toolkit names.
    if (!modal_up() && in_editor(a, x, y)) {
        int over_text = x >= tx && x < tx + tw && y >= ty && y < ty + th &&
                        !uui_menubar_is_open(&g_menu) &&
                        !uui_dialog_is_open(&g_ask) &&
                        !(g_find_open && uui_hit(g_find.x, g_find.y, g_find.w, g_find.h, x, y));
        uapp_set_cursor(a, over_text ? WIN_CURSOR_TEXT : WIN_CURSOR_DEFAULT);
    }

    // The overlay bars widen under the pointer.
    {
        int bx, by, bw, bh, vhot, hhot = 0;
        scrollbar_rect(tx, ty, tw, th, &bx, &by, &bw, &bh);
        vhot = uui_hit(bx, by, bw, bh, x, y);
        if (hbar_h() > 0) {
            hbar_rect(tx, ty, tw, th, &bx, &by, &bw, &bh);
            hhot = uui_hit(bx, by, bw, bh, x, y);
        }
        if (vhot != g_vbar_hot || hhot != g_hbar_hot) {
            g_vbar_hot = vhot;
            g_hbar_hot = hhot;
            uapp_redraw(a);
        }
    }

    if (!buttons) { ugfx_set_font(was_doc); return; }
    if (g_scrollbar_drag) {
        int total, visible;
        utext_metrics(T, tw, th, &total, &visible);
        if (total > visible) {
            int bx, by, bw, bh;
            scrollbar_rect(tx, ty, tw, th, &bx, &by, &bw, &bh);
            utext_scroll_set(T,
                uui_scrollbar_offset_for_drag(by, bh, total, visible, y,
                                               g_scrollbar_grab, bw, NP_SCROLLBAR_FLAGS));
            uapp_redraw(a);
        }
    } else if (g_hbar_drag) {
        int bx, by, bw, bh;
        hbar_rect(tx, ty, tw, th, &bx, &by, &bw, &bh);
        T->hscroll = uui_scrollbar_offset_for_drag(bx, bw, utext_widest_line(T, tw, th),
                                                   doc_cols(tw), x, g_hbar_grab, bh,
                                                   NP_SCROLLBAR_FLAGS | UUI_SCROLLBAR_HORIZ);
        uapp_redraw(a);
    } else if (g_dragging) {
        T->ed.cursor = utext_index_at_point(T, tx, ty, tw, th, x, y);
        uapp_redraw(a);
    }
    ugfx_set_font(was_doc);
}

static void on_release(struct uapp *a, int x, int y, unsigned buttons) {
    (void)x; (void)y; (void)buttons;
    g_dragging = 0;
    g_scrollbar_drag = 0;
    g_hbar_drag = 0;
    if (g_ctx_armed) {
        g_ctx_armed = 0;
        if (!modal_up()) uapp_context_menu(a, g_ctx_rows, g_ctx_count, g_ctx_x, g_ctx_y);
    }
    uapp_redraw(a);
}

// A file named on the command line, opened once the window exists --
// the File Manager spawns this with a path (Handles= in the .desktop).
static const char *g_arg_path;   // argv's, which lasts the process

// Somebody replaced the clipboard -- possibly this app. Paste greys and
// ungreys with it.
static void on_clipboard_cb(struct uapp *a, int op, unsigned serial) {
    (void)op; (void)serial;
    clip_refresh();
    uapp_redraw(a);
}

static void on_open_cb(struct uapp *a) {
    g_app = a;
    if (!doc_new()) { uapp_quit(a, 1); return; }
    g_cur = 0;

    if (recent()) uui_recent_set_max(recent(), g_conf.recent_max);
    g_doc_desc.recent = recent();
    uui_markdown_init(&g_md);
    uui_findbar_init(&g_find);
    g_find.pill = 1;
    g_find.can_replace = 1;
    uui_splitter_init(&g_split, !g_conf.preview_below, 500);
    g_split.line = UUI_ROLE(separator);
    uui_tabs_init(&g_tabs, g_tablist, 0, 0);
    g_tabs.on_select = tab_selected;
    g_tabs.on_close = tab_closed;
    g_tabs.on_new = tab_new;
    g_tabs.on_move = tab_moved;
    g_tabs.show_new = 1;
    g_tabs.baseline = UUI_ROLE(separator);   // a light rule over the white page
    refresh_tabs();
    clip_refresh();   // the broadcast only fires on a CHANGE, so ask once

    uui_dialog_init(&g_ask);
    uui_statusbar_init(&g_statusbar);
    update_indicators(uapp_width(a));   // and the panes

    // AFTER the widgets exist: opening writes the status and the title.
    if (g_conf.reopen) session_restore(a);
    if (g_arg_path) open_path(a, g_arg_path);
    uui_document_set_closing(session_written, NULL);
    uui_document_show(a, &cur()->ud);
}

// The X, Alt+F4, the window menu and File > Exit. The questions are the
// documents' (ui/uui_document.h), which quit once each unsaved tab is
// answered. A close while a question is up is refused -- under a TAB's
// close it becomes the window's, the answer going on to the other tabs.
//
// THE SESSION IS WRITTEN AS THE CLOSE BEGINS, before the answers remove
// tabs (session_written(), the documents' closing hook) -- and under a
// tab's close, once that tab is gone: written earlier, a tab the user
// just chose to close would reopen next time.
static int on_close_cb(struct uapp *a) {
    refresh_tabs();   // the dirty flags, as of now
    if (uapp_question_open(a)) {
        ulogf("notepad: close while asking -- document %d\n", uui_document_busy());
        return uui_document_close_all(a);
    }
    if (must_confirm_close()) { session_save(); ask_close_all(a); return 0; }
    return uui_document_close_all(a);
}

// SIZED FROM THE FONT: ninety-two columns of the document's face -- room for
// Markdown's two halves -- and twenty-three rows, plus the chrome -- the desktop stays visible around it. Runs before on_open, so the bars it measures
// are initialised in main().
static void default_size(int *w, int *h) {
    const struct ugfx_font *was = doc_font();
    // text-measure-ok: the mono family -- the document is a fixed grid
    int cw = ugfx_char_w(), chh = ugfx_char_h() + (g_conf.spacing == NP_SPACING_AIRY ? (ugfx_char_h() + 2) / 4 : 0);
    ugfx_set_font(was);
    *w = 92 * cw + scrollbar_w();
    *h = 23 * chh + menubar_h() + toolbar_h() + tabs_h() + uui_statusbar_height(&g_statusbar);
}

int main(int argc, char **argv) {
    if (argc > 1 && argv[1][0]) g_arg_path = argv[1];
    np_conf_load(&g_conf);
    g_conf_saved = g_conf;
    // Never freed: the menu rows live in the builder.
    struct uui_builder *ui = np_prefs_load(NAMES, (int)(sizeof NAMES / sizeof NAMES[0]));
    int bar_count;
    const struct uui_menu_item *bar_rows = uui_builder_menu(ui, "bar", &bar_count);
    g_ctx_rows = uui_builder_menu(ui, "ctx", &g_ctx_count);
    g_para_rows = uui_builder_menu(ui, "paragraph", &g_para_count);
    if (uui_builder_error(ui)) return uui_builder_run_error(ui);

    uui_menubar_init(&g_menu, bar_rows, bar_count);
    uui_menubar_set_folded(&g_menu, !g_conf.menubar);   // uapp's at open too; default_size() asks before it
    uui_toolbar_init(&g_tb, tb_plain, (int)(sizeof tb_plain / sizeof tb_plain[0]));
    uui_segmented_init(&g_view, VIEWS, 3, VIEW_EDIT);
    g_view.snug = 1;
    g_tb.controls = g_tb_controls;
    g_tb.control_count = 1;
    g_tb_controls[0].hidden = 1;
    g_tb.bg = UUI_ROLE(panel_bg);   // the title bar's chosen tab is this colour, and joins it
    g_tb.accent_latch = 1;
    g_tb.widest_menu = "Heading 1";
    g_tb.overflow = 1;
    uui_statusbar_init(&g_statusbar);

    struct uapp_desc desc = {
        .title        = "Untitled - Notepad",
        .app_id       = "notepad",
        .on_size      = default_size,
        .x            = 180,
        .y            = 90,
        // Resizable with no resize code: the text area is derived from
        // the content size. The minimum is the one tools/tests/gui/popup_test.py
        // opens it at.
        .flags        = UAPP_RESIZABLE,
        .min_w        = 240,
        .min_h        = 120,
        .tick_ms      = 500,
        .widgets      = g_widgets,
        .widget_count = (int)(sizeof g_widgets / sizeof g_widgets[0]),
        .on_open      = on_open_cb,
        .on_draw      = on_draw,
        .on_widget    = on_widget,
        .on_command   = do_command,
        .on_tab       = on_tab,
        .on_tab_move  = on_tab_move,
        .item_flags   = menu_item_flags,
        .wants_key    = wants_key,
        .on_key       = on_key,
        .on_press     = on_press,
        .on_motion    = on_motion,
        .on_release   = on_release,
        .on_wheel     = on_wheel,
        .on_clipboard = on_clipboard_cb,
        .on_close     = on_close_cb,
    };
    return uapp_run(&desc);
}
