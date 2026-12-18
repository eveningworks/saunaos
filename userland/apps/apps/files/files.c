// File Manager -- one bar across the window over Explorer's places, with
// a commander inside.
//
// The window is ONE BAR across its width -- Back/Forward, the breadcrumb,
// search, a grid | list switch and a menu holding every other command --
// then the places and the drives down the left and the listing, and, while
// anything is selected, a floating selection bar with its verbs. A second
// pane (Norton Commander's, with its F5/F6/F7/F8, Tab and Enter) is one
// menu row away and keeps its whole keymap. docs/decisions/gui-desktop.md
// ("The file manager is a commander, and it opens as an Explorer"; "The
// File Manager is one bar and a selection bar") has why each part is the
// shape it is.
//
// THE FILE OPERATIONS RUN HERE, over base/ufileop.h -- which /bin/cp,
// /bin/mv and /bin/rm are front ends over too, so there is still one
// implementation of what copying means and it is still testable as text
// at a prompt (tools/tests/sweep/fileop_test.py). They used to be spawned children;
// what that could never do is report progress, be cancelled, or ask
// anything when a destination already exists.
//
// The panes are uui_fileview (ui/uui_fileview.h), which is where the
// listing, the ordering, ".." and descend-on-activate live -- shared
// with Image Viewer, Notepad's dialog and the WM's file picker, so this
// app contains no directory-reading code at all.
//
// THIS FILE IS THE APP: the menus, the commands, the input, main(). The
// rest of it is in userland/apps/apps/files/, split by concern -- see fm_internal.h,
// which names what is where. It is not a library and the units are not
// modules; it is one event loop and one pile of state, filed so that
// finding a part of it is quick. `userland/apps/system/toywm/` is arranged the same
// way and for the same reason.
#include "apps/apps/files/fm_internal.h"
#include "ui/uui_ctxmenu.h"   // the right-click menu's source, uapp_popup_menu()
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>   // atoi -- the saved divider positions
#include <time.h>
#include "kpath.h"
#include "base/urecent.h"
#include "base/uconf.h"
#include "base/human.h"
#include "base/udate.h"
#include "base/uopen.h"
#include "base/ulaunch.h"
#include "media/uclip.h"
#include "base/upins.h"
#include "net/uvolinfo.h"
#include "ui/uui_verbs.h"
#include "ui/uui_compare.h"
#include <caltime.h>      // Keep newer compares the two dates
#include "base/ufiletype.h"
#include "media/icon_cache.h"
#include <errno.h>
#include <limits.h>   // PATH_MAX -- the most a saved folder can be
#include "ui/uui.h"
#include "ui/utheme.h"
#include "ui/uui_dialog.h"
#include "ui/uui_runask.h"
#include "base/ufileop.h"
#include "base/ufile.h"
#include "base/udclick.h"   // the folder tree's double-click
#include "base/ulog.h"
#include "keyboard.h"
#include "base/udirs.h"

#define WIN_W 960
#define WIN_H 560

// Each pane's directory is remembered across runs in FILES_CONF -- the
// per-app `/etc/<app>.conf` convention, whose second user this was.

// The panes are file-scope: a ring-3 frame is capped at 2 KiB
// (USERLAND_CFLAGS), and each listing grows on the heap to fit its folder.

struct uui_fileview g_pane[2];
int g_active;            // 0 = left, 1 = right

// The two dividers. Both are persisted as a FRACTION rather than a
// pixel column (ui/uui_splitter.h), so a window opened wider than the
// one they were dragged in keeps the proportion instead of stranding a
// pane at its old width.
//
// The defaults reproduce what these were before they could move: a tree
// about eighteen columns wide, and two panes of equal width.
#define TREE_SPLIT_DEFAULT 160
#define PANE_SPLIT_DEFAULT (UUI_SPLIT_SCALE / 2)

struct uui_splitter g_tree_split;   // tree | panes
struct uui_splitter g_pane_split;   // left | right

// View options, all persisted in FILES_CONF. `g_single` shows only the
// ACTIVE pane (Tab still swaps which one that is, and F5/F6 still act
// toward the hidden one's directory -- the pane keeps existing, it just
// is not shown).
//
// **THE DEFAULT IS ONE PANE WITH THE TREE BESIDE IT** -- Explorer's
// shape, and Dolphin's and Nautilus's out of the box. The commander
// layout is still here and is one toolbar click away; what changed is
// which of the two a person who has never opened this app gets. Two
// panes is a power user's arrangement and reads as cluttered to
// everyone else, and the tree is how most people navigate.
//
// Both are PERSISTED, so this only decides a machine's first run --
// after that the file wins, which is why changing it is safe.
int g_single = 1;
// OFF by default now: the places column is how most people move around,
// and the tree is one View-menu row away -- Explorer's navigation pane
// with its folder tree collapsed.
int g_tree_on = 0;

struct uui_menubar g_ctx;   // the context menu and the drop-downs -- no bar of its own
struct uui_toolbar g_nav;
struct uui_pathbar g_path;
struct uui_textbox g_search;
int g_search_on;
static char g_search_hint[ULIST_NAME_MAX + 16];   // "Search " + a folder's name

// THE SEARCH FILTERS, per pane like its query: type, date and size narrow
// the listing as you type and the search below it; "Inside text files"
// joins in on Enter, as reading every file is no per-keystroke act.
static struct ufind_filter g_filt[2] = { UFIND_FILTER_ANY, UFIND_FILTER_ANY };
static int g_inside[2];
// The search box was entered: the strip stays up, filters and all, until
// a new folder or Esc -- Explorer's Search tab. Without it a press on a
// chip took the keyboard from the box and the strip from under the press.
static int g_strip_open;
static char g_fkind_label[48], g_fdate_label[48], g_fsize_label[48];
struct uui_toolbar g_filter_bar;
static const struct uui_toolbar_item filter_items[] = {
    { "file",       "Type of file",            CMD_MENU_FKIND,    g_fkind_label, UUI_TB_MENU, 0, 0 },
    { "tb-history", "Date modified",           CMD_MENU_FDATE,    g_fdate_label, UUI_TB_MENU, 0, 0 },
    { "tb-drive",   "Size",                    CMD_MENU_FSIZE,    g_fsize_label, UUI_TB_MENU, 0, 0 },
    { "tb-text",    "Look inside text files too, when you press Enter",
                                               CMD_FILTER_INSIDE, "Contents",     0, 0, 0 },
};
// The drop-downs' rows, from base/ufind.h's names (filled in main).
static struct uui_menu_item fkind_items[1 + UFILETYPE_KINDS];
static struct uui_menu_item fdate_items[UFIND_AGES], fsize_items[UFIND_SIZES];
struct uui_places g_places;
struct uui_toolbar g_viewbar;
int g_dpane;   // closed until asked for: the listing is the hero (GNOME's, Finder's)
struct uui_button g_dp_open, g_dp_props;
struct uapp *g_app;         // for the widget callbacks, which carry none
struct uui_toolbar g_toolbar;
struct uui_statusbar g_status;

// THE OPERATIONS PANEL, there only while something runs or waits --
// Explorer's copy dialog folded into the window, as Dolphin and Nautilus
// show theirs: each operation a row with its bar, rate, time left, Pause
// and Cancel (fm_jobs.c fills the rows).
struct uui_transfers g_ops;
struct uui_button g_toast_btn;   // over the undo toast's action slot (fm_view.c)
struct uui_button g_toast_x;     // ...and over its dismiss slot

// A secondary press ARMS; the release OPENS. Not a preference: the
// router delivers a release for every button, so a menu opened on the
// press would be handed that same gesture's release and commit whatever
// row landed under the cursor (uui_menubar.h says it once, in full).
static int g_ctx_armed;
static int g_ctx_x, g_ctx_y;
static int g_ctx_on_tree;       // the menu was asked for in the left pane...
static int g_ctx_tree = -1;     // ...on this row of it, or -1 for the pane itself

char g_stat_dir[80];
char g_stat_items[48];
char g_stat_note[FM_LINE_MAX];   // a sentence naming a file

// --- live refresh -------------------------------------------------------
//
// SYS_FS_GENERATION, the desktop's idiom: one integer compare per tick
// and no disk I/O. A copy finishing in another process shows up here
// without anyone pressing anything, which is the whole reason this app
// does not have to be told when its own child is done either.
unsigned long long g_seen_generation;
// Each pane's folder counter as of its last listing (pane_listed()).
static long long g_pane_gen[2];

// WHAT IS ON THE CLIPBOARD, cached. The menus ask per item on every
// draw and hit test (`item_flags` is a query, by design), and a syscall
// per item per frame to answer "is Paste greyed" would be absurd. Kept
// current by on_clipboard(), which is why the event exists.
static int g_clip_op = UCLIP_NONE;

// --- the conflict dialog ----------------------------------------------
//
// Raised when the worker finds a destination that exists. The rows
// point at these buffers, which is why they are file-scope and not on a
// frame: uui_dialog does not own its text (ui/uui_dialog.h).
struct uui_dialog g_dialog;
static char g_dlg_rows[3][2 * ULIST_NAME_MAX + 40];   // a line naming a folder and a file
static const char *g_dlg_row_ptr[3] = { g_dlg_rows[0], g_dlg_rows[1], g_dlg_rows[2] };
static char g_dlg_rename[ULIST_NAME_MAX];

// APPLY-TO-ALL. Without it a paste of two hundred files asks two
// hundred times, which is the difference between a dialog and an
// obstacle. Remembered for one operation and cleared when it ends.
static int g_apply_all = -1;

// THE CONFLICT CARD'S BODY: the two files side by side (ui/uui_compare.h)
// and its "Do the same for the rest" box, which is what sets g_apply_all.
static struct uui_compare g_cmp;
static struct uui_item g_cmp_item = { .ops = &uui_compare_ops, .widget = &g_cmp,
                                      .id = ID_COMPARE, .name = "compare" };

static void answer_conflict(int code);   // defined with the dialog
static void answer_dialog(int code);
static void conflict_resume(void);

// The left pane has the keyboard (Ctrl+Shift+E): its accent edge shows it.
static int g_tree_focus;
static void tree_focus(int on) {
    g_tree_focus = on && g_tree_on;
    g_tree.focused = g_tree_focus;
}

enum dialog_kind g_dialog_kind;

// The address bars (fm_internal.h says what they are). The text is
// re-synced from the pane on every layout while nobody is editing.
struct uui_textbox g_addr[2];
int g_addr_edit = -1;

struct uui_fileview *active(void)  { return &g_pane[g_active]; }
struct uui_fileview *other(void)   { return &g_pane[!g_active]; }

// THE COMMAND BAR'S DROP-DOWNS. There is no menu bar: Windows 11's
// Explorer took it away, and what it held is here, in the context menu,
// or on a key -- and every drop-down row names its key, so the F-keys
// are still discoverable.
static const struct uui_menu_item new_items[] = {
    UUI_MENU_VERB("Folder",    CMD_MKDIR,    "Ctrl+Shift+N", NEW_FOLDER),
    UUI_MENU_VERB("Text file", CMD_NEW_FILE, 0,              NEW_FILE),
};

static const struct uui_menu_item sort_items[] = {
    UUI_MENU("Name",           CMD_SORT_NAME,     0),
    UUI_MENU("Date modified",  CMD_SORT_MODIFIED, 0),
    UUI_MENU("Type",           CMD_SORT_TYPE,     0),
    UUI_MENU("Size",           CMD_SORT_SIZE,     0),
    UUI_MENU_SEP,
    UUI_MENU("Ascending",      CMD_SORT_ASC,      0),
    UUI_MENU("Descending",     CMD_SORT_DESC,     0),
};

// Group by: bands in the Details view; choosing one from Icons switches to
// Details, so the choice is seen rather than stored for later.
static const struct uui_menu_item group_items[] = {
    UUI_MENU("None",           CMD_GROUP_NONE,     0),
    UUI_MENU("Name",           CMD_GROUP_NAME,     0),
    UUI_MENU("Date modified",  CMD_GROUP_MODIFIED, 0),
    UUI_MENU("Type",           CMD_GROUP_TYPE,     0),
    UUI_MENU("Size",           CMD_GROUP_SIZE,     0),
};

static const struct uui_menu_item view_items[] = {
    UUI_MENU_ICON("Large icons",  CMD_VIEW_LARGE,   0, "tb-icons",   UTHEME_ACT_ARRANGE),
    UUI_MENU_ICON("Icons",        CMD_VIEW_ICONS,   0, "tb-icons",   UTHEME_ACT_ARRANGE),
    UUI_MENU_ICON("Details",      CMD_VIEW_DETAILS, 0, "tb-details", UTHEME_ACT_ARRANGE),
    UUI_SUBMENU("Group by",       group_items),
    UUI_MENU_SEP,
    UUI_MENU_ICON("Home folder as a page", CMD_VIEW_HOMEPAGE, 0, "place-home", UTHEME_ACT_VIEW),
    UUI_MENU_SEP,
    UUI_MENU_ICON("Folder sizes", CMD_VIEW_SIZES,   0, "tb-chart",   UTHEME_ACT_VIEW),
    UUI_MENU_VERB("Folder tree",  CMD_VIEW_TREE,    0, TREE),
    UUI_MENU_SEP,
    UUI_MENU_ICON("Details pane",      CMD_VIEW_DPANE,  "Alt+Shift+P", "tb-pane",  UTHEME_ACT_VIEW),
    UUI_MENU_ICON("Two panes",         CMD_VIEW_PANES,  0,             "tb-panes", UTHEME_ACT_VIEW),
    UUI_MENU_ICON("Show hidden files", CMD_VIEW_HIDDEN, "Ctrl+H",      "tb-hide",  UTHEME_ACT_VIEW),
};

// THE MENU'S "More": the rarer verbs, each also on a key or the
// right-click menu.
static const struct uui_menu_item more_items[] = {
    UUI_MENU_VERB("Undo",               CMD_UNDO,       "Ctrl+Z", UNDO),
    UUI_MENU_VERB("Redo",               CMD_REDO,       "Ctrl+Y", REDO),
    UUI_MENU_SEP,
    UUI_MENU_VERB("New tab",            CMD_NEW_TAB,    "Ctrl+T", NEW_TAB),
    UUI_MENU_VERB("Close tab",          CMD_CLOSE_TAB,  "Ctrl+W", CLOSE),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Copy to other pane", CMD_COPY,       "F5",     OTHER_PANE),
    UUI_MENU_VERB("Move to other pane", CMD_MOVE,       "F6",     MOVE),
    UUI_MENU_VERB("Other pane",         CMD_SWAP,       "Tab",    SWAP),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Mount as a CD drive", CMD_MOUNT_IMAGE, 0,     MOUNT_DISC),
    UUI_MENU_VERB("Compress to ZIP",    CMD_COMPRESS_ZIP, 0,      COMPRESS),
    UUI_MENU_VERB("Compress...",        CMD_COMPRESS_ASK, 0,      COMPRESS),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Properties",         CMD_PROPERTIES, 0,        PROPERTIES),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Close",              CMD_EXIT,       "Alt+F4", CLOSE),
};

// THE MENU (the one bar's last button) -- GNOME Files' and Finder's shape:
// EVERYTHING a command bar held, what the folder can have done to it first
// (one of the four heads below, by what the pane shows), then this tail.
// Every row is also on a key or the right-click menu.
static const struct uui_menu_item folder_menu[] = {
    UUI_MENU_VERB("New folder",       CMD_MKDIR,         "Ctrl+Shift+N", NEW_FOLDER),
    UUI_MENU_VERB("New text file",    CMD_NEW_FILE,      0,        NEW_FILE),
    UUI_MENU_VERB("Paste",            CMD_CLIP_PASTE,    "Ctrl+V", PASTE),
    UUI_MENU_VERB("Select all",       CMD_SELECT_ALL,    "Ctrl+A", SELECT_ALL),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Open in Terminal", CMD_TERMINAL_HERE, 0,        TERMINAL),
    UUI_MENU_VERB("Pin to Places",    CMD_PIN_HERE,      0,        PIN),   // or Unpin: g_pin_label
};
// ...in the Recycle Bin, in Recent and inside an archive, the verbs their
// command bars had (Explorer's bin swaps its bar too).
static const struct uui_menu_item bin_menu[] = {
    UUI_MENU_VERB("Restore all",       CMD_RESTORE_ALL, 0,        RESTORE),
    UUI_MENU_VERB("Empty Recycle Bin", CMD_EMPTY_BIN,   0,        EMPTY_BIN),
    UUI_MENU_VERB("Select all",        CMD_SELECT_ALL,  "Ctrl+A", SELECT_ALL),
};
static const struct uui_menu_item recent_menu[] = {
    UUI_MENU_VERB("Clear list",        CMD_RECENT_CLEAR, 0,        CLEAR),
    UUI_MENU_VERB("Select all",        CMD_SELECT_ALL,   "Ctrl+A", SELECT_ALL),
};
static const struct uui_menu_item arc_menu[] = {
    UUI_MENU_VERB("Extract all",       CMD_EXTRACT_ALL, 0,        COMPRESS),
    UUI_MENU_VERB("Extract to...",     CMD_EXTRACT_TO,  0,        COMPRESS),
    UUI_MENU_VERB("Select all",        CMD_SELECT_ALL,  "Ctrl+A", SELECT_ALL),
};
// SHORT, so it fits under the bar in the default window: the view's
// toggles are View's, the rarer verbs More's.
static const struct uui_menu_item menu_tail[] = {
    UUI_MENU_SEP,
    UUI_SUBMENU("Sort by",             sort_items),
    UUI_SUBMENU("View",                view_items),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Refresh",           CMD_REFRESH,     "Ctrl+R", REFRESH),
    UUI_SUBMENU("More",                more_items),
    UUI_MENU_VERB("Options...",        CMD_OPTIONS,     0,        SETTINGS),
};

// COLOUR-CODED BY WHAT EACH COMMAND DOES (the File Manager design chosen
// 2026-10-01), through the theme's action roles: moving about and the
// clipboard, refresh and sort, new, rename, delete, the view mode.
#define TINT_NAV    UTHEME_ACT_NAV
#define TINT_TEAL   UTHEME_ACT_VIEW
#define TINT_GREEN  UTHEME_ACT_CREATE
#define TINT_VIOLET UTHEME_ACT_EDIT
#define TINT_RED    UTHEME_ACT_DANGER
#define TINT_ORANGE UTHEME_ACT_ARRANGE

