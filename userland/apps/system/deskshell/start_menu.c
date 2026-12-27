// See start_menu.h.
#include "start_menu.h"
#include "start_search.h"
#include "start_cascade.h"
#include "deskshell_internal.h"
#include <stdlib.h>
#include <string.h>
#include "base/uappreg.h"
#include "base/usetting.h"
#include "base/ustartstore.h"
#include "base/utween.h"
#include "media/icon_cache.h"
#include "ui/uui.h"
#include "ui/utheme.h"
#include "ui/ustyle.h"
#include "ui/uui_anim.h"
#include "ui/uui_caret.h"
#include "ui/uui_popup.h"
#include "ui/uui_textbox.h"
#include "win_proto.h"
#include "string.h"
#include "kfmt.h"
#include "keyboard.h"   // KEY_ARROW_* / KEY_MOD_*
#include "version.h"
#include "rt/sys.h"

int start_menu_open = 0;

static void redraw(void) { shell_redraw(); }

// What a folder holds may have changed: a pin, a launch, another file.
// measure()'s answers are kept until this moves.
static unsigned g_epoch;
void start_menu_changed(void) { g_epoch++; redraw(); }

// THE MENU'S SETTINGS, the Desktop > Start page (data/usr/share/settings/
// desktop.conf's [start.*]), read through usetting_get() so an unset key is its
// declared default. Read ONCE PER OPEN: a change applies the next time
// the menu opens, and nothing re-lays-out under the pointer.
enum sm_list  { SM_LIST_DETAILED, SM_LIST_COMPACT, SM_LIST_GRID };
enum sm_opens { SM_OPENS_FAVOURITES, SM_OPENS_RECENT, SM_OPENS_ALL, SM_OPENS_LAST };
enum sm_power { SM_POWER_ALL, SM_POWER_RESTART, SM_POWER_SHUTDOWN };
static struct {
    enum sm_list list;
    enum sm_opens opens;
    int hover;              // a folder opens when the pointer rests on it
    enum sm_power power;
    int menu;               // a column with submenus, not the panel
} g_cfg;
static int g_find;          // ...showing the panel's search all the same

int start_menu_is_column(void) { return g_cfg.menu && !g_find; }

static int setting_is(const char *name, const char *want) {
    char v[16];
    return usetting_get(name, v, sizeof v) && !k_strcmp(v, want);
}

static void read_settings(void) {
    g_cfg.list = setting_is("desktop.start.list", "compact") ? SM_LIST_COMPACT
               : setting_is("desktop.start.list", "grid") ? SM_LIST_GRID : SM_LIST_DETAILED;
    g_cfg.opens = setting_is("desktop.start.opens", "recent") ? SM_OPENS_RECENT
                : setting_is("desktop.start.opens", "all") ? SM_OPENS_ALL
                : setting_is("desktop.start.opens", "last") ? SM_OPENS_LAST : SM_OPENS_FAVOURITES;
    g_cfg.menu = setting_is("desktop.start.layout", "menu");
    g_cfg.hover = setting_is("desktop.start.hover", "on");
    start_store_recent_on();   // off: forgets, so Recent is not a folder
    g_cfg.power = setting_is("desktop.start.power", "restart") ? SM_POWER_RESTART
                : setting_is("desktop.start.power", "shutdown") ? SM_POWER_SHUTDOWN : SM_POWER_ALL;
}

// System actions shown under a divider at the foot of the sidebar --
// these don't open a window like a real gui_app_registry entry does,
// they trigger a WM-level action directly. "Exit to shell" replaces the
// old hardcoded "Esc always exits the window manager" shortcut: it's
// discoverable now instead of a hidden key.
//
// THE LAST THREE OPEN THE LEAVE PAGE (toywm's leave_page.h), with the chosen one
// focused: it asks every app to close before acting, offers the other
// two, and holds "Restart into" -- KDE's Leave screen. Lock is Super+L's
// lock screen; nothing closes. All four are the compositor's to do.
static void action_lock(void)          { uapp_shell_act(WIN_SHELL_LOCK); }
static void action_exit_to_shell(void) { uapp_shell_act(WIN_SHELL_EXIT); }
static void action_shutdown(void)      { uapp_shell_act(WIN_SHELL_SHUTDOWN); }
static void action_restart(void)       { uapp_shell_act(WIN_SHELL_RESTART); }

const struct start_action start_actions[] = {
    { "Lock", action_lock, "tb-lock" },
    { "Exit to shell", action_exit_to_shell, NULL },
    { "Restart", action_restart, NULL },
    { "Shutdown", action_shutdown, "tb-power" },
};
const int start_action_count = sizeof(start_actions) / sizeof(start_actions[0]);

// THE ACTIONS THE MENU OFFERS -- the footer's buttons and what search
// finds -- are a TAIL of start_actions[] (desktop.start.power):
// all four, Restart and Shutdown, or Shutdown alone. Slot `i` of the
// footer is action foot_action(i).
static int foot_count(void) {
    return g_cfg.power == SM_POWER_SHUTDOWN ? 1 : g_cfg.power == SM_POWER_RESTART ? 2
                                                : start_action_count;
}

// The glyph a footer button with this label carries, NULL for none.
static const char *action_icon(const char *label) {
    for (int i = 0; i < start_action_count; i++)
        if (!k_strcmp(start_actions[i].label, label)) return start_actions[i].icon;
    return NULL;
}
static int foot_action(int slot) { return slot + start_action_count - foot_count(); }

// --- state ------------------------------------------------------------

// A click used to close the menu in the same frame it ran the row's
// action -- no visible confirmation the click landed. The clicked row
// shows a brief flash first; its action still runs immediately, only
// closing is deferred. `flash_row` is a row index in the walk order
// below, -1 when idle.
static int flash_row = -1;
static uint64_t flash_until = 0;
#define START_MENU_FLASH_TICKS 10 // ~100ms at the PIT's 100Hz

// WHICH CONTROL IS HOVERED, tracked rather than derived inside the draw
// -- the draw used to compute it from (mx, my) on every full repaint,
// which forced a whole-screen repaint on every mouse move while the
// menu was open (60 ms a move at 1280x720).
static int hover_token = 0;

// OPEN FOLDERS ON HOVER (desktop.start.hover): the folder under a pointer
// that has RESTED on it HOVER_DWELL_MS opens. The dwell is what lets a
// hand cross other folders on its way to the app column.
#define HOVER_DWELL_MS 150
static int hover_cat = -1;            // the folder waiting to open, else -1
static uint64_t hover_cat_ns;         // when it opens

static int sel_cat = 0;   // the open folder, an index into the folder list
static int sel_row = -1;  // the keyboard-highlighted app row, -1 for none
// The first app LINE shown -- a row, or a grid's row of cells. The list
// is taller than the pane now, so a list index and a screen position are
// different things -- every place that had conflated them is the reason
// this is named rather than derived. pane_visible() turns it into the
// first ITEM.
static int scroll;

// THE SEARCH FIELD IS A REAL TEXT FIELD -- the toolkit's uui_textbox,
// as the desktop's rename is: a blinking caret, a click that places it,
// a drag or Shift+arrow that selects, editing anywhere in the text.
// `query` mirrors its text for the matching below.
#define START_QUERY_MAX UUI_TEXTBOX_MAX
static char query[START_QUERY_MAX];
static int query_len;
static struct uui_textbox g_search;
static int g_search_drag;     // 1 while a press in the field is held
static void search_clear(void);

// Hover tokens. Opaque to wm_overlay.c, which only compares them, so
// all that matters is that no two controls share one.
#define TOK_CAT(i)    (1 + (i))
#define TOK_ACTION(i) (100 + (i))
#define TOK_APP(i)    (200 + (i))
#define TOK_SEARCH    999
#define TOK_SETTINGS  998
#define TOK_SCROLLBAR 997

// THE APP COLUMN'S SCROLLBAR: thin at rest, widened while the pointer is
// on it or a drag holds it (an overlay bar, Windows 11's and Plasma's).
// Drawn and hit-tested by the shared uui_scrollbar helpers; the drag and
// the held-click paging run from the overlay's press op, every tick.
static int sb_drag;               // 1 while the thumb is held
static int sb_grab;               // where in the thumb the press landed
static int sb_page;               // -1 / +1 while a track click repeats, else 0
static uint64_t sb_next;          // when that repeat fires next, in ticks
#define SB_REPEAT_DELAY 40        // 400 ms, then
#define SB_REPEAT_EVERY 8         // every 80 ms -- Windows' typematic shape

// THE WIDENING IS A TWEEN, 0 (thin) to SB_FULL (the full bar): out over
// SB_GROW_MS at normal speed, back only after the pointer has been gone
// SB_LINGER_MS -- Windows 11's and GNOME's overlay bars wait, so a hand
// drifting off the bar does not snatch it away. Both go through
// desktop.animation_speed (uui_anim_ms()); "instant" lands at once.
#define SB_FULL      256
#define SB_GROW_MS   150
#define SB_LINGER_MS 400
static struct utween sb_tw;       // the widening, 0..SB_FULL
static int sb_want;               // where it is heading: 1 wide, 0 thin
static uint64_t sb_collapse_ns;   // when a pending shrink starts, else 0

// The breathing room above the first row and below the last, which a
// menu whose rows sit flush against its border does not have.
#define SM_INSET (ugfx_char_h() * 2 / 3)
// The icon on an APP row (two lines tall: the name and its Comment=),
// and the column it reserves -- stated once, so the width the layout
// books and the pixels the draw puts there cannot drift apart.
#define SM_ICON_SZ(app_h)  ((app_h) * 5 / 8)
#define SM_ICON_COL(app_h) (SM_ICON_SZ(app_h) + 34)  // the pill's inset and pad, the icon, a gap
// A FOLDER'S icon is smaller than an app's: it labels a list rather
// than standing for a program, and Kickoff and Whisker both draw it
// that way.
#define SM_FOLDER_SZ(item_h) ((item_h) / 2)
// A GRID cell's icon: 48 px at the default font, the size Kickoff's grid
// and Windows' pinned apps draw.
static int sm_grid_icon(void) { return ugfx_char_h() * 3 + 6; }

// HOW TALL THE APP COLUMN IS ALLOWED TO GET, in DETAILED rows -- a
// compact list or a grid fits more in the same height. Beyond this it
// SCROLLS: a menu as tall as its biggest folder was fine at nineteen
// apps and is not a design, and "All Applications" is unbounded by
// construction. Eight two-line rows is about half a 720p screen with
// the default font, and it is font-derived like everything else here.
#define SM_MAX_ROWS 8

// How many apps the Recent folder remembers. A history nobody can scan
// is not a shortcut -- Kickoff shows a handful for the same reason.
#define SM_RECENT_MAX 8

