#ifndef UUI_FILEDIALOG_H
#define UUI_FILEDIALOG_H

#include <stdint.h>
#include "syscall_abi.h"
#include "ui/uapp.h"
#include "ui/uui_button.h"
#include "ui/uui_fileview.h"
#include "ui/uui_focus.h"
#include "ui/uui_label.h"
#include "ui/uui_layout.h"
#include "ui/uui_places.h"
#include "ui/uui_pathbar.h"
#include "ui/uui_dropdown.h"
#include "ui/uui_dialog.h"
#include "ui/uui_menubar.h"
#include "base/utrash.h"
#include "base/unavhist.h"
#include "ui/uui_textbox.h"
#include "ui/uui_toolbar.h"
#include "base/ulistdir.h"   // struct ulist_entry

#ifdef __cplusplus
extern "C" {
#endif

// uui_filedialog -- THE OPEN/SAVE DIALOG every app uses: a window of its own, in the File Manager's shape (one bar, the places column, the listing, the name and type rows).
//
// ONE CHOOSER FOR EVERY APP, in a window of its own -- Win32's
// GetOpenFileName, Qt's QFileDialog, GtkFileChooserDialog. It is a
// ui/uapp.h uapp_window, not a ui/uui_dialog box drawn inside the app:
// in a small viewer window there is nowhere to put a browsable listing.
// docs/decisions.md ("A file chooser is a window of its own") has why,
// including why the out-of-process portal is deliberately not copied.
//
// **THE FILTER IS THE APP'S, AND THAT IS WHAT MAKES THIS SHAREABLE.**
// Image Viewer decides what an image is by probing magic bytes; a
// chooser that filtered by extension would take that away, and each app
// would go back to writing its own. Same argument uui_fileview.h makes
// one level down.
//
// **IT IS A SMALL FILE MANAGER, IN THE FILE MANAGER'S SHAPE** (Windows 11's
// and GNOME's choosers are theirs): one bar across the top -- Back,
// Forward, the breadcrumb capsule from a Home chip, search, New folder, the
// grid | list switch -- the places column under it in the File Manager's
// look, the listing with no ".." row and no dot-files, then the name, the
// type and the buttons. docs/decisions/gui-toolkit.md, "The file chooser
// follows the File Manager".
//
// **PLACES, NOT A TREE.** The column lists the places and the drives,
// drawn by uui_tree in the File Manager's look (ui/uui_places.h); the
// folder tree under a drive is the File Manager's -- it owns the
// rebuild-and-reveal logic one needs, and a second copy here would be
// exactly the duplication uui_fileview exists to have ended.

#define UUI_FILEDIALOG_PLACES 8
#define UUI_FILEDIALOG_FILTERS 8

enum uui_filedialog_mode {
    // "Open": the name must already exist as a file.
    UUI_FILEDIALOG_OPEN,
    // "Save": the name may be new, and is typed as often as chosen.
    UUI_FILEDIALOG_SAVE,
    // "Choose": a DIRECTORY is the answer, and files are listed only so
    // the user can see what is in it. GTK's SELECT_FOLDER action.
    UUI_FILEDIALOG_FOLDER,
};

// One row of the "Files of type" list. Directories are always offered
// whatever `fn` says -- a filter that hid them would make a chooser
// nobody can navigate -- so `fn` only ever decides about FILES, and a
// NULL one lists them all.
struct uui_filedialog_filter {
    const char *label;
    uui_fileview_filter_fn fn;
    void *ctx;
    // What a SAVE in this type writes (".png"), or NULL. Picking the row
    // in a Save dialog rewrites the typed name's extension to it --
    // Windows' "Save as type" -- and typing another extension still wins.
    const char *ext;
};

// The row every chooser ends with, written once here rather than in
// each app: Win32's "All Files (*.*)", KDE's "All Files".
#define UUI_FILEDIALOG_ALL_FILES { "All files", 0, 0, 0 }

// A row's `fn` for "files named *EXT": `ctx` is the extension (".dll"), compared without case.
// For a type that IS its extension; one an app recognises by content keeps its own fn.
int uui_filedialog_by_ext(void *ctx, const char *dir, const struct ulist_entry *e);

struct uui_filedialog_opts {
    enum uui_filedialog_mode mode;
    const char *title;         // NULL derives one from the mode
    const char *start_dir;     // NULL or "" starts at $HOME (else "/")
    const char *initial_name;  // pre-fills the name field

    // THE "FILES OF TYPE" LIST, caller-owned and outliving the window.
    // Empty means no combo and no filtering -- a chooser for a program
    // that opens anything. Picking a row re-lists.
    const struct uui_filedialog_filter *filters;
    int filter_count;
    int filter_index;          // which row starts selected

    // A SANDBOXED OWNER that may not spawn: a typed share address opens
    // only a share already mounted, rather than starting /bin/smbfsd --
    // a spawn the owner's pledge would answer by killing it.
    int no_mount;
    // LIST DOT-FILES from the start. Hidden otherwise, as in every desktop's
    // chooser; Ctrl+H and the right-click menu's "Show hidden files" toggle.
    int show_hidden;
};

struct uui_filedialog {
    // Chosen, or NULL on cancel. The window is closed BEFORE this runs,
    // so the callback is free to open another one.
    void (*on_done)(void *ctx, const char *path);
    void *ctx;

    enum uui_filedialog_mode mode;
    struct uapp_window *win;
    char app[48];   // the owner's name, for Recent (base/urecent.h)
    int no_mount;   // the opts' -- a share address must already be mounted

    // --- the content ------------------------------------------------
    struct uui_fileview view;
    // THE ONE BAR: Back and Forward, the breadcrumb (or the search field
    // in its capsule), then search, New folder and the grid | list switch.
    struct uui_toolbar nav, tools;
    struct uui_pathbar path;       // the File Manager's breadcrumb, from a Home chip
    struct uui_textbox search;     // stands in the path's place while searching
    int searching;
    int show_hidden;
    int swallow_key;               // the breadcrumb took this Enter/Esc, not the dialog
    // The places column: uui_places reads the places and drives, a uui_tree
    // draws them (ui/uui_places.h). place_of[] is a node's places row, -1 a caption.
    struct uui_places places;
    struct uui_tree tree;
    struct uui_tree_node nodes[UUI_PLACES_MAX + 3];   // + a caption per group
    int place_of[UUI_PLACES_MAX + 3];
    char notes[UUI_PLACES_MAX][24];
    int node_n;
    struct uui_label name_label;
    struct uui_textbox name;
    struct uui_label type_label;
    struct uui_dropdown type;
    const struct uui_filedialog_filter *filters;
    int filter_count;
    // The combo takes LABELS, not our rows, so the pointers are lifted
    // out once at open (ui/uui_dropdown.h). Bounded because the array
    // is the chooser's, not the caller's.
    const char *type_labels[UUI_FILEDIALOG_FILTERS];
    struct uui_button ok, cancel;

    // The geometry the last layout() chose: the content size, the bar's
    // height, where the foot starts and the places column's width.
    int cw, ch, bar_h, foot_y, side_w, note_h;

    // --- managing files, as Windows' common dialog does --------------
    //
    // New folder, Rename and Delete, on the right-click menu and their
    // keys, with New folder on the bar too. A delete goes to the Recycle
    // Bin and the strip under the listing offers Undo; Shift+Del, or a
    // place with no bin, asks first and deletes for good.
    struct uui_menubar menu;           // no bar: the right-click menu
    struct uui_menu_item menu_rows[8];
    int menu_count;
    int menu_armed;
    struct uui_dialog ask;             // "Delete for good?"
    const char *ask_rows[2];
    char ask_line[ULIST_NAME_MAX + 32];   // a name, or "N items", and the words
    // What a delete acts on: the marked set, else the selected row.
    char **ops;                        // op_n heap paths
    int op_n;
    int was_renaming;                  // before this key: Enter and Esc were the field's
    struct uui_label note;
    struct uui_button undo;
    char note_text[ULIST_NAME_MAX + 64];   // a line naming one name
    struct utrash_item *undone;        // what Undo puts back
    int undone_n;
    int can_undo;

    // Back and Forward: the folders this chooser has shown.
    struct unavhist hist;
    int replaying;   // a step is moving the listing: not a new place

    // Every widget, routed and drawn; placed by hand each frame (layout()
    // in uui_filedialog.c) -- the one bar and the columns are the File
    // Manager's geometry, which a box layout's margins cannot say.
    struct uui_item items[16];

    struct uui_focusable focusables[8];   // see uui_filedialog.c's FOCUS_*
    struct uui_focus focus;

    char title[64];
};

// Opens the chooser as a modal window owned by `a`'s. `fd` is the
// caller's and must outlive the window -- a file-scope struct, as every
// widget here is; it is tens of KB, so never a local.
//
// Returns the window, or NULL if the compositor refused one. The
// callback runs exactly once, with the chosen path or with NULL.
struct uapp_window *uui_filedialog_open(struct uapp *a, struct uui_filedialog *fd,
                                         const struct uui_filedialog_opts *opts,
                                         void (*on_done)(void *ctx, const char *path),
                                         void *ctx);

// Is one up? An app that must not open a second asks this.
int uui_filedialog_is_open(const struct uui_filedialog *fd);

// Closes it WITHOUT reporting anything -- for an app tearing down while
// a chooser is up. The ordinary ends (a choice, Cancel, the X) all go
// through the callback instead.
void uui_filedialog_close_window(struct uui_filedialog *fd);

#ifdef __cplusplus
}
#endif

#endif // UUI_FILEDIALOG_H