// THE ONE BAR (chosen from mockups 2026-12-17; docs/decisions/gui-desktop.md):
// Back and Forward, the path, then search, the view switch and the menu --
// GNOME Files' header bar. Up is Alt+Up and Backspace; everything the old
// command bar held is in the menu, on the right-click menu and on a key,
// and the selection's verbs float in the selection bar while it lasts.
static const struct uui_toolbar_item nav_items[] = {
    { "tb-back",    "Back (Alt+Left)",     CMD_BACK, 0, 0, 0, TINT_NAV },
    { "tb-forward", "Forward (Alt+Right)", CMD_FORWARD, 0, 0, 0, TINT_NAV },
};
static const struct uui_toolbar_item top_items[] = {
    { "tb-find",    "Search (Ctrl+F)",     CMD_SEARCH,       0, 0, "Ctrl+F", TINT_NAV },
    { "tb-icons",   "Icons",               CMD_VIEW_GRID,    0, UUI_TB_PILL, 0, 0 },
    { "tb-details", "Details",             CMD_VIEW_DETAILS, 0, UUI_TB_PILL, 0, 0 },
    { "tb-menu",    "Menu",                CMD_MENU_MORE,    0, 0, 0, 0 },
};
static char g_pin_label[24];   // "Pin to Places" / "Unpin from Places"
static char *g_pin_for;   // the folder g_pin_label is about (heap); NULL: ask again

// THE SELECTION BAR's verbs (ui/uui_selbar.h), by what the pane shows --
// the same codes the menus and keys run. Rename is one item's (selbar_flags).
static const struct uui_selbar_action sel_actions[] = {
    { "tb-copy",   "Copy",     "Copy (Ctrl+C)",               CMD_CLIP_COPY, TINT_VIOLET },
    { "tb-move",   "Move to...", "Move to a folder you choose", CMD_MOVE_TO, TINT_VIOLET },
    { "tb-rename", "Rename",   "Rename (F2)",                 CMD_RENAME,    TINT_VIOLET },
    { "tb-delete", "Delete",   "Delete (Del)",                CMD_DELETE,    TINT_RED },
};
static const struct uui_selbar_action bin_actions[] = {
    { "tb-bin-restore", "Restore", "Put it back where it was deleted from", CMD_RESTORE, TINT_GREEN },
    { "tb-delete", "Delete permanently", "Delete for good (Del)", CMD_DELETE_FOREVER, TINT_RED },
};
static const struct uui_selbar_action recent_actions[] = {
    { "tb-open",   "Open folder", "Go to the folder it is in",   CMD_RECENT_FOLDER, TINT_NAV },
    { "tb-copy",   "Copy",     "Copy (Ctrl+C)",                  CMD_CLIP_COPY,     TINT_VIOLET },
    { "tb-close",  "Remove from list", "Take it off this list (Del)", CMD_RECENT_FORGET, TINT_RED },
};
static const struct uui_selbar_action arc_actions[] = {
    { "tb-copy",   "Extract",  "Extract what is selected beside the archive", CMD_EXTRACT_SEL, TINT_GREEN },
    { "tb-move",   "Extract to...", "Extract the selection to a folder you choose", CMD_EXTRACT_TO, TINT_GREEN },
};
#define NACT(t) ((int)(sizeof t / sizeof t[0]))
struct uui_selbar g_selbar;

// THE CONTEXT MENU, on a secondary click inside a pane. A separate
// uui_menubar with NO bar of its own -- see uui_menubar.h's context-menu
// note for why that is the arrangement rather than a second widget type.
// The order is Explorer's and Dolphin's: open first, the verbs, then
// Properties last with a separator before it.
static const struct uui_menu_item ctx_items[] = {
    // WINDOWS 11'S COMMAND STRIP: the four verbs every file has, as icons
    // across the top (uui_menubar.h). A strip must be the LEADING run.
    UUI_STRIP_VERB("Cut",    CMD_CLIP_CUT,  "Ctrl+X", CUT),
    UUI_STRIP_VERB("Copy",   CMD_CLIP_COPY, "Ctrl+C", COPY),
    UUI_STRIP_VERB("Rename", CMD_RENAME,    "F2",     RENAME),
    UUI_STRIP_VERB("Delete", CMD_DELETE,    "F8",     DELETE),
    // A PROGRAM OR SCRIPT runs rather than opens: these two take Open's
    // place (build_ctx_items), Run in Terminal first because it is the
    // one that shows what the thing printed.
    UUI_MENU_VERB("Run in Terminal",   CMD_RUN_TERMINAL, "Shift+Enter", TERMINAL),
    UUI_MENU_VERB("Run",               CMD_RUN,      0,     RUN),
    UUI_MENU_VERB("Open",              CMD_OPEN,     "Enter", OPEN),
    UUI_MENU_VERB("Mount as a CD drive", CMD_MOUNT_IMAGE, 0, MOUNT_DISC), // a disc image (.iso) only
    UUI_MENU_VERB("Open in new tab",   CMD_OPEN_TAB, 0,     OPEN_TAB),   // dropped for anything but a folder
    UUI_MENU_VERB("Pin to Places",     CMD_PIN,      0,     PIN),        // a folder not yet pinned
    UUI_MENU_VERB("Unpin from Places", CMD_UNPIN,    0,     PIN),        // ...and one that is
    UUI_MENU_VERB("Edit in Notepad",   CMD_EDIT,     0,     NOTEPAD),    // dropped for anything but a text file
    UUI_MENU_VERB("Edit in Paint",     CMD_EDIT_PAINT, 0,   PAINT),      // ...and this for anything but a picture
    UUI_MENU_VERB("Extract here",      CMD_EXTRACT_HERE, 0, COMPRESS),   // an archive file only
    UUI_MENU_VERB("Extract to...",     CMD_EXTRACT_TO,   0, COMPRESS),   // ...or inside one
    UUI_MENU_VERB("Compress to ZIP",   CMD_COMPRESS_ZIP, 0, COMPRESS),
    UUI_MENU_VERB("Compress...",       CMD_COMPRESS_ASK, 0, COMPRESS),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Paste",       CMD_CLIP_PASTE, "Ctrl+V", PASTE),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Copy to other pane", CMD_COPY, "F5", OTHER_PANE),
    UUI_MENU_VERB("Move to other pane", CMD_MOVE, "F6", MOVE),
    UUI_MENU_SEP,
    UUI_MENU_VERB("New folder",  CMD_MKDIR,    "F7", NEW_FOLDER),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Properties",  CMD_PROPERTIES, 0, PROPERTIES),
    // Only inside a network share (fm_network.c).
    UUI_MENU_SEP,
    UUI_MENU_VERB("Sign in...",        CMD_NET_SIGNIN,     0, SIGN_IN),
    UUI_MENU_VERB("Disconnect",        CMD_NET_DISCONNECT, 0, DISCONNECT),
    UUI_MENU_VERB("Forget this share", CMD_NET_FORGET,     0, FORGET),
};

// ...and in Recent: a file elsewhere, so nothing moves INTO here.
static const struct uui_menu_item recent_ctx_items[] = {
    UUI_MENU_VERB("Open",             CMD_OPEN,          "Enter", OPEN),
    UUI_MENU_VERB("Open folder",      CMD_RECENT_FOLDER, 0,       OPEN),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Copy",             CMD_CLIP_COPY,     "Ctrl+C", COPY),
    UUI_MENU_VERB("Remove from list", CMD_RECENT_FORGET, "Del",    CLEAR),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Properties",       CMD_PROPERTIES,    0,        PROPERTIES),
};

// ...and inside the Recycle Bin: what a deleted item can have done to it.
static const struct uui_menu_item bin_ctx_items[] = {
    UUI_MENU_VERB("Restore",            CMD_RESTORE,        0,        RESTORE),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Copy",               CMD_CLIP_COPY,      "Ctrl+C", COPY),
    UUI_MENU_VERB("Delete permanently", CMD_DELETE_FOREVER, "Del",    DELETE),
    UUI_MENU_SEP,
    UUI_MENU_VERB("Properties",         CMD_PROPERTIES,     0,        PROPERTIES),
};

static void pin_label_stale(void) {
    free(g_pin_for);
    g_pin_for = 0;
}

static void pin_selected(int pin) {
    char *path = uui_fileview_selected_is_dir(active()) ? uui_fileview_selected_path(active()) : 0;
    if (!path) { set_note("select a folder"); return; }
    int e = pin ? upins_add(path) : upins_remove(path);
    if (e == -ENOSPC) set_note("Places is full -- unpin one first");
    else if (e && e != -EEXIST && e != -ENOENT) set_note(pin ? "could not pin it" : "could not unpin it");
    else set_notef(pin ? "pinned %s" : "unpinned %s", k_path_basename(path));
    free(path);
    pin_label_stale();
    places_build();
    tree_rebuild();
}

// The context menu as OPENED: ctx_items minus the rows that do not
// apply to what was clicked. "Edit in Notepad" is absent -- not greyed
// -- for a folder or a binary, since a row that can never apply here
// is noise rather than a hint. Static because the popup keeps the
// pointer while it is up.
static struct uui_menu_item *g_ctx_built;
static int g_ctx_cap;
int g_ctx_rows;
#define CTX_BASE ((int)(sizeof ctx_items / sizeof ctx_items[0]))

// Room for `n` rows in the menu being built; 0 when memory ran out.
static int ctx_room(int n) {
    if (n <= g_ctx_cap) return 1;
    struct uui_menu_item *g = realloc(g_ctx_built, sizeof *g * (size_t)n);
    if (!g) return 0;
    g_ctx_built = g;
    g_ctx_cap = n;
    return 1;
}

// The opening app's actions for the file the menu is about, under Open:
// "Show its calls" for a Windows program. Their labels live here until
// the next menu.
static struct uopen_action *g_acts;
static int g_nacts;   // how many of them the open popup holds (fm_view.c logs it)

// Text or binary, git's rule: a NUL in the first bytes says binary. A
// short read (an empty file, a permission problem) counts as text --
// the item then opens Notepad on it, which is the safe wrong answer.
static int looks_like_text(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 1;
    unsigned char buf[512];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    for (size_t i = 0; i < n; i++)
        if (buf[i] == 0) return 0;
    return 1;
}

// What the selected file is to base/ulaunch.h: ULAUNCH_NONE for a
// document, a folder or nothing selected. Reads its first bytes, so it
// is asked on a menu's opening and a command, never per frame.
static int selected_launch(struct ulaunch_info *out) {
    struct ulaunch_info li;
    if (!out) out = &li;
    memset(out, 0, sizeof *out);
    if (uui_fileview_selected_is_dir(active()) || in_bin(active()) || in_archive(active()))
        return ULAUNCH_NONE;
    char *path = uui_fileview_selected_path(active());
    if (!path) return ULAUNCH_NONE;
    ulaunch_classify(path, out);
    free(path);
    return out->kind;
}

static int build_ctx_items(void) {
    int is_dir = uui_fileview_selected_is_dir(active());
    char *path = uui_fileview_selected_path(active());
    int can_edit = path && !is_dir && looks_like_text(path);
    // A PICTURE IS EDITED IN PAINT and opened in the Image Viewer --
    // Explorer's "Edit" verb beside its default, rather than a second
    // app claiming the same extensions (data/wm/applications/README.md).
    int can_paint = 0;
    if (path && !is_dir) {
        uint8_t head[16];
        size_t got = ufile_read_head(path, head, sizeof head);
        can_paint = got >= 4 && uimg_probe(head, got) != 0;
    }
    int pinned = is_dir && path && upins_has(path);
    int n = 0;
    uopen_actions_free(g_acts, g_nacts);
    g_acts = 0;
    g_nacts = 0;
    if (!is_dir && !in_bin(active()) && !in_recent(active()) && !in_archive(active()) && path)
        g_nacts = uopen_actions(path, &g_acts);
    free(path);
    if (!ctx_room(CTX_BASE + g_nacts)) return 0;
    if (in_bin(active())) {
        for (int i = 0; i < (int)(sizeof bin_ctx_items / sizeof bin_ctx_items[0]); i++)
            g_ctx_built[n++] = bin_ctx_items[i];
        return n;
    }
    if (in_recent(active())) {
        for (int i = 0; i < (int)(sizeof recent_ctx_items / sizeof recent_ctx_items[0]); i++)
            g_ctx_built[n++] = recent_ctx_items[i];
        return n;
    }
    int runs = !is_dir && selected_launch(0) != ULAUNCH_NONE && selected_launch(0) != ULAUNCH_APP;
    int share = net_in_share(uui_fileview_dir(active()));
    char *arc_path = selected_archive(), *disc_path = disc_selected();
    int arc_file = arc_path != 0;   // Extract here / to...
    int disc = disc_path != 0;      // Mount as a CD drive
    free(arc_path);
    free(disc_path);
    // The opening app's own actions follow the rows that open it.
    int acts_after = disc ? CMD_MOUNT_IMAGE : CMD_OPEN;
    for (int i = 0; i < (int)(sizeof ctx_items / sizeof ctx_items[0]); i++) {
        int net = ctx_items[i].code == CMD_NET_SIGNIN || ctx_items[i].code == CMD_NET_DISCONNECT ||
                  ctx_items[i].code == CMD_NET_FORGET;
        if (net && !share) continue;
        // The separator before them goes with them.
        if (!share && !ctx_items[i].label && i + 1 < (int)(sizeof ctx_items / sizeof ctx_items[0]) &&
            ctx_items[i + 1].code == CMD_NET_SIGNIN) continue;
        if (ctx_items[i].code == CMD_EDIT && !can_edit) continue;
        if (ctx_items[i].code == CMD_EDIT_PAINT && !can_paint) continue;
        if (ctx_items[i].code == CMD_EXTRACT_HERE && !arc_file) continue;
        if (ctx_items[i].code == CMD_EXTRACT_TO && !arc_file && !in_archive(active())) continue;
        if ((ctx_items[i].code == CMD_COMPRESS_ZIP || ctx_items[i].code == CMD_COMPRESS_ASK) &&
            in_archive(active())) continue;
        if ((ctx_items[i].code == CMD_RUN || ctx_items[i].code == CMD_RUN_TERMINAL) && !runs) continue;
        if (ctx_items[i].code == CMD_OPEN && runs) continue;
        if (ctx_items[i].code == CMD_MOUNT_IMAGE && !disc) continue;
        if (ctx_items[i].code == CMD_OPEN_TAB && !uui_fileview_selected_is_dir(active())) continue;
        if (ctx_items[i].code == CMD_PIN && (!is_dir || pinned)) continue;
        if (ctx_items[i].code == CMD_UNPIN && (!is_dir || !pinned)) continue;
        g_ctx_built[n++] = ctx_items[i];
        if (ctx_items[i].code == CMD_MOUNT_IMAGE) g_ctx_built[n - 1].label = disc_mount_label();
        if (ctx_items[i].code == acts_after)
            for (int k = 0; k < g_nacts; k++)
                g_ctx_built[n++] = (struct uui_menu_item)UUI_MENU(g_acts[k].name, CMD_ACTION_FIRST + k, 0);
    }
    return n;
}

static enum uui_fileview_sort sort_key_of(int code) {
    switch (code) {
    case CMD_SORT_MODIFIED: return UUI_FILEVIEW_SORT_MODIFIED;
    case CMD_SORT_TYPE:     return UUI_FILEVIEW_SORT_TYPE;
    case CMD_SORT_SIZE:     return UUI_FILEVIEW_SORT_SIZE;
    default:                return UUI_FILEVIEW_SORT_NAME;
    }
}

// A chip is LATCHED while it narrows anything, so a filter left on is
// seen; its rows tick the one in force.
static int filter_item_flags(int code, unsigned *out) {
    const struct ufind_filter *f = &g_filt[g_active];
    int on;
    if (code == CMD_MENU_FKIND)      on = f->kind >= 0;
    else if (code == CMD_MENU_FDATE) on = f->age != UFIND_ANY_DATE;
    else if (code == CMD_MENU_FSIZE) on = f->size != UFIND_ANY_SIZE;
    else if (code == CMD_FILTER_INSIDE) on = g_inside[g_active];
    else if (code >= CMD_FKIND_ANY && code <= CMD_FKIND_LAST) on = code - CMD_FKIND_ANY - 1 == f->kind;
    else if (code >= CMD_FAGE_FIRST && code <= CMD_FAGE_LAST) on = code - CMD_FAGE_FIRST == f->age;
    else if (code >= CMD_FSIZE_FIRST && code <= CMD_FSIZE_LAST) on = code - CMD_FSIZE_FIRST == f->size;
    else return 0;
    *out = on ? UUI_MI_CHECKED : 0;
    return 1;
}