// --- FOLDERS: the sidebar's list, which is not just the categories ----
//
// Three pseudo-folders come before the `Category=` ones, each existing
// only when it has something in it -- the same rule the categories
// follow, and the reason an empty folder is unrepresentable here:
//
//   Favourites  what has been pinned, in PIN order (start_store.h)
//   Recent      what has been launched, newest first
//   All         every app, which is what the folders are a view of
//
// Kickoff opens on Favorites and keeps Recent beside it; Windows 11's
// whole Start is those two. `All Applications` is Kickoff's too, and it
// is what makes the categories a convenience rather than a maze: there
// is always one place everything is.
enum folder_kind { FOLDER_FAV = 0, FOLDER_RECENT, FOLDER_ALL, FOLDER_CAT };

static int have_favourites(void) {
    for (int i = 0; i < start_store_pin_count(); i++)
        if (gui_app_by_id(GUI_SHOW_STARTMENU, start_store_pin_at(i))) return 1;
    return 0;   // a pin whose app is gone is not a folder
}

// RECENT AS IT WAS WHEN THE MENU OPENED. A launch records itself while
// the menu is still on screen, and a live order moved the launched row
// to the top under the pointer mid-click -- Windows' Recommended and
// Kickoff's Recent both change on the next open, not this one. App ids,
// not pointers, so an app removed while the menu is up is skipped.
static char *g_recent[SM_RECENT_MAX];   // strdup()ed ids
static int g_recent_n;

// A SELECTION SORT over the visible apps, newest sequence first. A few
// dozen apps, once per open.
static void snapshot_recent(void) {
    uint32_t ceiling = 0xFFFFFFFFu;
    int apps = gui_app_visible_count(GUI_SHOW_STARTMENU);
    for (int i = 0; i < g_recent_n; i++) free(g_recent[i]);
    for (g_recent_n = 0; g_recent_n < SM_RECENT_MAX; g_recent_n++) {
        uint32_t best = 0;
        struct gui_app *pick = 0;
        for (int i = 0; i < apps; i++) {
            struct gui_app *a = gui_app_visible_at(GUI_SHOW_STARTMENU, i);
            uint32_t seq = start_store_last_seq(a->app_id);
            if (!seq || seq >= ceiling || seq <= best) continue;
            best = seq;
            pick = a;
        }
        if (!pick || !(g_recent[g_recent_n] = strdup(pick->app_id))) break;
        ceiling = best;
    }
}

static struct gui_app *recent_at(int n) {
    // Frozen only while OPEN: a closed menu reports what the next open
    // will show, which is what a caller reading its geometry expects.
    if (!start_menu_open) snapshot_recent();
    for (int i = 0; i < g_recent_n; i++) {
        struct gui_app *a = gui_app_by_id(GUI_SHOW_STARTMENU, g_recent[i]);
        if (a && n-- == 0) return a;
    }
    return 0;
}

static int have_recent(void) { return recent_at(0) != 0; }

// Recent's names in the order the menu showed them as it closed --
// a launch from a row closes it a flash later, so a test reading the
// rows after the click can only catch the freeze through this.
static char *g_recent_shown[SM_RECENT_MAX];
static int g_recent_shown_n;

const char *start_menu_recent_shown(int n) {
    return n >= 0 && n < g_recent_shown_n ? g_recent_shown[n] : 0;
}

// The pseudo-folders that exist right now, in order. Returned as a
// count plus a kind-for-index rather than a table, because which ones
// exist changes with a pin and with a launch.
static int pseudo_count(void) {
    return (have_favourites() ? 1 : 0) + (have_recent() ? 1 : 0) + 1;  // All always
}

static enum folder_kind folder_kind_at(int n) {
    if (have_favourites()) {
        if (n == 0) return FOLDER_FAV;
        n--;
    }
    if (have_recent()) {
        if (n == 0) return FOLDER_RECENT;
        n--;
    }
    if (n == 0) return FOLDER_ALL;
    return FOLDER_CAT;
}

// Which CATEGORY a folder index means, or -1 when it is a pseudo-folder.
static int folder_cat_index(int n) {
    int p = pseudo_count();
    return n >= p ? n - p : -1;
}

static int folder_count(void) {
    return pseudo_count() + gui_app_cat_count(GUI_SHOW_STARTMENU);
}

static const char *folder_label_at(int n) {
    switch (folder_kind_at(n)) {
    case FOLDER_FAV:    return "Favourites";
    case FOLDER_RECENT: return "Recent";
    case FOLDER_ALL:    return "All Apps";
    default: break;
    }
    const char *l = gui_app_cat_label(GUI_SHOW_STARTMENU, folder_cat_index(n));
    return l ? l : "";
}

// The icon a folder draws. A pseudo-folder gets its own; a category
// gets `cat-<key>`, which is the name gen_icons.py writes -- and a
// folder whose icon is missing simply draws none, since the label
// carries the meaning either way.
static const char *folder_icon_at(int n) {
    switch (folder_kind_at(n)) {
    case FOLDER_FAV:    return "cat-favourites";
    case FOLDER_RECENT: return "cat-recent";
    case FOLDER_ALL:    return "cat-all";
    default: break;
    }
    static char *buf;   // valid until the next call, like a static buffer
    const char *key = gui_app_cat_key(GUI_SHOW_STARTMENU, folder_cat_index(n));
    if (!key) return "";
    size_t len = k_strlen(key) + 5;
    free(buf);
    if (!(buf = malloc(len))) return "";
    k_snprintf(buf, len, "cat-%s", key);
    return buf;
}

// The n'th app of folder `f`, or NULL past its end. Only Recent has to
// ORDER anything, and snapshot_recent() did that at open: the registry
// is already sorted by (category, name), and the pins carry the order
// they were made in.
static struct gui_app *folder_app_at(int f, int n) {
    if (n < 0) return 0;
    switch (folder_kind_at(f)) {
    case FOLDER_FAV: {
        for (int i = 0; i < start_store_pin_count(); i++) {
            struct gui_app *a = gui_app_by_id(GUI_SHOW_STARTMENU, start_store_pin_at(i));
            if (!a) continue;           // pinned, but not installed today
            if (n-- == 0) return a;
        }
        return 0;
    }
    case FOLDER_RECENT:
        return recent_at(n);
    case FOLDER_ALL:
        return gui_app_visible_at(GUI_SHOW_STARTMENU, n);
    default:
        return gui_app_cat_at(GUI_SHOW_STARTMENU,
                              gui_app_cat_key(GUI_SHOW_STARTMENU, folder_cat_index(f)), n);
    }
}

// --- layout -----------------------------------------------------------

// A row pill's radius and its inset from the column -- the card's.
static int sm_pill_inset(void) { return ugfx_char_h() / 3; }

// KICKOFF'S SHAPE, refined (chosen from mockups 2026-10-01): a header
// with the search field and a settings button, the folder rail and the
// app column under it, a footer with the system actions as labelled
// buttons. App rows are TWO lines -- the name and its Comment= -- so the
// description lives on the row it describes rather than in a strip.
struct sm_layout {
    int x, y, w, h;   // the whole popup
    int item_h;       // a folder row
    int app_h;        // an app row: two lines of text and air
    int side_w;       // the folder rail
    int pane_x, pane_w, pane_h, pane_rows; // the app column; LINES it can show
    int cols, cell_w; // items per line (1 unless a grid), and an item's width
    int cats;         // folders in the rail
    int head_h, foot_h; // the header band and the footer band
    int main_y, main_h; // the rail and the column between them
    int btn;          // the header's square settings button
};

// The footer's button in slot `i`: its width, from its label
// plus its glyph.
static int sm_action_w(int i) {
    const struct start_action *a = &start_actions[foot_action(i)];
    int w = ugfx_text_width(a->label) + 2 * ugfx_char_h();
    if (a->icon) w += ugfx_char_h() + 9;
    return w;
}

// EVERY APP IS MEASURED, and every folder counted, for a size that changes only
// with what is listed: kept, since every draw, hover and hit test asks for it.
static struct { uint32_t apps, font; unsigned epoch; int valid, side, app, biggest; } g_m;

static void measure(int cats) {
    uint32_t apps = gui_apps_generation(), font = ugfx_font_generation();
    if (g_m.valid && g_m.apps == apps && g_m.font == font && g_m.epoch == g_epoch) return;
    g_m.apps = apps; g_m.font = font; g_m.epoch = g_epoch; g_m.valid = 1;
    g_m.side = g_m.app = g_m.biggest = 0;
    for (int i = 0; i < cats; i++) {
        int n = ugfx_text_width(folder_label_at(i));
        if (n > g_m.side) g_m.side = n;
        for (n = 0; folder_app_at(i, n);) n++;
        if (n > g_m.biggest) g_m.biggest = n;
    }
    int shown = gui_app_visible_count(GUI_SHOW_STARTMENU);
    for (int i = 0; i < shown; i++) {
        int n = ugfx_text_width(gui_app_visible_at(GUI_SHOW_STARTMENU, i)->name);
        if (n > g_m.app) g_m.app = n;
    }
}

// The tallest the card may be: the compositor's room for a popup, asked at an
// opening (start_menu_find_room()) and never here, which every hover runs.
static int g_room_h = 1 << 30;

void start_menu_find_room(void) {
    int x, y, w;
    uapp_work_area(1, &x, &y, &w, &g_room_h);
}

