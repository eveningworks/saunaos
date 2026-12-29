#ifndef FM_INTERNAL_H
#define FM_INTERNAL_H

#include <stdint.h>
#include "rt/sys.h"
#include "ui/ugfx.h"
#include "ui/uapp.h"
#include "ui/uui_fileview.h"
#include "ui/uui_tree.h"
#include "ui/uui_toolbar.h"
#include "ui/uui_menubar.h"
#include "ui/uui_selbar.h"
#include "ui/uui_splitter.h"
#include "base/ufolderopts.h"
#include "ui/uui_textbox.h"
#include "ui/uui_widget.h"
#include "ui/uui_pathbar.h"
#include "ui/uui_places.h"
#include "ui/uui_button.h"
#include "ui/uui_segmented.h"
#include "media/uimg.h"
#include "base/ufind.h"
#include "base/upath.h"   // upath_join() and friends: every path here is a heap string
#include <stdlib.h>
#include "ui/uui_transfers.h"
#include "base/urename.h"
#include "ui/uui_builder.h"   // files.ui's command= words

// The File Manager's own header, shared by the files it is split across
// and by nothing else.
//
// **THESE ARE NOT INDEPENDENT MODULES.** They are one app, one event
// loop and one pile of mutable state, organised by concern so that
// finding the right part of it is quick -- the same arrangement
// `userland/apps/system/toywm/` has, and this header is `wm_internal.h`'s counterpart.
// The units share the state below directly rather than through
// accessors, which is honest about what they are.
//
// Where things live:
//   files.c      the app -- the menus (the one bar's and its menu, the
//                selection bar's verbs, the context menu), the commands,
//                input, main()
//   fm_view.c    layout (the one bar, the full-height places column, where
//                the selection bar floats), drawing, and the geometry a
//                test asserts on
//   fm_jobs.c    the operations: one on a worker thread, the rest queued
//   fm_tree.c    the lazy folder tree
//   fm_thumbs.c  the lazy thumbnail cache
//   fm_modal.c   Rename / New folder (the two prompts with a text field)
//   fm_details.c the details pane: a preview and the selection's facts
//   fm_trash.c   the Recycle Bin's folder (trash:/) and its verbs
//   fm_places.c  the left pane's places and the menu on each of its rows
//   fm_home.c    the home folder as a page: its folders as tiles, recent
//                files, then its files (ui/uui_sectionpage.h over the grid)
//   fm_recent.c  Recent (recent:/), the files opened lately
//   fm_search.c  search into subfolders (search:<folder>) and its worker
//   fm_archive.c an archive as a folder (archive:<path>), Extract here/to
//   fm_compress.c Compress to ZIP and Compress...
//   fm_undo.c    Undo/Redo over base/ufileundo.h, and the toast
//   fm_tabs.c    title-bar tabs, each with both panes' folders and history
//   fm_history.c Back/Forward per pane
//   fm_sizes.c   folder sizes, counted on a worker
//   fm_options.c the Options dialog and files.conf
//   fm_network.c network places (SMB) in the left pane
//   fm_disc.c    a disc image opened here, mounted as a CD drive

// EVERY PATH HERE IS A HEAP STRING SIZED TO FIT (upath_join() and the
// widgets' allocating accessors), freed by whoever asked for it; a path
// that cannot be had is logged and the act refused, never cut. What is
// sized is a LINE a person reads, naming one file:
#define FM_LINE_MAX (ULIST_NAME_MAX + 128)

// The Properties window is a PROCESS, not a dialog in this one. See
// userland/apps/apps/properties/properties.c.
#define PROPERTIES_EXEC "/bin/wm/apps/properties"
// "Edit in Notepad" on the context menu. Named here rather than
// resolved through Handles=, because the item exists for the files
// Notepad does NOT claim -- a README, a .desktop -- and is what "open
// this as text anyway" means.
#define NOTEPAD_EXEC "/bin/wm/apps/notepad"
#define PAINT_EXEC "/bin/wm/apps/paint"