// dispatch-ok: ONE CASE PER COMMAND WHOSE ROW OR BUTTON HAS A STATE, all
// from this app's own CMD_* enum -- bounded by the menus it draws, and
// each answer reads different state, which a table would only hide.
// Details/Icons tick as a pair (the ACTIVE pane's current mode) and the
// two toggles tick when their thing is SHOWN -- so "Second pane" is
// checked in the default two-pane state, not when the option was used.
static unsigned menu_item_flags(int code) {
    unsigned bin;
    if (filter_item_flags(code, &bin)) return bin;
    if (places_item_flags(code, &bin)) return bin;   // the left pane's menus
    // ONE PANE SHOWN: nothing to copy, move or switch to -- nor INTO a view
    // that is not a folder (Recent, results), nor with nothing to send.
    int xfer = code == CMD_COPY || code == CMD_MOVE;
    if ((g_single && (xfer || code == CMD_SWAP)) ||
        (xfer && (uui_fileview_dir(other())[0] != '/' || operand_count() == 0)))
        return UUI_MI_DISABLED;
    if (bin_item_flags(code, &bin)) return bin;   // the Recycle Bin's own rules
    if (search_item_flags(code, &bin)) return bin;   // ...and a search's
    if (arc_item_flags(code, &bin)) return bin;      // ...and an archive's
    if (recent_item_flags(code, &bin)) return bin;   // ...and Recent's
    if (code == CMD_UNDO || code == CMD_REDO)
        return undo_can(code == CMD_REDO) ? 0 : UUI_MI_DISABLED;
    switch (code) {   // dispatch-ok: the bounded CMD_* set, as the function's comment says
    case CMD_UP: {
        const char *d = uui_fileview_dir(&g_pane[g_active]);
        return (d[0] == '/' && d[1] == '\0') ? UUI_MI_DISABLED : 0;
    }
    // GREYED AT THE ENDS, which is how a person reads "this is as far
    // back as it goes" without pressing it and getting a status note.
    case CMD_BACK:
        return fm_history_can_back(g_active) ? 0 : UUI_MI_DISABLED;
    case CMD_FORWARD:
        return fm_history_can_forward(g_active) ? 0 : UUI_MI_DISABLED;
    // Both act on ONE row, so both are dead with nothing selected --
    // said by greying them rather than by a status-bar complaint after
    // the click, which is the difference between a menu that tells you
    // and one that scolds you.
    case CMD_OPEN:
    case CMD_PROPERTIES:
        return uui_fileview_selected_name(&g_pane[g_active]) ? 0 : UUI_MI_DISABLED;
    // One disc image, and nothing else, can be mounted (a name test: no I/O here).
    case CMD_MOUNT_IMAGE: {
        char *p = disc_selected();
        free(p);
        return p ? 0 : UUI_MI_DISABLED;
    }
    // Several marked is Rename many, with or without a row under the cursor.
    case CMD_RENAME:
        return uui_fileview_selected_name(&g_pane[g_active]) ||
               uui_fileview_mark_count(&g_pane[g_active]) > 1 ? 0 : UUI_MI_DISABLED;
    case CMD_CLIP_COPY:
    case CMD_CLIP_CUT:
    case CMD_DELETE:
    case CMD_DELETE_FOREVER:
    case CMD_COMPRESS_ZIP:
    case CMD_COMPRESS_ASK:
        return operand_count() > 0 ? 0 : UUI_MI_DISABLED;
    case CMD_CLIP_PASTE:
        // Greyed when there is nothing to paste, which is what tells a
        // user the Ctrl+C in the other window did not take.
        return g_clip_op != UCLIP_NONE ? 0 : UUI_MI_DISABLED;
    // A folder you can stand in: not a search's results or a virtual one.
    case CMD_TERMINAL_HERE:
    case CMD_PIN_HERE: {
        const char *d = uui_fileview_dir(active());
        return d[0] == '/' ? 0 : UUI_MI_DISABLED;
    }
    case CMD_SELECT_ALL:
        return uui_fileview_count(active()) > 0 ? 0 : UUI_MI_DISABLED;
    case CMD_GROUP_NONE: case CMD_GROUP_NAME: case CMD_GROUP_MODIFIED:
    case CMD_GROUP_TYPE: case CMD_GROUP_SIZE:
        return active()->group_by == code - CMD_GROUP_NONE ? UUI_MI_CHECKED : 0;
    case CMD_VIEW_DETAILS:
        return g_pane[g_active].mode == UUI_FILEVIEW_DETAILS ? UUI_MI_CHECKED : 0;
    case CMD_VIEW_GRID:      // either icon size: the switch's grid half
        return g_pane[g_active].mode == UUI_FILEVIEW_ICONS ? UUI_MI_CHECKED : 0;
    case CMD_SEARCH:         // latched while the field is up; greyed where nothing searches
        return g_search.disabled ? UUI_MI_DISABLED : search_field_shown() ? UUI_MI_CHECKED : 0;
    case CMD_MOVE_TO:
        return operand_count() > 0 ? 0 : UUI_MI_DISABLED;
    case CMD_VIEW_ICONS:
        return g_pane[g_active].mode == UUI_FILEVIEW_ICONS && !g_pane[g_active].icon_px
               ? UUI_MI_CHECKED : 0;
    case CMD_VIEW_LARGE:
        return g_pane[g_active].mode == UUI_FILEVIEW_ICONS && g_pane[g_active].icon_px
               ? UUI_MI_CHECKED : 0;
    case CMD_VIEW_DPANE:
        return g_dpane ? UUI_MI_CHECKED : 0;
    case CMD_VIEW_SIZES:
        return g_sizes_on ? UUI_MI_CHECKED : 0;
    case CMD_VIEW_HIDDEN:
        return g_opt.folder.hidden ? UUI_MI_CHECKED : 0;
    case CMD_VIEW_HOMEPAGE:
        return g_opt.home_page ? UUI_MI_CHECKED : 0;
    case CMD_SORT_NAME: case CMD_SORT_MODIFIED: case CMD_SORT_TYPE: case CMD_SORT_SIZE:
        return uui_fileview_sort(active(), 0) == sort_key_of(code) ? UUI_MI_CHECKED : 0;
    case CMD_SORT_ASC: case CMD_SORT_DESC: {
        int dir;
        uui_fileview_sort(active(), &dir);
        return (dir > 0) == (code == CMD_SORT_ASC) ? UUI_MI_CHECKED : 0;
    }
    case CMD_VIEW_PANES:
        return g_single ? 0 : UUI_MI_CHECKED;
    case CMD_VIEW_TREE:
        return g_tree_on ? UUI_MI_CHECKED : 0;
    default:
        return 0;
    }
}

// The selection bar asks the menus' question, but Rename there is ONE
// item's: several go to Rename many from F2 and the menus.
static unsigned selbar_flags(int code) {
    if (code == CMD_RENAME && operand_count() != 1) return UUI_MI_DISABLED;
    return menu_item_flags(code);
}

// THE MENU BAR IS ROUTED, not hand-dispatched: this app has routed
// widgets, and the router runs before on_press -- hand-routing the
// popup made a click on a View item ALSO select the folder-tree row
// under it (CLAUDE.md's exact rule; the tree made it visible).
struct uui_item g_widgets[] = {
    { .ops = &uui_toolbar_ops, .widget = &g_nav, .id = ID_NAV, .name = "nav" },
    { .ops = &uui_pathbar_ops, .widget = &g_path, .id = ID_PATH, .name = "path" },
    { .ops = &uui_textbox_ops, .widget = &g_search, .id = ID_SEARCH, .name = "search" },
    { .ops = &uui_toolbar_ops, .widget = &g_toolbar, .id = ID_TOOLBAR, .name = "toolbar" },
    { .ops = &uui_places_ops, .widget = &g_places, .id = ID_PLACES, .name = "places" },
    { .ops = &uui_button_ops, .widget = &g_dp_open, .id = ID_DP_OPEN, .name = "dpopen", .hidden = 1 },
    { .ops = &uui_button_ops, .widget = &g_dp_props, .id = ID_DP_PROPS, .name = "dpprops", .hidden = 1 },
    { .ops = &uui_fileview_ops, .widget = &g_pane[0], .id = ID_LEFT, .name = "left" },
    { .ops = &uui_fileview_ops, .widget = &g_pane[1], .id = ID_RIGHT, .name = "right" },
    { .ops = &uui_tree_ops, .widget = &g_tree, .id = ID_TREE, .name = "tree" },
    { .ops = &uui_splitter_ops, .widget = &g_tree_split, .id = ID_TREE_SPLIT, .name = "treesplit" },
    { .ops = &uui_splitter_ops, .widget = &g_pane_split, .id = ID_PANE_SPLIT, .name = "panesplit" },
    // OVER THE PANES, so it is hit first; FLOATING, so the row under it
    // does not light as the pointer crosses it (ui/uui_route.h).
    { .ops = &uui_selbar_ops, .widget = &g_selbar, .id = ID_SELBAR, .flags = UUI_FLOATING, .name = "selbar" },
    { .ops = &uui_transfers_ops, .widget = &g_ops, .id = ID_OPS, .hidden = 1, .name = "ops" },
    { .ops = &uui_button_ops, .widget = &g_toast_btn, .id = ID_TOAST, .hidden = 1 },
    { .ops = &uui_button_ops, .widget = &g_toast_x, .id = ID_TOAST_X, .hidden = 1 },
    { .ops = &uui_segmented_ops, .widget = &g_scope_seg, .id = ID_SCOPE, .hidden = 1, .name = "scope" },
    { .ops = &uui_button_ops, .widget = &g_search_stop, .id = ID_SEARCH_STOP, .hidden = 1 },
    { .ops = &uui_toolbar_ops, .widget = &g_filter_bar, .id = ID_FILTERS, .hidden = 1, .name = "filters" },
    { .ops = &uui_infobar_ops, .widget = &g_netbar, .id = ID_NETBAR, .hidden = 1, .name = "netbar" },
    { .ops = &uui_textbox_ops, .widget = &g_addr[0], .id = ID_ADDR_L, .name = "addr0" },
    { .ops = &uui_textbox_ops, .widget = &g_addr[1], .id = ID_ADDR_R, .name = "addr1" },
    // LAST, so it is hit-tested FIRST: input order is the reverse of
    // draw order, and its popup covers whatever is under it.
    { .ops = &uui_menubar_ops, .widget = &g_ctx, .id = ID_CTX, .name = "ctxmenu" },  // not "ctx": the app's own `ctx <open>` line keeps that key
    // LAST OF ALL: a modal has to be offered every press before
    // anything else, and it draws over everything.
    { .ops = &uui_dialog_ops, .widget = &g_dialog, .id = ID_DIALOG },
};
const int g_widget_count = (int)(sizeof g_widgets / sizeof g_widgets[0]);

// A widget by its ID. Linear over a dozen entries, called a handful of
// times per layout -- and it cannot go stale when the array grows,
// which the position-derived indices it replaced could and did.
struct uui_item *widget_by_id(int id) {
    for (int i = 0; i < g_widget_count; i++)
        if (g_widgets[i].id == id) return &g_widgets[i];
    // Never NULL for a compiled-in id; returning slot 0 rather than
    // faulting keeps a typo a visual bug instead of a crash.
    return &g_widgets[0];
}

static unsigned g_note_gen;   // bumped by every set_note(): path_note() restarts the note's time
void set_note(const char *s) { strlcpy(g_stat_note, s, sizeof g_stat_note); g_note_gen++; }
void set_notef(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_stat_note, sizeof g_stat_note, fmt, ap);
    va_end(ap);
    g_note_gen++;
}

void fm_cell_dirname(const char *path, char *out, int cap) {
    char *d = upath_dirname(path);
    strlcpy(out, d ? d : "", (size_t)cap);
    free(d);
}

// --- the address bars ---------------------------------------------------

void addr_begin_edit(int pane) {
    if (g_addr_edit >= 0 && g_addr_edit != pane) addr_end_edit(0);
    g_active = pane;
    g_addr_edit = pane;
    uui_textbox_init(&g_addr[pane], uui_fileview_dir(&g_pane[pane]));
    uui_textbox_set_active(&g_addr[pane], 1);
    uui_textbox_key(&g_addr[pane], 0x01);   // Ctrl-A: typing replaces the path
    refresh_status();
}

// `commit` navigates the pane to what was typed -- resolved against the
// pane's own directory, so "sub" and "../etc" both mean what a shell
// would take them to mean. A directory that does not exist is said so
// and the field stays up, holding what was typed, for a second try.
void addr_end_edit(int commit) {
    int pane = g_addr_edit;
    if (pane < 0) return;
    if (commit && net_goto_address(pane, uui_textbox_text(&g_addr[pane]))) commit = 0;
    if (commit) {
        char *was = strdup(uui_fileview_dir(&g_pane[pane]));
        char *path = was ? upath_resolve(was, uui_textbox_text(&g_addr[pane])) : 0;
        int went = path && fm_goto(pane, path);
        if (!path) {
            set_note(errno == ENAMETOOLONG ? "too many folders deep" : "not enough memory");
        } else if (!went) {
            // The failed listing left the pane EMPTY (ui/uui_fileview.h);
            // put the directory it had back rather than show a hole.
            // DELIBERATELY NOT fm_goto(): this is undoing a navigation
            // that did not happen, and recording it would put the place
            // you already were into the history a second time, where
            // Back would then have to be pressed twice to leave it.
            uui_fileview_set_dir(&g_pane[pane], was);
            set_notef("no such directory: %s",
                      k_path_basename(path));
        }
        free(was);
        free(path);
        if (!went) return;
    }
    g_addr_edit = -1;
    uui_textbox_set_active(&g_addr[pane], 0);
    refresh_status();
}

// A divider's position, written when the drag ENDS rather than per
// motion: a drag is hundreds of events and every one of them would be a
// whole-file rewrite.
void save_split(const char *key, const struct uui_splitter *sp) {
    char v[12];
    snprintf(v, sizeof v, "%d", uui_splitter_frac(sp));
    uconf_set(FILES_CONF, key, v);
}

// --- status -----------------------------------------------------------

// THE BREADCRUMB'S READOUT: what was just said, for a few seconds after
// it changed (a refusal must reach the person who asked), else the item
// count. note_tick() takes the note down when its time is up.
#define NOTE_SHOWN_NS 4000000000ull
static char g_note_seen[FM_LINE_MAX];
static unsigned g_note_seen_gen;
static unsigned long long g_note_at;
static const char *path_note(void) {
    unsigned long long now = sys_monotonic_ns();
    // A new set_note() -- even of the same words -- or a job's line moving on.
    if (g_note_seen_gen != g_note_gen || strcmp(g_note_seen, g_stat_note)) {
        strlcpy(g_note_seen, g_stat_note, sizeof g_note_seen);
        g_note_seen_gen = g_note_gen;
        g_note_at = now;
    }
    return g_stat_note[0] && now - g_note_at < NOTE_SHOWN_NS ? g_stat_note : g_stat_dir;
}
static int note_tick(void) {
    const char *was = g_path.note;
    g_path.note = path_note();
    return was != g_path.note;
}

void refresh_status(void) {
    // WHILE A JOB RUNS the note is the job -- "Copy 3/7  notes.txt  62%"
    // -- which is the thing a spawned child could never report, and the
    // reason the operation moved in here.
    if (fm_job_running()) {
        fm_job_status(g_stat_note, sizeof g_stat_note);
    }
    path_sync();

    // Explorer's two facts: how many things are here, and what is
    // chosen -- with its size, since that is what a copy will cost.
    struct uui_fileview *fv = active();
    int n = uui_fileview_count(fv);
    snprintf(g_stat_dir, sizeof g_stat_dir, "%d item%s", n, n == 1 ? "" : "s");
    // A search's count is its progress: "Searching... 4 found, 120 looked
    // at" -- here as well as on the strip, which gives its room to the
    // filters first and has none left for it in a narrow window.
    if (in_search(fv)) search_status(g_stat_dir, sizeof g_stat_dir);
    char size[24];
    int marks = uui_fileview_mark_count(fv);
    const struct ulist_entry *e = uui_fileview_selected_entry(fv);
    if (marks > 1) {
        human_size(size, sizeof size, fm_marked_bytes(fv));
        snprintf(g_stat_items, sizeof g_stat_items, "%d items selected, %s", marks, size);
    } else if (e && !e->is_dir) {
        human_size(size, sizeof size, e->size);
        snprintf(g_stat_items, sizeof g_stat_items, "1 item selected, %s", size);
    } else if (e) {
        snprintf(g_stat_items, sizeof g_stat_items, "1 item selected");
    } else {
        g_stat_items[0] = '\0';
    }
    // THE PATH'S RIGHT END SAYS IT, there being no status bar: a note for
    // a few seconds after something was said (fm_view.c times it), else
    // how many things are here. The free space is the places column's.
    g_path.note = path_note();
}

// --- the breadcrumb, the search box and the places ------------------------

// ONE SEARCH QUERY PER PANE, snapshotted as it is typed: the filter is
// re-run on every reload, and reading the shared box from it let a search
// typed for one pane re-filter the other the next time the disk changed.
static char g_query[2][UUI_TEXTBOX_MAX];
// THE SEARCH STRIP (fm_search.c's results): Look in this folder, its
// subfolders, or the whole computer; a Stop while the walk runs. Up
// whenever the active pane has a query or shows results.
struct uui_segmented g_scope_seg;
struct uui_button g_search_stop;
static const char *const g_scope_names[] = { "This folder", "Subfolders too", "Whole computer" };
static char *g_scope[2];   // the real folder a pane's search is about (heap), NULL for none

static const char *scope_of(int pane) { return g_scope[pane] ? g_scope[pane] : ""; }
static void set_scope(int pane, const char *s) {
    char *c = s && s[0] ? strdup(s) : 0;
    free(g_scope[pane]);
    g_scope[pane] = c;
}
static int g_keep_query;                // the next navigation keeps the query (a scope switch)

int search_strip_shown(void) {
    return g_strip_open || g_query[g_active][0] || in_search(active()) ||
           ufind_filter_active(&g_filt[g_active]) || g_inside[g_active];
}

void filter_describe(char *out, int cap) {
    const struct ufind_filter *f = &g_filt[g_active];
    snprintf(out, (size_t)cap, "%d %d %d %d", f->kind, f->age, f->size, g_inside[g_active]);
}

// The chips' words: the filter in force, or "Any ..." -- short, so the
// four fit beside the switch at the window's default width. A size's
// bounds are the drop-down's to say: "Tiny", not "Tiny (under 16 KB)".
static void filter_labels(void) {
    const struct ufind_filter *f = &g_filt[g_active];
    snprintf(g_fkind_label, sizeof g_fkind_label, "%s",
             f->kind < 0 ? "Any type" : ufiletype_kind_name(f->kind));
    snprintf(g_fdate_label, sizeof g_fdate_label, "%s", ufind_age_name(f->age));
    const char *sz = ufind_size_name(f->size), *paren = strstr(sz, " (");
    snprintf(g_fsize_label, sizeof g_fsize_label, "%.*s",
             paren ? (int)(paren - sz) : (int)strlen(sz), sz);
}

// THE MARKED FILES' BYTES, for the status line and the details pane --
// stat()ed, since a listing's size field stops at 4 GiB. CACHED on what
// the marks and the listing are: both ask on every repaint, and a
// thousand marks is a thousand calls per frame otherwise.
unsigned long long fm_marked_bytes(struct uui_fileview *fv) {
    static const struct uui_fileview *k_fv;
    static const void *k_entries;
    static int k_count, k_marks;
    static uint32_t k_hash;
    static unsigned long long bytes;
    uint32_t h = 2166136261u;   // FNV-1a over the mark bitmap
    for (int w = 0; w < fv->mark_words; w++) h = (h ^ fv->marks[w]) * 16777619u;
    int marks = uui_fileview_mark_count(fv);
    if (fv == k_fv && fv->entries == k_entries && fv->count == k_count && marks == k_marks && h == k_hash)
        return bytes;
    k_fv = fv; k_entries = fv->entries; k_count = fv->count; k_marks = marks; k_hash = h;
    bytes = 0;
    for (int i = 0; i < marks; i++) {
        struct sys_stat st;
        if (uui_fileview_marked_is_dir(fv, i)) continue;
        char *path = uui_fileview_marked_path(fv, i);
        if (path && sys_stat(path, &st) == 0) bytes += st.size;
        free(path);
    }
    return bytes;
}

// A pane's virtual folders: the Recycle Bin, Recent, a search's results
// and the inside of an archive.
static const struct uui_fileview_source *resolve_virtual(void *ctx, const char *dir) {
    if (strcmp(dir, FM_BIN) == 0) return bin_source();
    if (strcmp(dir, FM_RECENT) == 0) return recent_source();
    if (search_scope(dir)) return search_source();
    if (!strncmp(dir, FM_ARC, sizeof FM_ARC - 1)) return arc_source((int)(intptr_t)ctx);
    return 0;
}

// ONE SEARCH WALKS AT A TIME (fm_search.c has one worker and one result
// list), and this is the pane showing it: only that pane's navigation
// stops it. A search started in the other pane sends this one back to
// the folder it searched, rather than letting both list one set.
static int g_search_pane = -1;

static void search_begin(int i, const char *scope, const char *query) {
    int was = g_search_pane;
    g_search_pane = i;
    if (was >= 0 && was != i && in_search(&g_pane[was])) {
        // fm_goto() copies it before the pane's own name goes.
        fm_goto(was, scope_of(was)[0] ? scope_of(was) : search_scope(uui_fileview_dir(&g_pane[was])));
        set_note("one search at a time -- the other pane went back to its folder");
    }
    search_start(scope, query);
}

static void search_end(int i) {
    if (i != g_search_pane) return;
    search_stop();
    g_search_pane = -1;
}