static void layout(struct sm_layout *L) {
    int ch = ugfx_char_h();
    L->cats = g_cfg.menu ? 0 : folder_count();   // a column's search has no folders beside it
    L->head_h = ch * 4 + 6;
    L->foot_h = ch * 3 + 9;
    L->btn = ch * 2 + 8;
    L->item_h = ch * 2 + 10;
    // The rail does not scroll, so on a short screen its rows close up -- as
    // far as a line of text allows -- or the footer goes under the taskbar.
    // Less the gap the compositor keeps off the taskbar (wm_shell.c's place()).
    int room = g_room_h - (ch / 2 + 2) - L->head_h - L->foot_h - 2 * SM_INSET;
    if (L->cats && L->cats * L->item_h > room) {
        L->item_h = room / L->cats;
        if (L->item_h < ch + 4) L->item_h = ch + 4;
    }
    // ...and then the air round the search field and the footer's buttons.
    for (int *band = &L->head_h; band; band = band == &L->head_h ? &L->foot_h : 0) {
        int over = L->cats * L->item_h - room, air = *band - L->btn - 6;
        if (over > air) over = air;
        if (over <= 0) continue;
        *band -= over;
        room += over;
    }
    // The DETAILED row sets the height cap in every list style, and the
    // width in Detailed and Grid; Compact is narrower (below).
    int det_h = ch * 4;
    L->app_h = g_cfg.list == SM_LIST_COMPACT ? L->item_h
             : g_cfg.list == SM_LIST_GRID ? sm_grid_icon() + ch + 22 : det_h;

    measure(folder_count());
    int side_label = g_m.side;
    // The folder icon's column, on the same terms as the app column's:
    // booked whether or not every folder has artwork, so a missing icon
    // file cannot move the labels.
    L->side_w = side_label + 36 + SM_FOLDER_SZ(L->item_h) + 6;
    // A FLOOR as well as the measure: sized to its labels alone the card
    // came out a narrow strip. Windows 11's Start and Kickoff are wider
    // still; this keeps the rail a comfortable column at any font.
    if (L->side_w < ch * 15) L->side_w = ch * 15;
    if (g_cfg.menu) L->side_w = 0;

    // MEASURED, not counted: the column is as wide as its widest label
    // DRAWS, which on a proportional face is not its longest label times
    // the widest advance -- that came out ~1.8x too wide. Measured over
    // EVERY app rather than the open folder's, so switching folders
    // never moves the menu's edge. The Comment= line is elided, so it
    // is not measured.
    int app_label = g_m.app;
    // COMPACT FITS ITS NAMES: a one-line row has no description to
    // book room for, so the column is as wide as the widest name (and
    // the footer below sets the real floor). Detailed and Grid keep the
    // floor that leaves room for the line under a name.
    if (g_cfg.list == SM_LIST_COMPACT) {
        L->pane_w = app_label + 16 + SM_ICON_COL(L->app_h);
    } else {
        L->pane_w = app_label + 16 + SM_ICON_COL(det_h);
        if (L->pane_w < ch * 34) L->pane_w = ch * 34;   // the same floor, room for the line under it
    }

    // THE FOOTER MUST HOLD ITS BUTTONS and the version beside them.
    int foot_need = ugfx_text_width("SaunaOS " SAUNAOS_VERSION) + 3 * ch;
    for (int i = 0; i < foot_count(); i++) foot_need += sm_action_w(i) + 4;
    if (L->side_w + 1 + L->pane_w < foot_need) L->pane_w = foot_need - L->side_w - 1;

    // AS TALL AS THE RAIL, OR AS THE BIGGEST FOLDER, WHICHEVER IS
    // SMALLER-BUT-ENOUGH -- and never past SM_MAX_ROWS, which is what
    // the scrolling is for. The rail's own height is a floor rather
    // than a target: a column shorter than the folders beside it would
    // leave the divider running past the bottom of the list.
    L->cols = 1;
    L->cell_w = L->pane_w;
    if (g_cfg.list == SM_LIST_GRID) {
        // As many cells as fit at ch*8 each, Kickoff's grid -- four
        // across at the default font.
        // Clear of the scrollbar's thin thumb on the right, which a
        // list's full-width pill can run under and a centred icon cannot.
        int inner = L->pane_w - 2 * sm_pill_inset() - ch / 2;
        L->cols = inner / (ch * 8);
        if (L->cols < 1) L->cols = 1;
        L->cell_w = inner / L->cols;
    }
    int side_h = L->cats * L->item_h;
    int biggest = g_m.biggest;
    int list_h = (biggest + L->cols - 1) / L->cols * L->app_h;
    if (list_h > SM_MAX_ROWS * det_h) list_h = SM_MAX_ROWS * det_h;
    if (list_h > room) list_h = room;
    int content_h = side_h > list_h ? side_h : list_h;
    L->main_h = content_h + 2 * SM_INSET;
    L->pane_h = L->main_h;
    // A SEARCH IS ONE LIST in every style, its rows one height so the
    // headings scroll with the results -- Windows 11's and Kickoff's
    // search lists. The card keeps its size: typing never moves its edge.
    if (query_len) {
        L->cols = 1;
        L->cell_w = L->pane_w;
        L->app_h = ch * 2 + 14;
    }
    L->pane_rows = L->app_h ? (L->main_h - 2 * SM_INSET) / L->app_h : 0;

    L->w = L->side_w + 1 + L->pane_w;
    L->h = L->head_h + L->main_h + L->foot_h;
    L->x = L->y = 0;   // the window is the card; the compositor places it
    L->main_y = L->y + L->head_h;
    L->pane_x = L->x + L->side_w + 1;
}

static int pane_count(void);
// The list in LINES -- what the scrollbar and `scroll` count.
static int pane_lines(const struct sm_layout *L) {
    return (pane_count() + L->cols - 1) / L->cols;
}
static int row_rect(const struct sm_layout *L, int apps, int n, const char **label,
                    int *kind, int *x, int *y, int *w, int *h, int *selected);
static int pane_visible(const struct sm_layout *L, int *first);

// The search field's TEXT box: inside its frame, right of the magnifier,
// clear of the accent underline. Also where the I-beam shows.
static int search_text_rect(const struct sm_layout *L, int *x, int *y, int *w, int *h) {
    int apps = pane_visible(L, 0);
    int fx, fy, fw, fh, kind;
    if (!row_rect(L, apps, L->cats + foot_count() + apps + 1, 0, &kind,
                  &fx, &fy, &fw, &fh, 0)) return 0;
    int mr = fh / 5;
    *x = fx + 12 + mr * 3;
    *y = fy + 3;
    *w = fx + fw - 6 - *x;
    *h = fh - 6;
    return 1;
}

static void search_place(const struct sm_layout *L) {
    int x, y, w, h;
    if (search_text_rect(L, &x, &y, &w, &h)) uui_textbox_set_geometry(&g_search, x, y, w, h);
}

int start_menu_text_at(int mx, int my) {
    if (!start_menu_open || start_menu_is_column()) return 0;
    struct sm_layout L;
    layout(&L);
    int x, y, w, h;
    return search_text_rect(&L, &x, &y, &w, &h) && uui_hit(x, y, w, h, mx, my);
}

// The bar's rect (the WIDE one, which is also its hit zone), and whether
// the column needs one at all. uui_scrollbar's vertical offset counts
// from the BOTTOM (a scrollback), this list from the top: sb_offset()
// is the one conversion.
static int sb_rect(const struct sm_layout *L, int *x, int *y, int *w, int *h) {
    int bw = uui_scrollbar_overlay_width();
    *w = bw;
    *x = L->x + L->w - 1 - sm_pill_inset() - bw;
    *y = L->main_y + SM_INSET;
    *h = L->main_h - 2 * SM_INSET;
    return pane_lines(L) > L->pane_rows;
}

static int sb_max_first(const struct sm_layout *L) {
    int m = pane_lines(L) - L->pane_rows;
    return m > 0 ? m : 0;
}

static int sb_offset(const struct sm_layout *L) { return sb_max_first(L) - scroll; }

static unsigned long long sb_now(void) { return uui_anim_now_ns(); }

// Head for wide (1) or thin (0). Widening starts now; thinning is
// scheduled, and a return before it fires cancels it.
static void sb_set_wide(int want) {
    unsigned long long now = sb_now();
    if (want) {
        sb_collapse_ns = 0;
        if (!sb_want) utween_retarget(&sb_tw, SB_FULL, uui_anim_ms(SB_GROW_MS), now);
    } else if (sb_want && !sb_collapse_ns) {
        unsigned linger = uui_anim_ms(SB_LINGER_MS);
        sb_collapse_ns = now + (unsigned long long)linger * 1000000ull + 1;
    }
    if (want) sb_want = 1;
}

static int sb_amount(void) { return utween_value(&sb_tw, sb_now()); }

// The menu is mid-widening, or waiting to thin: the WM must not park.
int start_menu_animating(void) {
    return start_menu_open && (utween_active(&sb_tw) || sb_collapse_ns);
}

static void sb_scroll_to(const struct sm_layout *L, int first) {
    int m = sb_max_first(L);
    if (first > m) first = m;
    if (first < 0) first = 0;
    if (first == scroll) return;
    scroll = first;
    redraw();
}

void start_menu_geometry(int *out_x, int *out_y, int *out_w, int *out_h,
                         int *out_item_h) {
    struct sm_layout L;
    if (start_menu_is_column()) {
        L.x = L.y = 0;
        start_cascade_size(g_room_h, &L.w, &L.h, &L.item_h);
    } else {
        layout(&L);
    }
    if (out_x) *out_x = L.x;
    if (out_y) *out_y = L.y;
    if (out_w) *out_w = L.w;
    if (out_h) *out_h = L.h;
    if (out_item_h) *out_item_h = L.item_h;
}

// --- what the app column holds ----------------------------------------

// THE SEARCH'S ROWS are start_search.c's, built once per query; the
// footer's actions it may offer are the ones the footer shows.
static const struct ss_item *result_at(int n) {
    start_search_update(query, start_action_count - foot_count());
    return start_search_at(n);
}

// Whether list row `n` takes the selection: a section's heading does not.
static int selectable(int n) {
    if (!query_len) return 1;
    const struct ss_item *it = result_at(n);
    return it && it->kind != SS_HEADER;
}

// The n'th row of the app column: the open folder's app, or a search
// result. *app is set for an app, *action for one of the footer's actions
// the search found (typing "shut" finds Shutdown, as on KDE and Windows),
// neither for a result of another kind. Returns 0 past the end.
static int pane_row(int n, struct gui_app **app, int *action) {
    if (app) *app = 0;
    if (action) *action = -1;
    if (n < 0) return 0;

    if (!query_len) {
        struct gui_app *a = folder_app_at(sel_cat, n);
        if (!a) return 0;
        if (app) *app = a;
        return 1;
    }
    const struct ss_item *it = result_at(n);
    if (!it) return 0;
    if (app && it->kind == SS_APP) *app = it->app;
    if (action && it->kind == SS_ACTION) *action = it->index;
    return 1;
}

// The nearest list row from `n` on, moving by `dir`, that takes the
// selection; -1 when none does.
static int step_selectable(int n, int dir) {
    int rows = pane_count();
    for (; n >= 0 && n < rows; n += dir)
        if (selectable(n)) return n;
    return -1;
}

// How many rows the column SHOWS -- capped at what fits, so the draw,
// the hit test, the keyboard and `gui menu --json` cannot disagree
// about which rows exist. A search with more matches than that shows
// the first of them; nothing scrolls here yet.
// EVERY row the open folder (or the query) has -- not what fits. The
// two were the same number until the pane started scrolling, and every
// place that still conflates them is a bug: `pane_count()` is the list,
// `L.pane_rows` is the window onto it, and `scroll` is where the window
// sits.
static int pane_count(void) {
    int n = 0;
    while (pane_row(n, 0, 0)) n++;
    return n;
}

// The rows actually on screen, and the first of them. Clamped here
// rather than at every caller, and clamping is also what makes a folder
// change safe: the new list is usually shorter than where the old one
// was scrolled to.
static int pane_visible(const struct sm_layout *L, int *first) {
    int total = pane_count();
    int lines = (total + L->cols - 1) / L->cols;
    int max_first = lines - L->pane_rows;
    if (max_first < 0) max_first = 0;
    if (scroll > max_first) scroll = max_first;
    if (scroll < 0) scroll = 0;
    int f = scroll * L->cols;
    if (first) *first = f;
    int n = total - f, room = L->pane_rows * L->cols;
    return n < room ? n : room;
}

