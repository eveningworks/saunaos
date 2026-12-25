#ifndef UUI_PREFS_H
#define UUI_PREFS_H

// uui_prefs -- an app's OPTIONS WINDOW: a sidebar of pages, each a big
// title over titled CARDS of setting rows -- the row's name and a muted
// line under it on the left, its control on the right -- over Defaults /
// OK / Cancel. System Settings' page (uui_section, uui_setting_row) in
// KDE's Configure-dialog shape; Notepad, Screenshot, Terminal, the File
// Manager, Process Monitor and Retro Launcher open theirs here, each
// described by its .ui file (ui/uui_builder.h's `options`). Modal; nothing
// is applied until OK; Esc cancels and Return keeps. RESIZABLE, as KDE's
// are: the page scrolls when the window is shorter than it.
//
// A ROW IS NAMED BY ITS CAPTION (a trailing ':' dropped) or, for a bound
// check, by the check's text -- a check alone on a row is drawn as a
// switch. Rows join the page's current card: uui_prefs_section() starts a
// titled one, and a page's first rows share an untitled one. A control
// that asks for UUI_FILL_H (a list) stands OUTSIDE any card, under its
// caption, and takes the page's spare height; a gallery, or a control
// with no caption that asks for UUI_FILL_W, goes under its row's text.
//
// **THE WINDOW IS SHARED, THE CONTROLS ARE THE APP'S.** The app owns its
// widgets and their ids (below UUI_PREFS_ID_BASE), fills them from its
// config before uui_prefs_open(), and reads them back in `on_ok`. This
// owns the pages, the rows, the focus ring, the buttons and the window.
//
// **BOUND ROWS ARE THE WINDOW'S TOO.** A row that edits one int field of
// the app's options struct -- a checkbox, a choice, a number -- names the
// field by its offset, and the window fills it from `edit` when it opens,
// resets it through `edit_defaults` on Defaults and writes it back before
// `on_ok`. The struct is the same one base/uprefs.h loads and saves, so an
// option that is only a key in a file is one table row and one window row,
// and no to_controls/from_controls pair. Rows the window cannot bind -- a
// gallery, a chooser, a key bound in another file -- stay the app's.
//
// ONE AT A TIME per process -- module state, as there is only ever one
// modal Options window up.

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

struct uapp;
struct uui_widget_ops;
struct uui_sidebar_row;

// Fixed tables, and each LOGS when an app outgrows it (a page or row past
// it is left out). Retro Launcher's Options are the largest user.
#define UUI_PREFS_PAGES_MAX 12
#define UUI_PREFS_ROWS_MAX  48
#define UUI_PREFS_ID_BASE   0x7F00   // the window's own ids; an app's stay below

struct uui_prefs_desc {
    const char *title;
    // A row's `id` is its page's NUMBER, 0 .. page_count - 1; the rows
    // may list the pages in any order (notes[] is by number too).
    const struct uui_sidebar_row *pages;
    int page_count;
    int w, h;                    // content size, a FLOOR: grown to fit the largest page; 0 derives 96 'n' by 30 lines
    const char *log_prefix;      // the layout log's name for it, or NULL
    void (*on_defaults)(void);   // put the defaults INTO THE CONTROLS
    void (*on_ok)(void);         // read the controls back; the window is already gone
    void (*on_widget)(int id, int reason);   // optional: a control changed
    void (*on_action)(int code);             // optional: one of the app's own buttons
    int first_page;              // the page it opens on; 0 is the first
    // Optional: a muted line under each page's title, indexed by page --
    // what the page is about, as System Settings' pages say. NULL, or "",
    // for none. A page's sidebar icon is its row's `icon`.
    const char *const *notes;
    // The struct the bound rows edit, and how to put its defaults in;
    // Defaults calls this, then `on_defaults` for the app's own rows.
    void *edit;
    void (*edit_defaults)(void *edit);
    // Optional: the window went, however -- OK, Cancel, Esc or its X.
    // For what the app holds only while it is up (a preview's buffers).
    void (*on_close)(void);
};

// Starts a new description, forgetting the last one's rows.
void uui_prefs_begin(const struct uui_prefs_desc *d);

// A row on `page`: a caption and its first control (see the top for where
// each goes). Returns the row, or -1 when UUI_PREFS_ROWS_MAX are taken.
int uui_prefs_row(int page, const char *caption, const struct uui_widget_ops *ops,
                  void *widget, int id, const char *name, unsigned flags);

// Starts a card on `page`, headed `title` (NULL or "" for none): the rows
// that follow join it.
void uui_prefs_section(int page, const char *title);
// A muted line (or a few, wrapped) under `row`'s name. Caller-owned.
void uui_prefs_describe(int row, const char *desc);
// A pill after `row`'s name: what the setting reaches beyond this window
// ("Desktop too"). Caller-owned.
void uui_prefs_tag(int row, const char *tag);

// BOUND ROWS (above). Each returns its row, like uui_prefs_row(), and is
// logged by `name`. `field` is offsetof() an int in `edit`.
//
// A check: the field is 0 or 1. Alone on its row it is a SWITCH, the row
// named by `text`; beside another control (uui_prefs_also_check) a box.
int uui_prefs_check(int page, const char *caption, const char *text, size_t field,
                    const char *name);
// Segments: `values[i]` is what segment i stores (NULL: i itself), so a
// row can show "On | Off" over a field where on is 1, or "2 | 4 | 8".
int uui_prefs_choice(int page, const char *caption, const char *const *labels,
                     const int *values, int count, size_t field, const char *name);
// A spinbox over lo..hi, moving by `step`.
int uui_prefs_number(int page, const char *caption, int lo, int hi, int step, const char *unit,
                     size_t field, const char *name);

// A font size where 0 means THE DESKTOP'S: a number over lo..hi and a
// checkbox (`text`, "Use the desktop's size") standing for 0, which greys
// the number and shows the desktop's (base/udisplaysize.h) in it. The box is logged as
// "<name>-desktop".
int uui_prefs_fontsize(int page, const char *caption, int lo, int hi, const char *unit, const char *text,
                       size_t field, const char *name);

// A bound checkbox BESIDE `row`'s control -- a cursor and its blink.
void uui_prefs_also_check(int row, const char *text, size_t field, const char *name);
// A bound number beside it -- a size's rows beside its columns.
void uui_prefs_also_number(int row, int lo, int hi, int step, const char *unit, size_t field,
                           const char *name);

// `row`'s first control at `width` pixels rather than its natural width --
// a slider's track a hand can travel.
void uui_prefs_widen(int row, int width);

// Another control on `row`, after the ones already there (two at most).
void uui_prefs_also(int row, const struct uui_widget_ops *ops, void *widget, int id,
                    const char *name);

// Greys the control bound to `field`, and its row's words, while `on` is 0
// -- a size that means nothing while its feature is off. Open or not.
void uui_prefs_enable(size_t field, int on);

// What the control bound to `field` says NOW, before OK writes it back --
// for a row that follows another as it changes. `dflt` when none is bound.
int uui_prefs_current(size_t field, int dflt);

// Opens it on `first_page`. 0 if it is already open or could not be.
int uui_prefs_open(struct uapp *a);
int uui_prefs_is_open(void);
void uui_prefs_close(void);
void uui_prefs_redraw(void);

#ifdef __cplusplus
}
#endif

#endif