// Search below `scope` for the active pane's query: the results become
// the pane's folder ("search:" + scope), and on_pane_dir starts the walk.
static void search_into(const char *scope) {
    if (scope[0] != '/') {   // a bin, Recent or an archive cannot be walked
        set_note("search looks in folders -- open one first");
        return;
    }
    if (!g_query[g_active][0] && !ufind_filter_active(&g_filt[g_active])) {
        set_note("type what to look for, or choose a filter");
        return;
    }
    search_set_filter(&g_filt[g_active], g_inside[g_active]);
    g_stat_note[0] = '\0';   // "press Enter to look inside" is answered now
    char *dir = 0;
    if (asprintf(&dir, "%s%s", FM_SEARCH, scope) < 0) { set_note("not enough memory"); return; }
    char *root = strdup(scope);   // `scope` may be the pane's own name, or g_scope's
    if (!root) { free(dir); set_note("not enough memory"); return; }
    set_scope(g_active, root);
    g_keep_query = 1;
    if (!strcmp(uui_fileview_dir(active()), dir)) {   // already there: search again
        search_begin(g_active, root, g_query[g_active]);
        reload_pane(active());
    } else {
        fm_goto(g_active, dir);
    }
    g_keep_query = 0;
    free(root);
    free(dir);
}

// The strip's switch, chosen: back to filtering the folder, or into its
// subfolders, or everything from the root.
static void scope_chosen(int sel) {
    const char *real = search_scope(uui_fileview_dir(active()));
    char *scope = strdup(scope_of(g_active)[0] ? scope_of(g_active) : (real ? real : uui_fileview_dir(active())));
    if (!scope) { set_note("not enough memory"); return; }
    if (sel == 0) {
        search_end(g_active);
        g_keep_query = 1;
        fm_goto(g_active, scope);
        g_keep_query = 0;
        reload_pane(active());   // the filter applies again
    } else {
        search_into(sel == 2 ? "/" : scope);
        if (sel == 2) set_scope(g_active, scope);
    }
    free(scope);
}

// THE SELECTION BAR: what the active pane shows decides its verbs, its
// operands the count -- asked every layout, as it costs no I/O.
// THE PILL'S SIZE, "2 selected \xc2\xb7 1.2 MB" (GNOME Files' "N items
// selected (size)"; there is no status bar to say it): the files' bytes,
// and a folder's only where Folder sizes has already counted it -- nothing
// here walks a folder. A folder not counted makes it "1.2 MB+", at least
// that much; only folders, none counted, and the pill says the count alone.
static void selbar_detail(struct uui_fileview *fv, char *out, int cap) {
    unsigned long long bytes = 0;
    int partial = 0, any = 0, files = 0;
    int marks = uui_fileview_mark_count(fv);
    for (int i = 0; i < (marks ? marks : 1); i++) {
        int dir = marks ? uui_fileview_marked_is_dir(fv, i) : uui_fileview_selected_is_dir(fv);
        if (!dir) {
            if (marks) { files = 1; continue; }   // fm_marked_bytes() below, cached
            const struct ulist_entry *e = uui_fileview_selected_entry(fv);
            if (e) { bytes += e->size; any = 1; }
            continue;
        }
        char *path = marks ? uui_fileview_marked_path(fv, i) : uui_fileview_selected_path(fv);
        long long b = path && fv->dirsize ? fv->dirsize(fv->dirsize_ctx, path) : -1;
        free(path);
        if (b >= 0) { bytes += (unsigned long long)b; any = 1; }
        else partial = 1;
    }
    if (files) { bytes += fm_marked_bytes(fv); any = 1; }
    out[0] = '\0';
    if (!any) return;
    human_size(out, (unsigned long)cap - 1, bytes);
    if (partial) strlcat(out, "+", (size_t)cap);
}

void selbar_sync(void) {
    if (in_bin(active()))          uui_selbar_set_actions(&g_selbar, bin_actions, NACT(bin_actions));
    else if (in_recent(active()))  uui_selbar_set_actions(&g_selbar, recent_actions, NACT(recent_actions));
    else if (in_archive(active())) uui_selbar_set_actions(&g_selbar, arc_actions, NACT(arc_actions));
    else                           uui_selbar_set_actions(&g_selbar, sel_actions, NACT(sel_actions));
    // A COMMANDER'S CURSOR IS ALWAYS ON A ROW, so with two panes only
    // marks (Insert) count; one pane opens folders with nothing selected.
    int marks = uui_fileview_mark_count(active());
    uui_selbar_set_count(&g_selbar, marks ? marks : g_single ? operand_count() : 0);
    char size[32] = "";
    if (g_selbar.selected) selbar_detail(active(), size, sizeof size);
    uui_selbar_set_detail(&g_selbar, size);
}

// The breadcrumb and the places follow the ACTIVE pane; the search box's
// hint names the folder it would search, as Explorer's does.
void path_sync(void) {
    home_sync();   // the switch, the panes or a search may have changed what ~ shows
    const char *dir = uui_fileview_dir(active());
    sizes_follow(dir, 0);
    tabs_sync(g_app);
    // Asked when the folder changes, not per refresh: upins_has() reads a
    // file. A pin made elsewhere shows on the next visit.
    if (!g_pin_for || strcmp(g_pin_for, dir) != 0) {
        free(g_pin_for);
        g_pin_for = strdup(dir);   // NULL: asked again next time
        strlcpy(g_pin_label, dir[0] == '/' && upins_has(dir) ? "Unpin from Places" : "Pin to Places",
                sizeof g_pin_label);
    }
    selbar_sync();
    if (!uui_pathbar_is_editing(&g_path) && strcmp(uui_pathbar_path(&g_path), dir) != 0)
        uui_pathbar_set_path(&g_path, dir);
    uui_places_select_path(&g_places, dir);
    // With the folder tree off the pane is flat, so a place or a volume
    // follows the directory here; with it on, a navigation reveals it
    // (on_pane_dir), and doing it here too would reopen a branch the
    // user collapsed.
    //
    // ONLY WHEN THE DIRECTORY CHANGED. This runs on every filesystem
    // change -- logd writes once a second -- and re-selecting there set a
    // folder that is no place to -1 between a row's PRESS and its RELEASE,
    // so the click navigated nowhere (pins_gui_test, ~1 in 15).
    static char *synced;
    if (!g_tree_on && (!synced || strcmp(synced, dir) != 0)) {
        tree_select_path(dir);
        free(synced);
        synced = strdup(dir);   // NULL: selected again next time
    }
    if (!g_search_on && strcmp(uui_textbox_text(&g_search), g_query[g_active]) != 0)
        uui_textbox_set_text(&g_search, g_query[g_active]);
    const char *sc = search_scope(dir);
    g_scope_seg.selected = !sc ? 0 : !strcmp(sc, "/") ? 2 : 1;
    filter_labels();
    const char *base = in_bin(active()) ? "Recycle Bin" : in_recent(active()) ? "Recent"
                     : (dir[0] == '/' && !dir[1]) ? "System" : k_path_basename(dir);
    snprintf(g_search_hint, sizeof g_search_hint, "Search %s", base);
    // THE BOX IS GREYED WHERE THERE IS NOTHING TO SEARCH: the bin, Recent
    // and an archive list themselves, and no filter or walk
    // reaches them. Search results keep it, to search again.
    g_search.disabled = dir[0] != '/' && !sc;
    if (g_search.disabled && g_search_on) {
        g_search_on = 0;
        uui_textbox_set_active(&g_search, 0);
    }
}

// EACH PANE'S ONE FILTER: hidden names (Options), then the search --
// a filter on the folder you are in, by name, Dolphin's filter bar
// rather than Explorer's recursive search, which would walk the disk on
// every keystroke. Case-insensitive, anywhere in the name.
static int pane_filter(void *ctx, const char *dir, const struct ulist_entry *e) {
    (void)dir;
    if (!g_opt.folder.hidden && e->name[0] == '.') return 0;
    const struct ufind_filter *f = &g_filt[(int)(intptr_t)ctx];
    if (ufind_filter_active(f) && !ufind_matches(f, e, f->age ? (long long)time(0) : 0)) return 0;
    return ufind_name_has(e->name, g_query[(int)(intptr_t)ctx]);
}

int pane_filtering(int pane) {
    return g_query[pane][0] || ufind_filter_active(&g_filt[pane]);
}

static void on_pane_listed(void *ctx) { home_listed((int)(intptr_t)ctx); }

void search_apply(void) {
    strlcpy(g_query[g_active], uui_textbox_text(&g_search), sizeof g_query[g_active]);
    reload_pane(active());
    ulogf("files: search \"%s\" rows %d\n", uui_textbox_text(&g_search),
          uui_fileview_count(active()));
}

// The search field up in the path's place, with the keyboard.
static void search_focus(void) {
    if (g_search.disabled) { set_note("search looks in folders -- open one first"); return; }
    g_search_on = 1;
    g_strip_open = 1;
    uui_textbox_set_active(&g_search, 1);
}

// It stands where the path is while it has the keyboard or a query, or
// the search strip is up -- GNOME Files' search bar replacing its path bar.
int search_field_shown(void) {
    return g_search_on || search_strip_shown();
}

void search_clear(void) {
    uui_textbox_set_text(&g_search, "");
    g_search_on = 0;
    g_strip_open = 0;
    uui_textbox_set_active(&g_search, 0);
    for (int i = 0; i < 2; i++)
        if (g_query[i][0] || ufind_filter_active(&g_filt[i]) || g_inside[i]) {
            g_query[i][0] = '\0';
            g_filt[i] = (struct ufind_filter)UFIND_FILTER_ANY;
            g_inside[i] = 0;
            reload_pane(&g_pane[i]);
        }
    filter_labels();
}

// A path from the breadcrumb: a segment's (absolute) or one typed there
// (resolved against the pane, so "sub" and "../etc" mean what a shell
// takes them to mean). A place that does not exist is said so, and the
// field stays up holding what was typed.
static void path_navigate(const char *typed) {
    if (net_goto_address(g_active, typed)) {
        uui_pathbar_set_path(&g_path, uui_fileview_dir(active()));
        return;
    }
    char *was = strdup(uui_fileview_dir(active()));
    char *path = !was ? 0
               : !strcmp(typed, FM_BIN) || !strcmp(typed, FM_RECENT) ? strdup(typed)   // not a relative path
               : upath_resolve(was, typed);
    if (!path) {
        set_note(was && errno == ENAMETOOLONG ? "too many folders deep" : "not enough memory");
    } else if (!fm_goto(g_active, path)) {
        uui_fileview_set_dir(active(), was);   // see addr_end_edit on why not fm_goto
        set_notef("no such folder: %s", k_path_basename(path));
    } else {
        uui_pathbar_set_path(&g_path, uui_fileview_dir(active()));
    }
    free(was);
    free(path);
}

// THE MENU as opened: the head for what the pane shows, then the tail,
// the rows that name something patched -- Pin or Unpin, and More's Mount
// naming the drive the selected image becomes. Static: the popup keeps
// the pointers while it is up.
static struct uui_menu_item g_menu[16 + sizeof menu_tail / sizeof menu_tail[0]];
static struct uui_menu_item g_menu_more[sizeof more_items / sizeof more_items[0]];
static int build_menu(void) {
    const struct uui_menu_item *head = in_bin(active()) ? bin_menu : in_recent(active()) ? recent_menu
                                     : in_archive(active()) ? arc_menu : folder_menu;
    int nh = head == bin_menu ? NACT(bin_menu) : head == recent_menu ? NACT(recent_menu)
           : head == arc_menu ? NACT(arc_menu) : NACT(folder_menu);
    int n = 0;
    for (int i = 0; i < nh; i++) g_menu[n++] = head[i];
    for (int i = 0; i < NACT(menu_tail); i++) g_menu[n++] = menu_tail[i];
    memcpy(g_menu_more, more_items, sizeof g_menu_more);
    for (int i = 0; i < NACT(more_items); i++)
        if (g_menu_more[i].code == CMD_MOUNT_IMAGE) g_menu_more[i].label = disc_mount_label();
    char rows[400] = "";
    for (int i = 0; i < n; i++) {
        if (g_menu[i].code == CMD_PIN_HERE) g_menu[i].label = g_pin_label;
        if (g_menu[i].sub == more_items) g_menu[i].sub = g_menu_more;
        // What a test picks rows by, as the context menu's (on_release).
        size_t l = strlen(rows);
        snprintf(rows + l, sizeof rows - l, "%s%s", i ? "|" : "", g_menu[i].label ? g_menu[i].label : "-");
    }
    ulogf("files: ctxmenu rows %s\n", rows);
    return n;
}

// A drop-down, under the command-bar button that asked for it.
static void open_dropdown(int code) {
    const struct uui_menu_item *items = 0;
    int n = 0;
    switch (code) {
    case CMD_MENU_NEW:  items = new_items;  n = (int)(sizeof new_items / sizeof new_items[0]); break;
    case CMD_MENU_SORT: items = sort_items; n = (int)(sizeof sort_items / sizeof sort_items[0]); break;
    case CMD_MENU_VIEW: items = view_items; n = (int)(sizeof view_items / sizeof view_items[0]); break;
    case CMD_MENU_FKIND: items = fkind_items; n = (int)(sizeof fkind_items / sizeof fkind_items[0]); break;
    case CMD_MENU_FDATE: items = fdate_items; n = (int)(sizeof fdate_items / sizeof fdate_items[0]); break;
    case CMD_MENU_FSIZE: items = fsize_items; n = (int)(sizeof fsize_items / sizeof fsize_items[0]); break;
    default:
        n = build_menu();
        items = g_menu;
        break;
    }
    int x = 0, y = 0, w = 0, h = 0;
    const struct uui_toolbar *tb = code == CMD_MENU_FKIND || code == CMD_MENU_FDATE ||
                                   code == CMD_MENU_FSIZE ? &g_filter_bar : &g_toolbar;
    for (int i = 0; i < tb->count; i++)
        if (tb->items[i].code == code) uui_toolbar_item_rect(tb, i, &x, &y, &w, &h);
    g_ctx_rows = n;
    uui_menubar_open_below(&g_ctx, items, n, x, y, w, h);   // a button's menu: leftwards at the right end
}

// NEW, IN PLACE: the item is created under a free name and its name is
// then edited where it stands -- Explorer's New folder, Dolphin's too.
static void create_and_rename(int cmd) {
    char name[ULIST_NAME_MAX];
    const char *base = cmd == CMD_MKDIR ? "New folder" : "New text file.txt";
    struct sys_stat st;
    strlcpy(name, base, sizeof name);
    char *path = upath_join(uui_fileview_dir(active()), base);
    int taken = path && sys_stat(path, &st) == 0;
    free(path);
    if (!path || (taken && !ufileop_unique_name(uui_fileview_dir(active()), base, name, sizeof name))) {
        set_note(path ? "no free name" : "not enough memory");
        return;
    }
    if (cmd == CMD_MKDIR) commit_mkdir(name);
    else commit_newfile(name);
    if (uui_fileview_select_name(active(), name)) uui_fileview_begin_rename(active());
}

// A rename the pane finished (Enter, or a click elsewhere): do it.
static void rename_poll(void) {
    char *from, *to;
    for (int i = 0; i < 2; i++)
        if (uui_fileview_take_rename(&g_pane[i], &from, &to)) {
            int was = g_active;
            g_active = i;
            commit_rename_named(from, to);
            g_active = was;
            free(from);
            free(to);
        }
}

// Each pane's last grid size, CMD_VIEW_ICONS or CMD_VIEW_LARGE: what the
// switch's grid half goes back to from the list. Large unless Icons was
// the last one used -- the default a window opens in.
static int g_grid_view[2] = { CMD_VIEW_LARGE, CMD_VIEW_LARGE };

static void set_view(int code) {
    struct uui_fileview *fv = active();
    if (code != CMD_VIEW_DETAILS) g_grid_view[g_active] = code;
    fv->icon_px = code == CMD_VIEW_LARGE ? ugfx_char_h() * 6 : 0;
    uui_fileview_set_mode(fv, code == CMD_VIEW_DETAILS ? UUI_FILEVIEW_DETAILS
                                                        : UUI_FILEVIEW_ICONS);
    uconf_set(FILES_CONF, g_active ? "right_view" : "left_view",
              code == CMD_VIEW_DETAILS ? "details" : code == CMD_VIEW_LARGE ? "large" : "icons");
}

// A filter chosen: the listing narrows now, and results already up are
// searched for again with it. "Inside text files" waits for Enter in a
// folder, as reading every file is no per-click act.
static int filter_command(int code) {
    struct ufind_filter *f = &g_filt[g_active];
    if (code == CMD_FILTER_INSIDE) g_inside[g_active] = !g_inside[g_active];
    else if (code >= CMD_FKIND_ANY && code <= CMD_FKIND_LAST) f->kind = code - CMD_FKIND_ANY - 1;
    else if (code >= CMD_FAGE_FIRST && code <= CMD_FAGE_LAST) f->age = code - CMD_FAGE_FIRST;
    else if (code >= CMD_FSIZE_FIRST && code <= CMD_FSIZE_LAST) f->size = code - CMD_FSIZE_FIRST;
    else return 0;
    filter_labels();
    const char *sc = search_scope(uui_fileview_dir(active()));
    if (sc && !g_query[g_active][0] && !ufind_filter_active(f)) {
        scope_chosen(0);   // nothing left to search for: back to the folder
    } else if (sc) {
        search_into(sc);   // copies it before the pane moves
    } else if (code != CMD_FILTER_INSIDE) {
        reload_pane(active());
    } else if (g_inside[g_active]) {
        set_note("press Enter in the search box to look inside files");
    }
    ulogf("files: filter kind %d age %d size %d inside %d\n",
          f->kind, f->age, f->size, g_inside[g_active]);
    return 1;
}

