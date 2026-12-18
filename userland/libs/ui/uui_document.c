// uui_document.c -- the document app's chores (ui/uui_document.h).
//
// THE QUESTIONS ARE ONE ENGINE, `g_eng`: one document's settle (Paint's
// New, a tab's close) or the window's close walking every unsaved one.
// Every answer arrives later, in a callback -- or AT ONCE, under a headless
// test's uui_msgbox_answer_with() -- so each step sets the state it needs
// BEFORE it opens a box or calls the app, and reads nothing after.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui/uui_document.h"
#include "ui/uui_msgbox.h"
#include "ui/uui_recent.h"
#include "base/upath.h"
#include "base/ulog.h"
#include "kpath.h"   // k_path_basename

enum { MODE_NONE = 0, MODE_ONE, MODE_ALL };
enum { STAGE_ASKING = 1, STAGE_SAVING };
enum { ANSWER_SAVE = 1, ANSWER_DISCARD, ANSWER_CANCEL };

static struct uui_document *g_head;    // every document, in the order made
static struct uapp *g_app;
static struct uui_document *g_active;  // whose title the window shows
static char *g_title;                  // the title last sent

static void (*g_closing)(void *ctx);
static void *g_closing_ctx;

// The chooser in flight, and what it is for.
static struct uui_document *g_choosing;
static int g_choose_saving;

static struct {
    int mode, stage;
    struct uui_document *doc;              // the one asked about
    void (*then)(struct uui_document *d, void *ctx);
    void *then_ctx;
    int is_close;                          // a uui_document_close(): a window close may take it over
    int taken_over;                        // ... and one did
} g_eng;

// --- names and the title --------------------------------------------------------

static int set_str(char **slot, const char *s) {
    char *c = NULL;
    if (s && s[0] && !(c = strdup(s))) return 0;
    free(*slot);
    *slot = c;
    return 1;
}

const char *uui_document_path(const struct uui_document *d) { return d && d->path ? d->path : ""; }

const char *uui_document_name(const struct uui_document *d) {
    if (d->name) return d->name;
    if (d->path) return k_path_basename(d->path);
    return d->desc->untitled ? d->desc->untitled : "Untitled";
}

static void refresh_title(void) {
    if (!g_app || !g_active) return;
    char *t = NULL;
    if (asprintf(&t, "%s%s - %s", uui_document_name(g_active), g_active->dirty ? "*" : "",
                 g_active->desc->app_name ? g_active->desc->app_name : "") < 0)
        return;
    // SENT ONLY WHEN IT CHANGES: a title is a message to the compositor,
    // and set_dirty() runs per keystroke and per stroke's motion.
    if (g_title && !strcmp(g_title, t)) { free(t); return; }
    free(g_title);
    g_title = t;
    uapp_set_title(g_app, t);
}

static void touched(struct uui_document *d) {
    if (d == g_active) refresh_title();
}

void uui_document_init(struct uui_document *d, const struct uui_document_desc *desc, void *user) {
    memset(d, 0, sizeof *d);
    d->desc = desc;
    d->user = user;
    struct uui_document **at = &g_head;
    while (*at) at = &(*at)->next;
    *at = d;
}

static void stop(void);

void uui_document_fini(struct uui_document *d) {
    for (struct uui_document **at = &g_head; *at; at = &(*at)->next)
        if (*at == d) { *at = d->next; break; }
    if (g_eng.mode != MODE_NONE && g_eng.doc == d) {
        ulog("document: the document asked about went\n");
        stop();
    }
    if (g_choosing == d) g_choosing = NULL;
    if (g_active == d) g_active = NULL;
    free(d->path);
    free(d->name);
    free(d->error);
    free(d->saving_to);
    d->path = d->name = d->error = d->saving_to = NULL;
    d->next = NULL;
}

void uui_document_show(struct uapp *a, struct uui_document *d) {
    if (a) {   // a window named afresh is sent its title, whatever was sent before
        g_app = a;
        free(g_title);
        g_title = NULL;
    }
    g_active = d;
    refresh_title();
}

void uui_document_set_dirty(struct uui_document *d, int dirty) {
    dirty = dirty != 0;
    if (d->dirty == dirty) return;
    d->dirty = dirty;
    touched(d);
}

int uui_document_dirty(const struct uui_document *d) { return d->dirty; }

int uui_document_set_path(struct uui_document *d, const char *path) {
    if (path == d->path) return 1;
    if (!set_str(&d->path, path)) { ulogf("document: no memory for the path %s\n", path); return 0; }
    d->named = 1;   // a save in flight named it itself
    touched(d);
    return 1;
}