// The list index of on-screen item `i`.
static int item_at(const struct sm_layout *L, int i) {
    int f;
    pane_visible(L, &f);
    return f + i;
}

// WHICH ROW THE STRIP IS ABOUT: the keyboard's selection when there is
// one, else whatever the pointer is over. Selection outranks hover --
// the same rule the row highlights follow, and for the same reason: the
// keyboard's idea of "current" must not be silently overridden by where
// a hand left the mouse.
const char *start_menu_description(void) {
    if (!start_menu_open) return "";
    struct gui_app *a = 0;
    int act = -1;
    if (sel_row >= 0) {
        pane_row(sel_row, &a, &act);
    } else if (hover_token >= TOK_APP(0) && hover_token < TOK_SEARCH) {
        struct sm_layout L;
        layout(&L);
        pane_row(item_at(&L, hover_token - TOK_APP(0)), &a, &act);
    }
    if (a && a->comment) return a->comment;
    // A system action found by the search has no `Comment=` to show,
    // and inventing one here would put words in a data file's mouth.
    return "";
}

void start_menu_scroll_state(int *out_first, int *out_total) {
    struct sm_layout L;
    layout(&L);
    int first = 0;
    pane_visible(&L, &first);
    if (out_first) *out_first = first;
    if (out_total) *out_total = pane_count();
}

int start_menu_wheel(int mx, int my, int notches) {
    if (!start_menu_open || !notches) return 0;
    if (start_menu_is_column()) return start_cascade_wheel(notches);
    struct sm_layout L;
    layout(&L);
    // OVER THE MENU, not just anywhere: a notch somewhere else belongs
    // to whatever is under it, exactly as the tray's wheel is scoped to
    // the tray (wm.c). The whole popup counts, not only the app column
    // -- a pointer resting on the sidebar while the other hand scrolls
    // is still scrolling THIS.
    if (!uui_hit(L.x, L.y, L.w, L.h, mx, my)) return 0;
    int total = pane_lines(&L);
    if (total <= L.pane_rows) return 1;   // consumed: nothing behind the menu should scroll
    // Positive notches are "up" (mouse.h), which means EARLIER lines.
    scroll -= notches;
    if (scroll > total - L.pane_rows) scroll = total - L.pane_rows;
    if (scroll < 0) scroll = 0;
    redraw();
    return 1;
}

// --- rows, as reported and as hit-tested ------------------------------
//
// ONE walk shared by the draw, the hit test, the keyboard and the debug
// console, so no two of them can disagree about where a row is. Order:
// the sidebar's folders, then its actions, then the app column, then the
// search field.

// `apps` is pane_count(), passed in rather than asked for per row: a
// walk of ten rows would otherwise re-scan the registry ten times, and
// the hover op runs this every frame the menu is open.
static int row_rect(const struct sm_layout *L, int apps, int n, const char **label,
                    int *kind, int *x, int *y, int *w, int *h, int *selected) {
    int acts = foot_count();
    const char *lb = "";
    int k, rx, ry, rw, rh, sel = 0;

    if (n < 0) return 0;
    if (n < L->cats) {
        lb = folder_label_at(n);
        k = START_ROW_CATEGORY;
        rx = L->x; ry = L->main_y + SM_INSET + n * L->item_h;
        rw = L->side_w; rh = L->item_h;
        sel = (n == sel_cat && !query_len);
    } else if (n < L->cats + acts) {
        // THE FOOTER'S BUTTONS, right-aligned in the actions' own order.
        int i = n - L->cats;
        lb = start_actions[foot_action(i)].label;
        k = START_ROW_ACTION;
        int total = 0;
        for (int j = 0; j < acts; j++) total += sm_action_w(j) + 4;
        rx = L->x + L->w - ugfx_char_h() / 2 - total;
        for (int j = 0; j < i; j++) rx += sm_action_w(j) + 4;
        rh = L->btn - 4;
        ry = L->y + L->h - L->foot_h + (L->foot_h - rh) / 2;
        rw = sm_action_w(i);
    } else if (n < L->cats + acts + apps) {
        // `i` IS THE SCREEN ITEM; the entry it shows is `scroll * cols + i`.
        // Everything that persists -- the keyboard selection, what a
        // click launches -- is in LIST coordinates, and the two are
        // different numbers the moment the pane scrolls.
        int i = n - L->cats - acts;
        struct gui_app *a; int act;
        int item = scroll * L->cols + i;
        pane_row(item, &a, &act);
        lb = a ? a->name : (act >= 0 ? start_actions[act].label : "");
        k = START_ROW_APP;
        const struct ss_item *it = query_len ? result_at(item) : 0;
        if (it) {
            static const int ROW_OF[] = {
                [SS_HEADER] = START_ROW_HEADER, [SS_APP] = START_ROW_APP,
                [SS_ACTION] = START_ROW_APP,    [SS_SETTING] = START_ROW_SETTING,
                [SS_SUM] = START_ROW_SUM,       [SS_MORE] = START_ROW_MORE,
            };
            lb = it->label;
            k = ROW_OF[it->kind];
        }
        // A grid's cells inside the column's pill inset; a list row is
        // the column, and the draw insets its pill.
        int gx = L->cols > 1 ? sm_pill_inset() : 0;
        rx = L->pane_x + gx + (i % L->cols) * L->cell_w;
        ry = L->main_y + SM_INSET + (i / L->cols) * L->app_h;
        rw = L->cell_w; rh = L->app_h;
        sel = (item == sel_row);
    } else if (n == L->cats + acts + apps) {
        // The description: reported for its TEXT, with no rect -- it is
        // drawn on the row it describes now, as that row's second line.
        lb = start_menu_description();
        k = START_ROW_DESC;
        rx = L->x; ry = L->main_y; rw = 0; rh = 0;
    } else if (n == L->cats + acts + apps + 1) {
        lb = "Search";
        k = START_ROW_SEARCH;
        rh = ugfx_char_h() + 21;
        rx = L->x + ugfx_char_h();
        ry = L->y + (L->head_h - rh) / 2;
        rw = L->w - 2 * ugfx_char_h() - L->btn - ugfx_char_h() / 2;
    } else if (n == L->cats + acts + apps + 2) {
        lb = "System Settings";
        k = START_ROW_SETTINGS;
        rw = rh = L->btn;
        rx = L->x + L->w - ugfx_char_h() - rw;
        ry = L->y + (L->head_h - rh) / 2;
    } else {
        return 0;
    }

    if (label) *label = lb;
    if (kind) *kind = k;
    if (x) *x = rx;
    if (y) *y = ry;
    if (w) *w = rw;
    if (h) *h = rh;
    if (selected) *selected = sel;
    return 1;
}

int start_menu_row_count(void) {
    if (start_menu_is_column()) {
        const char *label;
        int n = 0, x, y, w, h, hot, sub;
        while (start_cascade_row(n, &label, &x, &y, &w, &h, &hot, &sub)) n++;
        return n;
    }
    struct sm_layout L;
    layout(&L);
    return L.cats + foot_count() + pane_visible(&L, 0) + 3;
}

int start_menu_row_info(int n, const char **label, int *kind,
                        int *x, int *y, int *w, int *h, int *selected) {
    if (start_menu_is_column()) {
        int submenu;
        *kind = START_ROW_ENTRY;
        return start_cascade_row(n, label, x, y, w, h, selected, &submenu);
    }
    struct sm_layout L;
    layout(&L);
    return row_rect(&L, pane_visible(&L, 0), n, label, kind, x, y, w, h, selected);
}

// The icon box on an app row, for a test that compares those pixels
// against the source artwork. Exported rather than re-derived: the
// offsets moved once and icons_test.py's own copy of them went on
// sampling the old place, which reads as a wrong icon.
// Where an app item's icon goes -- left of its text in a list, centred
// over its label in a grid. The draw and start_menu_row_icon() both ask.
static void app_icon_box(const struct sm_layout *L, int x, int y, int w, int h,
                         int *ix, int *iy, int *sz) {
    if (L->cols > 1) {
        *sz = sm_grid_icon();
        *ix = x + (w - *sz) / 2;
        *iy = y + 8;
    } else {
        *sz = SM_ICON_SZ(L->app_h);
        *ix = x + sm_pill_inset() + 12;
        *iy = y + (h - *sz) / 2;
    }
}

int start_menu_row_icon(int n, int *x, int *y, int *sz) {
    if (start_menu_is_column()) return 0;
    struct sm_layout L;
    layout(&L);
    int kind, rx, ry, rw, rh, ix, iy, isz;
    if (!row_rect(&L, pane_visible(&L, 0), n, 0, &kind, &rx, &ry, &rw, &rh, 0)) return 0;
    if (kind != START_ROW_APP) return 0;
    app_icon_box(&L, rx, ry, rw, rh, &ix, &iy, &isz);
    if (x) *x = ix;
    if (y) *y = iy;
    if (sz) *sz = isz;
    return 1;
}

const char *start_menu_query(void) { return query; }

const char *start_menu_category(void) {
    return folder_label_at(sel_cat);
}

// Which row (mx, my) lands on, or -1 -- THE ONE COPY of that
// arithmetic, walked rather than divided, because the rows are no
// longer one uniform column.
static int row_at(int mx, int my) {
    if (!start_menu_open) return -1;
    struct sm_layout L;
    layout(&L);
    int apps = pane_visible(&L, 0);
    int total = L.cats + foot_count() + apps + 3;
    for (int i = 0; i < total; i++) {
        int x, y, w, h, kind;
        if (!row_rect(&L, apps, i, 0, &kind, &x, &y, &w, &h, 0)) break;
        // THE STRIP IS NOT A CONTROL. It sits between the list and the
        // field, so a click passing over it must fall through to the
        // menu's own "clicked nothing" rather than land on a row.
        if (kind == START_ROW_DESC || kind == START_ROW_HEADER) continue;
        if (uui_hit(x, y, w, h, mx, my)) return i;
    }
    return -1;
}

const struct gui_app *start_menu_app_at(int mx, int my) {
    if (start_menu_is_column()) return start_cascade_app(mx, my);
    struct sm_layout L;
    layout(&L);
    int n = row_at(mx, my);
    if (n < L.cats + foot_count()) return 0;
    if (n >= L.cats + foot_count() + pane_visible(&L, 0)) return 0;
    struct gui_app *a = 0;
    pane_row(item_at(&L, n - L.cats - foot_count()), &a, 0);
    return a;
}

