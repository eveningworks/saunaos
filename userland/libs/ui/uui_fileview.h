#ifndef UUI_FILEVIEW_H
#define UUI_FILEVIEW_H

#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_table.h"
#include "syscall_abi.h"  // struct ulist_entry
#include "base/dirsort.h"  // enum dirsort_key, dirsort_cmp()
#include "base/rubberband.h"   // the icons view's drag selection
#include "ui/uui_scrollanim.h"
#include "ui/uui_textbox.h"

#ifdef __cplusplus
extern "C" {
#endif

// --- fileview: a directory, as a widget -------------------------------
//
// THE FOURTH IMPLEMENTATION IS WHY THIS EXISTS. Before it, three places
// listed a directory and every one of them was written from scratch:
// the WM's own file picker (deleted 2026-09-14, orphaned since the apps
// moved to ring 3), Notepad's Open/Save dialog, and Image Viewer's
// sidebar. All three did the same four
// things -- ulistdir(), dirsort(), a synthetic ".." row, and
// descend-on-activate -- and a file manager would have been the fourth.
// No real toolkit ships four: Win32 has one SysListView32, Qt one
// QFileSystemModel, GTK one GtkFileChooser.
//
// **It COMPOSES uui_table rather than reimplementing it.** The table
// already owns rows, columns, scrolling, the clickable sorting header
// and keyboard motion. What is added here is everything specific to
// directories, which is the only part those three copies had in common.
//
// **THE VIEW OWNS ITS LISTING AND GROWS IT TO THE DIRECTORY.** A folder
// of 570 files lists 570 files: the listing is paged (base/ulistdir.h)
// into a malloc'd array, and the mark and dim bitmaps are sized to the
// rows. It once took a caller's fixed array and stopped at 256 with a
// "(more)" in the status bar, which is how a Windows folder copied to a
// disk looked as if it had lost most of its files. uui_fileview_free()
// gives the storage back.
//
// **Filtering is a CALLBACK, not an extension list.** Image Viewer
// decides what an image is by probing magic bytes, deliberately, so
// that a JPEG named .dat is listed and a text file named photo.jpg is
// not. A widget that filtered by extension would take that away.

// **EVERY PATH IS SIZED TO FIT** -- the directory and each path handed
// out are heap strings (GIO's g_file_get_path() shape): an accessor that
// answers `char *` is the caller's to free(), and uui_fileview_dir() is
// valid until the next set_dir(), up() or activate() of this view.

enum uui_fileview_mode {
    // Names only, no header -- a narrow sidebar or a picker's list.
    UUI_FILEVIEW_LIST,
    // Name / Size / Modified, with the sortable header. LVS_REPORT vs
    // LVS_LIST on Win32: one widget, and the difference is columns.
    UUI_FILEVIEW_DETAILS,
    // An icon grid (LVS_ICON). The FIRST mode that is not the table:
    // drawing, hit-testing, scrolling and keyboard motion are the
    // widget's own here, over icon_grid.h's cell math -- but the
    // SELECTION, the marks, the sort order and every path accessor stay
    // the table's state, so a caller sees one widget whatever the mode.
    UUI_FILEVIEW_ICONS,
    // THE DESKTOP: icons where the person put them, over a picture the
    // caller drew (ui/uui_fileview_desk.h). Set `desk` first.
    UUI_FILEVIEW_DESK,
};

// Return 1 to list this entry, 0 to hide it. Directories are offered
// too -- a filter that hides them makes a view nobody can navigate, so
// most callers accept every `e->is_dir`.
typedef int (*uui_fileview_filter_fn)(void *ctx, const char *dir,
                                       const struct ulist_entry *e);

// The ICONS view's thumbnail source: the image to draw for this entry
// at (up to) `px` x `px`, or NULL for the generic file icon. Called
// during DRAW for visible cells only, so it must be a CACHE LOOKUP,
// never a decode -- a JPEG decoded in the draw path freezes the window
// for as long as the folder has photos, which is why every desktop
// thumbnails asynchronously. The caller owns the pixels and their
// lifetime; the widget only blits what it is handed this frame.
struct uimg;
typedef const struct uimg *(*uui_fileview_thumb_fn)(void *ctx, const char *dir,
                                                     const struct ulist_entry *e,
                                                     int px);

// A thumbnail's BADGE: a few characters drawn in a dark capsule at the
// picture's bottom-right corner -- a video's length, Explorer's and
// Dolphin's. Into `out`, returning 1; 0 for none. A LOOKUP, like the
// thumbnail (media/uthumb.h's uthumb_note()).
typedef int (*uui_fileview_badge_fn)(void *ctx, const char *dir, const struct ulist_entry *e,
                                     int px, char *out, int cap);

// A VIRTUAL FOLDER: rows the CALLER supplies instead of a directory's,
// with columns of its own -- KDE's KIO workers (trash:/, zip:/,
// filenamesearch:/) and a Windows shell folder are this. The view's
// `dir` is then a name like "trash:/", and a resolver (below) maps it to
// its source on every reload, so Back, Forward and a saved folder reach
// it like any other.
//
// **A SOURCE'S ROWS ARE ITS OWN**: the filter is not applied (the source
// filters), so entry `index` is exactly the position `list` wrote it at
// and stays valid for `path`, `cell` and `compare` until the next
// reload. There is no "..", no drag out, no drop in, and activating a
// folder reports `on_open` with its real path -- unless the source
// `descends`, and then its path is the next folder to show.
struct uui_table_column;
struct uui_fileview_source {
    // Fill `out` (at most `cap`) for `dir`; the count, or -errno.
    int (*list)(void *ctx, const char *dir, struct ulist_entry *out, int cap);
    // Entry `index`'s REAL path, allocated (the view frees it) -- what
    // opening, copying and thumbnails use; NULL for none. Required: a
    // virtual folder has no directory to join.
    char *(*path)(void *ctx, int index);
    // The details view's columns, the NAME FIRST (the widget draws that
    // one), and each other cell's text; `compare` sorts by a column
    // (NULL: by its text).
    const struct uui_table_column *cols;
    int ncols;
    void (*cell)(void *ctx, int index, int col, char *out, int cap);
    int (*compare)(void *ctx, int index_a, int index_b, int col);
    void *ctx;
    // 1: a folder row OPENS -- set_dir() to its `path`, itself a name
    // the resolver answers (the inside of an archive). 0: on_open.
    int descends;
    // Where Up (Backspace) goes from `dir`, allocated (the view frees
    // it), or NULL for nowhere. NULL: Up does nothing in this folder.
    char *(*up)(void *ctx, const char *dir);
    // Rows in bands under captions, numbered by the source (0..
    // UUI_TABLE_MAX_GROUPS-1, shown in that order) -- Recent's Today and
    // Yesterday. Details view only. NULL: no groups.
    int (*group)(void *ctx, int index);
    void (*group_title)(void *ctx, int group, char *out, int cap);
    // The sort on arriving, as uui_table_set_sort() takes it; 0/0 keeps
    // the view's. Leaving such a folder goes back to Name, ascending.
    int sort_col, sort_dir;
    // Entry `index`'s icon_get() name, when its name alone would not say
    // what it is (a drive listed by its label). NULL: by the name.
    const char *(*icon)(void *ctx, int index);
};
typedef const struct uui_fileview_source *(*uui_fileview_resolve_fn)(void *ctx, const char *dir);

// FOLDER SIZES, which the CALLER counts (in the background -- a folder's
// size is a walk of everything under it): the bytes under `path`, or -1
// while it is not known yet. With it set, a folder's Size cell shows the
// count ("..." until it arrives), sorting by Size uses it, and every
// row's Size cell carries a meter -- its share of the folder. Dolphin's
// "size of contents", WinDirStat's column. NULL = folders show none.
typedef long long (*uui_fileview_dirsize_fn)(void *ctx, const char *path);

struct uui_fileview {
    struct uui_table table; // the whole visual/input mechanism

    // The listing, owned (see the header comment): `cap` is how many it has room for.
    struct ulist_entry *entries;
    int cap;
    int count;      // entries actually held, EXCLUDING the ".." row
    int has_up;     // 1 when a synthetic ".." leads the rows
    int failed;     // the directory could not be read AT ALL, which is
                     // not the same as it being empty (wm_fs.h's rule)

    char *dir;      // OWNED; read it with uui_fileview_dir()

    enum uui_fileview_mode mode;

    // Can the user LEAVE this directory? 1 (the default) shows the ".."
    // row and descends into a directory when one is activated. 0 pins
    // the view to one directory -- what Image Viewer's sidebar wants,
    // since it filters directories out entirely and a ".." leading into
    // a view with no way back would be a control that strands you.
    int navigable;
    // NO ".." ROW, the view still navigable -- Explorer's, Finder's and
    // GNOME Files' listings, whose way up is a key (Backspace, Alt+Up) and
    // the path bar. 0 (the default) keeps the commander's ".." row.
    int no_up;
    // EMPTY SPACE UNDER THE LAST ROW, in pixels, that the view scrolls
    // over: a floating bar's room (ui/uui_selbar.h), so the last row can
    // come clear of it. Both views: the grid by pixel, details by rows.
    int tail_px;

    // A PAGE OVER THE GRID (ui/uui_sectionpage.h), icons mode only: its
    // sections drawn above the first cell and scrolled with the grid, the
    // keys and the pointer walking from its items into the cells and back.
    // The page's selection and the listing's are one: selecting an item
    // lets go of the rows, and a row selected or marked hides the item's.
    // NULL (the default): none. The caller's; set it, then reload.
    //
    // THE PAGE'S EXTERNAL SECTION IS THE LISTING'S FOLDERS: its tiles are
    // the folder rows themselves (the same row numbers, the one selection,
    // marks, the menu, rename, drag and drop), laid out in the page instead
    // of as cells -- the files alone are the grid. Folders come first
    // whatever the sort direction while it is so.
    struct uui_sectionpage *head;
    int head_sec, head_t0, head_nt;   // the external section, its first view row, its tiles. OWNED.
    int head_sorted;                  // the order was built folders-first for it. OWNED.
    // THE ROWS WERE RE-READ -- a reload, set_dir() or up(): the moment a
    // caller whose filter kept something aside takes it. Optional; `ctx`.
    void (*on_listed)(void *ctx);
    // UUI_FILEVIEW_DESK's cells and callbacks, the caller's; else NULL.
    struct uui_fileview_desk *desk;
    // A hover's damage (the damage op), page and cells alike; on a desktop
    // everything that changed since the last draw. OWNED.
    int dmg_x0, dmg_y0, dmg_x1, dmg_y1, dmg_all;

    // A directory just entered starts with NOTHING selected -- Explorer's
    // and Dolphin's -- rather than on its first row, a commander's cursor
    // (0, the default). An arrow key or a click picks a row; Up still
    // selects the folder it came out of.
    int enter_unselected;

    // GROUP BY (enum uui_fileview_group); set through uui_fileview_set_group().
    int group_by;

    // CHOOSABLE COLUMNS (uui_fileview_set_columns()): a folder's details
    // header takes uui_table's column moves, resizes and checklist. The
    // folder's layout is kept here while a virtual folder, with columns
    // of its own, has the table. OWNED.
    int columns_on;
    int hdr_held;              // a press on the header is the table's until release
    char cols_layout[128];

    uui_fileview_filter_fn filter;
    void *filter_ctx;

    uui_fileview_thumb_fn thumb; // NULL = every file gets the generic icon
    void *thumb_ctx;
    uui_fileview_badge_fn badge; // NULL = no thumbnail carries one

    uui_fileview_resolve_fn resolve; // NULL = every dir is a directory
    void *resolve_ctx;
    const struct uui_fileview_source *src; // this listing's; OWNED

    uui_fileview_dirsize_fn dirsize;
    void *dirsize_ctx;
    unsigned long long sized_total;  // OWNED: files + counted folders, for the meters

    // --- marks ------------------------------------------------------
    //
    // A SET of files the next operation acts on, which is what Insert
    // (or Space) toggles in every commander -- Midnight Commander,
    // Total Commander and Far all have it, and a file manager that can
    // only ever act on one file is a shell with pictures.
    //
    // A BITMAP rather than a flag per entry, so the entries need no
    // second array of their own. Sized in ROWS -- the listing PLUS the
    // synthetic ".." -- one more than the entries, and the off-by-one
    // that would put the last row's mark one word past the end. Grown by
    // every reload (fv_size_bits), so a row always has its bit.
    //
    // RE-APPLIED BY NAME ON EVERY RELOAD: a mark names a ROW, the rows
    // are re-read from the filesystem, and a mark kept as a row would
    // point at whatever landed in that slot -- which is how a delete
    // ends up pointed at the wrong file. So reload() remembers every
    // marked row's PATH and marks those rows again.
    // A caller acting on marks still SNAPSHOTS the paths before it
    // starts: the set can change under a long operation.
    uint32_t *marks;
    int mark_words;
    int mark_count;
    uint32_t mark_bg;
    // WHERE THE LAST "n-th mark" LOOKUP LANDED, so a caller walking
    // marks 0..count-1 is linear, not quadratic (Ctrl+A over tens of
    // thousands of rows). Good while mark_gen is: every change to the
    // bits or the rows bumps it.
    unsigned mark_gen, mark_seek_gen;
    int mark_seek_n, mark_seek_row, mark_seek_rows;

    // WHERE A SHIFT-RANGE STARTS. A source row, or -1. Set by a plain
    // or Ctrl click and by Insert/Space, exactly as Explorer, Dolphin
    // and every list view since the Finder: Shift extends from the last
    // row you touched WITHOUT Shift, not from the selection's edge.
    int anchor;

    // DIMMED rows -- present but pending, which is what a cut looks
    // like. A separate bitmap from `marks` because the two are
    // independent: a staged file can also be marked. Same lifetime rule
    // as the marks, and for the same reason -- see the note above.
    uint32_t *dimmed;
    int dim_words;
    int dim_count;

    // Double-click state, in sys_ticks(). OWNED.
    int last_click_row;
    unsigned long last_click_tick;
    // THE PRESSED ROW, kept until the release: a plain press on a row
    // that is already MARKED must not clear the set on the way down, or
    // a drag could never carry more than one file -- the clear is
    // deferred to a release that turned out to be a click (Explorer's
    // and Dolphin's rule). A source row, or -1.
    int press_row;
    int press_bare;   // it is on a details row, off its icon and name: a drag is a band
    int deferred_clear;
    // --- a drop target's state (ui/uui_widget.h's drag ops) ----------
    // -2 nothing hovering; -1 the directory itself; a source row that
    // is a directory. Drawn as an accent outline.
    int drop_row;
    char *drop_target;   // OWNED: resolved at the drop
    char *drag_label;    // OWNED: what the ghost says
    char *drag_dir;      // OWNED: the dragged items' folder, for the drag's life

    // --- icons mode only (see enum uui_fileview_mode) ---------------
    int icon_scroll;         // PIXELS scrolled off the grid's top; OWNED
    // The icon (and thumbnail) box in pixels, or 0 for two text lines.
    // The cell grows with it; set it, then relayout.
    int icon_px;
    struct uui_scrollanim ic_anim; // the glide (ui/uui_scrollanim.h); OWNED
    // A drag from EMPTY SPACE -- a details row's off its icon and name too --
    // sweeps a rubber band that MARKS what it covers, in every view
    // (rubberband.h's second caller); a plain click on empty space clears
    // the selection (fv_empty_press()).
    struct rubberband band;  // OWNED

    // A 2px border in `active_mark_color`, drawn by the WIDGET as the
    // last step of its own draw -- which is what keeps it under a menu
    // popup. It lived in the File Manager's on_draw_over, which runs
    // AFTER the router's overlay pass, so the active-pane outline
    // painted straight across an open menu. Dolphin's split view marks
    // its active pane inside the view for the same z-order reason.
    int active_mark;
    uint32_t active_mark_color;

    // --- options ------------------------------------------------------
    // A click OPENS rather than selects (KDE's single-click mode): on the
    // release, when the press did not become a drag or carry Ctrl/Shift.
    int single_click;
    // Known types show their name without the extension ("dusk"); an
    // unknown one keeps it, since it is part of what the name says.
    int hide_ext;
    // A name starting with a dot is drawn as a cut one is (the icon
    // washed, a row's text faded): Explorer's hidden item. Drawing only.
    int dim_dotfiles;
    int press_plain, dragged;   // OWNED -- this press, for single_click

    // --- rename in place (uui_fileview_begin_rename) -------------------
    //
    // The name becomes the field, where it is -- Explorer's and Dolphin's
    // F2. The widget only EDITS: Enter, or a click elsewhere, parks the
    // new name for uui_fileview_take_rename() and the app renames the
    // file; Esc drops it. The row is found by NAME on every frame, so a
    // reload under the edit keeps it on the right file.
    int renaming;
    char *rename_from;   // OWNED: the name being edited
    struct uui_textbox rename_box;
    int rename_parked;
    char *rename_to;     // OWNED: the name typed, once parked

    // --- what the app hears about. All optional. --------------------
    //
    // A DIRECTORY IS THE WIDGET'S BUSINESS AND A FILE IS THE APP'S:
    // activating a directory descends into it here and reports
    // `on_dir_changed`, while activating a file only ever reports
    // `on_open`. That split is what let three callers stop writing
    // navigation code and keep their own idea of what opening means.
    void (*on_select)(void *ctx, const char *path, int is_dir);
    void (*on_open)(void *ctx, const char *path);
    void (*on_dir_changed)(void *ctx, const char *dir);
    void *ctx;
};

// The view starts empty: call uui_fileview_set_dir() to point it somewhere.
void uui_fileview_init(struct uui_fileview *fv, int x, int y, int w, int h);
// Gives back the listing and the bitmaps. The view is empty afterwards and may be reused.
void uui_fileview_free(struct uui_fileview *fv);

void uui_fileview_set_mode(struct uui_fileview *fv, enum uui_fileview_mode mode);

// GROUP BY -- Explorer's View > Group by, Dolphin's "Show in groups": the
// rows in bands under captions, by what the sort alone does not show at a
// glance. A virtual folder with groups of its own (Recent's days) keeps
// those. DETAILS VIEW ONLY: the icon grid has no caption rows. ".." is
// left out while grouped, as Explorer has none -- Backspace still goes up.
enum uui_fileview_group {
    UUI_FILEVIEW_GROUP_NONE,
    UUI_FILEVIEW_GROUP_NAME,       // 0-9, A-H, I-P, Q-Z, Other
    UUI_FILEVIEW_GROUP_MODIFIED,   // Today, Yesterday, Earlier this week, ...
    UUI_FILEVIEW_GROUP_TYPE,       // Folders, Pictures, Music and sounds, ...
    UUI_FILEVIEW_GROUP_SIZE,       // Folders, Empty, Tiny, Small, Medium, Large
};
// Reloads, keeping the selection by name.
void uui_fileview_set_group(struct uui_fileview *fv, enum uui_fileview_group g);

// CHOOSE, MOVE AND RESIZE COLUMNS in a folder's details view -- uui_table's
// own (a right-click on the header is the checklist; a divider drags, and
// a double click fits it). A virtual folder's columns stay as declared.
// The layout is a uui_table_columns_save() string, the folder's even while
// a virtual folder shows; the caller saves it when
// uui_fileview_take_columns_changed() says so.
void uui_fileview_set_columns(struct uui_fileview *fv, int on);
int  uui_fileview_columns_save(const struct uui_fileview *fv, char *out, int cap);
void uui_fileview_columns_load(struct uui_fileview *fv, const char *layout);
int  uui_fileview_take_columns_changed(struct uui_fileview *fv);
// See `active_mark` above. `on` 0 turns it off; the colour is kept.
void uui_fileview_set_active_mark(struct uui_fileview *fv, int on, uint32_t color);
// See `navigable` above. Takes effect on the next reload.
void uui_fileview_set_navigable(struct uui_fileview *fv, int navigable);

void uui_fileview_set_filter(struct uui_fileview *fv,
                              uui_fileview_filter_fn fn, void *ctx);
void uui_fileview_set_thumb(struct uui_fileview *fv,
                             uui_fileview_thumb_fn fn, void *ctx);
// Called with the thumbnail's own `ctx`.
void uui_fileview_set_badge(struct uui_fileview *fv, uui_fileview_badge_fn fn);
// Virtual folders: `fn` answers a source for a dir it serves, else NULL.
// Asked on every reload. See struct uui_fileview_source.
void uui_fileview_set_resolver(struct uui_fileview *fv,
                                uui_fileview_resolve_fn fn, void *ctx);
// Folder sizes (see uui_fileview_dirsize_fn); NULL turns them off.
void uui_fileview_set_dirsize(struct uui_fileview *fv, uui_fileview_dirsize_fn fn, void *ctx);
// The caller learned more sizes: re-total the folder for the meters.
void uui_fileview_sizes_changed(struct uui_fileview *fv);
// The listing's source, or NULL for a directory.
const struct uui_fileview_source *uui_fileview_source(const struct uui_fileview *fv);

// How `name` is captioned under its icon in the icons modes: the lines
// joined with '|' into `out` ("badge-|alpha.bmp"), the last ellipsized when
// it runs on; returns how many. The draw's own split, for a test to read.
int  uui_fileview_label_lines(const struct uui_fileview *fv, const char *name, char *out, int cap);

// The icons-mode cell rectangle for a VIEW position, content-relative --
// a tile's, for a folder row the head draws as one.
// For tests and layout logs (docs/gui-guidelines.md: a test asks the
// app where things are). Returns 0 outside icons mode or the range.
int  uui_fileview_cell_rect(const struct uui_fileview *fv, int view,
                             int *x, int *y, int *w, int *h);

// What the listing is ordered by -- a Sort menu's choices. Folders lead
// under every order, as the header's own sort already does.
enum uui_fileview_sort {
    UUI_FILEVIEW_SORT_NAME, UUI_FILEVIEW_SORT_SIZE,
    UUI_FILEVIEW_SORT_MODIFIED, UUI_FILEVIEW_SORT_TYPE,
};
// `dir` 1 ascending, -1 descending. The same state a header click sets.
void uui_fileview_set_sort(struct uui_fileview *fv, enum uui_fileview_sort key, int dir);
enum uui_fileview_sort uui_fileview_sort(const struct uui_fileview *fv, int *dir);

// Lists `dir` and shows it. Returns 1 on success; on failure the view
// shows the directory as EMPTY and `failed` is set -- a caller that
// treats the two the same reports a missing directory as an empty one.
int  uui_fileview_set_dir(struct uui_fileview *fv, const char *dir);

// Re-lists the CURRENT directory, keeping the selection on the same
// NAME where it still exists. That is what makes a live refresh
// (SYS_FS_GENERATION) invisible: without it every reload would fling
// the selection back to the first row.
int  uui_fileview_reload(struct uui_fileview *fv);
// The same with the directory ALREADY READ, on a worker (ulistdir()'s array
// and count, the view's to free from here), so that a volume that waits does
// not hold up the caller's loop.
int  uui_fileview_reload_with(struct uui_fileview *fv, struct ulist_entry *list, int n);
// Names the directory without reading it, for a caller that lists on a worker
// from the first: nothing is shown until its uui_fileview_reload_with(). 0 with
// no memory.
int  uui_fileview_name_dir(struct uui_fileview *fv, const char *dir);

// Up one level. No-op at the root. Selects the directory just left, the
// way every file manager does, so Backspace-then-Enter returns.
int  uui_fileview_up(struct uui_fileview *fv);

const char *uui_fileview_dir(const struct uui_fileview *fv);

// The selected row's full path, allocated (free() it), or NULL when
// nothing is selected or the ".." row is -- ".." is a navigation
// control, not a file, and handing back its path is how a delete key
// ends up pointed at the parent directory -- or memory is out.
char *uui_fileview_selected_path(const struct uui_fileview *fv);
int  uui_fileview_selected_is_dir(const struct uui_fileview *fv);
const char *uui_fileview_selected_name(const struct uui_fileview *fv);
// The selected row's listing entry (size, time, is_dir), or NULL for
// none or "..". Valid until the next reload.
const struct ulist_entry *uui_fileview_selected_entry(const struct uui_fileview *fv);

// Selects the row with this name, if it is there. Returns 1 if found.
int  uui_fileview_select_name(struct uui_fileview *fv, const char *name);
// Selects nothing: the folder itself is what is described (a details
// pane), as after entering a drive from Explorer's navigation pane. An
// arrow key or a click picks a row again.
void uui_fileview_select_none(struct uui_fileview *fv);

// --- marks; see the struct ------------------------------------------
//
// Toggling ".." or an out-of-range row does nothing: it is a navigation
// control, not a file.
int  uui_fileview_toggle_mark(struct uui_fileview *fv, int row);
int  uui_fileview_is_marked(const struct uui_fileview *fv, int row);
int  uui_fileview_mark_count(const struct uui_fileview *fv);
void uui_fileview_clear_marks(struct uui_fileview *fv);

// The nth marked row's full path (n counts from 0 in ROW order),
// allocated, or NULL when there is no such mark (or no memory). This is
// what a caller snapshots before acting -- see the struct's note on why
// marks do not survive a reload.
char *uui_fileview_marked_path(const struct uui_fileview *fv, int n);
int  uui_fileview_marked_is_dir(const struct uui_fileview *fv, int n);

// --- dimmed rows; see the struct ------------------------------------
//
// CLEARED BY EVERY RELOAD, like the marks. An app that dims a set held
// somewhere else (the clipboard, say) re-applies it from the on_dir
// callback, by NAME -- a row index does not survive a re-read.
void uui_fileview_set_dimmed(struct uui_fileview *fv, int row, int on);
int  uui_fileview_is_dimmed(const struct uui_fileview *fv, int row);
void uui_fileview_clear_dimmed(struct uui_fileview *fv);

// The row a given name is on, or -1. What an app dimming a set of paths
// walks, since it holds names and this holds rows.
int  uui_fileview_row_of(const struct uui_fileview *fv, const char *name);

// A rubber-band drag is in progress, or a desktop's icons are being dragged.
// A caller that reloads
// on a timer must skip the reload while this is set: a reload clears the
// marks the band is mid-way through choosing (the desktop's
// desktop_drag_active() rule).
int  uui_fileview_band_active(const struct uui_fileview *fv);

// Acts on the selection: descends into a directory (reporting
// on_dir_changed), or reports on_open for a file. Returns 1 if anything
// happened.
int  uui_fileview_activate(struct uui_fileview *fv);

// --- rename in place; see the struct --------------------------------
// Starts editing the selected entry's name, the part before the
// extension selected. Returns 0 on "..", nothing selected.
int  uui_fileview_begin_rename(struct uui_fileview *fv);
int  uui_fileview_renaming(struct uui_fileview *fv);
void uui_fileview_cancel_rename(struct uui_fileview *fv);
// Ends the edit KEEPING what was typed (a click elsewhere in the window).
void uui_fileview_finish_rename(struct uui_fileview *fv);
// A committed rename, once: 1 with the old and new NAMES (not paths),
// each the caller's to free().
int  uui_fileview_take_rename(struct uui_fileview *fv, char **from, char **to);

// The `head` page's item (sec, item) opened, as a cell is: a folder is
// entered, a file reported to `on_open`. 1 when anything happened.
int  uui_fileview_head_activate(struct uui_fileview *fv, int sec, int item);
// The `head` page's origin, in the view's coordinates now (it scrolls), and
// the width it is laid out at; 0 when there is no page.
int  uui_fileview_head_origin(const struct uui_fileview *fv, int *x, int *y, int *w);
// The head's external section takes the listing's folder rows as its tiles:
// done by every reload after `on_listed`, and here for a caller that attached
// the head in on_listed and wants its tiles now. The tile count.
int  uui_fileview_head_layout(struct uui_fileview *fv);
// Tile `item`'s entry; the tile a SOURCE row is drawn as (-1: a cell or
// nothing); and, in `*first`, the view row of tile 0. Tiles exist only with
// a head in the icons mode.
const struct ulist_entry *uui_fileview_tile_entry(const struct uui_fileview *fv, int item);
int  uui_fileview_tile_of(const struct uui_fileview *fv, int row);
int  uui_fileview_tiles(const struct uui_fileview *fv, int *first);

// Rows currently shown, INCLUDING ".." -- the table's row count.
int  uui_fileview_row_count(const struct uui_fileview *fv);
// Real entries, excluding "..", and their total size in bytes.
int  uui_fileview_count(const struct uui_fileview *fv);
unsigned long long uui_fileview_total_bytes(const struct uui_fileview *fv);

// The direct interface, for a caller the toolkit router never sees --
// the WM's file picker is a screen-absolute modal and draws itself.
// Same arrangement uui_listbox and uui_table already have.
void uui_fileview_set_geometry(struct uui_fileview *fv, int x, int y, int w, int h);
void uui_fileview_draw(struct ugfx_surface *s, const struct uui_fileview *fv);
void uui_fileview_natural_size(const struct uui_fileview *fv, int *out_w, int *out_h);
int  uui_fileview_hit(const struct uui_fileview *fv, int cx, int cy);
int  uui_fileview_hover(struct uui_fileview *fv, int cx, int cy);
// A press: selects, and ACTIVATES on a double click. Returns 1 if
// anything changed (so the caller repaints).
// `mods` is the KEY_MOD_* bits held. Ctrl toggles the row's mark and
// moves the anchor; Shift marks the range from the anchor; neither
// clears the set, and a PLAIN click does -- the selection and the
// marked set are one thing here, as in Explorer and Dolphin.
int  uui_fileview_press(struct uui_fileview *fv, int cx, int cy, unsigned mods);

// Selects whatever row is at (cx, cy), and NOTHING else -- no double
// click, no rubber band, no scrollbar. What a SECONDARY click needs: a
// context menu acts on the selection, so right-clicking a row the user
// has not selected must move the selection there first (Explorer's and
// Dolphin's rule) without any chance of a second right-click counting
// as a double and opening the file. Returns 1 if the selection moved.
int  uui_fileview_select_at(struct uui_fileview *fv, int cx, int cy);
// The row at (cx, cy) -- a source row, as `table.selected` is -- or -1
// on the empty space, the header or the bar.
int  uui_fileview_row_at(const struct uui_fileview *fv, int cx, int cy);
int  uui_fileview_drag(struct uui_fileview *fv, int cx, int cy);
void uui_fileview_drag_end(struct uui_fileview *fv);
int  uui_fileview_wheel(struct uui_fileview *fv, int notches);
// Arrows/Home/End/PageUp/PageDown, plus Enter (activate), Backspace
// (up) and Insert/Space (toggle a mark and step down). Returns 1 if the
// view consumed the key.
int  uui_fileview_key(struct uui_fileview *fv, int key, unsigned mods);

// --- drag and drop (routed: ui/uui_route.h's third rule) -------------
//
// AS A SOURCE: a press on a row that moves past the threshold drags
// the marked set if the row is in it, else that row alone, with the
// selection made to match -- so the app's usual "marks, else the
// selection" operand rule names exactly what was carried.
// AS A TARGET: a directory row (".." included) is a drop onto it; a
// file row or empty space is a drop into this directory. Refused when
// that is the items' own directory or one of the items themselves.
// After a drop, the resolved directory:
const char *uui_fileview_drop_target(const struct uui_fileview *fv);

struct uui_widget_ops;
extern const struct uui_widget_ops uui_fileview_ops;

#ifdef __cplusplus
}
#endif

#endif