// The router's ids. A widget reports its own (ui/uui_widget.h).
#define ID_LEFT  1
#define ID_RIGHT 2
#define ID_TREE  3
#define ID_MENU  4
#define ID_TOOLBAR 5
#define ID_TREE_SPLIT 6
#define ID_PANE_SPLIT 7
#define ID_CTX   8
#define ID_DIALOG 9
#define ID_OPS    10  // the Operations panel's rows (files.c)
#define ID_ADDR_L 11
#define ID_ADDR_R 12
#define ID_NAV     13   // Back / Forward / Up / Refresh
#define ID_PATH    14   // the breadcrumb
#define ID_SEARCH  15
#define ID_PLACES  16
#define ID_DP_OPEN  18  // the details pane's buttons
#define ID_DP_PROPS 19
#define ID_TOAST    20  // the undo toast's button
#define ID_TOAST_X  21  // ...and its dismiss
#define ID_SCOPE    22  // the search strip's Look in switch
#define ID_SEARCH_STOP 23
#define ID_NETBAR   24  // "Opened for this session" + Save to Network (fm_network.c)
#define ID_COMPARE  25  // the conflict card's two files and its "the rest" box (files.c)
#define ID_FILTERS  26  // the search strip's filter chips (files.c)
#define ID_SELBAR   27  // the selection bar over the active pane (files.c)
// A LONE BUTTON'S CODE is FM_BTN + its router id: it reaches on_command
// beside the CMD_* below, so it sits past every one of them.
#define FM_BTN     0x10000
#define FM_BTN_IDS 64

// The commands, shared by the menu bar, the toolbar, the context menu
// and the function keys -- one code per act, so those four cannot
// disagree about what a command does.
enum {
    CMD_COPY = 1, CMD_MOVE, CMD_MKDIR, CMD_RENAME, CMD_DELETE,
    CMD_REFRESH, CMD_SWAP,
    CMD_VIEW_DETAILS, CMD_VIEW_ICONS, CMD_VIEW_PANES, CMD_VIEW_TREE,
    CMD_UP, CMD_OPEN, CMD_PROPERTIES,
    CMD_CLIP_COPY, CMD_CLIP_CUT, CMD_CLIP_PASTE,
    CMD_EDIT, CMD_EDIT_PAINT,
    CMD_BACK, CMD_FORWARD,
    // The drop-downs and the one bar's menu (they open a menu, they do nothing
    // themselves) and what is in them.
    CMD_MENU_MORE,
    CMD_NEW_FILE,
    CMD_SORT_NAME, CMD_SORT_MODIFIED, CMD_SORT_TYPE, CMD_SORT_SIZE,
    CMD_SORT_ASC, CMD_SORT_DESC,
    CMD_VIEW_LARGE, CMD_VIEW_DPANE,
    CMD_SELECT_ALL,
    // The Recycle Bin (fm_trash.c). DELETE moves to it; DELETE_FOREVER
    // (Shift+Delete, and Delete inside the bin) does not.
    CMD_DELETE_FOREVER, CMD_RESTORE, CMD_RESTORE_ALL, CMD_EMPTY_BIN,
    // The worker's own operations, never a user's command.
    CMD_TRASH, CMD_PURGE,
    // Undo and Redo (fm_undo.c): commands, and CMD_UNDO the worker's op.
    CMD_UNDO, CMD_REDO, CMD_TOAST,
    CMD_VIEW_SIZES,          // View > Folder sizes (fm_sizes.c)
    CMD_VIEW_HIDDEN,         // View > Hidden files, Ctrl+H (fm_options.c)
    CMD_VIEW_SELBAR,         // View > Selection bar (fm_options.c)
    CMD_VIEW_HOMEPAGE,       // View > Home folder as a page (fm_options.c)
    CMD_OPEN_TAB, CMD_NEW_TAB, CMD_CLOSE_TAB,   // fm_tabs.c
    CMD_PIN, CMD_UNPIN,                          // base/upins.h, Places
    CMD_EXTRACT_ALL, CMD_EXTRACT_SEL,            // fm_archive.c; CMD_EXTRACT the worker's op
    CMD_EXTRACT_HERE, CMD_EXTRACT_TO,            // an archive file's, and Extract to... inside one
    CMD_EXTRACT,
    CMD_COMPRESS_ZIP, CMD_COMPRESS_ASK,          // fm_compress.c; CMD_COMPRESS the worker's op
    CMD_COMPRESS,
    CMD_RECENT_FOLDER, CMD_RECENT_FORGET, CMD_RECENT_CLEAR,   // fm_recent.c
    CMD_RUN_TERMINAL, CMD_RUN,                   // a program or script, base/ulaunch.h
    CMD_NET_SIGNIN, CMD_NET_DISCONNECT, CMD_NET_FORGET,   // a network share, fm_network.c
    CMD_NET_OPEN,
    CMD_MOUNT_IMAGE,                             // an .iso as a CD drive, fm_disc.c
    // The menu's folder verbs, and the selection bar's close (files.c).
    CMD_SELECT_NONE, CMD_TERMINAL_HERE, CMD_PIN_HERE,
    // The one bar's: the view switch's grid half, the search button, and
    // the selection bar's Move to... (a folder chooser).
    CMD_VIEW_GRID, CMD_SEARCH, CMD_MOVE_TO,
    // View > Group by, in enum uui_fileview_group's order.
    CMD_GROUP_NONE, CMD_GROUP_NAME, CMD_GROUP_MODIFIED, CMD_GROUP_TYPE, CMD_GROUP_SIZE,
    // The search strip's filters: its chips, then each drop-down's rows
    // in base/ufind.h's order (a kind's code is CMD_FKIND_ANY + 1 + kind).
    CMD_MENU_FKIND, CMD_MENU_FDATE, CMD_MENU_FSIZE, CMD_FILTER_INSIDE,
    CMD_FKIND_ANY, CMD_FKIND_LAST = CMD_FKIND_ANY + UFILETYPE_KINDS,
    CMD_FAGE_FIRST, CMD_FAGE_LAST = CMD_FAGE_FIRST + UFIND_AGES - 1,
    CMD_FSIZE_FIRST, CMD_FSIZE_LAST = CMD_FSIZE_FIRST + UFIND_SIZES - 1,
    // The left pane's own menus (fm_places.c), aimed at the row clicked
    // rather than the selection. CMD_PL_FIRST..CMD_PL_LAST go there whole.
    CMD_PL_FIRST,
    CMD_PL_OPEN = CMD_PL_FIRST, CMD_PL_OPEN_TAB, CMD_PL_OPEN_OTHER,
    CMD_PL_RESTORE_DEFAULTS, CMD_PL_COPY_PATH, CMD_PL_COPY_ADDRESS,
    CMD_PL_TERMINAL, CMD_PL_PROPERTIES, CMD_PL_RENAME, CMD_PL_UP, CMD_PL_DOWN,
    CMD_PL_PIN, CMD_PL_UNPIN, CMD_PL_DISKS, CMD_PL_CHECK, CMD_PL_UNMOUNT,
    CMD_PL_SIGNIN, CMD_PL_DISCONNECT, CMD_PL_FORGET, CMD_PL_ADD_SHARE,
    CMD_PL_RESTORE_ALL, CMD_PL_EMPTY_BIN, CMD_PL_CLEAR_RECENT, CMD_PL_BIN_SETTINGS,
    CMD_PL_EJECT,
    CMD_PL_LAST = CMD_PL_EJECT,
    // The opening app's own actions (base/uopen.h's desktop actions), by place.
    CMD_ACTION_FIRST,
};

