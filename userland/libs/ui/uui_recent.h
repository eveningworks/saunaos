#ifndef UUI_RECENT_H
#define UUI_RECENT_H

// uui_recent -- AN APP'S "RECENT FILES" SUBMENU, filled from the system's
// list (base/urecent.h) with the files THIS APP opened: Windows' per-app
// jump list read from one Recent store, so the File menu and the taskbar's
// jump list name the same files. KDE's KRecentFilesAction is the menu's
// shape: each row the file's icon and name, its folder dimmed where a key
// would be ("~/Documents"), then "Clear list"
// (docs/design/app-commands-design.md, stage 3's Recent).
//
// A .ui row says `item std=recent` and an on_command app's uapp keeps one
// for it (uapp_recent()); a C table points a row at one with
// uui_recent_attach(). THE APP RECORDS WHAT IT OPENS AND SAVES
// (uui_recent_add(), KRecentFilesAction::addUrl()) -- only it knows a load
// worked -- and a row's commit is UUI_CMD_RECENT_0 + i, its file
// uui_recent_path() (ui/uui_document.h opens it for a document app).
//
// ONE LINE PER FILE, under the app that opened it LAST (base/urecent.h):
// a file this app opened and another opened since is the other's now, and
// leaves this list -- as it leaves this app's jump list. The price of one
// store the File Manager's recent:/ lists without a file twice.
//
// READ WHEN A MENU OPENS, never on a timer: the menu bar's about_to_show
// calls uui_recent_about_to_show(), which re-reads only when the list's
// file changed (one stat otherwise -- a read takes urecent's lock FILE, a
// write in the person's state folder), and checks the rows' files as the
// submenu itself opens, so a deleted one is gone from it.

#include "ui/uui_menubar.h"
#include "rt/sys.h"   // struct sys_stat

#ifdef __cplusplus
extern "C" {
#endif

// The codes it gives its rows, beside ui/uui_stdcmd.h's UUI_CMD_RECENT.
enum {
    UUI_CMD_RECENT_CLEAR = 0x7FFF01FE,   // "Clear list": the app's files off the system list
    UUI_CMD_RECENT_NONE  = 0x7FFF01FF,   // an empty list's one row, greyed
    UUI_CMD_RECENT_0     = 0x7FFF0200,   // + i: the i-th newest file
};
// Rows a list may show: the codes reserved past UUI_CMD_RECENT_0.
#define UUI_RECENT_ROWS_MAX 64
// What uapp's list shows -- KRecentFilesAction's default.
#define UUI_RECENT_DEFAULT 10

struct uui_recent_file {
    char *path;     // heap; the row's label points at its last part
    char *folder;   // heap: "~/Documents", shortened from the left when long
};

struct uui_recent {
    // Private.
    char *app;                       // urecent's name for the app ("Notepad")
    int max;                         // rows shown; 0 remembers nothing
    struct uui_recent_file *files;   // newest first
    int nfile, file_cap;
    struct uui_menu_item *rows;      // the submenu: files, a separator, Clear list
    int nrow, row_cap;
    struct uui_menu_item **attached; // the rows that open it
    int nattached, attached_cap;
    struct sys_stat seen;            // the list's file as last read
    int seen_ok, fresh;              // fresh: `files` was read from `seen`
};

// `app`: the name urecent keeps beside each file -- the Start-menu entry's
// Name=, which the file dialog and a double click record under too.
void uui_recent_init(struct uui_recent *r, const char *app, int max);
void uui_recent_fini(struct uui_recent *r);
// 0: nothing is remembered and the row is greyed (an app's privacy option).
void uui_recent_set_max(struct uui_recent *r, int max);
// `row` (a table the app owns) becomes the submenu: code UUI_CMD_RECENT,
// `sub` its rows from now on. 0 when out of memory.
int  uui_recent_attach(struct uui_recent *r, struct uui_menu_item *row);
// For uui_menubar.about_to_show: any code brings the list up to date.
void uui_recent_about_to_show(struct uui_recent *r, int code);
// 1 when `code` is one of its rows' (or UUI_CMD_RECENT), its UUI_MI_* in
// *flags -- the app's item_flags asks it first.
int  uui_recent_flags(const struct uui_recent *r, int code, unsigned *flags);
// The file row `code` names, or NULL. COPY IT before opening it: the
// open's uui_recent_add() rebuilds the rows.
const char *uui_recent_path(const struct uui_recent *r, int code);
// The app opened or saved `path` (absolute): to the top of its list.
void uui_recent_add(struct uui_recent *r, const char *path);
// Clear list: this app's files off the system list; others' stay.
void uui_recent_clear(struct uui_recent *r);
// UUI_CMD_RECENT_CLEAR carried out: 1 when `code` was it.
int  uui_recent_command(struct uui_recent *r, int code);
int  uui_recent_count(const struct uui_recent *r);

#ifdef __cplusplus
}
#endif

#endif