int uui_document_set_name(struct uui_document *d, const char *name) {
    if (name == d->name) return 1;
    if (!set_str(&d->name, name)) return 0;
    touched(d);
    return 1;
}

void uui_document_set_error(struct uui_document *d, const char *why) { set_str(&d->error, why); }

void uui_document_set_closing(void (*fn)(void *ctx), void *ctx) {
    g_closing = fn;
    g_closing_ctx = ctx;
}

// --- the engine -------------------------------------------------------------------

static void reset(void) { memset(&g_eng, 0, sizeof g_eng); }

// Cancel, a failed or cancelled save: the whole close is given up, and the
// documents a window close had let go are asked about again next time.
static void end_walk(void) {
    reset();
    for (struct uui_document *d = g_head; d; d = d->next) d->let_go = 0;
}

static void stop(void) {
    if (g_eng.mode == MODE_ALL) ulog("document: the close stopped\n");
    end_walk();
}

int uui_document_busy(void) { return g_eng.mode != MODE_NONE; }

// A question the helper is waiting on that nobody can answer any more: a
// prompt closed without a word (ui/uui_nameask.h tells nothing of a
// Cancel). Given up, so the next request starts afresh.
static int stale(void) {
    if (g_eng.mode == MODE_NONE || !g_app || uapp_question_open(g_app)) return 0;
    ulog("document: a save prompt went unanswered -- starting afresh\n");
    stop();
    return 1;
}

static void ask(struct uui_document *d);
static void settled(struct uui_document *d);
static int begin_all(void);

static void step(void) {
    for (struct uui_document *d = g_head; d; d = d->next)
        if (d->dirty && !d->let_go) { ask(d); return; }
    end_walk();
    ulog("document: every document answered -- closing\n");
    if (g_app) uapp_quit(g_app, 0);
}

static void asked(void *ctx, int code);

static void ask(struct uui_document *d) {
    g_eng.doc = d;
    g_eng.stage = STAGE_ASKING;
    if (d->desc->show) d->desc->show(d);
    uui_document_show(NULL, d);
    char *msg = NULL;
    if (asprintf(&msg, "Save changes to %s?", uui_document_name(d)) < 0) msg = NULL;
    static const struct uui_msgbox_button btns[] = {
        { "Save", ANSWER_SAVE, UUI_MSGBOX_RETURN },
        { "Don't save", ANSWER_DISCARD, 0 },
        { "Cancel", ANSWER_CANCEL, UUI_MSGBOX_ESCAPE },
    };
    struct uui_msgbox m = {
        .title = d->desc->app_name, .message = msg ? msg : "Save changes?",
        .kind = UUI_MSGBOX_WARNING, .buttons = btns, .count = 3,
    };
    ulogf("document: asking about %s\n", uui_document_name(d));
    int ok = uui_msgbox_open(g_app, &m, asked, NULL);
    free(msg);   // the box copied it
    if (!ok && g_eng.stage == STAGE_ASKING && g_eng.doc == d) {
        ulog("document: the question could not open\n");
        stop();
    }
}

static void save_doc(struct uui_document *d, int as);

static void asked(void *ctx, int code) {
    (void)ctx;
    struct uui_document *d = g_eng.doc;
    if (g_eng.mode == MODE_NONE || g_eng.stage != STAGE_ASKING || !d) return;
    ulogf("document: answered %d about %s\n", code, uui_document_name(d));
    if (code == ANSWER_SAVE) {
        g_eng.stage = STAGE_SAVING;
        save_doc(d, 0);
    } else if (code == ANSWER_DISCARD) {
        settled(d);
    } else {
        stop();
    }
}

// `d` may be thrown away now: saved, discarded, or never changed.
static void settled(struct uui_document *d) {
    g_eng.doc = NULL;
    if (g_eng.mode == MODE_ONE) {
        void (*then)(struct uui_document *, void *) = g_eng.then;
        void *ctx = g_eng.then_ctx;
        int over = g_eng.taken_over;
        reset();
        if (then) then(d, ctx);   // may fini `d`
        if (over && begin_all() && g_app) uapp_quit(g_app, 0);
        return;
    }
    // LET GO FIRST: an app whose closed() keeps the document must not be
    // asked about it again in this walk.
    d->let_go = 1;
    if (d->desc->closed) d->desc->closed(d);   // may fini `d`
    step();
}