// WHAT THE POINTER IS RESTING ON, handed to the tooltip every frame.
// Told rather than asked, because the menu is the only thing that knows
// which row is which -- and saying the same thing twice is free
// (shell_tip() sends a change alone).
static void track_tooltip(const struct sm_layout *L, int n) {
    int apps = pane_visible(L, 0);
    int acts = foot_count();
    if (n < L->cats + acts || n >= L->cats + acts + apps) {
        shell_tip(0, 0, 0, 0, 0, 0);
        return;
    }
    struct gui_app *a = 0; int act;
    pane_row(item_at(L, n - L->cats - acts), &a, &act);
    int x, y, w, h;
    if (!a || !row_rect(L, apps, n, 0, 0, &x, &y, &w, &h, 0)) { shell_tip(0, 0, 0, 0, 0, 0); return; }
    // A GRID CELL that cut its name says the name -- the one thing a
    // cell exists to show.
    if (L->cols > 1 && ugfx_text_width(a->name) > w - 12) {
        shell_tip(a, 1, x, y, w, h);
        return;
    }
    if (!a->comment || !a->comment[0]) { shell_tip(0, 0, 0, 0, 0, 0); return; }
    // A DETAILED row: ONLY WHEN THE ROW CUT IT -- its second line already
    // says what the app is, and a tooltip repeating it covers the next
    // row. Compact rows and grid cells show no description at all.
    if (g_cfg.list == SM_LIST_DETAILED) {
        int room = w - 2 * sm_pill_inset() - 10 - (12 + SM_ICON_SZ(L->app_h) + 12);
        if (ugfx_text_width(a->comment) <= room) { shell_tip(0, 0, 0, 0, 0, 0); return; }
    }
    shell_tip(a, 0, x, y, w, h);
}

int start_menu_hover_at(int mx, int my) {
    if (!start_menu_open) { hover_token = 0; shell_tip(0, 0, 0, 0, 0, 0); return 0; }
    if (start_menu_is_column()) { start_cascade_hover(mx, my); return 0; }
    struct sm_layout L;
    layout(&L);
    int bx, by, bw, bh;
    if (sb_rect(&L, &bx, &by, &bw, &bh) && uui_hit(bx, by, bw, bh, mx, my)) {
        shell_tip(0, 0, 0, 0, 0, 0);
        hover_token = TOK_SCROLLBAR;
        sb_set_wide(1);
        return hover_token;
    }
    if (!sb_drag) sb_set_wide(0);
    int n = row_at(mx, my);
    track_tooltip(&L, n);
    int want = g_cfg.hover && n >= 0 && n < L.cats && n != sel_cat && !query_len ? n : -1;
    if (want != hover_cat) {
        hover_cat = want;
        hover_cat_ns = sys_monotonic_ns() + (uint64_t)HOVER_DWELL_MS * 1000000ull;
    }
    if (n < 0) { hover_token = 0; return 0; }
    int acts = foot_count();
    if (n < L.cats) hover_token = TOK_CAT(n);
    else if (n < L.cats + acts) hover_token = TOK_ACTION(n - L.cats);
    else if (n < L.cats + acts + pane_visible(&L, 0)) hover_token = TOK_APP(n - L.cats - acts);
    else if (n == L.cats + acts + pane_visible(&L, 0) + 2) hover_token = TOK_SETTINGS;
    else hover_token = TOK_SEARCH;
    return hover_token;
}

// A pin or unpin that keeps the open folder the SAME folder. sel_cat is
// an index, and Favourites appearing or going shifts every index after
// it -- the pane would swap to another folder under the pointer.
void start_menu_set_pin(const char *app_id, int pinned) {
    enum folder_kind k = folder_kind_at(sel_cat);
    int cat = sel_cat - pseudo_count();          // FOLDER_CAT's offset
    if (pinned) start_store_pin(app_id);
    else start_store_unpin(app_id);
    g_epoch++;
    if (k == FOLDER_CAT) {
        sel_cat = pseudo_count() + cat;
    } else {
        sel_cat = 0;                             // it went: open's default
        for (int i = 0; i < pseudo_count(); i++)
            if (folder_kind_at(i) == k) { sel_cat = i; break; }
    }
    if (k == FOLDER_FAV || folder_kind_at(sel_cat) != k) {
        sel_row = -1;                            // a different list now
        scroll = 0;
    }
    redraw();
}

// --- open / close -----------------------------------------------------

// The folder open when the menu last closed, BY LABEL -- an index shifts
// when Favourites or Recent comes or goes. For desktop.start.opens=last.
static char *g_last_folder;   // strdup()ed label, NULL before the first close

static int folder_of_kind(enum folder_kind k) {
    for (int i = 0; i < pseudo_count(); i++)
        if (folder_kind_at(i) == k) return i;
    return -1;
}

// WHERE THE MENU OPENS. Favourites (the default) is the first folder
// that has anything in it -- Favourites, else Recent, else All, which is
// what a first boot gets; Kickoff opens on Favorites for the same
// reason. A reset each open, unless the setting asks for the last
// folder: a menu that reopens where it was left makes the same click do
// different things on different days, so that is opt-in.
static int opening_folder(void) {
    int f = -1;
    switch (g_cfg.opens) {
    case SM_OPENS_RECENT: f = folder_of_kind(FOLDER_RECENT); break;
    case SM_OPENS_ALL:    f = folder_of_kind(FOLDER_ALL); break;
    case SM_OPENS_LAST:
        for (int i = 0; i < folder_count() && g_last_folder; i++)
            if (!k_strcmp(folder_label_at(i), g_last_folder)) { f = i; break; }
        break;
    default: break;
    }
    if (f < 0 && g_cfg.opens == SM_OPENS_RECENT) f = folder_of_kind(FOLDER_ALL);
    return f < 0 ? 0 : f;
}

void start_menu_opened(void) {
    g_epoch++;
    read_settings();
    start_search_warm();   // the settings a search finds, read off the frame
    start_menu_open = 1;
    snapshot_recent();
    flash_row = -1;
    hover_token = 0;
    hover_cat = -1;
    g_find = 0;
    if (g_cfg.menu) start_cascade_opened(g_cfg.power == SM_POWER_ALL);
    sel_cat = g_cfg.menu ? folder_of_kind(FOLDER_ALL) : opening_folder();
    sel_row = -1;
    scroll = 0;
    // Always focused: nothing else in the popup takes text, so typing
    // goes here with no click (docs/conventions/INDEX.md).
    uui_textbox_init(&g_search, "");
    g_search.placeholder = "Search";
    g_search.bg = UTHEME_WHITE;
    g_search.frameless = g_search.bare = 1;   // the card draws the frame and the focus mark
    uui_textbox_set_active(&g_search, 1);
    uui_caret_reset();
    query[0] = '\0';
    query_len = 0;
    redraw();
}

void start_menu_closed(void) {
    uui_textbox_set_active(&g_search, 0);
    g_search_drag = 0;
    sb_drag = sb_page = 0;
    sb_want = 0;
    sb_collapse_ns = 0;
    utween_start(&sb_tw, 0, 0, 0, sb_now());   // a menu opens with the bar thin

    if (!start_menu_open) return;
    if (g_cfg.menu) start_cascade_closed();
    g_find = 0;
    shell_tip(0, 0, 0, 0, 0, 0);   // it describes a row that is about to not exist
    free(g_last_folder);
    g_last_folder = folder_label_at(sel_cat) ? strdup(folder_label_at(sel_cat)) : 0;
    hover_cat = -1;
    for (int i = 0; i < g_recent_shown_n; i++) free(g_recent_shown[i]);
    struct gui_app *ra;
    for (g_recent_shown_n = 0; g_recent_shown_n < SM_RECENT_MAX &&
                               (ra = recent_at(g_recent_shown_n)); g_recent_shown_n++)
        if (!(g_recent_shown[g_recent_shown_n] = strdup(ra->name))) break;
    start_menu_open = 0;
    g_epoch++;   // Recent is live again
    flash_row = -1;
    hover_token = 0;
    redraw();
}

// --- drawing ----------------------------------------------------------

// A magnifier, drawn rather than blitted: it is three primitives and an
// icon file would be a fourth thing to seed for a glyph this small.
static void draw_magnifier(int cx, int cy, int r, uint32_t c) {
    ugfx_draw_circle(shell_surface(), cx, cy, r, c, GEOM_AA);
    ugfx_draw_line(shell_surface(), cx + r - 1, cy + r - 1,
                   cx + r + r / 2, cy + r + r / 2, c, GEOM_AA);
}

// A SEARCH RESULT THAT IS NOT AN APP, laid out as an app row: a setting
// or a settings page (its folder's icon, where it lives under its name),
// a sum's answer (Calculator's icon, what Enter does), or the row that
// opens every matching setting in System Settings (a link, in the accent).
static void draw_result(struct ugfx_surface *s, const struct sm_layout *L,
                        const struct ss_item *it, int kind, const char *label,
                        int x, int y, int h, int right, uint32_t note_fg, uint32_t fg,
                        uint32_t ink_bg) {
    int ch = ugfx_char_h();
    int ix, iy, isz;
    app_icon_box(L, x, y, L->pane_w, h, &ix, &iy, &isz);
    int text_x = ix + isz + 12;
    if (kind == START_ROW_MORE) {
        ugfx_draw_string_elided(s, text_x, y + (h - ch) / 2, right - text_x, label,
                                fg == UTHEME_TEXT ? UTHEME_ACCENT : fg, ink_bg);
        return;
    }
    const struct uimg *ico = icon_get(kind == START_ROW_SUM ? "calculator" : start_search_icon(it),
                                      isz);
    if (ico) ugfx_blit_alpha(s, ix, y + (h - ico->h) / 2, ico->w, ico->h, ico->px, ico->w);
    const char *note = kind == START_ROW_SUM ? "Enter copies it, Ctrl+Enter opens Calculator"
                                             : start_search_crumb(it);
    int top = y + (h - 2 * ch - 4) / 2;
    ugfx_draw_string_elided(s, text_x, top, right - text_x, label, fg, ink_bg);
    ugfx_draw_string_elided(s, text_x, top + ch + 4, right - text_x, note, note_fg, ink_bg);
}

void start_menu_draw_submenus(struct ugfx_surface *s) {
    if (start_menu_is_column()) start_cascade_draw_submenus(s);
}