// The Recycle Bin's folder, as uui_fileview and the breadcrumb see it --
// KIO's trash:/. A search's results are "search:" + the folder searched.
#define FM_BIN "trash:/"
#define FM_SEARCH "search:"
#define FM_ARC "archive:"
#define FM_RECENT "recent:/"
// The tree's "Add network share..." row: not a folder, an action.
#define FM_NET_ADD "net:add"

// The dialog's answers. ONE widget serves both questions the app asks
// (a conflict, a delete), so `g_dialog_kind` says which one is up and
// the codes never overlap.
enum {
    DLG_OVERWRITE = 1, DLG_OVERWRITE_ALL, DLG_SKIP, DLG_SKIP_ALL,
    DLG_RENAME, DLG_RENAME_ALL, DLG_CANCEL,
    DLG_DELETE, DLG_OK,
    DLG_NEWER,   // the conflict's Keep newer: replace when the incoming file is newer, else skip
};
enum dialog_kind { DIALOG_NONE, DIALOG_CONFLICT, DIALOG_DELETE, DIALOG_PROMPT, DIALOG_NETSHARE,
                   DIALOG_COMPRESS, DIALOG_CLOSE };
extern enum dialog_kind g_dialog_kind;

// --- navigation history, per pane (fm_history.c) ---------------------
//
// EVERY directory change goes through fm_goto()/fm_history_record(), or
// the history silently stops matching where the panes actually are --
// which is worse than having none, because Back then goes somewhere the
// user has never been.
void fm_history_record(int pane, const char *dir);
// Record wherever the panes are NOW -- the backstop for a navigation the
// widget made by itself (a double click). Call it per frame; see
// fm_history.c for why that is cheaper than keeping a list of call
// sites complete.
void fm_history_sync(void);
int  fm_history_back(int pane);      // 1 moved, 0 nowhere to go, -1 all gone
struct unavhist;
void fm_history_save(int pane, struct unavhist *out);       // a copy, which `out` owns
void fm_history_load(int pane, const struct unavhist *in);  // copied; NULL: empty
void fm_history_replay(int pane, const char *dir); // set_dir without a record
int  fm_history_forward(int pane);
int  fm_history_can_back(int pane);
int  fm_history_can_forward(int pane);

// The choke point: set a pane's directory AND record it. Returns what
// uui_fileview_set_dir() returned.
int  fm_goto(int pane, const char *dir);
int  fm_goto_up(int pane);        // the fileview's own "up"
int  fm_goto_activate(int pane);  // ...and its "open what is selected"