// After a save: a close waiting on it goes on, or stops.
static void finished(struct uui_document *d, int result) {
    if (g_eng.mode == MODE_NONE || g_eng.stage != STAGE_SAVING || g_eng.doc != d) return;
    if (result == UUI_DOC_DONE) settled(d);
    else stop();
}

// --- saving -----------------------------------------------------------------------

static void failed_box(struct uui_document *d) {
    char *msg = NULL;
    if (asprintf(&msg, "Could not save %s%s%s.", uui_document_name(d), d->error ? ": " : "",
                 d->error ? d->error : "") < 0)
        msg = NULL;
    static const struct uui_msgbox_button ok[] = { { "OK", 0, UUI_MSGBOX_RETURN | UUI_MSGBOX_ESCAPE } };
    struct uui_msgbox m = { .title = d->desc->app_name, .message = msg ? msg : "Could not save.",
                            .kind = UUI_MSGBOX_ERROR, .buttons = ok, .count = 1 };
    ulogf("document: %s\n", m.message);
    if (g_app) uui_msgbox_open(g_app, &m, NULL, NULL);
    free(msg);
}

void uui_document_saved(struct uui_document *d, int result) {
    char *path = d->saving_to;
    d->saving_to = NULL;
    if (result == UUI_DOC_DONE) {
        // OUT OF MEMORY NAMING IT, IT IS UNNAMED, never left under its OLD
        // name: the next Save would write this content over that file.
        if (path && !d->named && !uui_document_set_path(d, path)) {
            uui_document_set_path(d, NULL);
            ulogf("document: out of memory naming it %s -- the next Save asks where\n", path);
        }
        d->dirty = 0;
        touched(d);
        ulogf("document: saved %s\n", uui_document_name(d));
    } else if (result == UUI_DOC_FAILED) {
        failed_box(d);
    } else {
        result = UUI_DOC_CANCELLED;
        ulogf("document: the save of %s was cancelled\n", uui_document_name(d));
    }
    free(path);
    finished(d, result);
}

static int chooser(struct uui_document *d, int saving);

// Writes `d` to `path` through the app; answers what the app answered,
// after carrying it out.
static int write_to(struct uui_document *d, const char *path) {
    free(d->saving_to);
    d->saving_to = NULL;
    if (path && !(d->saving_to = strdup(path))) {
        uui_document_set_error(d, "out of memory");
        uui_document_saved(d, UUI_DOC_FAILED);
        return UUI_DOC_FAILED;
    }
    free(d->error);
    d->error = NULL;
    d->named = 0;
    // The COPY goes to the app: a save that renames the document frees
    // d->path, which `path` may be.
    int r = d->desc->save ? d->desc->save(d, d->saving_to) : UUI_DOC_FAILED;
    if (r == UUI_DOC_PENDING) return r;
    uui_document_saved(d, r);
    return r == UUI_DOC_DONE ? r : UUI_DOC_FAILED;
}

// Save writes where the document came from, unless the app cannot.
static int in_place(const struct uui_document *d) {
    return d->path && (!d->desc->can_save || d->desc->can_save(d->path));
}

static void save_doc(struct uui_document *d, int as) {
    if (d->desc->no_file) { write_to(d, NULL); return; }
    if (!as && in_place(d)) { write_to(d, d->path); return; }
    if (!chooser(d, 1)) uui_document_saved(d, UUI_DOC_FAILED);
}

// A save the person asked for, not the engine: a question left waiting
// by a prompt nobody answered must not carry on from it.
static int save_entry(struct uui_document *d, int as) {
    if (g_eng.mode != MODE_NONE && !stale()) return UUI_DOC_FAILED;   // asking: that answer decides
    if (d->desc->no_file) return write_to(d, NULL);
    if (!as && in_place(d)) return write_to(d, d->path);
    return chooser(d, 1) ? UUI_DOC_PENDING : UUI_DOC_FAILED;
}

int uui_document_save(struct uui_document *d) { return save_entry(d, 0); }
int uui_document_save_as(struct uui_document *d) { return save_entry(d, 1); }

// --- the chooser ------------------------------------------------------------------

static void chosen(void *ctx, const char *path) {
    (void)ctx;
    struct uui_document *d = g_choosing;
    int saving = g_choose_saving;
    g_choosing = NULL;
    if (!d) return;
    if (saving) {
        if (path) write_to(d, path);
        else uui_document_saved(d, UUI_DOC_CANCELLED);
    } else if (path && d->desc->load) {
        d->desc->load(d, path);
    }
    if (g_app) uapp_redraw(g_app);
}