void start_menu_draw(int clear, uint32_t ground) {
    if (start_menu_is_column()) { start_cascade_draw(shell_surface(), clear, ground); return; }
    struct sm_layout L;
    layout(&L);
    struct ugfx_surface *s = shell_surface();
    int pr = sm_pill_inset();
    int ch = ugfx_char_h();

    // THE TOOLKIT'S CARD (ui/uui_popup.h): the header, the rail and the
    // footer on a step of chrome, the app column on the card's lighter
    // ground -- Kickoff's bands in this theme's roles.
    uint32_t edge = uui_popup_border(), fg = UTHEME_TEXT;
    uint32_t pane_bg = uui_popup_bg();
    uint32_t bg = ugfx_blend(pane_bg, UTHEME_CHROME, 128);
    uint32_t dim = ugfx_blend(fg, pane_bg, 110);
    // Hover comes from uui_state_bg(), derived from the row's OWN
    // colour, rather than a hand-picked tint (docs/gui-guidelines.md).
    uint32_t side_hover = uui_state_bg(bg, UUI_STATE_HOVER);
    uint32_t pane_hover = uui_state_bg(pane_bg, UUI_STATE_HOVER);
    // The click flash stays a deliberately DISTINCT warm colour, not a
    // ui_state derivation: it is not an interaction state, it is a
    // momentary confirmation that a row was chosen.
    uint32_t flash_bg = ugfx_rgb(230, 190, 90);
    uint32_t flash_fg = UTHEME_WHITE;
    uint32_t rule = ugfx_blend(edge, pane_bg, 96);

    // SQUARE, its corners the compositor's to round. The ground is the
    // compositor's too when it is glass (start_menu_ground()): left `clear`,
    // or MARKED, when text can only blend its edges against the tint.
    const struct ustyle_face *card = ustyle_face(USTYLE_MENU, UUI_STATE_REST);
    int fr = card ? ustyle_metric(USTYLE_M_MENU_FRAME, 1) : 1;   // opaque and framed, as the theme's menus are
    if (card) {
        ustyle_draw(s, card, 0, 0, L.w, L.h, bg);
    } else if (clear) {
        ugfx_fill_rect(s, 0, 0, L.w, L.h, ground);
    } else {
        ugfx_fill_rect(s, 0, 0, L.w, L.h, bg | WIN_GLASS_PX);
        ugfx_fill_rect(s, L.pane_x, L.main_y, L.w - 1 - L.pane_x, L.main_h, pane_bg | WIN_GLASS_PX);
    }
    if (!card) ugfx_draw_rect(s, 0, 0, L.w, L.h, edge);
    ugfx_fill_rect(s, L.x + fr, L.main_y, L.w - 2 * fr, 1, rule);
    ugfx_fill_rect(s, L.x + fr, L.main_y + L.main_h - 1, L.w - 2 * fr, 1, rule);
    if (L.side_w) ugfx_fill_rect(s, L.x + L.side_w, L.main_y, 1, L.main_h, rule);
    {
        // The version, quiet, where Kickoff puts the user's name.
        int fy = L.main_y + L.main_h;
        ugfx_draw_string_clipped(s, L.x + ch, fy + (L.foot_h - ch) / 2, L.w / 3,
                                 "SaunaOS " SAUNAOS_VERSION, dim, clear ? UGFX_TRANSPARENT : bg);
    }

    int apps = pane_visible(&L, 0);
    int total = L.cats + foot_count() + apps + 3;
    for (int i = 0; i < total; i++) {
        const char *label; int kind, x, y, w, h, selected;
        if (!row_rect(&L, apps, i, &label, &kind, &x, &y, &w, &h, &selected)) break;
        if (kind == START_ROW_DESC) continue;   // each app row draws its own

        if (kind == START_ROW_SEARCH) {
            // A field with the query in it, always focused -- there is
            // nothing else here that takes text, so a caret is drawn
            // unconditionally rather than following a focus that cannot
            // move. Windows 11's and Plasma's: rounded, an accent rule.
            int cr = pr + 2;
            const struct ustyle_face *field = ustyle_face(USTYLE_FIELD, UUI_STATE_REST);
            if (field) {
                ustyle_draw(s, field, x, y, w, h, UTHEME_WHITE);
            } else {
                uui_fill_round_rect(s, x, y, w, h, cr, UTHEME_OUTLINE);
                uui_fill_round_rect(s, x + 1, y + 1, w - 2, h - 2, cr - 1, UTHEME_WHITE);
                ugfx_fill_rect(s, x + cr, y + h - 2, w - 2 * cr, 2, UTHEME_ACCENT);
            }
            int mr = h / 5;
            draw_magnifier(x + 10 + mr, y + h / 2 - 1, mr, ugfx_blend(fg, UTHEME_WHITE, 80));
            search_place(&L);
            uui_textbox_draw(s, &g_search);
            continue;
        }

        if (kind == START_ROW_HEADER) {
            // A SECTION'S HEADING, not a control: quiet, on the row's lower
            // edge, so the row above it reads as the gap between sections.
            int tx = x + pr + 12;
            ugfx_draw_string_elided(s, tx, y + h - ch - 4, x + w - pr - tx, label, dim,
                                    clear ? UGFX_TRANSPARENT : pane_bg);
            continue;
        }

        int hot = 0;
        if (kind == START_ROW_CATEGORY) hot = (hover_token == TOK_CAT(i));
        else if (kind == START_ROW_ACTION) hot = (hover_token == TOK_ACTION(i - L.cats));
        else if (kind == START_ROW_SETTINGS) hot = (hover_token == TOK_SETTINGS);
        else hot = (hover_token == TOK_APP(i - L.cats - foot_count()));
        int on_pane = (kind == START_ROW_APP || kind >= START_ROW_HEADER);
        uint32_t row_bg = on_pane ? pane_bg : bg, row_fg = fg;

        // A ROW IS A PILL, inset from its column -- the card's. Footer and
        // header buttons are their own rects already.
        int px = x, pw = w;
        if (kind == START_ROW_CATEGORY || (on_pane && L.cols == 1)) { px = x + pr; pw = w - 2 * pr; }
        else if (on_pane) { px = x + 2; pw = w - 4; }   // a grid cell
        if (i == flash_row) {
            row_bg = flash_bg; row_fg = flash_fg;
            uui_fill_round_rect(s, px, y, pw, h, pr, row_bg);
        } else if (selected) {
            // SELECTION OUTRANKS HOVER -- the soft accent fill with its
            // 1px edge (docs/gui-guidelines.md), and a folder's accent
            // bar, Windows 11's navigation-pane mark.
            row_bg = UTHEME_SELECTION;
            row_fg = UTHEME_SELECTION_TEXT;
            int themed = uui_row_draw(s, px, y, pw, h, pane_bg, 1, 0);
            if (!themed) {
                uui_fill_round_rect(s, px, y, pw, h, pr, ugfx_blend(UTHEME_SELECTION, UTHEME_ACCENT, 110));
                uui_fill_round_rect(s, px + 1, y + 1, pw - 2, h - 2, pr - 1, row_bg);
            }
            if (kind == START_ROW_CATEGORY && !themed)
                uui_fill_round_rect(s, px + 2, y + h / 4, 3, h / 2, UUI_CAPSULE, UTHEME_ACCENT);
        } else if (hot) {
            row_bg = on_pane ? pane_hover : side_hover;
            uui_fill_round_rect(s, px, y, pw, h, pr, row_bg);
        }
        uint32_t row_dim = selected && i != flash_row ? utheme_on_selection(dim) : dim;
        uint32_t ink_bg = clear && (row_bg == bg || row_bg == pane_bg) ? UGFX_TRANSPARENT : row_bg;

        if (kind == START_ROW_SETTINGS) {
            const struct uimg *ico = icon_get("tb-gear", ch + 3);
            if (ico) ugfx_blit_alpha(s, x + (w - ico->w) / 2, y + (h - ico->h) / 2,
                                     ico->w, ico->h, ico->px, ico->w);
            continue;
        }
        if (kind == START_ROW_ACTION) {
            // A labelled footer button, Lock and Shut down with a glyph.
            int tx = x + ch;
            const char *glyph = action_icon(label);
            if (glyph) {
                const struct uimg *ico = icon_get(glyph, ch + 3);
                if (ico) ugfx_blit_alpha(s, tx, y + (h - ico->h) / 2, ico->w, ico->h, ico->px, ico->w);
                tx += ch + 9;
            }
            ugfx_draw_string_clipped(s, tx, y + (h - ch) / 2, x + w - tx, label, row_fg, ink_bg);
            continue;
        }

        if (kind == START_ROW_SETTING || kind == START_ROW_SUM || kind == START_ROW_MORE) {
            draw_result(s, &L, result_at(item_at(&L, i - L.cats - foot_count())), kind, label,
                        x, y, h, px + pw - 10, i == flash_row ? row_fg : row_dim, row_fg, ink_bg);
            continue;
        }

        if (kind == START_ROW_APP) {
            // TWO LINES: the name, and what the app IS under it -- the
            // Comment= the description strip used to show for one row at
            // a time. THE INDENT IS UNCONDITIONAL, the icon is not, so a
            // row with no artwork (Crash Test, on purpose) lines up.
            struct gui_app *a; int act;
            pane_row(item_at(&L, i - L.cats - foot_count()), &a, &act);
            int ix, iy, icon_sz;
            app_icon_box(&L, x, y, w, h, &ix, &iy, &icon_sz);
            const struct uimg *ico = a ? icon_get(a->icon_name, icon_sz) : 0;
            if (L.cols > 1) {
                // A GRID CELL: the icon, the name centred under it.
                if (ico) ugfx_blit_alpha(s, x + (w - ico->w) / 2, iy, ico->w, ico->h, ico->px, ico->w);
                int avail = pw - 8, lw = ugfx_text_width(label);
                int lx = px + 4 + (lw < avail ? (avail - lw) / 2 : 0);
                ugfx_draw_string_elided(s, lx, iy + icon_sz + 6, avail, label, row_fg, ink_bg);
                continue;
            }
            int text_x = ix + icon_sz + 12;
            int right = px + pw - 10;
            if (ico) ugfx_blit_alpha(s, ix, y + (h - ico->h) / 2, ico->w, ico->h, ico->px, ico->w);
            // A COMPACT row is the name alone; its description is the
            // tooltip's.
            const char *note = a && a->comment && (g_cfg.list == SM_LIST_DETAILED || query_len)
                               ? a->comment : "";
            if (note[0]) {
                int top = y + (h - 2 * ch - 4) / 2;
                ugfx_draw_string_elided(s, text_x, top, right - text_x, label, row_fg, ink_bg);
                ugfx_draw_string_elided(s, text_x, top + ch + 4, right - text_x, note,
                                        i == flash_row ? row_fg : ugfx_blend(row_fg, row_bg, 110), ink_bg);
            } else {
                ugfx_draw_string_elided(s, text_x, y + (h - ch) / 2, right - text_x, label,
                                        row_fg, ink_bg);
            }
            continue;
        }

        // A folder: its own icon, on the same terms -- the column is
        // booked whether or not the file exists, so a theme missing one
        // folder's artwork does not move the other labels.
        int fsz = SM_FOLDER_SZ(L.item_h);
        int text_x = px + 12 + fsz + 10;
        const struct uimg *fico = icon_get(folder_icon_at(i), fsz);
        if (fico)
            ugfx_blit_alpha(s, px + 12, y + (h - fico->h) / 2, fico->w, fico->h, fico->px, fico->w);
        // Elided, for the same reason the strip is -- and a row label
        // that ran past its column used to be drawn through the border
        // before it was even clipped.
        ugfx_draw_string_elided(s, text_x, y + (h - ch) / 2, px + pw - 8 - text_x,
                                label, row_fg, ink_bg);
    }

    // THE SCROLLBAR, an overlay over the rows' right end: a thin thumb
    // at rest, the shared uui_scrollbar's groove and thumb while the
    // pointer is on it or holds it -- so it says where you are without
    // costing the rows a gutter, and it can be dragged.
    int bx, by, bw, bh;
    if (sb_rect(&L, &bx, &by, &bw, &bh)) {
        int e = sb_amount();   // 0 thin .. SB_FULL wide, eased
        // The toolkit's overlay bar, which is this one's look moved there
        // so Notepad and the Markdown preview draw the same.
        uui_scrollbar_draw_overlay(s, bx, by, bw, bh, pane_lines(&L), L.pane_rows,
                                   sb_offset(&L), pane_bg, fg, e * 255 / SB_FULL,
                                   sb_drag ? UUI_SCROLLBAR_HELD : 0);
    }
}