void do_command(struct uapp *a, int code) {
    if (code >= CMD_PL_FIRST && code <= CMD_PL_LAST) { places_command(a, code); return; }
    if (code >= CMD_ACTION_FIRST && code < CMD_ACTION_FIRST + g_nacts) {
        char *path = uui_fileview_selected_path(active());
        if (path) {
            int pid = uopen_action_run(&g_acts[code - CMD_ACTION_FIRST], path);
            if (pid > 0) uapp_track_child(a, pid);
        }
        free(path);
        return;
    }
    if (g_single && (code == CMD_COPY || code == CMD_MOVE || code == CMD_SWAP)) {
        set_note("one pane is shown -- the menu's Two panes adds the other");
        return;
    }
    // A command the bin greys is refused here too: a key reaches this
    // without asking menu_item_flags().
    if ((in_bin(active()) || in_search(active()) || in_archive(active()) || in_recent(active())) &&
        (menu_item_flags(code) & UUI_MI_DISABLED) && code != CMD_UP) {
        set_note(in_bin(active()) ? "not in the Recycle Bin"
                 : in_archive(active()) ? "an archive is read-only -- extract it first"
                 : in_recent(active()) ? "not in Recent -- open the folder first"
                 : "not in search results");
        return;
    }
    // In Recent, Delete takes the row off the list, never the file.
    if (in_recent(active()) && code == CMD_DELETE) code = CMD_RECENT_FORGET;
    if ((code == CMD_COPY || code == CMD_MOVE) && uui_fileview_dir(other())[0] != '/') {
        set_note("the other pane is not showing a folder");
        return;
    }
    // Inside an archive, Copy to the other pane EXTRACTS there.
    if (in_archive(active()) && code == CMD_COPY) {
        do_extract(0, uui_fileview_dir(other()), 0);
        return;
    }
    // dispatch-ok: THE SET IS THE APP'S OWN MENUS and nothing else can
    // extend it -- every branch is one entry of the CMD_* enum in
    // fm_internal.h, which exists so the menu bar, the toolbar, the
    // context menu and the function keys cannot disagree about what a
    // command does. That is the opposite of the case this check is for:
    // syscall_table.c is a table because its entries are UNIFORM and the
    // set is open-ended. These bodies are not uniform -- some are one
    // call, some take a selection and bail, some spawn a process -- so a
    // {code, handler} table would mean 21 one-line functions each needing
    // the uapp and the locals this one already has, which is more code
    // saying less. It crossed 20 branches when Back and Forward were
    // added on 2026-09-19.
    switch (code) {
    case CMD_COPY:   do_copy(); break;
    case CMD_MOVE:   do_move(); break;
    case CMD_DELETE:         do_delete(0); break;
    case CMD_DELETE_FOREVER: do_delete(1); break;
    case CMD_RESTORE:        bin_restore(0); break;
    case CMD_RESTORE_ALL:    bin_restore(1); break;
    case CMD_EMPTY_BIN:      do_empty_bin(); break;
    case CMD_RECENT_FOLDER:  recent_open_folder(); break;
    case CMD_RECENT_FORGET:  recent_forget(); break;
    case CMD_RECENT_CLEAR:   recent_clear(); break;
    case CMD_UNDO:           do_undo(0); break;
    case CMD_VIEW_SIZES:     sizes_set(!g_sizes_on); break;
    case CMD_VIEW_HIDDEN:    options_toggle_hidden(); break;
    case CMD_VIEW_HOMEPAGE:  options_toggle_home_page(); break;
    case CMD_PIN:            pin_selected(1); break;
    case CMD_NET_SIGNIN: case CMD_NET_DISCONNECT: case CMD_NET_FORGET: case CMD_NET_OPEN:
        net_command(code); break;
    case CMD_COMPRESS_ZIP:
    case CMD_COMPRESS_ASK:   compress_command(code); break;
    case CMD_EXTRACT_HERE:
    case CMD_EXTRACT_TO:     extract_command(code); break;
    case CMD_MOUNT_IMAGE: {
        char *path = disc_selected();
        if (path) disc_open(g_active, path);
        else set_note("select one disc or floppy image (.iso, .img)");
        free(path);
        break;
    }
    case CMD_EXTRACT_ALL:
    case CMD_EXTRACT_SEL: {
        const char *inner;
        char *archive = arc_split(uui_fileview_dir(active()), &inner);
        char *dest = archive ? arc_default_dest(archive) : 0;
        if (dest) do_extract(code == CMD_EXTRACT_ALL, dest, 1);
        free(dest);
        free(archive);
        break;
    }
    case CMD_UNPIN:          pin_selected(0); break;
    case CMD_NEW_TAB:        tab_new(a, uui_fileview_dir(active())[0] == '/' ? uui_fileview_dir(active()) : udir_home()); break;
    case CMD_CLOSE_TAB:      tab_close(a, tab_current()); break;
    case CMD_OPEN_TAB: {
        char *path = uui_fileview_selected_is_dir(active()) ? uui_fileview_selected_path(active()) : 0;
        if (path) tab_new(a, path);
        free(path);
        break;
    }
    case CMD_REDO:           do_undo(1); break;
    case CMD_MKDIR:
        if (g_opt.rename_dialog) open_prompt(CMD_MKDIR, "New folder", "New folder");
        else create_and_rename(CMD_MKDIR);
        break;
    case CMD_RENAME: {
        // SEVERAL MARKED: the rename-many dialog, Dolphin's -- one name
        // at a time would be the same dialog N times.
        if (uui_fileview_mark_count(active()) > 1) { rename_many_open(a); break; }
        const char *name = uui_fileview_selected_name(active());
        if (!name) { set_note("nothing selected"); break; }
        // Options: the name edited where it is (Explorer's F2), or asked
        // for in a dialog.
        if (g_opt.rename_dialog) open_prompt(CMD_RENAME, "Rename", name);
        else uui_fileview_begin_rename(active());
        break;
    }
    case CMD_OPTIONS:
        options_open(a);
        break;
    case CMD_BACK:
        if (fm_history_back(g_active) == 0) set_note("nothing to go back to");
        break;
    case CMD_FORWARD:
        if (fm_history_forward(g_active) == 0) set_note("nothing to go forward to");
        break;
    case CMD_UP:
        fm_goto_up(g_active);
        break;
    case CMD_CLIP_COPY:  clip_copy();  break;
    case CMD_CLIP_CUT:   clip_cut();   break;
    case CMD_CLIP_PASTE: clip_paste(); break;
    case CMD_OPEN:
        // The same act as Enter or a double click, so a directory
        // descends and a file goes to whatever ~/.config/mimeapps.conf and
        // the Handles= declarations resolve to (base/uopen.h).
        if (!fm_goto_activate(g_active)) set_note("nothing selected");
        break;
    case CMD_RUN_TERMINAL:
    case CMD_RUN: {
        struct ulaunch_info li;
        char *path = selected_launch(&li) == ULAUNCH_NONE ? 0 : uui_fileview_selected_path(active());
        if (!path) {
            set_note("not a program");
            break;
        }
        // Chosen from the menu, so not asked -- unless it cannot run as
        // it is, and then the card says why.
        if (!li.runnable || !li.interp_found) launch_ask(path, &li);
        else launch_start(path, li.kind, code == CMD_RUN ? ULAUNCH_RUN : ULAUNCH_TERMINAL);
        free(path);
        break;
    }
    case CMD_EDIT:
    case CMD_EDIT_PAINT: {
        // A launch, like on_pane_open(): not waited for.
        char *path = uui_fileview_selected_path(active());
        if (!path) {
            set_note("nothing selected");
            break;
        }
        const char *exec = code == CMD_EDIT ? NOTEPAD_EXEC : PAINT_EXEC;
        if (uapp_spawn(a, exec, path) < 0) {
            set_note(code == CMD_EDIT ? "could not start Notepad" : "could not start Paint");
            ulogf("files: edit %s -- spawn %s FAILED\n", path, exec);
        } else {
            set_notef("editing %s", k_path_basename(path));
        }
        free(path);
        break;
    }
    case CMD_PROPERTIES: {
        char *path = uui_fileview_selected_path(active());
        if (!path) {
            set_note("nothing selected");
            break;
        }
        // A WINDOW OF ITS OWN, spawned. It walks a directory tree to
        // total it up, which is work no event loop should be doing --
        // and a Properties window you can leave open beside the listing
        // is what Explorer and Dolphin both give you.
        if (uapp_spawn(a, PROPERTIES_EXEC, path) < 0) {
            set_note("could not open Properties");
            ulogf("files: spawn %s FAILED\n", PROPERTIES_EXEC);
        }
        free(path);
        break;
    }
    case CMD_REFRESH:
        sizes_follow(uui_fileview_dir(active()), 1);
        reload_panes();
        set_note("refreshed");
        break;
    case CMD_SWAP:
        g_active = !g_active;
        break;
    case CMD_VIEW_DETAILS:
    case CMD_VIEW_ICONS:
    case CMD_VIEW_LARGE:
        // The ACTIVE pane's, not the window's: two panes with two modes
        // is normal in every commander that grew a thumbnail view.
        set_view(code);
        break;
    case CMD_VIEW_GRID:
        // The grid half of the switch: the icon size this pane last had
        // (Large unless it was Icons), so list and back lands where it was.
        if (active()->mode != UUI_FILEVIEW_ICONS) set_view(g_grid_view[g_active]);
        break;
    case CMD_SEARCH:
        // GNOME Files' button: the field in the path's place, or away
        // again with its query emptied.
        if (search_field_shown()) {
            const char *sc = search_scope(uui_fileview_dir(active()));
            if (sc) scope_chosen(0);
            search_clear();
        } else {
            search_focus();
        }
        break;
    case CMD_MOVE_TO:
        move_to_command();
        break;
    case CMD_VIEW_DPANE:
        g_dpane = !g_dpane;
        uconf_set(FILES_CONF, "details_pane", g_dpane ? "1" : "0");
        break;
    case CMD_MENU_FKIND: case CMD_MENU_FDATE: case CMD_MENU_FSIZE:
    case CMD_MENU_NEW: case CMD_MENU_SORT: case CMD_MENU_VIEW: case CMD_MENU_MORE:
        open_dropdown(code);
        break;
    case CMD_NEW_FILE:
        if (g_opt.rename_dialog) open_prompt(CMD_NEW_FILE, "New text file", "New text file.txt");
        else create_and_rename(CMD_NEW_FILE);
        break;
    case CMD_SORT_NAME: case CMD_SORT_MODIFIED: case CMD_SORT_TYPE: case CMD_SORT_SIZE: {
        int dir;
        uui_fileview_sort(active(), &dir);
        uui_fileview_set_sort(active(), sort_key_of(code), dir);
        break;
    }
    case CMD_SORT_ASC: case CMD_SORT_DESC:
        uui_fileview_set_sort(active(), uui_fileview_sort(active(), 0),
                              code == CMD_SORT_ASC ? 1 : -1);
        break;
    case CMD_SELECT_ALL: {
        struct uui_fileview *fv = active();
        for (int r = 0; r < uui_fileview_row_count(fv); r++)
            if (!uui_fileview_is_marked(fv, r)) uui_fileview_toggle_mark(fv, r);
        break;
    }
    case CMD_SELECT_NONE:
        uui_fileview_clear_marks(active());
        uui_fileview_select_none(active());
        break;
    case CMD_GROUP_NONE: case CMD_GROUP_NAME: case CMD_GROUP_MODIFIED:
    case CMD_GROUP_TYPE: case CMD_GROUP_SIZE: {
        static const char *const keys[] = { "none", "name", "modified", "type", "size" };
        int g = code - CMD_GROUP_NONE;
        // One choice for the window, as the sort is: both panes follow.
        for (int i = 0; i < 2; i++) uui_fileview_set_group(&g_pane[i], (enum uui_fileview_group)g);
        if (g && active()->mode != UUI_FILEVIEW_DETAILS) set_view(CMD_VIEW_DETAILS);
        uconf_set(FILES_CONF, "group", keys[g]);
        break;
    }
    case CMD_TERMINAL_HERE:
        fm_open_terminal(a, uui_fileview_dir(active()));
        break;
    case CMD_PIN_HERE: {
        const char *dir = uui_fileview_dir(active());
        int e = upins_has(dir) ? upins_remove(dir) : upins_add(dir);
        if (e == -ENOSPC) set_note("Places is full -- unpin one first");
        else if (e) set_note("could not change Places");
        pin_label_stale();
        places_build();
        tree_rebuild();
        break;
    }
    case CMD_VIEW_PANES:
        g_single = !g_single;
        uconf_set(FILES_CONF, "panes", g_single ? "1" : "2");
        break;
    case CMD_VIEW_TREE:
        g_tree_on = !g_tree_on;
        if (!g_tree_on) tree_focus(0);
        if (g_tree_on) tree_reveal_path(uui_fileview_dir(active()));
        else { tree_rebuild(); tree_select_path(uui_fileview_dir(active())); }
        uconf_set(FILES_CONF, "tree", g_tree_on ? "1" : "0");
        break;
    case CMD_EXIT:
        fm_request_quit(a);
        return;
    default:
        if (!filter_command(code)) return;
        break;
    }
    refresh_status();
    uapp_redraw(a);
}

// --- input --------------------------------------------------------------

// Double-click tracking for the folder tree: the desktop's double-click
// time (base/udclick.h) PLUS SLACK, because the first click of the pair
// does real work -- it navigates a pane, which lists a directory and
// relayouts the window -- and the second is not looked at until that
// frame is done. Measured at 60-90 ticks in the emulator against the
// fileview's 30, where both clicks are cheap.
#define TREE_CLICK_SLACK_TICKS 60
static int g_tree_click_id = -1;
static uint64_t g_tree_click_tick = 0;
static int g_tree_click_collapsed = 0;

static void on_widget(struct uapp *a, int id, int reason) {
    // The modal owns the window: a routed widget can still be clicked
    // under it, and acting on that could open a second modal over the
    // first. The menu's parked code is TAKEN so it cannot replay later.
    // The dialog IS the modal when it asks for a name, so it answers
    // before the gate below -- behind it, Esc and both buttons were
    // parked and never taken, and the window stayed modal for good.
    if (id == ID_DIALOG) {
        int code = uui_dialog_take_code(&g_dialog);
        if (code > 0) { answer_dialog(code); conflict_resume(); }
        uapp_redraw(a);
        return;
    }
    if (g_modal != MODAL_NONE) {
        if (id == ID_CTX) (void)uui_menubar_take_code(&g_ctx);
        if (id == ID_TOOLBAR) (void)uui_toolbar_take_code(&g_toolbar);
        if (id == ID_NAV) (void)uui_toolbar_take_code(&g_nav);
        if (id == ID_SELBAR) (void)uui_selbar_take_code(&g_selbar);
        if (id == ID_FILTERS) (void)uui_toolbar_take_code(&g_filter_bar);
        if (id == ID_OPS) (void)uui_transfers_take(&g_ops, 0);
        if (id == ID_PATH) free(uui_pathbar_take(&g_path));
        if (id == ID_PLACES) free(uui_places_take(&g_places));
        return;
    }
    if (id == ID_TOOLBAR || id == ID_NAV || id == ID_FILTERS) {
        // The commit is PARKED in the widget (ui/uui_toolbar.h): the
        // ops release slot can only say "changed", not which item.
        struct uui_toolbar *tb = id == ID_NAV ? &g_nav : id == ID_FILTERS ? &g_filter_bar : &g_toolbar;
        int code = uui_toolbar_take_code(tb);
        if (code >= 0) do_command(a, code);
        return;
    }
    if (id == ID_SELBAR) {   // parked, as a toolbar's is
        int code = uui_selbar_take_code(&g_selbar);
        if (code >= 0) do_command(a, code);
        else uapp_redraw(a);
        return;
    }
    if (id == ID_OPS) {   // a row's Pause, Resume or Cancel
        int row, ev = uui_transfers_take(&g_ops, &row);
        if (ev) fm_job_action(ev, row);
        if (ev == UUI_XFER_EV_CANCEL && row == 0 && fm_job_running()) set_note("cancelling");
        refresh_status();
        uapp_redraw(a);
        return;
    }
    if (id == ID_PATH) {
        char *taken = uui_pathbar_take(&g_path);
        if (taken) path_navigate(taken);
        free(taken);
        refresh_status();
        uapp_redraw(a);
        return;
    }
    if (id == ID_NETBAR) {
        if (reason == UUI_REASON_RELEASE && uui_infobar_take(&g_netbar)) net_save_session();
        refresh_status();
        uapp_redraw(a);
        return;
    }
    if (id == ID_PLACES) {
        char *taken = uui_places_take(&g_places);
        if (taken && strcmp(taken, uui_fileview_dir(active())) != 0 && !fm_goto(g_active, taken))
            set_notef("cannot open %s", taken);
        free(taken);
        refresh_status();
        uapp_redraw(a);
        return;
    }
    if (id == ID_SCOPE) {   // the Look in switch moved
        scope_chosen(g_scope_seg.selected);
        refresh_status();
        uapp_redraw(a);
        return;
    }
    if (id == ID_SEARCH) {
        if (reason == UUI_REASON_PRESS) {
            g_search_on = 1;
            g_strip_open = 1;
            uui_textbox_set_active(&g_search, 1);
        }
        uapp_redraw(a);
        return;
    }
    if (id == ID_ADDR_L || id == ID_ADDR_R) {
        // A click in a path strip starts editing it (and makes that
        // pane the active one, as clicking anywhere in a pane does).
        if (reason == UUI_REASON_PRESS) addr_begin_edit(id == ID_ADDR_R);
        uapp_redraw(a);
        return;
    }
    if (id == ID_CTX) {
        int code = uui_menubar_take_code(&g_ctx);
        if (code >= 0) do_command(a, code);
        uapp_redraw(a);
        return;
    }
    if (id == ID_TREE_SPLIT || id == ID_PANE_SPLIT) {
        // Every motion repaints -- the divider follows the pointer live,
        // as every splitter since Qt 3 has; only the release is saved.
        if (reason == UUI_REASON_RELEASE)
            save_split(id == ID_TREE_SPLIT ? "tree_split" : "pane_split",
                        id == ID_TREE_SPLIT ? &g_tree_split : &g_pane_split);
        uapp_redraw(a);
        return;
    }
    if (reason == UUI_REASON_DROP) {
        // Files dropped on a pane or a tree row: the TARGET widget says
        // where, the payload says from which pane and whether Ctrl
        // asked for a copy. The source pane stays the active one.
        const struct uui_drag *d = uapp_drag(a);
        // A gap in the Places list: a row moved, or folders pinned there.
        if (d && id == ID_TREE &&
            places_drop(d->kind == UUI_DRAG_FILES && d->source == &g_pane[1] ? &g_pane[1]
                        : d->kind == UUI_DRAG_FILES && d->source == &g_pane[0] ? &g_pane[0] : 0)) {
            refresh_status();
            uapp_redraw(a);
            return;
        }
        if (!d || d->kind != UUI_DRAG_FILES) return;
        // No source widget: the drag came from ANOTHER window (or the
        // desktop), and its files are in the drag slot.
        int extern_drop = d->source == 0;
        struct uui_fileview *src = d->source == &g_pane[1] ? &g_pane[1] : &g_pane[0];
        const char *dest = 0;
        if (id == ID_LEFT || id == ID_RIGHT) {
            dest = uui_fileview_drop_target(&g_pane[id == ID_RIGHT]);
        } else if (id == ID_TREE) {
            int nid = uui_tree_drop_id(&g_tree);
            if (nid >= 0 && nid < g_tree_count) dest = g_tree_path[nid];
        }
        if (dest && dest[0]) {
            if (extern_drop) do_drop_extern(dest, d->copy);
            else do_drop(src, dest, d->copy);
        }
        refresh_status();
        uapp_redraw(a);
        return;
    }
    if (reason != UUI_REASON_RELEASE) return;

    if (id == ID_LEFT || id == ID_RIGHT) {
        // Clicking a pane makes it the active one, which is what makes
        // "the other pane" a thing the mouse can choose.
        g_active = (id == ID_RIGHT);
        refresh_status();
        uapp_redraw(a);
        return;
    }
    if (id == ID_TREE) {
        // A row's Eject: it chose no row.
        int act = uui_tree_take_action(&g_tree);
        if (act >= 0) {
            places_eject_row(act);
            refresh_status();
            uapp_redraw(a);
            return;
        }
        // A SECOND CLICK ON THE SAME ROW EXPANDS OR COLLAPSES IT, which
        // is what Explorer and Dolphin do and what the expander column
        // alone made a small target for. The first click still
        // navigates; the node index IS the id here (fm_tree.c numbers
        // them by slot), so the toggle needs no lookup.
        int nid = uui_tree_selected_id(&g_tree);
        uint64_t now = sys_ticks();
        if (nid >= 0 && nid == g_tree_click_id &&
            now - g_tree_click_tick <= udclick_ticks() + TREE_CLICK_SLACK_TICKS) {
            // THE STATE THE FIRST CLICK SAW, not the state now: that
            // click navigated, and navigating REVEALS the node's path,
            // so a blind toggle here reads an already-expanded node and
            // closes the folder the user just asked to open.
            uui_tree_set_collapsed(&g_tree, nid, !g_tree_click_collapsed);
            g_tree_click_id = -1;   // a third click is not a second
            refresh_status();
            uapp_redraw(a);
            return;
        }
        g_tree_click_id = nid;
        g_tree_click_collapsed = uui_tree_is_collapsed(&g_tree, nid);
        // Navigate the ACTIVE pane there. Guarded against the selection
        // that did not move -- an expander click also releases here, and
        // re-entering the same directory would reset its selection.
        if (nid >= 0 && nid < g_tree_count &&
            strcmp(g_tree_path[nid], uui_fileview_dir(active())) != 0)
            tree_goto(g_tree_path[nid]);
        // AFTER the navigation, which lists a directory: the window is
        // meant to measure the gap between the user's two clicks, not
        // the work the first one caused.
        g_tree_click_tick = sys_ticks();
        refresh_status();
        uapp_redraw(a);
        return;
    }
}