static int chooser(struct uui_document *d, int saving) {
    struct uui_filedialog *fd = d->desc->chooser;
    if (!fd || !g_app || uui_filedialog_is_open(fd)) return 0;
    char *dir = d->path ? upath_dirname(d->path) : NULL;   // NULL: the dialog's own, $HOME
    struct uui_filedialog_opts o = {
        .mode = saving ? UUI_FILEDIALOG_SAVE : UUI_FILEDIALOG_OPEN,
        .title = saving ? "Save As" : "Open",
        .start_dir = dir,
        .initial_name = saving && d->path ? k_path_basename(d->path) : "",
    };
    if (d->desc->dialog) d->desc->dialog(d, saving, &o);
    g_choosing = d;
    g_choose_saving = saving;
    int ok = uui_filedialog_open(g_app, fd, &o, chosen, NULL) != NULL;
    free(dir);   // the dialog keeps its own copy
    if (!ok) {
        g_choosing = NULL;
        ulog("document: the chooser could not open\n");
    }
    return ok;
}

static void open_then(struct uui_document *d, void *ctx) {
    (void)ctx;
    chooser(d, 0);
}

int uui_document_open(struct uui_document *d) {
    if (!d->desc->replaces) return chooser(d, 0);
    uui_document_settle(d, open_then, NULL);
    return 1;
}

// A Recent row's file, opened as Open's choice is: the helper's own copy,
// as the open's uui_recent_add() rebuilds the rows -- kept here, not in
// the settle's ctx, because a Cancel never calls `then` to free it.
static char *g_recent_path;

static void recent_then(struct uui_document *d, void *ctx) {
    (void)ctx;
    char *path = g_recent_path;
    g_recent_path = NULL;
    if (path && d->desc->load) d->desc->load(d, path);
    free(path);
    if (g_app) uapp_redraw(g_app);
}

static int recent_command(struct uui_document *d, int code) {
    struct uui_recent *r = d->desc->recent;
    if (!r) return 0;
    if (uui_recent_command(r, code)) return 1;
    const char *p = uui_recent_path(r, code);
    if (!p) return 0;
    free(g_recent_path);
    if (!(g_recent_path = strdup(p))) return 1;
    ulogf("document: opening %s from Recent\n", g_recent_path);
    if (d->desc->replaces) uui_document_settle(d, recent_then, NULL);
    else recent_then(d, NULL);
    return 1;
}

int uui_document_command(struct uui_document *d, int code) {
    if (recent_command(d, code)) return 1;
    switch (code) {
    case UUI_CMD_OPEN:    uui_document_open(d); return 1;
    case UUI_CMD_SAVE:    uui_document_save(d); return 1;
    case UUI_CMD_SAVE_AS: uui_document_save_as(d); return 1;
    default:              return 0;
    }
}

// --- settling and closing ---------------------------------------------------------

static void settle(struct uui_document *d, void (*then)(struct uui_document *, void *), void *ctx, int is_close) {
    if (g_eng.mode != MODE_NONE && !stale()) return;   // asking already: that answer decides
    if (!d->dirty) { if (then) then(d, ctx); return; }
    reset();
    g_eng.mode = MODE_ONE;
    g_eng.then = then;
    g_eng.then_ctx = ctx;
    g_eng.is_close = is_close;
    ask(d);
}

void uui_document_settle(struct uui_document *d, void (*then)(struct uui_document *d, void *ctx), void *ctx) {
    settle(d, then, ctx, 0);
}

static void close_then(struct uui_document *d, void *ctx) {
    (void)ctx;
    if (d->desc->closed) d->desc->closed(d);
}

void uui_document_close(struct uui_document *d) { settle(d, close_then, NULL, 1); }

// 1 when nothing is unsaved.
static int begin_all(void) {
    if (g_closing) g_closing(g_closing_ctx);
    int any = 0;
    for (struct uui_document *d = g_head; d; d = d->next) any |= d->dirty;
    if (!any) return 1;
    reset();
    g_eng.mode = MODE_ALL;
    ulog("document: the window's close asks about unsaved documents\n");
    step();
    return 0;
}

int uui_document_close_all(struct uapp *a) {
    if (a) g_app = a;
    if (g_eng.mode != MODE_NONE && !stale()) {
        // UNDER ONE DOCUMENT'S CLOSE the window's close takes the answer on.
        if (g_eng.mode == MODE_ONE && g_eng.is_close && !g_eng.taken_over) {
            g_eng.taken_over = 1;
            ulog("document: the window's close takes over a document's\n");
        }
        return 0;
    }
    if (g_app && uapp_question_open(g_app)) return 0;   // the answer showing decides
    return begin_all();
}
