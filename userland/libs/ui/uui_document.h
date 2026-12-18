#ifndef UUI_DOCUMENT_H
#define UUI_DOCUMENT_H

// uui_document -- A DOCUMENT APP'S CHORES, DONE ONCE: the title with its
// `*` while unsaved, Open, Save and Save As through the shared chooser,
// "Save changes to notes.txt?" before a document is thrown away, and a
// failed save said in a message box. Qt's windowModified with
// QMainWindow, macOS's NSDocument, Kate's KTextEditor::Document
// (docs/design/app-commands-design.md, stage 3).
//
// ONE PER DOCUMENT: a tabbed editor has one per tab. The app keeps its
// own data and says what changed -- uui_document_set_dirty() whenever the
// document may have changed, uui_document_set_path() when it is named --
// and the helper keeps the path, the title and the questions.
//
// THE WINDOW'S TITLE FOLLOWS THE ACTIVE DOCUMENT (uui_document_show()):
// `notes.txt* - Notepad`, the `*` right after the name while unsaved.
//
// THE WINDOW'S CLOSE, uui_document_close_all() -- uapp_desc.on_close's
// signature, so an app may set it there -- asks about EACH unsaved
// document in turn, in the order they were made: Save, Don't save or
// Cancel, on a ui/uui_msgbox.h box of its own. Cancel, or a save that
// fails or is cancelled, stops the whole close; the window quits once
// every one is answered. A close that arrives while a question is up is
// refused (the answer showing decides) -- except under ONE document's
// close (uui_document_close()), which the window's close takes over, as
// Notepad's tab close always did.
//
// THE TRAP: a save prompt that tells nobody it was cancelled (a
// ui/uui_nameask.h window) leaves the helper waiting on it. The next
// close, settle or save finds no question open and starts afresh.

#include "ui/uapp.h"
#include "ui/uui_filedialog.h"

#ifdef __cplusplus
extern "C" {
#endif

// What an app's save answers, and what uui_document_saved() is told.
enum {
    UUI_DOC_FAILED = 0,   // not written: the helper says so (uui_document_set_error() says why)
    UUI_DOC_DONE,         // written: the document is clean, and named `path`
    UUI_DOC_PENDING,      // the app asks something first: uui_document_saved() later
    UUI_DOC_CANCELLED,    // the person gave up: nothing said, a close waiting on it stops
};

struct uui_document;

// The app's half, shared by all of its documents and outliving them.
struct uui_document_desc {
    const char *app_name;   // "Notepad": the title's tail and the questions' window title
    const char *untitled;   // an unnamed document's name; NULL is "Untitled"
    // Saved where the app decides (Theme Editor's named themes): no
    // chooser, and save() is called with path NULL.
    int no_file;
    // Open REPLACES this document, asked about first -- a one-document
    // app (Paint). Without it Open adds a document (Notepad's new tab).
    int replaces;
    // The app's chooser (~20 KB, file scope); NULL with no_file.
    struct uui_filedialog *chooser;
    // Optional: its Recent files (ui/uui_recent.h), whose rows
    // uui_document_command() opens as Open's choice is -- asked about
    // first with `replaces`. The app still records what it opens and saves.
    struct uui_recent *recent;

    // Writes the document to `path` (NULL with no_file). A UUI_DOC_*.
    // A save that names the document otherwise (Paint's added ".png")
    // says so with uui_document_set_path() before answering DONE.
    int (*save)(struct uui_document *d, const char *path);
    // Opens `path`, chosen in Open: the app fills a document -- this one
    // with `replaces`, else one it makes -- and names it. 1 on success.
    int (*load)(struct uui_document *d, const char *path);
    // Optional: 0 when the document's own path cannot be written as it is
    // (Paint's opened .gif), so Save asks where, as Save As does.
    int (*can_save)(const char *path);
    // Optional: adjusts the chooser before it opens -- its title, filters,
    // start folder, name. Strings must last until it returns.
    void (*dialog)(struct uui_document *d, int saving, struct uui_filedialog_opts *o);
    // Optional: brings `d` forward before it is asked about (a tab).
    void (*show)(struct uui_document *d);
    // Optional: `d` was let go by a close -- saved or discarded. The app
    // removes it (and may uui_document_fini() it). Without it, a window
    // close simply quits once every document is answered.
    void (*closed)(struct uui_document *d);
};

struct uui_document {
    const struct uui_document_desc *desc;
    void *user;               // the app's, e.g. its struct for the document
    // Private to the helper.
    char *path;               // NULL while unnamed
    char *name;               // shown instead of the path's last part
    char *error;              // why the last save failed
    char *saving_to;          // the path a save in flight was given
    int dirty, named, let_go;
    struct uui_document *next;
};

void uui_document_init(struct uui_document *d, const struct uui_document_desc *desc, void *user);
// Unlinks and frees what the helper holds; a question about it is given up.
void uui_document_fini(struct uui_document *d);

// `d` is window `a`'s active document: the title is its from now on.
void uui_document_show(struct uapp *a, struct uui_document *d);
void uui_document_set_dirty(struct uui_document *d, int dirty);
int  uui_document_dirty(const struct uui_document *d);
// 0 when out of memory, the old path kept. NULL or "" unnames it.
int  uui_document_set_path(struct uui_document *d, const char *path);
const char *uui_document_path(const struct uui_document *d);   // "" while unnamed, never NULL
// The name shown instead of the path's last part (a theme's name); NULL drops it.
int  uui_document_set_name(struct uui_document *d, const char *name);
// What the title and the questions call it: the name, the path's last
// part, or the untitled word.
const char *uui_document_name(const struct uui_document *d);
// Why the save failing now failed, for its message ("disk full").
void uui_document_set_error(struct uui_document *d, const char *why);

// THE STANDARD COMMANDS (ui/uui_stdcmd.h): UUI_CMD_OPEN, _SAVE and
// _SAVE_AS carried out on `d`, and with desc->recent a Recent row
// opened or Clear list; 1 when `code` was one of them -- an on_command
// app's first line.
int  uui_document_command(struct uui_document *d, int code);
int  uui_document_open(struct uui_document *d);
// A UUI_DOC_*: DONE or FAILED at once, PENDING while a chooser or the
// app's own prompt is up.
int  uui_document_save(struct uui_document *d);
int  uui_document_save_as(struct uui_document *d);
// The end of a save the app's save() answered PENDING to -- or one it
// did on its own (Theme Editor's Save as): DONE marks it clean, FAILED
// says so, and a close waiting on it goes on or stops.
void uui_document_saved(struct uui_document *d, int result);

// Makes `d` safe to throw away -- asks if it is unsaved, and saves if
// told to -- then calls `then`; Cancel calls nothing. Paint's New.
void uui_document_settle(struct uui_document *d, void (*then)(struct uui_document *d, void *ctx), void *ctx);
// One document's close (a tab's): settled, then desc->closed.
void uui_document_close(struct uui_document *d);
// The window's close: 1 when nothing is unsaved (close now), else 0 and
// the questions are up -- the helper quits the app when they are done.
int  uui_document_close_all(struct uapp *a);
// Called as a window close begins, before its first question (Notepad
// writes its session); under a taken-over document close, once that
// document is gone.
void uui_document_set_closing(void (*fn)(void *ctx), void *ctx);
// A question or save of the helper's is in flight.
int  uui_document_busy(void);

#ifdef __cplusplus
}
#endif

#endif