// The ground start_menu_draw() marks, for the compositor to paint as glass.
void start_menu_ground(struct win_shell_ground *g) {
    if (start_menu_is_column()) { start_cascade_ground(g); return; }
    struct sm_layout L;
    layout(&L);
    uint32_t pane = uui_popup_bg();
    *g = (struct win_shell_ground){ L.pane_x, L.main_y, L.w - 1 - L.pane_x, L.main_h,
                                    ugfx_blend(pane, UTHEME_CHROME, 128), pane, 128, 0, g_cfg.menu };
}

// Every picture an opening can show, decoded before it: an icon met first in
// a frame is that frame's wait.
void start_menu_warm(void) {
    struct sm_layout L;
    read_settings();
    layout(&L);
    int ch = ugfx_char_h(), found = ch * 2 + 14;   // a search's row (layout())
    for (int i = 0; i < gui_app_visible_count(GUI_SHOW_STARTMENU); i++) {
        const char *icon = gui_app_visible_at(GUI_SHOW_STARTMENU, i)->icon_name;
        icon_get(icon, L.cols > 1 ? sm_grid_icon() : SM_ICON_SZ(L.app_h));
        icon_get(icon, SM_ICON_SZ(found));
    }
    for (int i = 0; i < L.cats; i++) {
        icon_get(folder_icon_at(i), SM_FOLDER_SZ(L.item_h));
        icon_get(folder_icon_at(i), SM_ICON_SZ(found));   // a setting's, by its category
    }
    for (int i = 0; i < start_action_count; i++)
        if (start_actions[i].icon) icon_get(start_actions[i].icon, ch + 3);
    icon_get("tb-gear", ch + 3);
    if (g_cfg.menu) start_cascade_warm();
}

// --- acting on a row ---------------------------------------------------

// The compositor runs it, records it and gives it the focus; this process's
// copy of the history hears of it here.
void start_menu_launch(const struct gui_app *a) {
    uapp_shell_row(WIN_SHELL_OPEN, gui_app_hash(a->app_id), 0, 0, 0, 0, 0);
    if (start_store_recent_on()) start_store_record_launch(a->app_id);
}

static void flash(int row) {
    flash_row = row;
    flash_until = sys_ticks() + START_MENU_FLASH_TICKS;
    redraw();
}

// Runs whatever row `n` is. Returns 1 when the menu should flash and
// close, 0 when it stays up (selecting a folder is not a commit).
static int activate(int n) {
    struct sm_layout L;
    layout(&L);
    int acts = foot_count();
    if (n < 0) return 0;
    if (n < L.cats) {
        sel_cat = n;
        sel_row = -1;
        scroll = 0;
        search_clear();
        redraw();
        return 0;
    }
    if (n < L.cats + acts) {
        start_actions[foot_action(n - L.cats)].on_select();
        return 1;   // the Leave page replaces Start
    }
    if (n < L.cats + acts + pane_visible(&L, 0)) {
        struct gui_app *a; int act;
        int item = item_at(&L, n - L.cats - acts);
        pane_row(item, &a, &act);
        if (a) start_menu_launch(a);
        else if (act >= 0) start_actions[act].on_select();
        else return query_len && start_search_open(result_at(item), query);
        return 1;
    }
    if (n == L.cats + acts + pane_visible(&L, 0) + 2) {
        // The header's settings button: System Settings, by its app id.
        for (int i = 0; i < gui_app_registry_count; i++)
            if (gui_app_registry[i].app_id && !k_strcmp(gui_app_registry[i].app_id, "settings")) {
                start_menu_launch(&gui_app_registry[i]);
                return 1;
            }
        return 0;
    }
    return 0;   // the search field: clicking it changes nothing, it is always focused
}

void start_menu_release(int mx, int my) {
    if (start_menu_open && start_menu_is_column()) start_cascade_release(mx, my);
}

int start_menu_handle_click(int mx, int my) {
    if (!start_menu_open) return 0;
    if (start_menu_is_column()) { start_cascade_press(mx, my); return 1; }

    // THE BAR TAKES ITS CLICK before the rows under its right end: the
    // thumb starts a drag, the groove pages toward the click and keeps
    // paging while the button is held (start_menu_update_press()).
    {
        struct sm_layout L;
        layout(&L);
        int bx, by, bw, bh;
        if (sb_rect(&L, &bx, &by, &bw, &bh) && uui_hit(bx, by, bw, bh, mx, my)) {
            int total = pane_lines(&L);
            enum uui_scrollbar_zone z = uui_scrollbar_hit(bx, by, bw, bh, total, L.pane_rows,
                                                          sb_offset(&L), mx, my, 0);
            if (z == UUI_SB_THUMB) {
                int ty, th;
                uui_scrollbar_thumb_rect(by, bh, total, L.pane_rows, sb_offset(&L), &ty, &th, bw, 0);
                sb_drag = 1;
                sb_grab = my - ty;
            } else if (z == UUI_SB_ABOVE || z == UUI_SB_BELOW) {
                sb_page = z == UUI_SB_ABOVE ? -1 : 1;
                sb_scroll_to(&L, scroll + sb_page * L.pane_rows);
                sb_next = sys_ticks() + SB_REPEAT_DELAY;
            } else if (z == UUI_SB_UP || z == UUI_SB_DOWN) {
                sb_scroll_to(&L, scroll + (z == UUI_SB_UP ? -1 : 1));
            }
            hover_token = TOK_SCROLLBAR;
            sb_set_wide(1);
            redraw();
            return 1;
        }
    }

    // THE FIELD: a click places the caret, and a drag from it selects
    // (start_menu_update_press()).
    if (start_menu_text_at(mx, my)) {
        struct sm_layout L;
        layout(&L);
        search_place(&L);
        uui_textbox_ops.press(&g_search, mx, my, 0);
        uui_caret_reset();
        g_search_drag = 1;
        redraw();
        return 1;
    }

    int n = row_at(mx, my);
    if (n < 0) {
        // Clicked elsewhere while the menu was open (the desktop, a
        // window) -- no row was selected, so there's nothing to flash.
        shell_close();
    } else if (activate(n)) {
        // The row's action already ran -- only closing is deferred, so
        // the click gets a brief visible flash instead of vanishing in
        // the same frame it landed. start_menu_update() closes it.
        flash(n);
    }
    redraw();
    return 1;
}

// --- the keyboard -----------------------------------------------------

// Mirror the field into `query`; 1 when the text changed.
static int search_sync(void) {
    const char *t = uui_textbox_text(&g_search);
    if (!k_strcmp(t, query)) return 0;
    k_strlcpy(query, t, sizeof query);
    query_len = (int)k_strlen(query);
    return 1;
}

static void search_clear(void) {
    uui_textbox_set_text(&g_search, "");
    query[0] = '\0';
    query_len = 0;
}

static void query_changed(void) {
    sel_row = step_selectable(0, 1);
    scroll = 0;             // a new list is read from its top
    redraw();
}

// BETWEEN THE COLUMN AND ITS SEARCH: another size in the same place, so the
// compositor puts it over the button again (shell_refit()).
static void find(int on) {
    g_find = on;
    hover_token = 0;
    shell_tip(0, 0, 0, 0, 0, 0);   // of a row of the list that is going
    search_clear();
    query_changed();
    sel_row = -1;
    if (on) start_cascade_closed();
    else start_cascade_opened(g_cfg.power == SM_POWER_ALL);
    shell_refit();
}

void start_menu_find(void) { find(1); }

// THE SELECTION STAYS where the arrows put it when it still takes one --
// the index can arrive mid-way through a person's arrowing.
void start_menu_refresh(void) {
    if (!start_menu_open) return;
    if (start_menu_is_column()) start_cascade_settings_read();
    if (query_len && (sel_row < 0 || !selectable(sel_row))) {
        int to = sel_row > 0 ? step_selectable(sel_row, -1) : -1;
        sel_row = to >= 0 ? to : step_selectable(0, 1);
    }
    redraw();
}

// KEEP THE SELECTION ON SCREEN. The arrows move a LIST index and the
// pane shows a window onto that list, so without this the highlight
// walks off the bottom and the keyboard appears to stop working while
// Enter goes on launching something invisible.
static void scroll_to_selection(const struct sm_layout *L) {
    if (sel_row < 0) return;
    int line = sel_row / L->cols;
    if (line < scroll) scroll = line;
    if (line >= scroll + L->pane_rows) scroll = line - L->pane_rows + 1;
    if (scroll < 0) scroll = 0;
}