// --- the app's own state (files.c) -----------------------------------

extern struct uui_fileview g_pane[2];
extern int g_active;             // 0 = left, 1 = right
extern struct uui_splitter g_tree_split;   // tree | panes
extern struct uui_splitter g_pane_split;   // left | right
extern int g_single;             // one pane shown, not two
extern int g_tree_on;
extern struct uui_menubar g_ctx; // the context menu -- no bar of its own

// THIS APP, for the code that has no `struct uapp *` of its own: the
// fileview's callbacks are the widget's and carry only `ctx`, and the
// worker thread has no call stack from the event loop at all. Set once
// in on_open().
extern struct uapp *g_app;
extern int g_ctx_rows;           // rows in the open popup, separators included
struct uui_dialog;
extern struct uui_dialog g_dialog;
// The one bar's right end: search, the view switch, the menu (files.c).
extern struct uui_toolbar g_toolbar;
// The selection bar, floating over the active pane while anything is
// selected (ui/uui_selbar.h); its verbs follow what the pane shows.
extern struct uui_selbar g_selbar;
void selbar_sync(void);          // its verbs and count, from the active pane
// The Operations panel, at the listing's foot while anything runs or waits.
// One row per operation, running or waiting, grown to fit (fm_view.c).
extern struct uui_transfers g_ops;
extern struct uui_button g_toast_btn, g_toast_x;

// THE ADDRESS BARS. Each pane's path strip is a text field: read-only
// looking until it is clicked (or Ctrl+L), then edited in place, Enter
// navigates and Esc puts the path back -- Dolphin's split view. Only
// one can be editing, `g_addr_edit` (-1 for none).
extern struct uui_textbox g_addr[2];
extern int g_addr_edit;
void addr_begin_edit(int pane);
void addr_end_edit(int commit);
// THE WINDOW'S CHROME: the places column the window's full height on
// the left; over the content beside it ONE BAR -- Back/Forward, the
// breadcrumb (or the search field in its place), search, the view switch
// and the menu -- then the panes and the details pane; no status bar, the
// item count at the breadcrumb's right end. GNOME Files' header bar over
// Explorer's places (docs/decisions/gui-desktop.md has why).
extern struct uui_toolbar g_nav;
extern struct uui_pathbar g_path;
extern struct uui_textbox g_search;
extern int g_search_on;          // the search box has the keyboard
int  search_field_shown(void);   // the search field stands in the breadcrumb's place
extern struct uui_places g_places;
extern int g_dpane;              // the details pane is shown
extern struct uui_button g_dp_open, g_dp_props;
void search_apply(void);         // re-filter the active pane by g_search
void search_clear(void);
void path_sync(void);            // breadcrumb, places and placeholder follow the active pane

// --- Options (fm_options.c) -------------------------------------------------
//
// The File Manager's own preferences, in FILES_CONF beside the rest of its
// state, edited in a window of its own (the menu's Options...). Explorer's
// Folder Options and Dolphin's Configure dialog are the same idea.
enum { FM_START_LAST, FM_START_HOME, FM_START_ROOT };
enum { FM_VIEW_ICONS, FM_VIEW_LARGE, FM_VIEW_DETAILS };
struct fm_options {
    int start;           // FM_START_*
    int view;            // FM_VIEW_* -- what a new window shows
    int rename_dialog;   // F2 asks in a dialog rather than editing in place
    int sys_drives;      // the places column lists dev and Temporary too
    int selbar;          // the selection bar comes up over the listing (View > Selection bar)
    int home_page;       // ~ in the grid is drawn as a page (fm_home.c); off: a plain folder
    struct ufolderopts folder;   // the ones the desktop follows too (base/ufolderopts.h)
};
extern struct fm_options g_opt;
void options_load(void);           // from FILES_CONF, defaults for what is missing
void options_apply(void);          // to both panes, now
void options_toggle_hidden(void);  // View > Hidden files: saved, then applied
void options_toggle_selbar(void);      // View > Selection bar: the same
void options_toggle_home_page(void);   // View > Home folder as a page: the same
void options_open(struct uapp *a); // the window
// files.ui at start, its command= words `names`: 0 when it is wrong,
int options_ui_load(const struct uui_builder_name *names, int count);
int options_ui_error(void);        // and this runs the window saying why
// A files.ui `menu #name`'s rows; NULL, and the error set, when absent.
const struct uui_menu_item *options_ui_menu(const char *name, int *count);

// --- the details pane (fm_details.c) --------------------------------------
int  details_width(int cw);
void details_layout(int x, int y, int w, int h);
void details_draw(struct ugfx_surface *s);
int  details_button(struct uapp *a, int id);   // ID_DP_*: 1 when a volume card took it