// The buttons: the details pane's Open / Properties and a job's Cancel.
// Under a modal they do nothing, as every routed widget does.
// A QUESTION IS UP -- a name prompt, or any card in g_dialog (Delete,
// Replace or skip, a share's sign-in). uapp hands on_press every button
// even then, and a right-click or a thumb button behind a Delete card
// would move the selection it is about to act on.
static int question_up(void) {
    return g_modal != MODAL_NONE || uui_dialog_is_open(&g_dialog);
}

static void on_action(struct uapp *a, int code) {
    if (question_up()) return;
    if ((code == ID_DP_OPEN || code == ID_DP_PROPS) && details_button(a, code)) { uapp_redraw(a); return; }
    if (code == ID_DP_OPEN)  do_command(a, CMD_OPEN);
    if (code == ID_DP_PROPS) do_command(a, CMD_PROPERTIES);
    if (code == ID_SEARCH_STOP) {
        search_stop();   // the results stay, and stay this pane's
        uapp_redraw(a);
    }
    if (code == ID_TOAST_X) {
        undo_toast_hide();
        uapp_redraw(a);
    }
    if (code == ID_TOAST) {
        undo_toast_action();
        uapp_redraw(a);
    }
}

// A SECONDARY CLICK ARMS THE CONTEXT MENU. It opens on the release --
// uui_menubar.h says why in full, and it is not a style choice.
static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    // A press anywhere but the name being edited in place KEEPS the edit
    // (Explorer's rule) -- a press in the pane itself does this inside
    // the widget; this catches the toolbar, the places, the other pane.
    for (int i = 0; i < 2; i++)
        if (g_pane[i].renaming && !uui_textbox_hit(&g_pane[i].rename_box, x, y)) {
            uui_fileview_finish_rename(&g_pane[i]);
            rename_poll();
            uapp_redraw(a);
        }
    // A press anywhere but the field being edited ends the edit,
    // keeping the path as it was -- Dolphin's and Explorer's rule, and
    // the only one under which a click on a row cannot ALSO navigate.
    if (g_addr_edit >= 0 && !uui_textbox_hit(&g_addr[g_addr_edit], x, y)) {
        addr_end_edit(0);
        uapp_redraw(a);
    }
    if (uui_pathbar_is_editing(&g_path) && !uui_pathbar_ops.hit(&g_path, x, y)) {
        uui_pathbar_end_edit(&g_path);
        uapp_redraw(a);
    }
    // The search box lets go of the keyboard, and keeps what it holds.
    if (g_search_on && !uui_textbox_hit(&g_search, x, y)) {
        g_search_on = 0;
        uui_textbox_set_active(&g_search, 0);
        uapp_redraw(a);
    }
    // THE THUMB BUTTONS ARE NAVIGATION, which is the app's decision and
    // not the compositor's -- it delivers SIDE and EXTRA and says
    // nothing about what they mean (abi/win_proto.h). Explorer, Dolphin
    // and every browser read them this way round: the one nearer the
    // thumb's rest position goes back.
    //
    // Before the modal check on purpose: a dialog is up means the app
    // should not navigate, and falling through to the right-click path
    // below with a thumb bit set would open a context menu instead.
    if (g_tree_focus && !(x >= g_tree.x && x < g_tree.x + g_tree.w && y >= g_tree.y && y < g_tree.y + g_tree.h))
        tree_focus(0);   // a press elsewhere takes the keyboard back to the listing
    unsigned b = WIN_MOUSE_BUTTONS(buttons);
    if (b & (WIN_MOUSE_BTN_SIDE | WIN_MOUSE_BTN_EXTRA)) {
        if (!question_up())
            do_command(a, (b & WIN_MOUSE_BTN_SIDE) ? CMD_BACK : CMD_FORWARD);
        uapp_redraw(a);
        return;
    }

    if (!(buttons & 0x2) || question_up()) return;
    if (uui_menubar_is_open(&g_ctx)) {
        uui_menubar_close(&g_ctx);  // a right-click dismisses a bar button's drop-down
        uapp_redraw(a);
        return;
    }
    // THE LEFT PANE HAS MENUS OF ITS OWN, one per kind of row, and one
    // for the pane itself on a heading or below the rows (fm_places.c).
    // The row is not selected: the menu acts on it, the pane stays put.
    g_ctx_on_tree = !widget_by_id(ID_TREE)->hidden &&
                    x >= g_tree.x && x < g_tree.x + g_tree.w && y >= g_tree.y && y < g_tree.y + g_tree.h;
    if (g_ctx_on_tree) {
        g_ctx_armed = 1;
        g_ctx_tree = uui_tree_hit(&g_tree, x, y);
        g_ctx_x = x; g_ctx_y = y;
        return;
    }
    int p = pane_at(x, y);
    if (p < 0) return;   // not over a listing: no menu, as on the chrome
    // ...nor over the selection bar floating on it: a click there is the bar's.
    if (!widget_by_id(ID_SELBAR)->hidden && uui_selbar_ops.hit(&g_selbar, x, y)) return;
    g_ctx_armed = 1;
    g_ctx_x = x; g_ctx_y = y;

    // THE CLICK MOVES THE SELECTION FIRST, Explorer's and Dolphin's
    // rule: a menu acting on a row other than the one you pointed at
    // deletes the wrong file.
    g_active = p;
    uui_fileview_select_at(&g_pane[p], x, y);
    refresh_status();
    uapp_redraw(a);
}

// THE RIGHT-CLICK MENU IS THE TOOLKIT'S (uapp_popup_menu()), its rows
// g_ctx_built; g_ctx stays the bar buttons' drop-downs.
static unsigned ctx_flags(void *w, int code) { (void)w; return menu_item_flags(code); }
static int ctx_run(void *w, int code) {
    if (!question_up()) do_command(w, code);
    return 0;   // the command redraws what it changed; no widget is told
}

static void on_release(struct uapp *a, int x, int y, unsigned buttons) {
    (void)x; (void)y; (void)buttons;
    if (!g_ctx_armed) return;
    g_ctx_armed = 0;
    if (question_up()) return;
    if (g_ctx_on_tree)
        g_ctx_rows = ctx_room(CTX_BASE) ? places_ctx_items(g_ctx_built, g_ctx_cap, g_ctx_tree) : 0;
    else {
        g_ctx_rows = build_ctx_items();
        // What a test picks rows by: the labels, in order ("-" a separator).
        char rows[400] = "";
        for (int i = 0; i < g_ctx_rows; i++) {
            size_t l = strlen(rows);
            snprintf(rows + l, sizeof rows - l, "%s%s", i ? "|" : "",
                     g_ctx_built[i].label ? g_ctx_built[i].label : "-");
        }
        ulogf("files: ctxmenu rows %s\n", rows);
    }
    g_ctx_on_tree = 0;
    if (!g_ctx_rows) { uapp_redraw(a); return; }
    struct uui_ctxmenu_src src = { a, g_ctx_built, g_ctx_rows, ctx_flags, ctx_run };
    uapp_popup_menu(&src, 0, g_ctx_x, g_ctx_y);
    uapp_redraw(a);
}

static void on_key(struct uapp *a, int key, unsigned mods) {
    // THE DIALOG FIRST, and it consumes every key: behind it is a
    // listing where a letter seeks and Delete deletes.
    if (uui_dialog_is_open(&g_dialog)) {
        uui_dialog_key(&g_dialog, key);
        int code = uui_dialog_take_code(&g_dialog);
        if (code > 0) { answer_dialog(code); conflict_resume(); }
        uapp_redraw(a);
        return;
    }
    // THE NAME BEING EDITED IN PLACE takes every key -- F2, Delete and
    // Ctrl+C mean text editing inside it, not file operations.
    if (uui_fileview_renaming(active())) {
        if (!uui_key_is_shortcut(key, mods)) uui_fileview_key(active(), key);
        rename_poll();
        refresh_status();
        uapp_redraw(a);
        return;
    }

    // THE SEARCH BOX, while it has the keyboard: every key edits the
    // query and the listing follows it; Esc empties it, Enter hands the
    // keyboard back to the listing with the results still up.
    if (g_search_on) {
        if (key == 0x1B) {
            const char *sc = search_scope(uui_fileview_dir(active()));
            if (sc) scope_chosen(0);   // out of the results, to the folder
            search_clear();
        } else if (key == '\n' || key == '\r') {
            // ENTER SEARCHES THE SUBFOLDERS, with the results up and the
            // keyboard back on the listing; typing alone only filters.
            g_search_on = 0;
            uui_textbox_set_active(&g_search, 0);
            strlcpy(g_query[g_active], uui_textbox_text(&g_search), sizeof g_query[g_active]);
            const char *sc = search_scope(uui_fileview_dir(active()));
            if (g_query[g_active][0] || ufind_filter_active(&g_filt[g_active]))
                search_into(sc ? sc : uui_fileview_dir(active()));
        } else if (uui_textbox_key_mods(&g_search, key, mods)) {
            search_apply();
        }
        refresh_status();
        uapp_redraw(a);
        return;
    }
    // THE BREADCRUMB AS TEXT: Enter goes there, Esc puts it back.
    if (uui_pathbar_is_editing(&g_path)) {
        uui_pathbar_ops.key(&g_path, key, mods);
        char *typed = uui_pathbar_take(&g_path);
        if (typed) path_navigate(typed);
        free(typed);
        refresh_status();
        uapp_redraw(a);
        return;
    }
    // THE ADDRESS BAR BEING EDITED takes every key: Enter navigates,
    // Esc puts the path back, the rest is typing.
    if (g_addr_edit >= 0) {
        if (key == '\n' || key == '\r') addr_end_edit(1);
        else if (key == 0x1B) addr_end_edit(0);
        else uui_textbox_key_mods(&g_addr[g_addr_edit], key, mods);
        uapp_redraw(a);
        return;
    }
    int code;
    // AN OPEN POPUP TAKES THE KEY, wherever the app thinks it is
    // (CLAUDE.md) -- before Esc's cancel and every shortcut below, so an
    // Esc meant for a context menu opened during a copy closes the menu
    // rather than stopping the copy. Asked before the bar, which is
    // closed whenever this one is open.
    if (uui_menubar_key(&g_ctx, key, &code)) {
        if (code >= 0) do_command(a, code);
        else uapp_redraw(a);
        return;
    }
    // CTRL+SHIFT+E: THE KEYBOARD INTO THE LEFT PANE, Explorer's key for
    // its navigation pane (Tab is the commander's pane swap, F6 its Move).
    // Arrows and Home/End move there, Enter opens, Esc or Tab come back.
    // Ctrl+E arrives as its control code with Shift as a bit.
    if (key == 0x05 && (mods & KEY_MOD_SHIFT)) {
        if (!g_tree_on) do_command(a, CMD_VIEW_TREE);
        tree_reveal_path(uui_fileview_dir(active()));
        tree_focus(1);
        uapp_redraw(a);
        return;
    }
    if (g_tree_focus) {
        if (key == 0x1B || key == '\t') {
            tree_focus(0);
        } else if (key == '\n' || key == '\r') {
            int nid = uui_tree_selected_id(&g_tree);
            if (nid >= 0 && nid < g_tree_count &&
                strcmp(g_tree_path[nid], uui_fileview_dir(active())) != 0)
                tree_goto(g_tree_path[nid]);
            refresh_status();
        } else {
            uui_tree_key(&g_tree, key);
        }
        uapp_redraw(a);
        return;
    }
    // ALT+SHIFT+P, Windows 11's key for its details pane.
    if ((mods & KEY_MOD_ALT) && (mods & KEY_MOD_SHIFT) && (key == 'P' || key == 'p')) {
        do_command(a, CMD_VIEW_DPANE);
        uapp_redraw(a);
        return;
    }
    // ALT+LEFT / ALT+RIGHT, the binding Explorer, Dolphin and every
    // browser use. Tested before the pane's own key handling, where a
    // bare arrow moves the selection -- the modifier is the whole
    // difference between "move down the list" and "leave this folder".
    if ((mods & KEY_MOD_ALT) && (key == KEY_ARROW_LEFT || key == KEY_ARROW_RIGHT)) {
        do_command(a, key == KEY_ARROW_LEFT ? CMD_BACK : CMD_FORWARD);
        uapp_redraw(a);
        return;
    }
    if (key == 0x0C) {   // Ctrl-L: the path as text, as in every file manager
        uui_pathbar_begin_edit(&g_path);
        uapp_redraw(a);
        return;
    }
    if (key == 0x06) {   // Ctrl-F: to the search box
        search_focus();
        uapp_redraw(a);
        return;
    }
    // ALT+UP, Explorer's and GNOME's Up (Backspace is the listing's own).
    if ((mods & KEY_MOD_ALT) && key == KEY_ARROW_UP) {
        do_command(a, CMD_UP);
        return;
    }
    if (key == 0x01) { do_command(a, CMD_SELECT_ALL); return; }   // Ctrl-A
    // Ctrl+Shift+N: a new folder, Explorer's key. Ctrl+N arrives as its
    // control code with Shift as a modifier bit (api/keyboard.h).
    if (key == 0x0E && (mods & KEY_MOD_SHIFT)) { do_command(a, CMD_MKDIR); return; }

    // ESC STOPS A RUNNING OPERATION, and only then -- asked AFTER the
    // dialog, the prompts and the popup above, so an Esc meant for one of
    // those still closes it rather than killing the copy behind it.
    // Explorer's stop button and Esc do the same one thing.
    if (key == 0x1B && fm_job_running()) {
        fm_job_cancel();
        set_note("cancelling");
        uapp_redraw(a);
        return;
    }
    // ...and otherwise lets go of a selection: the selection bar's close.
    if (key == 0x1B && g_selbar.selected > 0) {
        do_command(a, CMD_SELECT_NONE);
        return;
    }

    if (key == '\t' && (mods & KEY_MOD_CTRL)) {   // Ctrl+Tab: the next tab, Shift: the previous
        tab_step(a, (mods & KEY_MOD_SHIFT) ? -1 : 1);
        uapp_redraw(a);
        return;
    }
    // TAB WALKS THE HOME PAGE'S SECTIONS, with one pane and nothing to swap.
    if (key == '\t' && g_single && active()->head && uui_fileview_key(active(), key)) {
        refresh_status();
        uapp_redraw(a);
        return;
    }
    switch (key) {
    case '\t':       do_command(a, CMD_SWAP);    return;
    case KEY_F5:     do_command(a, CMD_COPY);    return;
    case KEY_F6:     do_command(a, CMD_MOVE);    return;
    case KEY_F7:     do_command(a, CMD_MKDIR);   return;
    case KEY_F2:     do_command(a, CMD_RENAME);  return;
    case KEY_F8:
    case KEY_DELETE:
        do_command(a, (mods & KEY_MOD_SHIFT) ? CMD_DELETE_FOREVER : CMD_DELETE);
        return;
    default: break;
    }
    if (key == 0x12 && (mods & KEY_MOD_CTRL)) { do_command(a, CMD_REFRESH); return; } // Ctrl-R
    // Ctrl+H. Ctrl+Backspace is the same code (api/keyboard.h), and toggles too.
    if (key == 0x08 && (mods & KEY_MOD_CTRL)) { do_command(a, CMD_VIEW_HIDDEN); return; }

    // THE CLIPBOARD KEYS. Ctrl+<letter> arrives as the control code, not
    // as a letter plus a modifier bit (api/keyboard.h), so these are
    // matched as codes -- 0x03/0x18/0x16 ARE Ctrl-C/X/V. Ctrl+C is an
    // ordinary key here and the WM routes nothing: a terminal needs it
    // for INTR, and a compositor that took it globally would have taken
    // that away.
    if (key == 0x03) { do_command(a, CMD_CLIP_COPY);  return; } // Ctrl-C
    if (key == 0x18) { do_command(a, CMD_CLIP_CUT);   return; } // Ctrl-X
    if (key == 0x16) { do_command(a, CMD_CLIP_PASTE); return; } // Ctrl-V
    if (key == 0x1A) { do_command(a, CMD_UNDO); return; }       // Ctrl-Z
    if (key == 0x14) { do_command(a, CMD_NEW_TAB); return; }    // Ctrl-T
    if (key == 0x17) { do_command(a, CMD_CLOSE_TAB); return; }  // Ctrl-W
    if (key == 0x19) { do_command(a, CMD_REDO); return; }       // Ctrl-Y

    // MOVING A DIVIDER FROM THE KEYBOARD. GtkPaned focuses its handle
    // and takes the arrows from there; this app cannot, because Tab is
    // the commander's pane swap and there is no focus ring to put a
    // handle in. So the chord names the divider instead: Ctrl for the
    // one between the panes, Ctrl+Shift for the one beside the tree.
    // Shift arrives as a DIFFERENT key code, not as a modifier bit
    // (api/keyboard.h's KEY_SHIFT_ARROW_* family).
    if (mods & KEY_MOD_CTRL) {
        struct uui_splitter *sp = 0;
        const char *save_key = 0;
        int k = key;
        if ((key == KEY_ARROW_LEFT || key == KEY_ARROW_RIGHT) && !g_single) {
            sp = &g_pane_split; save_key = "pane_split";
        } else if ((key == KEY_SHIFT_ARROW_LEFT || key == KEY_SHIFT_ARROW_RIGHT)
                    && g_tree_on) {
            sp = &g_tree_split; save_key = "tree_split";
            k = (key == KEY_SHIFT_ARROW_LEFT) ? KEY_ARROW_LEFT : KEY_ARROW_RIGHT;
        }
        if (sp) {
            if (uui_splitter_key(sp, k)) save_split(save_key, sp);
            uapp_redraw(a);
            return;
        }
    }

    // SHIFT+ENTER RUNS a program or script in a Terminal without asking;
    // plain Enter is the double-click, which asks.
    if ((key == '\n' || key == '\r') && (mods & KEY_MOD_SHIFT) &&
        selected_launch(0) != ULAUNCH_NONE && selected_launch(0) != ULAUNCH_APP) {
        do_command(a, CMD_RUN_TERMINAL);
        uapp_redraw(a);
        return;
    }

    // Everything else is the active pane's: arrows, Home/End, PageUp/
    // PageDown, Enter (descend) and Backspace (up) are all one call,
    // because uui_fileview owns what a directory listing does.
    //
    // **AND THAT INCLUDES NAVIGATING**, which is why the directory is
    // compared across the call rather than recorded by whoever asked.
    // Enter and Backspace move the pane from INSIDE the widget, so they
    // never pass through fm_goto()/fm_goto_up() -- history recorded the
    // descent and not the climb back, and Back then pointed at the
    // directory the pane was already showing and appeared to do
    // nothing. Comparing here catches every navigation the widget does
    // on its own, including any it grows later.
    char *before = strdup(uui_fileview_dir(active()));   // the key may free the pane's own
    if (!uui_key_is_shortcut(key, mods) && uui_fileview_key(active(), key)) {
        const char *now = uui_fileview_dir(active());
        if (!before || strcmp(before, now) != 0) fm_history_record(g_active, now);
        refresh_status();
        uapp_redraw(a);
    }
    free(before);
}