int start_menu_key(int key, uint8_t mods) {
    if (!start_menu_open) return 0;
    if (start_menu_is_column()) {
        if (mods & (KEY_MOD_CTRL | KEY_MOD_ALT | KEY_MOD_ALTGR | KEY_MOD_SUPER)) return 0;
        if (start_cascade_key(key)) return 1;
        if (!IS_PRINTABLE_KEY(key)) return 1;   // Tab, Page Down, F5: nothing to do here
        find(1);                                // a letter: the search has it, below
    }
    struct sm_layout L;
    layout(&L);
    // THE FIELD'S OWN EDITING CHORDS: Ctrl+A/C/X/V and the word keys are
    // the text field's, as in every search box.
    if ((mods & KEY_MOD_CTRL) && !(mods & (KEY_MOD_ALT | KEY_MOD_SUPER))) {
        // CTRL+ENTER ON A SUM opens Calculator; Enter alone copies the answer.
        const struct ss_item *on = query_len && sel_row >= 0 ? result_at(sel_row) : 0;
        if ((key == '\n' || key == '\r') && on && on->kind == SS_SUM) {
            struct gui_app *c = gui_app_by_id(GUI_SHOW_STARTMENU, "calculator");
            if (c) start_menu_launch(c);
            shell_close();
            redraw();
            return 1;
        }
        int k = key >= 'A' && key <= 'Z' ? key + 32 : key;
        if (k == 'a' || k == 'c' || k == 'x' || k == 'v' || k == 0x01 || k == 0x03 ||
            k == 0x18 || k == 0x16 || k == '\b' || k == KEY_DELETE || k == KEY_ARROW_LEFT || k == KEY_ARROW_RIGHT) {
            search_place(&L);
            uui_textbox_key_mods(&g_search, key, mods);
            uui_caret_reset();
            if (search_sync()) query_changed();
            redraw();
            return 1;
        }
    }
    // A BOUND SHORTCUT IS NEVER SHADOWED BY AN OPEN MENU: anything else
    // held with a modifier falls through to wm_shortcut.c and to Alt+F4.
    if (mods & (KEY_MOD_CTRL | KEY_MOD_ALT | KEY_MOD_ALTGR | KEY_MOD_SUPER)) return 0;

    int rows = pane_count();

    switch (key) {
    case 0x1B: // Esc clears the query first and closes only then --
               // one level at a time, as docs/gui-guidelines.md says.
        if (query_len) {
            search_clear();
            query_changed();
            redraw();
        } else if (g_cfg.menu) {
            find(0);
        } else {
            shell_close();
        }
        return 1;
    case '\n':
    case '\r':
        if (rows > 0) {
            // activate() takes a SCREEN row and sel_row is a LIST index:
            // bring the selection into view, then subtract the scroll.
            scroll_to_selection(&L);
            int first = 0;
            pane_visible(&L, &first);
            int row = sel_row >= 0 ? sel_row : step_selectable(first, 1);
            if (row < 0) return 1;   // nothing here takes Enter
            int n = L.cats + foot_count() + (row - first);
            if (activate(n)) flash(n);
            redraw();
        }
        return 1;
    case KEY_ARROW_DOWN:
        if (L.cols > 1) {
            // A GRID moves a line down, stopping at the last cell -- the
            // wrap a list makes would jump columns.
            if (rows > 0) sel_row = sel_row < 0 ? 0
                                  : sel_row + L.cols < rows ? sel_row + L.cols : sel_row;
        } else if (rows > 0) {
            int to = step_selectable(sel_row + 1, 1);
            sel_row = to >= 0 ? to : step_selectable(0, 1);
        }
        scroll_to_selection(&L);
        redraw();
        return 1;
    case KEY_ARROW_UP:
        // A grid's top line goes back to NO selection, where Left and
        // Right move between folders again.
        if (L.cols > 1) sel_row = sel_row - L.cols >= 0 ? sel_row - L.cols : -1;
        else if (rows > 0) {
            int to = sel_row > 0 ? step_selectable(sel_row - 1, -1) : -1;
            sel_row = to >= 0 ? to : step_selectable(rows - 1, -1);
        }
        scroll_to_selection(&L);
        redraw();
        return 1;
    // A PAGE IS THE PANE, which is what makes Page Down land where the
    // eye already is rather than at some fixed count of rows.
    case KEY_PAGE_DOWN:
    case KEY_PAGE_UP: {
        if (rows <= 0) return 1;
        int step = (L.pane_rows > 1 ? L.pane_rows - 1 : 1) * L.cols;
        sel_row = (sel_row < 0 ? 0 : sel_row) +
                  (key == KEY_PAGE_DOWN ? step : -step);
        if (sel_row < 0) sel_row = 0;
        if (sel_row >= rows) sel_row = rows - 1;
        if (!selectable(sel_row)) {
            int dir = key == KEY_PAGE_DOWN ? 1 : -1;
            int to = step_selectable(sel_row, dir);
            sel_row = to >= 0 ? to : step_selectable(sel_row, -dir);
        }
        scroll_to_selection(&L);
        redraw();
        return 1;
    }
    case KEY_HOME:
    case KEY_END:
        if (query_len) break;   // the caret's, while there is text
        if (rows > 0) sel_row = (key == KEY_HOME) ? 0 : rows - 1;
        scroll_to_selection(&L);
        redraw();
        return 1;
    case KEY_ARROW_LEFT:
    case KEY_ARROW_RIGHT:
        // FOLDERS, not panes: there is no second focusable thing here,
        // so left/right is the cheapest way to reach every folder
        // without a focus model. Inert while searching, where the
        // results span every folder.
        if (query_len) break;   // the caret's, while there is text
        if (L.cols > 1 && sel_row >= 0) {
            // In a grid with a cell selected, the cells' -- a folder is
            // one Up away.
            int to = sel_row + (key == KEY_ARROW_RIGHT ? 1 : -1);
            if (to >= 0 && to < rows) sel_row = to;
            scroll_to_selection(&L);
            redraw();
            return 1;
        }
        if (L.cats > 0) {
            sel_cat += (key == KEY_ARROW_RIGHT) ? 1 : -1;
            if (sel_cat < 0) sel_cat = L.cats - 1;
            if (sel_cat >= L.cats) sel_cat = 0;
            sel_row = -1;
            scroll = 0;   // a different folder is read from its top
            redraw();
        }
        return 1;
    default:
        break;
    }

    // EVERYTHING ELSE IS THE FIELD'S: typing, Backspace, Delete, the
    // caret's moves and Shift+arrow selection -- uui_edit's keymap.
    search_place(&L);
    if (!uui_textbox_key_mods(&g_search, key, mods)) return 0;
    uui_caret_reset();
    if (search_sync()) query_changed();
    redraw();
    return 1;
}

void start_menu_update(void) {
    if (start_menu_open && start_menu_is_column()) { start_cascade_update(); return; }
    if (start_menu_open && hover_cat >= 0 && sys_monotonic_ns() >= hover_cat_ns) {
        int f = hover_cat;
        hover_cat = -1;
        activate(f);   // a folder: selects it, and the menu stays up
    }
    // THE SCROLLBAR'S TWEEN: a shrink whose linger has run out starts
    // now, and every frame of a widening or a shrink repaints the card.
    if (start_menu_open && sb_collapse_ns && sb_now() >= sb_collapse_ns) {
        sb_collapse_ns = 0;
        sb_want = 0;
        utween_retarget(&sb_tw, 0, uui_anim_ms(SB_GROW_MS), sb_now());
    }
    // READ HERE, not only where the bar is drawn: a tween ends by being read
    // past its end, and a folder that fits has no bar -- Start then redrew as
    // fast as it could for as long as it was open.
    if (start_menu_animating()) {
        redraw();
        sb_amount();
    }

    if (flash_row < 0) return;
    if (sys_ticks() >= flash_until) {
        // THROUGH start_menu_close(), not by clearing the flag here.
        // Three paths closed this menu and two of them did it inline,
        // so anything the close has to tidy up was done in one of them
        // and forgotten in the others -- measured: a launch left the
        // hover TOOLTIP on screen over a menu that had gone.
        flash_row = -1;
        shell_close();
    }
}

// The overlay's press op, every tick: a thumb drag follows the pointer,
// and a held groove click repeats its page while the thumb has not yet
// reached the pointer -- a press is a gesture, not an edge.
void start_menu_update_press(int mx, int my, uint8_t buttons) {
    if (start_menu_open && start_menu_is_column()) { start_cascade_hover(mx, my); return; }
    if (start_menu_open && g_search_drag) {
        if (!(buttons & 0x1)) { g_search_drag = 0; return; }
        uui_textbox_ops.motion(&g_search, mx, my, buttons);
        redraw();
        return;
    }
    if (!start_menu_open || (!sb_drag && !sb_page)) return;
    struct sm_layout L;
    layout(&L);
    int bx, by, bw, bh;
    if (!(buttons & 0x1) || !sb_rect(&L, &bx, &by, &bw, &bh)) {
        sb_drag = 0;
        sb_page = 0;
        if (!uui_hit(bx, by, bw, bh, mx, my)) { hover_token = 0; sb_set_wide(0); }
        redraw();
        return;
    }
    int total = pane_lines(&L);
    if (sb_drag) {
        int off = uui_scrollbar_offset_for_drag(by, bh, total, L.pane_rows, my, sb_grab, bw, 0);
        sb_scroll_to(&L, sb_max_first(&L) - off);
        return;
    }
    (void)mx;
    if (sys_ticks() < sb_next) return;
    enum uui_scrollbar_zone z = uui_scrollbar_hit(bx, by, bw, bh, total, L.pane_rows,
                                                  sb_offset(&L), bx + bw / 2, my, 0);
    if ((sb_page < 0 && z != UUI_SB_ABOVE) || (sb_page > 0 && z != UUI_SB_BELOW)) return;
    sb_scroll_to(&L, scroll + sb_page * L.pane_rows);
    sb_next = sys_ticks() + SB_REPEAT_EVERY;
}

int start_menu_scrollbar(int *x, int *y, int *w, int *h, int *thumb_y, int *thumb_h, int *wide) {
    if (!start_menu_open || start_menu_is_column()) return 0;
    struct sm_layout L;
    layout(&L);
    if (!sb_rect(&L, x, y, w, h)) return 0;
    uui_scrollbar_thumb_rect(*y, *h, pane_lines(&L), L.pane_rows, sb_offset(&L), thumb_y, thumb_h, *w, 0);
    *wide = sb_want;
    return 1;
}

int start_menu_scrollbar_grow(void) { return start_menu_open ? sb_amount() : 0; }

// Milliseconds until something here happens with no event to say so -- a
// flash ends, a rested-on folder opens, the bar's tween or its repeat -- or -1.
int start_menu_next_ms(void) {
    if (!start_menu_open) return -1;
    if (start_menu_is_column()) return start_cascade_next_ms();
    int w = -1;
    uint64_t ns = sys_monotonic_ns(), t = sys_ticks();
#define SOONER(ms) do { int m_ = (int)(ms); if (w < 0 || m_ < w) w = m_ < 1 ? 1 : m_; } while (0)
    if (hover_cat >= 0) SOONER(hover_cat_ns > ns ? (hover_cat_ns - ns + 999999) / 1000000 : 1);
    if (flash_row >= 0) SOONER(flash_until > t ? (flash_until - t) * 10 : 1);
    if (utween_active(&sb_tw)) SOONER(UUI_ANIM_FRAME_MS);
    else if (sb_collapse_ns) SOONER(sb_collapse_ns > ns ? (sb_collapse_ns - ns + 999999) / 1000000 : 1);
    if (sb_page) SOONER(sb_next > t ? (sb_next - t) * 10 : 1);
#undef SOONER
    return w;
}
