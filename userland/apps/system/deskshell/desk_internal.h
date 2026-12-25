#ifndef DESKSHELL_DESK_INTERNAL_H
#define DESKSHELL_DESK_INTERNAL_H
// Between the desktop's own files: desk.c (the surface), desk_items.c (what is
// in the folder, and the settings), desk_thumbs.c, desk_verbs.c (what is done
// to files), desk_bin.c and desk_menu.c. desk.h is for the rest of the shell.
#include "deskshell_internal.h"
#include "base/icon_place.h"
#include "base/uappreg.h"
#include "base/udesklet_file.h"
#include "base/udirs.h"
#include "base/ufolderopts.h"
#include "base/ulistdir.h"
#include "media/uimg.h"
#include "ui/uui_fileview.h"
#include "ui/uui_fileview_desk.h"

#define DESK_DIR  udir_path(UDIR_DESKTOP)
// Where each icon was put, and the Undo card's one time: the person's own file.
#define DESK_CONF "desktop.conf"
#define DESK_PEEKS 2

// WHAT THE VIEW'S ROW `i` IS BESIDES A FILE. The list is the view's, item for
// row, and both are replaced at once (desk_items.c): KEEP AN INDEX ACROSS
// NOTHING that may list again.
struct desk_item {
    struct ulist_entry e;
    struct gui_app_entry app;     // a launcher's; name NULL for any other file
    struct icon_cell cell;        // where the person put it, col -1 for nowhere
    struct uimg thumb, peek[DESK_PEEKS];
    int asked;                    // /bin/thumb has been asked about it
    uint64_t changed;             // ticks: when it last did
};
extern struct desk_item *desk_items;
extern int desk_item_n;
int  desk_item_of(const char *name);      // its index, or -1
int  desk_is_app(int i);
int  desk_is_bin(int i);
const char *desk_label(int i);            // as it is captioned; good until the next call
char *desk_path(const char *name);        // heap, NULL with no memory

// The settings of the icons (desktop.*) and the Folder Options they share with
// the File Manager.
enum { DESK_SORT_NAME, DESK_SORT_TYPE, DESK_SORT_SIZE, DESK_SORT_DATE };
struct desk_conf {
    char size_word[16];
    int  icon_px;                 // at the display's scale
    int  sort_by, auto_arrange, show_icons, show_trash;
    int  show_gpl;                // launchers into GPL components are listed
    struct ufolderopts fo;
};
extern struct desk_conf desk_conf;

// --- desk.c ---
struct uui_fileview *desk_view(void);     // NULL while there is no surface
struct uapp_window *desk_window(void);
int  desk_held(void);                     // the primary button is down on it
void desk_redraw(void);                   // all of it
void desk_redraw_item(int i);
unsigned desk_told(void);                 // WIN_DESK_* as the compositor last said
void desk_origin(int *x, int *y);           // the surface's place on the screen
const char *desk_esc(const char *s);      // for inside a report's quotes; good until the next

// --- work off the loop: ONE AT A TIME, in the order asked, so that a listing
// asked for after a rename sees it. `done` (may be NULL) on the loop.
void desk_work(void (*run)(void *ctx), void (*done)(void *ctx), void *ctx);

// --- desk_items.c ---
void desk_items_start(void);              // the first listing, waited for
void desk_items_attach(void);             // the view is new: the list is its
void desk_items_ask(int force);           // list again; `force`: draw it even if the same
void desk_items_settle(void);             // a finished listing a drag held back
void desk_items_rename_when_listed(const char *name);
void desk_items_cell(const char *name, struct icon_cell c);   // put there by hand
void desk_items_write_cells(void);        // those since the last call
void desk_items_conf(void);               // a setting may have changed
void desk_items_sort(const char *key);    // Sort by: `key`, NULL the one there is
int  desk_items_bin_full(void);
const struct udesklet_type *desk_items_desklets(int *n);
void desk_items_free_list(char **list, int n);

// --- desk_thumbs.c ---
void desk_thumbs_forget(int i);
void desk_thumbs_reset(void);
void desk_thumbs_refresh(void);
int  desk_thumbs_next_ms(void);
void desk_thumbs_tick(void);

// --- desk_verbs.c ---
enum desk_verb {
    DESK_OPEN = 1, DESK_CUT, DESK_COPY, DESK_PASTE, DESK_DELETE, DESK_DELETE_FOREVER,
    DESK_RENAME, DESK_PROPERTIES, DESK_NEW_FOLDER, DESK_NEW_TEXT, DESK_UNDO, DESK_REFRESH,
    DESK_EMPTY_BIN,
};
void desk_do(enum desk_verb v);           // to what is selected
void desk_open_path(const char *path);
void desk_open_file(const char *path);     // any document, in the program its type opens in
void desk_spawn(char *const *argv);
void desk_launch(const char *app_id);     // an application's, by the compositor
void desk_renamed(const char *from, const char *to);
void desk_dropped(const char *target, int copy);   // the drag slot's files
int  desk_takes(void *ctx, int row, const struct uui_drag *d, char *says, int cap);
void desk_add_launcher(uint32_t app);     // Start's "Add to desktop"
int  desk_can_paste(void);
const char *desk_undo_label(void);        // "Moved a.txt to Box", NULL for none
int  desk_selected_count(void);
const char *desk_asking(void);            // the question on the screen, or NULL
const char *desk_asking_title(void);      // ...its window's title

// --- desk_bin.c ---
void desk_bin_changed(void);
void desk_bin_conf(void);
int  desk_bin_next_ms(void);
void desk_bin_tick(void);

// --- desk_menu.c ---
void desk_menu_open(int row, int x, int y);
void desk_menu_warm(void);
int  desk_menu_report(char *out, int cap, int ox, int oy);   // "menu": ..., or nothing

#endif