extern char g_stat_dir[80];   // "118 items", or a search's progress
extern char g_stat_items[48];
extern char g_stat_note[FM_LINE_MAX];

// WHAT HAS CHANGED, PER FOLDER (on_tick). The volume-wide
// SYS_FS_GENERATION is only the cheap first gate; each pane and the
// tree then compare SYS_FS_GENERATION_OF for the folders they show, so
// a write elsewhere -- this app's own config, its thumbnail cache --
// reloads nothing. A pane's counter is sampled whenever it is listed
// (pane_listed()), which is what keeps the app from reacting to the
// listing it just made.
extern unsigned long long g_seen_generation;
void pane_listed(int pane);

// The widget tree, declared by the app and consumed by the router. The
// indices are here because the layout hides panes and the input code
// hit-tests them, and both need to name the same slots.
extern struct uui_item g_widgets[];
extern const int g_widget_count;

// BY ID, NEVER BY POSITION. These were `g_widget_count - 3` and friends,
// which is a number a different file has to keep true (CLAUDE.md):
// appending one widget to the array silently shifted all three, so
// hiding the tree hid the tree SPLITTER and hiding the pane splitter hid
// the CONTEXT MENU -- a right-click that stopped working in single-pane
// view, and a tree drawn over the menu bar. An id is a name.
struct uui_item *widget_by_id(int id);