static int on_tick(struct uapp *a) {
    // BEFORE anything that can return early. The backstop: on_pane_dir
    // records each move as it happens; this catches one that reached no
    // callback (fm_history.c).
    fm_history_sync();
    int changed = poll_job();
    {
        // The taskbar button's bar follows the job, minimized or not.
        int st, pm;
        fm_job_taskbar(&st, &pm);
        uapp_taskbar_progress(a, st, pm);
    }
    conflict_resume();
    if (uui_toolbar_tick(&g_toolbar)) changed = 1;
    if (uui_toolbar_tick(&g_filter_bar)) changed = 1;
    if (uui_toolbar_tick(&g_nav)) changed = 1;
    if (uui_selbar_tick(&g_selbar)) changed = 1;
    if (note_tick()) changed = 1;
    if (thumb_tick()) changed = 1;
    if (undo_toast_tick()) changed = 1;
    // A column chosen, moved or resized: written once it is done, never
    // per motion (the table says "changed" on the release).
    for (int i = 0; i < 2; i++) {
        char cols[128];
        if (uui_fileview_take_columns_changed(&g_pane[i]) &&
            uui_fileview_columns_save(&g_pane[i], cols, sizeof cols))
            uconf_set(FILES_CONF, i ? "right_cols" : "left_cols", cols);
    }
    if (net_tick()) changed = 1;
    if (places_eject_tick()) { refresh_status(); changed = 1; }

    // Not under a rubber band: a reload clears the marks the band is
    // mid-way through choosing (the desktop's desktop_drag_active() rule).
    if (uui_fileview_band_active(&g_pane[0]) ||
        uui_fileview_band_active(&g_pane[1]))
        return changed;

    unsigned long long gen = sys_fs_generation();
    if (gen != g_seen_generation) {
        g_seen_generation = gen;
        for (int i = 0; i < 2; i++)
            if (sys_fs_generation_of(fm_watch_path(uui_fileview_dir(&g_pane[i]))) != g_pane_gen[i])
                reload_pane(&g_pane[i]);
        home_tick();
        unsigned places = places_signature();
        uui_places_refresh(&g_places);  // free space moved, or a disk came
        if (places_signature() != places) tree_rebuild();
        else if (!tree_poll()) tree_refresh_meters();
        refresh_status();
        changed = 1;
    }
    return changed;
}

// The resolver is base/uopen.h now -- the user's ~/.config/mimeapps.conf
// override outranks the .desktop declarations, and /bin/open speaks
// the same one, so a double click here and `open x.txt` at a prompt
// cannot disagree.
void open_path(const char *path);

static void on_pane_open(void *ctx, const char *path) {
    if (in_search(&g_pane[(int)(intptr_t)ctx]) || in_recent(&g_pane[(int)(intptr_t)ctx])) {   // a folder: go there
        struct sys_stat st;
        if (sys_stat(path, &st) == 0 && st.is_dir) { fm_goto((int)(intptr_t)ctx, path); return; }
    }
    if (in_bin(&g_pane[(int)(intptr_t)ctx])) {   // Explorer's rule: a deleted file is not opened
        set_notef("restore %s to open it",
                 k_path_basename(path));
        return;
    }
    // A FILE INSIDE AN ARCHIVE is extracted to /tmp first and that copy
    // opened -- Explorer's way; an app cannot read "zip:...".
    if (in_archive(&g_pane[(int)(intptr_t)ctx])) {
        do_extract(0, "/tmp/zip-open", 2);
        return;
    }
    // A DISC IMAGE MOUNTS as a CD drive and opens there: Windows 8
    // Explorer's default for an .iso (fm_disc.c). `open` elsewhere still
    // goes by Handles=.
    if (disc_opens(path)) {
        disc_open((int)(intptr_t)ctx, path);
        return;
    }
    // AN ARCHIVE OPENS AS A FOLDER, Explorer's compressed folders.
    if (is_archive_name(path)) {
        char *dir = 0;
        if (asprintf(&dir, "%s%s", FM_ARC, path) < 0) { set_note("not enough memory"); return; }
        fm_goto((int)(intptr_t)ctx, dir);
        free(dir);
        return;
    }
    open_path(path);
}

// --- running a program or a script (base/ulaunch.h) -----------------------

void launch_start(const char *path, int kind, int act) {
    if (act == ULAUNCH_ASK) return;
    if (uui_runask_start(g_app, path, kind, act) < 0) {
        set_notef("could not run %s", k_path_basename(path));
        ulogf("files: run %s act %d FAILED\n", path, act);
        return;
    }
    set_notef(
             act == ULAUNCH_TERMINAL ? "started %s in Terminal" :
             act == ULAUNCH_EDIT ? "editing %s" : "started %s", k_path_basename(path));
    ulogf("files: run %s act %d\n", path, act);
}

static void launch_answered(void *ctx, const char *path, int kind, int act) {
    (void)ctx;
    launch_start(path, kind, act);
    uapp_redraw(g_app);
}

void launch_ask(const char *path, const struct ulaunch_info *li) {
    if (!uui_runask_open(g_app, path, li, launch_answered, 0))
        set_note("could not ask");
}

// By base/uopen.h's decision, the same one the desktop and `open` make;
// what is done HERE is only the asking, in this window, and the tracking.
void open_path(const char *path) {
    struct uopen_decision d;
    switch (uopen_decide(path, &d)) {
    case UOPEN_ASK:
        launch_ask(path, &d.info);
        return;
    case UOPEN_RUN:
        launch_start(path, d.info.kind, d.act);
        return;
    case UOPEN_WITH:
        break;
    default:
        // Said out loud rather than doing nothing: a double click that
        // produces silence reads as a broken app.
        set_notef("no app for %s",
                  k_path_basename(path));
        ulogf("files: open %s -- no handler\n", path);
        return;
    }
    const char *exec = d.exec;
    // NOT a tracked JOB -- this is a launch, not an operation on files,
    // and waiting for a text editor to exit would freeze the manager
    // for as long as somebody was editing. It IS a tracked CHILD, which
    // is a different thing: uapp reaps it when it exits, so opening and
    // closing files does not fill `ps` with zombies (ui/uapp.h).
    if (uapp_spawn(g_app, exec, path) < 0) {
        set_notef("could not start %s", exec);
        ulogf("files: open %s -- spawn %s FAILED\n", path, exec);
    } else {
        set_notef("opened %s", k_path_basename(path));
        ulogf("files: open %s -- %s\n", path, exec);
        // Recent's, but not an archive member's /tmp copy.
        if (strncmp(path, "/tmp/zip-open/", 14) != 0) {
            char app[URECENT_APP];
            urecent_app_of_exec(exec, app, sizeof app);
            urecent_add(path, app);
        }
    }
    uopen_decision_free(&d);
}

// `ctx` is the pane index: the callback is the widget's, so which pane
// it came from has to be carried rather than guessed from g_active,
// which the WIDGET does not know about.
static void on_pane_dir(void *ctx, const char *dir) {
    int i = (int)(intptr_t)ctx;
    // RECORDED HERE, AS THE PANE MOVES: a double click descends from inside
    // uui_fileview, and waiting for the tick's fm_history_sync() left half
    // a second in which Back stepped from the folder BEFORE this one --
    // pressed quickly, it did nothing, then emptied the history.
    fm_history_record(i, dir);
    undo_toast_hide();   // it was about the folder being left
    // A NEW FOLDER ENDS A SEARCH, Explorer's rule: the query was about
    // the folder you left. Re-listed without the filter. Entering a
    // search's results, or switching its scope, keeps it.
    const char *sc = search_scope(dir);
    if (sc) {
        if (g_keep_query || g_query[i][0]) {
            search_set_filter(&g_filt[i], g_inside[i]);
            search_begin(i, sc, g_query[i]);
        }
    } else if (g_keep_query) {
        /* the strip's "This folder": the filter stays */
    } else {
        search_end(i);
        set_scope(i, 0);
        if (i == g_active) g_strip_open = 0;
    }
    // ...and its filters with it: they were about that folder too.
    int filtered = ufind_filter_active(&g_filt[i]);
    if ((g_query[i][0] || filtered || g_inside[i]) && !sc && !g_keep_query) {
        g_query[i][0] = '\0';
        g_filt[i] = (struct ufind_filter)UFIND_FILTER_ANY;
        g_inside[i] = 0;
        if (i == g_active) uui_textbox_set_text(&g_search, "");
        uui_fileview_reload(&g_pane[i]);
    }
    refresh_dim();   // the reload cleared the bits; see refresh_dim()
    // Written on every change rather than at exit, because a window
    // manager can Force Quit this process and an exit-time save is a
    // save that does not happen. Two keys, so the whole document is
    // rewritten twice per navigation -- 512 bytes, and the alternative
    // is a dirty flag that has to be right.
    // A search is not a place to come back to: the folder it searched is.
    uconf_set(FILES_CONF, i ? "right" : "left", sc ? (scope_of(i)[0] ? scope_of(i) : sc) : dir);
    // AFTER that write: a pane showing /etc would otherwise read it as a
    // change and repaint a second time on every navigation there.
    pane_listed(i);

    // The tree follows the ACTIVE pane on a NAVIGATION: ancestors
    // opened, the node selected and scrolled to. Never on a toggle, so
    // a branch collapsed while standing in it stays collapsed until the
    // next directory change (fm_tree.c's tree_reveal_path).
    if (g_tree_on && i == g_active) tree_reveal_path(dir);

    refresh_status();
}

// The conflict card's pictures: each file's own thumbnail once one is
// ready, its type's icon until then. Asked again when a thumbnail lands.
static const struct uimg *picture_of(const char *path, int px) {
    struct sys_stat st;
    if (sys_stat(path, &st) != 0) return icon_get("file", px);
    if (!st.is_dir && g_opt.folder.thumbs) {
        struct ulist_entry e;
        memset(&e, 0, sizeof e);
        strlcpy(e.name, k_path_basename(path), sizeof e.name);
        e.size = (uint32_t)st.size;
        e.modified = st.modified;
        char *dir = upath_dirname(path);
        const struct uimg *t = dir ? pane_thumb(0, dir, &e, px) : 0;
        free(dir);
        if (t) return t;
    }
    return icon_get(ufiletype_icon(k_path_basename(path), st.is_dir), px);
}

void conflict_pictures(void) {
    if (g_dialog_kind != DIALOG_CONFLICT || !uui_dialog_is_open(&g_dialog)) return;
    int px = ugfx_char_h() * 5;
    uui_compare_set_picture(&g_cmp, 0, picture_of(fm_conflict_src(), px));
    uui_compare_set_picture(&g_cmp, 1, picture_of(fm_conflict_dst(), px));
}

// Answers the worker, and remembers the answer when it was an
// apply-to-all.
static void answer_conflict(int code) {
    const char *src = fm_conflict_src(), *dst = fm_conflict_dst();
    // The card's box makes this answer the rest's too. Asked before the
    // body goes, which is also what keeps the next dialog plain.
    if (g_dialog.body == &g_cmp_item) {   // answer_dialog() has already cleared the kind
        if (g_cmp.rest.checked && code != DLG_CANCEL) g_apply_all = code;
        uui_dialog_set_body(&g_dialog, NULL, 0, 0);
    }
    if (code == DLG_NEWER) {
        // Replace only what is older than what is coming in: Windows'
        // "Replace the files in the destination" with a date rule, and
        // rsync's --update. Unreadable either side: leave it alone.
        struct sys_stat a, b;
        int newer = sys_stat(src, &a) == 0 && sys_stat(dst, &b) == 0 &&
                    cal_rtc_to_epoch(&a.modified) > cal_rtc_to_epoch(&b.modified);
        fm_conflict_answer(newer ? UFILEOP_OVERWRITE : UFILEOP_SKIP, 0);
        return;
    }
    switch (code) {
    case DLG_OVERWRITE_ALL: g_apply_all = DLG_OVERWRITE; /* fall through */
    case DLG_OVERWRITE:     fm_conflict_answer(UFILEOP_OVERWRITE, 0); break;
    case DLG_SKIP_ALL:      g_apply_all = DLG_SKIP; /* fall through */
    case DLG_SKIP:          fm_conflict_answer(UFILEOP_SKIP, 0); break;
    case DLG_RENAME_ALL:    g_apply_all = DLG_RENAME; /* fall through */
    case DLG_RENAME: {
        char *dir = upath_dirname(dst);
        // "notes.txt" -> "notes (1).txt", the number before the
        // extension so the copy still opens with the same app.
        int ok = dir && ufileop_unique_name(dir, k_path_basename(src), g_dlg_rename,
                                             sizeof g_dlg_rename);
        free(dir);
        if (ok)
            fm_conflict_answer(UFILEOP_RENAME, g_dlg_rename);
        else
            fm_conflict_answer(UFILEOP_SKIP, 0);
        break;
    }
    default:                fm_conflict_answer(UFILEOP_CANCEL, 0); break;
    }
}

// One dialog widget, two questions: which one is up decides what an
// answer means.
static void answer_dialog(int code) {
    enum dialog_kind kind = g_dialog_kind;
    g_dialog_kind = DIALOG_NONE;
    if (kind == DIALOG_NETSHARE) {
        net_answer(code);
        refresh_status();
        return;
    }
    if (kind == DIALOG_PROMPT) {
        answer_prompt(code);
        refresh_status();
        return;
    }
    if (kind == DIALOG_COMPRESS) {
        compress_answer(code);
        refresh_status();
        return;
    }
    if (kind == DIALOG_DELETE) {
        if (code == DLG_DELETE) commit_delete();
        else { delete_forget(); set_note("cancelled"); }
        refresh_status();
        return;
    }
    if (kind == DIALOG_CLOSE) {
        if (code == DLG_OK) {
            fm_job_stop_all();
            uapp_quit(g_app, 0);
        }
        return;
    }
    answer_conflict(code);
}

// --- closing with a job running ------------------------------------------
//
// THE WINDOW ASKS BEFORE IT CUTS A JOB OFF, and stopping is a real cancel
// that waits for the worker: a process ending under it would leave a
// half-written file with the right name, and a move or a delete half done
// with no undo. Explorer and Dolphin keep the job alive in a separate
// progress window; this app has no process to hand it to, so it asks.
static char g_close_row[96];
static const char *const g_close_rows[] = { g_close_row };

static int on_close(struct uapp *a) {
    if (uapp_question_open(a)) return 0;   // the answer already showing decides
    if (!fm_job_running() && !fm_job_waiting()) return 1;
    snprintf(g_close_row, sizeof g_close_row, "%s",
             fm_job_waiting() ? "File operations are still running." : "A file operation is still running.");
    static const struct uui_dialog_button btns[] = {
        { "Keep working",   DLG_CANCEL, 0 },
        { "Stop and close", DLG_OK,     UUI_DLG_DANGER },
    };
    g_dialog_kind = DIALOG_CLOSE;
    uui_dialog_open(&g_dialog, "Stop and close?", g_close_rows, 1, btns, 2, 0, DLG_CANCEL);
    uui_dialog_set_note(&g_dialog, "What is already done stays done.");
    uapp_redraw(a);
    return 0;
}

void fm_request_quit(struct uapp *a) {
    if (on_close(a)) uapp_quit(a, 0);
}

// A CONFLICT THAT ARRIVED UNDER ANOTHER DIALOG waits for it to close:
// opening the card over a Rename prompt or a Delete card would drop that
// question unanswered (g_modal stuck, the delete lost). Asked after every
// answer and on the tick.
static int g_conflict_deferred;
static void raise_conflict(struct uapp *a);

static void conflict_resume(void) {
    if (!g_conflict_deferred || uui_dialog_is_open(&g_dialog)) return;
    g_conflict_deferred = 0;
    if (fm_conflict_pending()) raise_conflict(g_app);
}