struct uui_fileview *active(void);
struct uui_fileview *other(void);
// A NOTE IS SAID AGAIN when it is set again, even word for word: each call
// restarts its few seconds at the bar's right end (files.c, path_note()).
void set_note(const char *s);
void set_notef(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
// A Folder cell: the folder `path` is in, cut to the cell -- read, never acted on.
void fm_cell_dirname(const char *path, char *out, int cap);
void refresh_dim(void);
void refresh_status(void);

// RELOAD THROUGH THESE, never uui_fileview_reload() directly. A reload
// drops the dim bits (ui/uui_fileview.h) and re-applying them is what
// three of the four call sites forgot, so a staged cut stopped being
// drawn the moment anything touched the filesystem.
void reload_pane(struct uui_fileview *fv);
void reload_panes(void);
void do_command(struct uapp *a, int code);

// A divider's position, written when a drag ENDS rather than per motion:
// a drag is hundreds of events and every one would be a whole-file
// rewrite.
void save_split(const char *key, const struct uui_splitter *sp);

#define FILES_CONF UFOLDEROPTS_CONF

// --- the folder tree (fm_tree.c) -------------------------------------

extern struct uui_tree g_tree;
extern char **g_tree_path;   // g_tree_count rows, each a heap path ("" for a caption)
extern int g_tree_count;

void tree_init(void);
void tree_select_path(const char *path);
void tree_reveal_path(const char *path);   // ancestors opened, then selected
void tree_rebuild(void);
int  tree_poll(void);           // rebuild if an open folder changed; 1 if it did
void tree_refresh_meters(void); // the volumes' notes and meters, from g_places
// Which rows g_places holds, as one number: a stick swapped for another
// keeps the count and changes this.
unsigned places_signature(void);
void tree_toggle(void *ctx, int id, int expand);
// The g_places row a tree row shows, or TREE_FOLDER (a folder under a
// volume), TREE_HEADER (a group heading) or TREE_ADD_ROW.
#define TREE_FOLDER  (-1)
#define TREE_HEADER  (-2)
#define TREE_ADD_ROW (-3)
int  tree_place_of(int nid);

// --- the places and their menus (fm_places.c) ------------------------
void places_build(void);        // g_places: the named places not hidden, the pins, the mounts
void fm_open_terminal(struct uapp *a, const char *dir);   // a Terminal standing in `dir`
void tree_goto(const char *path);   // a row clicked: there, or "not there any more"
// The menu for tree row `nid` (-1: the pane itself, below the rows);
// aims places_command() at that row. Rows written, separators included.
int  places_ctx_items(struct uui_menu_item *out, int cap, int nid);
// The tree row that menu is about, now: `nid` while it still is, else where a
// rebuild moved it; -1 for a menu about no row, or a row that is gone.
int  places_menu_row(int nid);
int  places_item_flags(int code, unsigned *out);   // its rows' state; 0 leaves `code` alone
void places_command(struct uapp *a, int code);   // CMD_PL_*
// Eject the USB stick or disc image tree row `nid` is (its row's Eject button).
void places_eject_row(int nid);
// Reads automountd's answers -- to an Eject, and to a disc image's mount
// or eject (disc_reply()) -- into the status line; 1 when it changed.
// From on_tick: a refusal must reach the person who asked.
int places_eject_tick(void);
// Moves any pane standing on the volume at `point` off it, to /home: a
// pane in it would keep it busy.
void fm_leave_volume(const char *point);

// --- disc images (fm_disc.c) -----------------------------------------
struct udrive_msg;
int  disc_is_image_name(const char *path);   // an .iso or .cue, or a floppy's .img or .ima, by its name
const char *disc_mount_label(void);          // "Mount as a CD drive", or a floppy's, for the selected image
int  disc_opens(const char *path);           // opening it mounts it: an .iso, or an .img that IS a FAT floppy
// The one selected item, when it is an .iso: its path (free() it), else NULL.
char *disc_selected(void);
// Mount the image at `path` as a CD drive (asked of automountd) and open
// it in `pane` when mounted; one mounted already just opens.
void disc_open(int pane, const char *path);
void disc_eject(const char *point);          // unmount the image mounted there
// automountd's answer to one of those: 1 when it was (and is handled).
int  disc_reply(const struct udrive_msg *m);
void places_rename_pin(const char *label);        // Rename pin's prompt answered
void places_reorder_init(void);                   // the tree's rows move by drag
int  places_drop(struct uui_fileview *src);       // a drop in a gap of the list: 1 if it was

// --- thumbnails (fm_thumbs.c) ----------------------------------------

// uui_fileview's thumb callback: a LOOKUP, never a decode (see
// ui/uui_fileview.h). The decoding happens on a worker thread; this
// enqueues and posts POST_THUMB.
const struct uimg *pane_thumb(void *ctx, const char *dir,
                               const struct ulist_entry *e, int px);
// uui_fileview's badge callback: a video's length, from the same lookup.
int pane_badge(void *ctx, const char *dir, const struct ulist_entry *e, int px, char *out, int cap);
// POST_THUMB arrived -- a decode finished, or a lookup wants one
// started. 1 if a thumbnail became ready.
int thumb_posted(void);
// The tick's backstop, for a kick that found the post queue full.
int thumb_tick(void);

// --- operations (fm_jobs.c) ------------------------------------------

// How many rows the next operation would act on -- the marks, or the
// selection when nothing is marked.
int operand_count(void);
// The marked files' bytes in `fv`, cached until the marks or the listing change.
unsigned long long fm_marked_bytes(struct uui_fileview *fv);
extern int g_job_at, g_job_count;

void do_copy(void);
void do_move(void);
void move_to_command(void);   // the selection bar's Move to...: a folder chooser, then a move
// A DROP: `src`'s operands (its marks, else its selection) into `dest`,
// moved -- or copied when `copy` (Ctrl held, the toolkit's convention).
void do_drop(struct uui_fileview *src, const char *dest, int copy);
// A drop from ANOTHER window: the files are in the drag slot (media/uclip.h).
void do_drop_extern(const char *dest, int copy);
void do_delete(int forever); // asks (or not, per Options); commit_delete() acts
void delete_picture(void);
void conflict_pictures(void);   // the conflict card's, again (files.c)   // the delete card's picture, again (a thumbnail landed)
void commit_delete(void);
void delete_forget(void);   // the card was cancelled: drop what it staged
void do_empty_bin(void);  // asks, then purges every bin

// --- Undo and Redo (fm_undo.c) -----------------------------------------------
struct ufu_op;
extern struct uui_toast g_toast;
// `results[i]` NULL or "" for an item that did not land.
void undo_record_job(int op, const char *what, char **paths, char **results, int n,
                     const char *dest);
void undo_record(int kind, const char *a, const char *b);   // UFU_RENAME / UFU_CREATE
void undo_record_renames(const char *dir, char (*olds)[URENAME_NAME], char (*news)[URENAME_NAME], int n);
// fm_undo.c: rename-many's temporary name for item `i`, ".rename-<i>-<old>",
// the old name's tail cut on a CHARACTER boundary to fit one entry --
// the move and its undo record must build the same one.
void rename_tmp_name(char *out, int cap, int i, const char *old);
void rename_many_open(struct uapp *a);   // fm_modal.c: the marked set, in a uui_renamer
void undo_applied(int redo, int failures, int ran);
int  undo_can(int redo);
void do_undo(int redo);
void undo_toast_hide(void);
int  undo_toast_tick(void);        // 1 when it timed out and the window should repaint
void undo_toast_action(void);      // its button
void fm_job_undo(struct ufu_op *op, int redo);

// --- tabs in the title bar (fm_tabs.c) ---------------------------------------
void tabs_init(struct uapp *a);
void tabs_sync(struct uapp *a);      // after a navigation: the labels follow
int  tabs_count(void);
int  tab_current(void);
void tab_select(struct uapp *a, int i);
void tab_new(struct uapp *a, const char *dir);
void tab_close(struct uapp *a, int i);
void tab_move(struct uapp *a, int from, int to);
void tab_step(struct uapp *a, int delta);

// --- folder sizes (fm_sizes.c) -----------------------------------------------
extern int g_sizes_on;
void sizes_set(int on);
void sizes_follow(const char *dir, int again);   // count `dir`'s folders (again: even if it is current)
void sizes_posted(void);

// --- search into subfolders (fm_search.c) -----------------------------------
void search_set_filter(const struct ufind_filter *f, int contents);   // before search_start
void search_start(const char *root, const char *query);
void search_stop(void);
int  search_running(void);
void search_log_hits(void);                    // after the walk: what it found, to the log
void search_status(char *out, int cap);
const struct uui_fileview_source *search_source(void);
int  in_search(const struct uui_fileview *fv);
const char *search_scope(const char *dir);     // "search:/usr" -> "/usr", else NULL
int  search_item_flags(int code, unsigned *out);
int  search_strip_shown(void);                 // files.c: the Look in strip is up
void filter_describe(char *out, int cap);      // files.c: "kind age size inside", for the layout log
extern struct uui_segmented g_scope_seg;
extern struct uui_button g_search_stop;
extern struct uui_toolbar g_filter_bar;          // files.c: the strip's filter chips

// --- the inside of a .zip (fm_zip.c) ----------------------------------------
const struct uui_fileview_source *arc_source(int pane);   // each pane lists its own
int  in_archive(const struct uui_fileview *fv);
int  is_archive_name(const char *path);
// "zip:/a/b.zip/in/side" -> the archive's path (free() it) with `*inner`
// at "in/side"; NULL when `dir` is no archive view (or memory is out).
char *arc_split(const char *dir, const char **inner);
int  arc_item_flags(int code, unsigned *out);
// The folder Extract here makes beside `archive` (free() it), or NULL.
char *arc_default_dest(const char *archive);
// Extract here / Extract to... (fm_archive.c), and whether the selected
// row is an archive file outside one.
void extract_command(int code);
char *selected_archive(void);   // fm_archive.c: free() it
// Extract: the selection (or everything, `all`) into `dest`, a job;
// `then` 1 goes there when it is done, 2 opens the one file extracted.
void do_extract(int all, const char *dest, int then);
// The whole archive at `archive` into `dest` (made if it is not there).
// `then`: 0 stay, 1 go to `dest`, 3 stay and select `dest`.
void do_extract_archive(const char *archive, const char *dest, int then);
// The marked items (or the selected one) into a new archive at `out`, on
// the worker. `rename_after`: select it and start an in-place rename when
// it is made -- Compress to ZIP's Explorer shape.
void do_compress(int kind, int level, const char *out, int rename_after);
// fm_compress.c: the two commands, the dialog's answer, and its per-frame
// sync (the note and the level row follow the format chosen).
void compress_command(int code);
void compress_answer(int code);
void compress_sync(void);
void open_path(const char *path);   // files.c: by its type, through lib/uopen
// files.c: a program or script (base/ulaunch.h) -- run it with an
// ULAUNCH_* act, or ask with the card (ui/uui_runask.h).
struct ulaunch_info;
void launch_start(const char *path, int kind, int act);
void launch_ask(const char *path, const struct ulaunch_info *li);

// --- Recent (fm_recent.c) ---------------------------------------------------
const struct uui_fileview_source *recent_source(void);   // recent:/
int  in_recent(const struct uui_fileview *fv);
int  recent_item_flags(int code, unsigned *out);
void recent_forget(void);
void recent_clear(void);
void recent_open_folder(void);

// --- the home folder as a page (fm_home.c) -----------------------------------
//
// ONE PANE, THE GRID, ~ AND NO SEARCH: the page is on (home_wanted()). The
// listing's end (the view's on_listed) is home_listed(), which puts the page
// on the pane or takes it off; its tiles are the listing's folder rows.
int  home_wanted(int pane, const char *dir);
void home_listed(int pane);
void home_sync(void);         // relist a pane whose page should come or go
int  home_posted(void);       // POST_HOME: counts landed; 1 to repaint
int  home_tick(void);         // a tile's folder changed: counted again
void home_log(void);
int  pane_filtering(int pane);   // files.c: a name typed or a filter chosen

// --- the Recycle Bin (fm_trash.c) -------------------------------------------
const struct uui_fileview_source *bin_source(void);   // trash:/
int  in_bin(const struct uui_fileview *fv);  // the pane is showing the bin
int  bin_count(void);
int  bin_item_flags(int code, unsigned *out);  // 1 when the bin decides `code`
unsigned long long bin_bytes(void);
void bin_restore(int all);
// Every item in every bin, as heap paths in `*out` (free each and the
// array); how many, or -1 out of memory.
int  bin_paths(char ***out);
const char *fm_watch_path(const char *dir);  // what a pane on `dir` polls
void commit_mkdir(const char *name);
void commit_newfile(const char *name);
// The in-place rename's answer: the file called `from` in the active
// pane's folder becomes `to` (names, not paths).
void commit_rename_named(const char *from, const char *to);
int  poll_job(void);

// --- the worker, and the question it can ask --------------------------
//
// The operation runs on a THREAD (fm_jobs.c). It touches nothing in
// Toykit: it records what it is doing and posts, and every decision is
// made here on the main thread.
#define POST_DONE     1
#define POST_CONFLICT 2
#define POST_THUMB    3   // fm_thumbs.c's worker, and its wake-up
#define POST_SEARCH   4   // fm_search.c's worker: results, or (a1 = 1) done
#define POST_SIZES    5   // fm_sizes.c's worker: a folder was counted
#define POST_HOME     6   // fm_home.c's worker: the home page's folders were counted

int  fm_job_running(void);
int  fm_job_row_count(void);   // the Operations panel's rows: the job, then those waiting
void fm_job_cancel(void);
// 1, with a note, while an Undo or Redo runs: nothing may record into the
// journal it is reading (fm_undo.c).
int  fm_undo_busy(void);
// Drop the queue, cancel the running job and wait for its worker: the
// window is going, and a worker cut off mid-file leaves half a file.
void fm_job_stop_all(void);
// Close the window: at once, or after asking when a job would be cut off.
void fm_request_quit(struct uapp *a);
void fm_job_pause(int paused);
int  fm_job_paused(void);
void fm_job_status(char *out, int cap);
// The main thread's end of a job; 1 when it finished whole (not cancelled, nothing failed).
int  fm_job_finished(void);
// The Operations panel (ui/uui_transfers.h): the running operation and
// each one waiting, and what a row's button does.
struct uui_xfer;
int  fm_job_rows(struct uui_xfer *out, int cap);
// The running job as the taskbar button's bar: a WIN_PROGRESS_* and per mille.
void fm_job_taskbar(int *state, int *permille);
int  fm_job_waiting(void);
int  fm_job_has_rest(void);   // another clash may follow: the card offers "for the rest"
void fm_job_action(int ev, int row);

int         fm_conflict_pending(void);
const char *fm_conflict_src(void);
const char *fm_conflict_dst(void);
void        fm_conflict_answer(int decision, const char *rename);

// The clipboard's three verbs. A CUT MOVES NOTHING until the paste.
void clip_copy(void);
void clip_cut(void);
void clip_paste(void);

// --- the modal (fm_modal.c) ------------------------------------------

// Rename and New folder only: the delete confirmation is a
// uui_dialog now (files.c's open_delete_dialog), since a question with
// buttons is what that widget is.
enum modal_kind { MODAL_NONE, MODAL_PROMPT };
extern enum modal_kind g_modal;

void open_prompt(int cmd, const char *title, const char *initial);
void answer_prompt(int code);

// --- layout and drawing (fm_view.c) ----------------------------------

void layout_all(int cw, int ch);
void log_layout(void);
void on_draw(struct uapp *a, struct uapp_draw *d);
void on_draw_over(struct uapp *a, struct uapp_draw *d);

// Which VISIBLE pane holds this point, or -1.
int pane_at(int x, int y);

// --- network shares (fm_network.c) ----------------------------------
//
// fm_goto() asks net_intercept() first (a share that needs a password
// opens Sign in instead of an empty listing; the Add row opens Add) and
// tells net_after_goto() once it has listed (a share that turned out to
// need one, or did not answer). net_tick() runs every tick.
void net_add_share(void);
int  net_intercept(int pane, const char *dir);
void net_after_goto(int pane, const char *dir);
void net_answer(int code);
int  net_tick(void);
int  net_in_share(const char *dir);
void net_command(int code);
// The Save bar: whether the active pane is in a share opened for the
// session (cheap: one QUERY_FSINFO walk), its widget, and its click.
#include "ui/uui_infobar.h"
#include "base/ulistdir.h"
extern struct uui_infobar g_netbar;
int  net_bar_wanted(void);
void net_save_session(void);
// An address typed anywhere a path is (smb://, //, \\): 1 and the pane
// navigated (or the reason in the status bar), 0 if it was not one.
int  net_goto_address(int pane, const char *typed);
// Aim net_command() at a share's mount point (the tree row's menu,
// fm_places.c) until the next command.
void net_aim(const char *point);

#endif // FM_INTERNAL_H