static void raise_conflict(struct uapp *a) {
    // ANSWERED WITHOUT ASKING when an apply-to-all is standing. The
    // dialog is not even built, which is the point of the checkbox
    // every real file manager has.
    if (g_apply_all > 0) { answer_conflict(g_apply_all); return; }
    if (uui_dialog_is_open(&g_dialog) && g_dialog_kind != DIALOG_CONFLICT) {
        g_conflict_deferred = 1;
        return;
    }
    g_dialog_kind = DIALOG_CONFLICT;

    const char *src = fm_conflict_src(), *dst = fm_conflict_dst();
    // THE TWO FILES SIDE BY SIDE (chosen from mockups 2026-10-23): what is
    // coming in and what is there, each with its picture, size and date
    // and a badge on the newer and the larger -- Windows' Replace or Skip
    // card -- so the answer is read off the screen rather than recalled.
    char cap[64];
    char *sdir = upath_dirname(src), *ddir = upath_dirname(dst);
    // A folder by its name; "/" (or none to be had) is the System.
    const char *sname = sdir && sdir[1] ? k_path_basename(sdir) : "System";
    const char *dname = ddir && ddir[1] ? k_path_basename(ddir) : "System";
    snprintf(g_dlg_rows[0], sizeof g_dlg_rows[0], "%s already has \"%s\".", dname, k_path_basename(dst));
    uui_compare_init(&g_cmp, fm_job_has_rest() ? "Do the same for the rest" : 0);
    snprintf(cap, sizeof cap, "Coming in, from %s", sname);
    uui_compare_set(&g_cmp, 0, cap, src, 0);
    snprintf(cap, sizeof cap, "Already in %s", dname);
    uui_compare_set(&g_cmp, 1, cap, dst, 0);
    free(sdir);
    free(ddir);

    static const struct uui_dialog_button btns[] = {
        { "Replace",    DLG_OVERWRITE, 0 },
        { "Keep newer", DLG_NEWER, 0 },
        { "Skip",       DLG_SKIP, 0 },
        { "Keep both",  DLG_RENAME, 0 },
        { "Cancel",     DLG_CANCEL, 0 },
    };
    uui_dialog_open(&g_dialog, "Replace or skip", g_dlg_row_ptr, 1,
                     btns, (int)(sizeof btns / sizeof btns[0]),
                     0, DLG_CANCEL);
    int bw, bh;
    uui_compare_ops.natural_size(&g_cmp, &bw, &bh);
    g_dialog.body_full = 1;
    uui_dialog_set_body(&g_dialog, &g_cmp_item, bw, bh);
    conflict_pictures();   // once it is open: a thumbnail landing asks again
    uapp_redraw(a);
}

// A click on a title-bar tab, from the compositor.
// The tab strip is the compositor's, outside the dialog's scrim: a click
// on it while a question is up would change the folder the question is
// about.
static void on_tab(struct uapp *a, int tab, int action) {
    if (question_up()) return;
    if (action == WIN_TAB_SELECT) tab_select(a, tab);
    else if (action == WIN_TAB_CLOSE) tab_close(a, tab);
    else if (action == WIN_TAB_NEW) do_command(a, CMD_NEW_TAB);
}

// The worker posted. Both cases run HERE, on the main thread.
static int on_user(struct uapp *a, int a0, int a1) {
    (void)a1;
    if (a0 == POST_CONFLICT) { raise_conflict(a); return 1; }
    if (a0 == POST_DONE) {
        g_apply_all = -1;       // one operation, one memory
        // A job that finished whole is counted while the window is away.
        if (fm_job_finished()) uapp_taskbar_finished(a);
        return 1;
    }
    if (a0 == POST_SEARCH) {
        for (int i = 0; i < 2; i++)
            if (in_search(&g_pane[i])) uui_fileview_reload(&g_pane[i]);
        if (a1) {
            search_log_hits();
            ulogf("files: search done, %d found\n", uui_fileview_count(active()));
        }
        refresh_status();
        return 1;
    }
    if (a0 == POST_SIZES) {
        sizes_posted();
        return 1;
    }
    if (a0 == POST_HOME) return home_posted();
    if (a0 == POST_THUMB) {
        int got = thumb_posted();
        if (got) { delete_picture(); conflict_pictures(); }   // a card may be waiting on it
        return got;
    }
    return 0;
}

// The clipboard changed -- ours or anyone's.
// A PENDING CUT IS DRAWN FADED, which is what Explorer and Dolphin both
// do and the only thing on screen that says a cut is staged at all.
//
// Applied BY NAME, every time: the clipboard holds paths and a pane
// holds rows, and a row index does not survive a reload (see
// ui/uui_fileview.h). Only a CUT dims -- a copy takes nothing away, so
// fading its source would say something untrue.
void refresh_dim(void) {
    for (int i = 0; i < 2; i++) uui_fileview_clear_dimmed(&g_pane[i]);
    if (g_clip_op != UCLIP_CUT) return;

    static struct uclip c;
    uclip_load(&c);
    if (uclip_op(&c) != UCLIP_CUT) { uclip_free(&c); return; }

    for (int n = 0; n < uclip_count(&c); n++) {
        const char *path = uclip_path(&c, n);
        if (!path) break;
        char *dir = upath_dirname(path);
        for (int i = 0; dir && i < 2; i++) {
            if (strcmp(uui_fileview_dir(&g_pane[i]), dir) != 0) continue;
            int row = uui_fileview_row_of(&g_pane[i], k_path_basename(path));
            if (row >= 0) uui_fileview_set_dimmed(&g_pane[i], row, 1);
        }
        free(dir);
    }
    uclip_free(&c);
}

void pane_listed(int pane) {
    g_pane_gen[pane] = sys_fs_generation_of(fm_watch_path(uui_fileview_dir(&g_pane[pane])));
}

void reload_pane(struct uui_fileview *fv) {
    int i = fv == &g_pane[1];
    pane_listed(i);   // BEFORE the listing: a change during it shows next tick
    ulogf("files: reload %d %s\n", i, uui_fileview_dir(fv));
    uui_fileview_reload(fv);
    refresh_dim();
}

void reload_panes(void) {
    reload_pane(&g_pane[0]);
    reload_pane(&g_pane[1]);
}

static void on_clipboard(struct uapp *a, int op, unsigned serial) {
    (void)serial;
    g_clip_op = op;
    refresh_dim();
    uapp_redraw(a);   // Paste greys and ungreys with it
}

// The file this launch was handed, selected in main() and scrolled to
// here: main() runs before the first layout, when the view has no size
// to scroll within.
static const char *g_start_select;

static void on_open(struct uapp *a) {
    g_app = a;
    // Large icons are two text lines tall doubled: measured now, with the
    // font up -- in main() every size is 0.
    char opt[16];
    for (int i = 0; i < 2; i++) {
        int got = uconf_get(FILES_CONF, i ? "right_view" : "left_view", opt, sizeof opt);
        if (got ? !strcmp(opt, "large") : g_opt.view == FM_VIEW_LARGE)
            g_pane[i].icon_px = ugfx_char_h() * 6;
        if (got ? !strcmp(opt, "icons") : g_opt.view == FM_VIEW_ICONS) g_grid_view[i] = CMD_VIEW_ICONS;
    }
    layout_all(uapp_width(a), uapp_height(a));
    if (g_start_select) uui_fileview_select_name(&g_pane[0], g_start_select);
    tabs_init(a);   // one tab, the window as it opened
    refresh_status();
}

static void on_resize(struct uapp *a, int w, int h) {
    (void)a;
    layout_all(w, h);
}

int main(int argc, char **argv) {
    // Argument first, then the remembered directory, then the root. An
    // explicit argument must win: "open the file manager HERE" is a
    // statement about this launch, not a new preference.
    options_load();
    if (!options_ui_load()) return options_ui_error();
    fm_history_load(0, 0);   // empty, not zeroed: a zeroed one held "" as its first place
    fm_history_load(1, 0);
    // FS_PATH_MAX each, the most a saved folder can be (limits.h's
    // PATH_MAX): read cut, a deep folder would come back as another.
    char *saved_left = calloc(1, PATH_MAX), *saved_right = calloc(1, PATH_MAX);
    if (!saved_left || !saved_right) { ulogf("files: out of memory at start\n"); return 1; }
    if (!uconf_get(FILES_CONF, "left", saved_left, PATH_MAX)) saved_left[0] = '\0';
    if (!uconf_get(FILES_CONF, "right", saved_right, PATH_MAX)) saved_right[0] = '\0';

    // Options' "Open in": where the last run left off, Home, or the root.
    if (g_opt.start != FM_START_LAST) {
        strlcpy(saved_left, g_opt.start == FM_START_HOME ? udir_home() : "/", PATH_MAX);
        strlcpy(saved_right, saved_left, PATH_MAX);
    }
    const char *left = (argc > 1 && argv[1][0]) ? argv[1]
                        : (saved_left[0] ? saved_left : "/");
    const char *right = (argc > 2 && argv[2][0]) ? argv[2]
                         : (saved_right[0] ? saved_right : "/");

    uui_toolbar_init(&g_nav, nav_items, NACT(nav_items));
    g_nav.item_flags = menu_item_flags;
    g_nav.edgeless = g_nav.round = 1;   // part of the one bar, not a strip of its own
    uui_pathbar_init(&g_path, "System", "drive");
    g_path.capsule = 1;
    // In the home folder the crumbs start at a Home chip, as GNOME Files'.
    g_path.home = udir_home();
    g_path.home_icon = "place-home";
    g_path.home_label = "Home";
    uui_pathbar_set_scheme(&g_path, FM_BIN, "Recycle Bin", "place-trash");
    uui_pathbar_set_scheme(&g_path, FM_RECENT, "Recent", "place-recent");
    uui_pathbar_set_scheme(&g_path, "search:/", "Search results", "tb-find");
    uui_pathbar_set_scheme(&g_path, FM_ARC "/", "Archive", "file-archive");
    uui_segmented_init(&g_scope_seg, g_scope_names, 3, 0);
    uui_button_init(&g_search_stop, 0, 0, 0, 0, "Stop", UUI_ROLE(control_bg), UUI_ROLE(text), ID_SEARCH_STOP);
    uui_toolbar_init(&g_filter_bar, filter_items, (int)(sizeof filter_items / sizeof filter_items[0]));
    g_filter_bar.item_flags = menu_item_flags;
    g_filter_bar.edgeless = 1;
    g_filter_bar.accent_latch = 1;   // a filter in force reads at a glance
    g_filter_bar.overflow = 1;
    fkind_items[0] = (struct uui_menu_item)UUI_MENU("Any type", CMD_FKIND_ANY, 0);
    for (int k = 0; k < UFILETYPE_KINDS; k++)
        fkind_items[1 + k] = (struct uui_menu_item)UUI_MENU(ufiletype_kind_name(k), CMD_FKIND_ANY + 1 + k, 0);
    for (int i = 0; i < UFIND_AGES; i++)
        fdate_items[i] = (struct uui_menu_item)UUI_MENU(ufind_age_name(i), CMD_FAGE_FIRST + i, 0);
    for (int i = 0; i < UFIND_SIZES; i++)
        fsize_items[i] = (struct uui_menu_item)UUI_MENU(ufind_size_name(i), CMD_FSIZE_FIRST + i, 0);
    uui_textbox_init(&g_search, "");
    g_search.placeholder = g_search_hint;
    // The places are the file chooser's (ui/uui_filedialog.c) -- one
    // idea of where Documents is.
    places_build();
    uui_button_init(&g_dp_open, 0, 0, 0, 0, "Open", UUI_ROLE(control_bg), UUI_ROLE(text), ID_DP_OPEN);
    uui_button_init(&g_dp_props, 0, 0, 0, 0, "Properties", UUI_ROLE(control_bg), UUI_ROLE(text), ID_DP_PROPS);
    // NO ITEMS: a context menu has no bar strip, so Left/Right have no
    // titles to walk out into (ui/uui_menubar.h).
    uui_menubar_init(&g_ctx, 0, 0);
    g_ctx.item_flags = menu_item_flags;
    uui_toolbar_init(&g_toolbar, top_items, NACT(top_items));
    g_toolbar.item_flags = menu_item_flags; // ONE state source -- see uui_toolbar.h
    g_toolbar.edgeless = g_toolbar.round = 1;
    g_toolbar.accent_latch = 1;   // the view switch's current half, and search while it is up
    uui_selbar_init(&g_selbar, sel_actions, NACT(sel_actions), CMD_SELECT_NONE);
    g_selbar.item_flags = selbar_flags;
    uui_transfers_init(&g_ops);
    // On the toast's light card: the accent button, and a flat dismiss
    // in the card's own colour, so only its hover shows a face.
    uui_button_init(&g_toast_btn, 0, 0, 0, 0, "Undo", UUI_ROLE(accent), UUI_ROLE(field_bg), ID_TOAST);
    g_toast_btn.outlined = 1;
    uui_button_init(&g_toast_x, 0, 0, 0, 0, "\xd7", uui_popup_bg(), UUI_ROLE(text), ID_TOAST_X);

    for (int i = 0; i < 2; i++) {
        uui_fileview_init(&g_pane[i], 0, 0, 100, 100);
        g_pane[i].on_open = on_pane_open;
        g_pane[i].ctx = (void *)(intptr_t)i;
        uui_fileview_set_resolver(&g_pane[i], resolve_virtual, (void *)(intptr_t)i);
        uui_fileview_set_thumb(&g_pane[i], g_opt.folder.thumbs ? pane_thumb : 0, 0);
        uui_fileview_set_badge(&g_pane[i], g_opt.folder.thumbs ? pane_badge : 0);
        uui_fileview_set_filter(&g_pane[i], pane_filter, (void *)(intptr_t)i);
        g_pane[i].on_listed = on_pane_listed;
        g_pane[i].single_click = g_opt.folder.single_click;
        g_pane[i].hide_ext = !g_opt.folder.extensions;
        g_pane[i].dim_dotfiles = 1;   // drawn only when the filter lets one through
        g_pane[i].no_up = 1;          // Up is Backspace, Alt+Up and the path, Explorer's way
        g_pane[i].table.ring_rows_only = 1;   // no frame round the listing (fm_view.c)
    }

    // The remembered view options. Unknown values fall back to the
    // defaults they misspell, deliberately -- a config file is not a
    // place to fail from.
    char opt[16];
    if (uconf_get(FILES_CONF, "panes", opt, sizeof opt))
        g_single = (opt[0] == '1');
    // Before the first folder is entered; layout_all() keeps it in step.
    for (int i = 0; i < 2; i++) g_pane[i].enter_unselected = g_single;
    if (uconf_get(FILES_CONF, "tree", opt, sizeof opt))
        g_tree_on = (opt[0] == '1');
    if (uconf_get(FILES_CONF, "group", opt, sizeof opt)) {
        int g = !strcmp(opt, "name") ? UUI_FILEVIEW_GROUP_NAME
              : !strcmp(opt, "modified") ? UUI_FILEVIEW_GROUP_MODIFIED
              : !strcmp(opt, "type") ? UUI_FILEVIEW_GROUP_TYPE
              : !strcmp(opt, "size") ? UUI_FILEVIEW_GROUP_SIZE : UUI_FILEVIEW_GROUP_NONE;
        for (int i = 0; i < 2; i++) g_pane[i].group_by = g;   // before the first listing
    }
    // Each pane's columns: chosen, moved and sized from its header, kept
    // as uui_table's layout string (on_tick saves a change).
    for (int i = 0; i < 2; i++) {
        char cols[128];
        uui_fileview_set_columns(&g_pane[i], 1);
        if (uconf_get(FILES_CONF, i ? "right_cols" : "left_cols", cols, sizeof cols))
            uui_fileview_columns_load(&g_pane[i], cols);
    }
    // ICONS unless the file says details: the default every desktop
    // file manager opens in, and what the thumbnails were built for.
    static const char *const NEW_VIEW[] = { "icons", "large", "details" };   // FM_VIEW_*
    for (int i = 0; i < 2; i++) {
        if (!uconf_get(FILES_CONF, i ? "right_view" : "left_view", opt, sizeof opt))
            strlcpy(opt, NEW_VIEW[g_opt.view], sizeof opt);   // a new window: Options' choice
        if (!strcmp(opt, "details")) continue;
        if (!strcmp(opt, "large")) g_pane[i].icon_px = 0;   // sized in on_open, once the font is up
        uui_fileview_set_mode(&g_pane[i], UUI_FILEVIEW_ICONS);
    }
    if (uconf_get(FILES_CONF, "details_pane", opt, sizeof opt))
        g_dpane = (opt[0] == '1');
    if (uconf_get(FILES_CONF, "folder_sizes", opt, sizeof opt) && opt[0] == '1')
        sizes_set(1);
    for (int i = 0; i < 2; i++) uui_textbox_init(&g_addr[i], "/");

    uui_splitter_init(&g_tree_split, 1, TREE_SPLIT_DEFAULT);
    uui_splitter_init(&g_pane_split, 1, PANE_SPLIT_DEFAULT);
    if (uconf_get(FILES_CONF, "tree_split", opt, sizeof opt))
        uui_splitter_set_frac(&g_tree_split, atoi(opt));
    if (uconf_get(FILES_CONF, "pane_split", opt, sizeof opt))
        uui_splitter_set_frac(&g_pane_split, atoi(opt));

    tree_init();

    // HANDED A FILE, open its FOLDER with the file selected -- Explorer's
    // `/select,` and Dolphin's --select, which is what Task Manager's
    // "Open file location" means. Opened as a folder, a file listed as
    // an error. The selection goes after the goto (docs/conventions/INDEX.md,
    // "AN APP HANDED A FILE MUST SELECT IT").
    char *start_dir = 0;   // select_name points into argv, not into this
    const char *select_name = 0;
    struct sys_stat st;
    if (argc > 1 && sys_stat(left, &st) == 0 && !st.is_dir && (start_dir = upath_dirname(left))) {
        select_name = k_path_basename(left);
        left = start_dir;
    }

    fm_goto(0, left);
    if (select_name) uui_fileview_select_name(&g_pane[0], select_name);
    g_start_select = select_name;
    fm_goto(1, right);
    // Hooked up AFTER the opening directories are set, so starting the
    // app with an explicit argument does not silently rewrite the
    // remembered pair -- an argument is a statement about this launch.
    for (int i = 0; i < 2; i++) {
        g_pane[i].on_dir_changed = on_pane_dir;
        pane_listed(i);   // the baseline on_tick() compares against
    }
    g_seen_generation = sys_fs_generation();
    if (g_tree_on) tree_reveal_path(uui_fileview_dir(active()));
    else { tree_rebuild(); tree_select_path(uui_fileview_dir(active())); }
    // ASKED ONCE AT STARTUP: the broadcast only fires on a CHANGE, so an
    // app that opens after somebody else copied would show Paste greyed
    // until the next one.
    g_clip_op = uclip_peek_op();
    set_note("");

    // One line, once: which directories this instance opened with and
    // where they came from. It is what turned "the pane is in the wrong
    // place" from a guess into a diagnosis in one run.
    ulogf("files: start left=%s right=%s (saved %s|%s)\n", left, right,
          saved_left, saved_right);
    free(start_dir);   // the panes keep their own copies; `left` may point here
    free(saved_left);
    free(saved_right);

    struct uapp_desc desc = {
        .title        = "File Manager",
        .app_id       = "files",
        .w            = WIN_W,
        .h            = WIN_H,
        .flags        = UAPP_RESIZABLE | UAPP_HOVER_PARTIAL,   // a hover repaints its rows, not the window
        .min_w        = 420,
        .min_h        = 260,
        .tick_ms      = 500,
        .widgets      = g_widgets,
        .widget_count = (int)(sizeof g_widgets / sizeof g_widgets[0]),
        .on_open      = on_open,
        .on_draw      = on_draw,
        .on_draw_over = on_draw_over,
        .on_widget    = on_widget,
        .on_action    = on_action,
        .on_press     = on_press,
        .on_release   = on_release,
        .on_key       = on_key,
        .on_tick      = on_tick,
        .on_resize    = on_resize,
        .on_clipboard = on_clipboard,
        .on_user      = on_user,
        .on_tab       = on_tab,
        .on_close     = on_close,
    };
    return uapp_run(&desc);
}
