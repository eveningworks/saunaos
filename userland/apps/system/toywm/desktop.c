// See desktop.h for the design writeup.
#include "apps/system/toywm/wm_watch.h" // desktop_poll_config()'s change counter
#include "desktop.h"
#include "base/usetting.h" // the MERGED registry: these settings are declared, not registered
#include "start_store.h"
#include "wm_internal.h"
#include "wm_spawn.h"   // the desktop's verbs start off the frame
#include "context_menu.h"
#include "ui/uui.h"
#include "ui/utheme.h"
#include "base/rubberband.h"
#include "base/upath.h"     // upath_join -- every path here is sized to fit
#include "build_date.h" // GENERATED, and included ONLY here -- see gen_version.sh
#include "kapi.h"
#include "rt/sys.h"
#include "apps/system/toywm/wm_rawin.h"
#include "base/icon_grid.h"
#include <stdio.h>
#include "apps/system/toywm/wm_conf.h"
#include "media/icon_cache.h"
#include "base/ufiletype.h"  // a file's icon, by its type
#include "base/uopen.h"      // what a launcher opens, for a file dropped on it
#include "media/uthumb.h"     // thumbnails: made by /bin/thumb, only READ here
#include "caltime.h"         // cal_rtc_to_epoch(), for a file's age
#include "crash_notice.h"   // the Undo card
#include "apps/system/toywm/wm_log.h"
#include "media/uimg.h"
#include "ui/ulivewall.h" // ulivewall_colour() -- the plain colours
#include "wm_background.h"   // a live frame, drawn where the picture would be
#include "ui/uui_image.h"
#include "ui/uui_label.h"  // uui_label_wrap_next() -- the caption's wrap
#include "media/uclip.h"      // the desktop's Copy/Cut/Paste ride the system clipboard
#include "base/udirs.h"      // where the desktop folder is
#include "ui/uui_verbs.h"   // each verb's icon and colour, shared with the File Manager
#include "confirm_dialog.h" // Delete asks first
#include "wm_dnd.h"         // a file icon dragged onto a window
#include "base/udclick.h"    // the double-click time
#include "base/ufolderopts.h" // the File Manager's options, which the desktop follows
#include "base/ufiletype.h"
#include "base/utrash.h"       // the bin's limits, kept by `trash expire`
#include "base/uworker.h"      // the wallpaper's decode, off the frame
#include "base/uwallpaper.h"   // which of a picture's sizes fits the screen
#include "base/ucomponent.h"   // the GPL switch: a launcher it hides
#include "base/uappentry.h"    // a launcher's program, for it
#include "kpath.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>   // strdup -- heap paths
#include <errno.h>
#include "base/ulistdir.h"   // the desktop folder, however many files
#include "base/uargbatch.h"  // a long path list split across spawns

// THE ICON SIZE IS A SETTING (`desktop.icon_size`, small|medium|large ->
// 32/48/64 px), read on the same generation poll as the wallpaper; the
// column pitch stays font-derived. Labels get TWO lines under the icon
// (DESKTOP_LABEL_LINES), word-wrapped and centred, the second cut with
// ".." when there is more -- KDE's and Windows' default.
#define DESKTOP_ICON_X 16
#define DESKTOP_ICON_START_Y 16
#define DESKTOP_LABEL_LINES 2
static int g_icon_px = 48;
// The icon under the pointer, or -1 -- a glass wash fainter than the
// selection's (Windows 11's and Plasma's desktop hover). Reset on reload:
// it is a registry index, like the selection.
static int g_hover = -1;
static int g_rename = -1;   // the icon whose caption is being edited, or -1 (rename in place, below)
static void draw_rename(void);
static char g_icon_size[16];   // the setting's word, to notice a change
static int icon_px(void) { return ugfx_px(g_icon_px); }   // the setting is at 100%
static int label_line_h(void) { return ugfx_char_h() + 1; }
static int label_h(void) { return DESKTOP_LABEL_LINES * label_line_h(); }
static int row_h(void) { return icon_px() + 4 + label_h() + 10; } // icon + gap + label + gap to the next row
// Column pitch, in CHARACTERS of the active font -- see icon_col_w().
// 13 is "Control Panel"/"Task Manager", the longest labels that should
// never be truncated; anything longer (the "(ring 3)" launchers) is cut
// with a ".." marker rather than widening every column to fit it.
#define DESKTOP_ICON_LABEL_CHARS 13
// Where each icon was put, and the undo card's one-time note: the PERSON's
// (users D3b2a), so the bare name -- ~/.config/desktop.conf over /etc's,
// base/uconf.h -- and never /etc, which is root's.
#define DESKTOP_CONF_PATH "desktop.conf"
// THE DESKTOP FOLDER IS THE DESKTOP. Every icon is an entry of this
// directory, in name order with directories first -- KDE's Folder View
// and the Windows desktop, a folder with the shortcuts in it. A
// `.desktop` file here is a LAUNCHER: drawn with its Name= and Icon=,
// opened as the app it names (g_launch[i], parsed by reload_run()).
// The application database (/usr/wm/applications) feeds the Start menu
// and the Open > submenu, never an icon. Read on the same generation
// poll as the wallpaper; a change re-derives the grid.
// The known folder (base/udirs.h): /home/user/Desktop unless moved.
#define DESKTOP_DIR udir_path(UDIR_DESKTOP)
// EVERY PER-ITEM ARRAY BELOW is indexed by the item and `g_item_cap` long,
// grown together by items_reserve() -- so a desktop holds however many
// files its folder does. Each grows by realloc, so NOTHING KEEPS A
// POINTER into one across a reload; an index is what is kept.
static struct ulist_entry *g_files;
static struct gui_app_entry *g_launch;   // name NULL: a plain file
static int g_file_count, g_item_cap;
// The plain background, shown when there is no wallpaper and behind a
// letterboxed one.
#define DESKTOP_BG ugfx_rgb(24, 60, 90)
// Where wallpapers live, and what a machine shows when the setting
// cannot be read at all (the registry's own default is the one that
// normally answers -- see wallpaper_reload()).
#define WALLPAPER_DIR     "/usr/share/wallpapers"
#define WALLPAPER_DEFAULT "lakeside"

// Selection AND the in-progress band, both owned by the shared module
// (base/rubberband.h) rather than by this file. That is what lets a
// future ring-3 file manager get identical behaviour from the identical
// source rather than a second implementation -- and it is why the rules
// (a shrinking band deselects, Ctrl adds, a plain click on empty space
// clears) are KTESTed with no desktop involved at all.
static struct rubberband sel;
// A path here is a HEAP string sized to it (base/upath.h): a desktop
// item's name runs to 255 bytes, so a fixed budget would act on a cut
// path. A list of them is freed with paths_free().
typedef char *desk_path;
static void item_activate(int i);
static void reflow_overflow(void);
static int selected_paths(desk_path *paths, int cap);
static int add_selection(struct uclip *c, int icon, void (*begin)(struct uclip *));

// The band's rect as it was last DRAWN, so a motion can damage the union
// of where it was and where it now is. Same bookkeeping-at-the-point-of-
// drawing rule as wm_render.c's prev_cursor_* -- a band that damages
// only its new rect leaves its old outline on screen.
static int band_drawn = 0;
static int band_x, band_y, band_w, band_h;
static int last_click_index = -1;
static uint64_t last_click_tick = 0;
// Single-click mode: the press armed an open on release, and the last
// icon opened that way (so the second click of a double opens nothing).
static int g_click_opens;
static int g_opened_index = -1;
static uint64_t g_opened_tick;

// Per-icon grid position, indexed the same as g_files[] --
// see desktop.h's top comment. Loaded from DESKTOP_CONF_PATH (or
// defaulted) on first use by desktop_load_positions().
static int *icon_col;
static int *icon_row;
// THE SAVED CELL OF AN ICON SHOWN ELSEWHERE (reflow_overflow), -1 for
// one shown where it was saved. Counted as TAKEN, or a new icon placed
// meanwhile takes and saves it, and the next reload stacks the two.
static int *home_col;
static int *home_row;
static int positions_loaded = 0;

// The active icon drag, if any -- armed by desktop_handle_click() on
// mouse-down over an icon, driven by desktop_update_drag() each tick,
// ended on mouse-up. drag_px/drag_py are the dragged icon's live pixel
// position while drag.active (desktop_draw_icons() reads them instead of the
// icon's cell position); see ui_icon_grid.h for the reusable geometry/
// session this is built on.
static struct icon_drag drag = { .active = 0, .index = -1 };
static int drag_px, drag_py;

// GROUP DRAG: when the grabbed icon is part of a multi-selection, every
// selected icon moves together by the same delta and commits as a group
// -- as on Windows and GNOME, where dragging any one of a marquee'd set
// drags the whole set. `drag.index` is still the grabbed "primary"; the
// rest follow it.
//
// drag_start_col/row remember each icon's cell at grab time, so the live
// preview and the drop both offset from where the group STARTED rather
// than from wherever a member has been shoved to mid-drag. drag_origin_*
// is the primary's pixel position at grab, used to tell a real drag from
// a plain click (which collapses the selection to just the primary, the
// only way to single out one icon from a group by clicking it).
static int group_drag = 0;
static int drag_moved = 0;
static int drag_origin_px, drag_origin_py;
static int *drag_start_col;
static int *drag_start_row;

// A drag resting ON an icon (desktop_drop_hover()): which one, what a
// release there does, and what the drag's label says meanwhile.
enum { DROP_NONE, DROP_MOVE, DROP_COPY, DROP_OPEN, DROP_CANT, DROP_BIN };
static int g_drop_on = -1;
static int g_drop_verb = DROP_NONE;
static char g_drop_label[96];
static int item_is_bin(int i);
static int drop_desktop_drag(void);
static int g_bin_full;          // the Recycle Bin's picture: anything in it
static void damage_icon_hl(int i);

// THUMBNAILS, by item: a picture's or a video's own, and up to two of
// the pictures inside a folder. Loaded on the poll, never while drawing,
// and ONLY from the cache: /bin/thumb makes them (media/uthumb.h says why
// the compositor never decodes someone else's file).
#define DESKTOP_PEEKS 2
static struct uimg *g_thumb;
static struct uimg (*g_peek)[DESKTOP_PEEKS];
static uint8_t *g_thumb_asked;   // /bin/thumb already asked about it
// When each item last changed: a file still being copied grows a block at
// a time, and asking at every step ran /bin/thumb once per block. An item
// is asked about only once it has kept still for THUMB_SETTLE_TICKS.
static uint64_t *g_thumb_changed;
static uint64_t g_thumb_due;     // a refresh owed then, for what was too fresh; 0 none
#define THUMB_SETTLE_TICKS 100   // a second
static uint32_t g_files_epoch;   // moves when the list or the icon size does
static void thumbs_reset(void);
static void thumbs_refresh(void);
static void thumbs_poll(void);
static void thumb_forget(int i);
// A new item opens straight into rename once it is listed (Explorer's
// rule): its name waits here until the folder poll brings it in.
static char g_rename_pending[64];
static void begin_rename(int i);
static void spawn_argv(char *const *argv);

// Room for `n` items in every per-item array, the new entries zeroed and
// placed nowhere (-1); 0 when there is no memory, the arrays as they were
// up to the old capacity.
#define ITEMS_GROW(arr) do {                                                  \
        void *n_ = realloc((arr), (size_t)cap * sizeof *(arr));               \
        if (!n_) return 0;                                                    \
        (arr) = n_;                                                           \
        k_memset((arr) + g_item_cap, 0, (size_t)(cap - g_item_cap) * sizeof *(arr)); \
    } while (0)
static int items_reserve(int n) {
    if (n <= g_item_cap) return 1;
    int cap = g_item_cap ? g_item_cap : 32;
    while (cap < n) cap *= 2;
    ITEMS_GROW(g_files);
    ITEMS_GROW(g_launch);
    ITEMS_GROW(icon_col);
    ITEMS_GROW(icon_row);
    ITEMS_GROW(home_col);
    ITEMS_GROW(home_row);
    ITEMS_GROW(drag_start_col);
    ITEMS_GROW(drag_start_row);
    ITEMS_GROW(g_thumb);
    ITEMS_GROW(g_peek);
    ITEMS_GROW(g_thumb_asked);
    ITEMS_GROW(g_thumb_changed);
    for (int i = g_item_cap; i < cap; i++)
        icon_col[i] = icon_row[i] = home_col[i] = home_row[i] = -1;
    g_item_cap = cap;
    return 1;
}
#undef ITEMS_GROW

// The grid geometry, recomputed live (cheap -- a handful of registry
// entries) rather than cached, same "derive fresh, don't persist a
// stale answer" idiom wm_input.c's title-bar hover uses.
//
// Column width: wide enough for a DESKTOP_ICON_LABEL_CHARS label at the
// active font, never narrower than the icon box itself.
//
// It is a FIXED pitch, NOT sized to the longest label actually present.
// An earlier version did that (label_w-driven cell_w) and it meant a
// single long name anywhere in the registry widened EVERY column, even
// ones nowhere near it -- measured against a real 2-column layout, a
// ~144px pitch driven solely by "Task Manager" in column 0 row 2, while
// the row-0 icons that were actually adjacent needed ~94px. A fixed
// pitch is the standard real-desktop tradeoff (Windows/GNOME both do
// it), and it is what desktop_draw_icons() clips labels against.
//
// The value used to be DESKTOP_ICON_ROW_H -- square 76px cells. That
// was survivable only while the desktop was one column deep: a long
// label ran off to the right over empty background and stayed readable,
// which desktop_draw_icons()'s comment recorded as an accepted quirk. Adding
// a second column ended that -- the overflow landed on the neighbouring
// column's labels and both became unreadable. Clipping alone was not
// the fix either: at 76px only ~7 characters fit, turning "Control
// Panel" and "Calculator" into "Contr.." and "Calcu..". So the pitch
// widened to fit a real label, and clipping handles what still doesn't.
// **RESERVED IN A REPRESENTATIVE GLYPH, NOT THE WIDEST ONE.**
// `ugfx_char_w()` is the widest advance in the face: the same number as
// every other advance on a monospace face, and nearly twice the average
// on a proportional one. Thirteen of it took the column from 112px to
// 190px the day the interface face became Liberation Sans, and the
// selection highlight -- which is a column wide -- went with it.
//
// `advance('n')` keeps the column at the 112px it has always been,
// which is what the captions were sized against: "System Settings"
// measures ~105px and fits, a longer name still wraps to the second
// line. A column is a PITCH for text nobody has seen yet, so it wants
// the width of ordinary text rather than of the one widest glyph.
static int icon_col_w(void) {
    int per = ugfx_char_advance('n');
    if (per <= 0) per = ugfx_char_w();
    int w = DESKTOP_ICON_LABEL_CHARS * per + 8;
    return w < icon_px() + 8 ? icon_px() + 8 : w;
}

static int usable_h(void) { return (screen_h - taskbar_h) - DESKTOP_ICON_START_Y; }
static int usable_w(void) { return screen_w - 2 * DESKTOP_ICON_X; }

// Rows that fit above the taskbar at the current size -- what the
// default layout wraps at, what a drop is clamped to, and what a reflow
// after a size change keeps every icon within.
static int rows_that_fit(void) {
    int per_col = usable_h() / row_h();
    return per_col < 1 ? 1 : per_col;
}

// THE PITCH IS STRETCHED to share out what whole columns and rows leave
// over, KDE Plasma's folder view's extra spacing: a fixed pitch put all
// of it past the last column, a gap on the right up to a column wide.
// The COUNTS are the natural pitch's, so a saved col,row means the same
// cell at a given size; the content keeps its natural size, centred in
// the column (cell_pad()) and at the top of the row.
static struct icon_grid current_grid(void) {
    struct icon_grid g;
    g.origin_x = DESKTOP_ICON_X;
    g.origin_y = DESKTOP_ICON_START_Y;
    g.cols = usable_w() / icon_col_w();
    if (g.cols < 1) g.cols = 1;
    g.cell_w = usable_w() / g.cols;
    if (g.cell_w < icon_col_w()) g.cell_w = icon_col_w();
    g.cell_h = usable_h() / rows_that_fit();
    if (g.cell_h < row_h()) g.cell_h = row_h();
    return g;
}

// How far the natural column sits inside a stretched cell -- added to
// everything measured from a cell's left: the icon, its label, its
// highlight and the rename box.
static int cell_pad(void) { return (current_grid().cell_w - icon_col_w()) / 2; }

// The icon is CENTRED in its column (every desktop's arrangement); the
// cell's own x stays the column's left edge, which is what the grid,
// the drag and the saved positions speak.
static int icon_dx(void) { return (icon_col_w() - icon_px()) / 2 + cell_pad(); }

// Formats "col,row" into `out` (at least 12 bytes) -- no snprintf in
// this freestanding build, so a small local decimal formatter, same
// "stays local, not shared kernel-wide surface for one caller"
// reasoning as tz.c's tz_format_int(). col/row are always >= 0 here
// (icon_grid_nearest_cell() clamps), so no sign handling needed.
static void format_pos(char *out, int col, int row) {
    int n = 0;
    int vals[2] = { col, row };
    for (int v_i = 0; v_i < 2; v_i++) {
        int v = vals[v_i];
        if (v == 0) {
            out[n++] = '0';
        } else {
            char digits[12];
            int dn = 0;
            while (v > 0) { digits[dn++] = (char)('0' + v % 10); v /= 10; }
            while (dn > 0) out[n++] = digits[--dn];
        }
        if (v_i == 0) out[n++] = ',';
    }
    out[n] = '\0';
}

// --- the item space: the folder's entries -------------------------------
static int item_count(void) { return g_file_count; }
static int item_is_launcher(int i) { return g_launch[i].name != 0; }
static int item_is_dir(int i) { return g_files[i].is_dir; }
static const char *item_name(int i) {
    return item_is_launcher(i) ? g_launch[i].name : g_files[i].name;
}
// The Icons group's other settings (data/etc/settings.d/desktop.*).
enum { SORT_NAME, SORT_TYPE, SORT_SIZE, SORT_DATE };
static int g_sort_by = SORT_NAME;
static int g_auto_arrange;       // icons packed in sort order, no free cells
static int g_show_icons = 1;     // off: the wallpaper bare, nothing to hit
static int g_show_trash = 1;     // desktop.show_trash: the Recycle Bin's icon
static int item_visible(int i) {
    return g_show_icons && i >= 0 && i < item_count() && (g_show_trash || !item_is_bin(i));
}
// The File Manager's Folder Options -- single click, thumbnails and their
// size cap, hidden files, extensions, asking before a delete.
static struct ufolderopts g_fo;
// The caption: a launcher's Name=, else the file's name as the File
// Manager shows it. A ring of buffers, as a caller may hold two.
static const char *item_label(int i) {
    static char ring[4][sizeof g_files[0].name];
    static int next;
    if (item_is_launcher(i)) return g_launch[i].name;
    char *out = ring[next++ & 3];
    ufiletype_display_name(g_files[i].name, item_is_dir(i), !g_fo.extensions, out, (int)sizeof ring[0]);
    return out;
}
// The saved-position key is the FILENAME, so a launcher keeps its cell
// whatever its Name= says (the "file:" prefix is what older configs
// keyed files by, kept so their cells survive).
// A heap string to free(); NULL with no memory (a NULL key reads and
// writes nothing).
static char *item_key(int i) {
    char *key = 0;
    return asprintf(&key, "file:%s", g_files[i].name) < 0 ? 0 : key;
}
// Item `i`'s path, to free(); NULL (logged) with no memory for it.
static char *item_path(int i) {
    char *p = upath_join(DESKTOP_DIR, g_files[i].name);
    if (!p) wm_logf("desktop: no memory for the path of %s", g_files[i].name);
    return p;
}
static void paths_free(desk_path *p, int n) {
    for (int i = 0; p && i < n; i++) free(p[i]);
    free(p);
}
static int is_desktop_file(const char *name) {
    size_t n = k_strlen(name);
    return n > 8 && k_strcmp(name + n - 8, ".desktop") == 0;
}
// ---- the folder, listed on the worker ----------------------------------
//
// THE LISTING AND EVERY LAUNCHER'S PARSE ARE THE WORKER'S (base/uworker.h):
// a folder read and a file read per launcher, each able to wait out the
// volume's lock. The frame asks (ask_reload()) and installs the answer on a
// later frame (reload_poll()) -- never under a drag or a band, whose
// selection indexes the list it would replace. Only the first listing, at
// start, is read where it is asked.
struct reload_job {
    struct uworker_job job;        // first: the worker hands this pointer back
    int hidden;                    // in: list dot-files (Folder Options)
    struct ulist_entry *fresh;     // out: sorted, filtered; NULL on n < 0
    struct gui_app_entry *launch;  // out: parsed, one per entry (name NULL: no launcher)
    int n, err;
};
static struct reload_job g_rl;
static int g_rl_again;   // asked while the job ran: ask once more after it
static int g_rl_flags;   // RL_* for the answer in flight
#define RL_ENTRIES 1     // names changed: reset what indexed them
#define RL_PARSE   2     // install every launcher, names changed or not

static void reload_run(struct uworker_job *j) {
    struct reload_job *r = (struct reload_job *)j;
    struct ulist_entry *fresh = 0;
    r->fresh = 0;
    r->launch = 0;
    int n = ulistdir(DESKTOP_DIR, &fresh);
    r->err = n < 0 ? errno : 0;
    if (n < 0) { r->n = n; return; }
    if (!r->hidden) {   // a dot-file is listed only when the File Manager would list it
        int kept = 0;
        for (int i = 0; i < n; i++) if (fresh[i].name[0] != '.') fresh[kept++] = fresh[i];
        n = kept;
    }
    // THE GPL SWITCH (software.show_gpl): a launcher whose program lies in
    // a GPL-licensed optional component is not listed while it is off --
    // the Start menu's rule (gui_apps.c), for a launcher copied out here.
    static struct ucomponent_view view;   // the worker's alone
    ucomponent_view_load(&view);
    if (view.hiding) {
        int kept = 0;
        for (int i = 0; i < n; i++) {
            struct uappentry e;
            char *path = !fresh[i].is_dir && is_desktop_file(fresh[i].name)
                       ? upath_join(DESKTOP_DIR, fresh[i].name) : 0;
            int got = path && uappentry_read(path, &e);
            int hides = got && ucomponent_view_hides(&view, e.exec);
            if (got) uappentry_free(&e);
            free(path);
            if (hides) continue;
            fresh[kept++] = fresh[i];
        }
        n = kept;
    }
    ucomponent_view_free(&view);
    // Directories first, then by name -- the File Manager's order.
    for (int i = 1; i < n; i++) {
        struct ulist_entry t = fresh[i];
        int j = i - 1;
        while (j >= 0 && (( !fresh[j].is_dir && t.is_dir) ||
                          (fresh[j].is_dir == t.is_dir && k_strcmp(fresh[j].name, t.name) > 0))) {
            fresh[j + 1] = fresh[j];
            j--;
        }
        fresh[j + 1] = t;
    }
    struct gui_app_entry *launch = calloc(n > 0 ? (size_t)n : 1, sizeof *launch);
    if (!launch) { free(fresh); r->n = -1; r->err = ENOMEM; return; }
    for (int i = 0; i < n; i++) {
        if (fresh[i].is_dir || !is_desktop_file(fresh[i].name)) continue;
        char *path = upath_join(DESKTOP_DIR, fresh[i].name);
        if (path) gui_app_read_entry(path, &launch[i]);
        free(path);
    }
    r->fresh = fresh;
    r->launch = launch;
    r->n = n;
}

static void reload_free(struct reload_job *r) {
    for (int i = 0; r->launch && i < r->n; i++) gui_app_entry_free(&r->launch[i]);
    free(r->launch);
    free(r->fresh);
    r->launch = 0;
    r->fresh = 0;
}

// Item i's launcher becomes the answer's (moved, not copied).
static void take_launcher(int i, struct gui_app_entry *from) {
    gui_app_entry_free(&g_launch[i]);
    g_launch[i] = *from;
    k_memset(from, 0, sizeof *from);
}

// Installs a finished listing. Returns 1 if the set of names changed,
// which is what re-derives positions and drops a selection that indexed
// the old list.
static int reload_install(struct reload_job *r, int parse_all) {
    int n = r->n;
    if (n < 0) {
        // A folder that cannot be read lists nothing; no memory for the
        // listing keeps the icons there are.
        if (r->err == ENOMEM) {
            wm_logf("desktop: no memory to list %s -- icons left as they were", DESKTOP_DIR);
            return 0;
        }
        n = 0;
    }
    if (!items_reserve(n)) {
        wm_logf("desktop: no memory for %d icons -- icons left as they were", n);
        reload_free(r);
        return 0;
    }
    struct ulist_entry *fresh = r->fresh;
    int changed = (n != g_file_count);
    for (int i = 0; !changed && i < n; i++)
        if (k_strcmp(fresh[i].name, g_files[i].name) != 0 || fresh[i].is_dir != g_files[i].is_dir)
            changed = 1;
    if (!changed) {
        // SAME NAMES, EDITED LAUNCHER: its new parse, keeping the positions.
        // A launcher written in pieces (`write`, then `append`) is listed
        // after its first line, with no Name= yet, and only this notices
        // the rest arrive -- KDE's desktop re-reads a modified file too.
        int edited = 0;
        for (int i = 0; i < n; i++) {
            int moved = fresh[i].size != g_files[i].size ||
                        k_memcmp(&fresh[i].modified, &g_files[i].modified, sizeof fresh[i].modified) != 0;
            if (!is_desktop_file(fresh[i].name)) {
                // A picture that finished arriving, or a folder that gained
                // one, is asked about again: the first ask may have met a
                // half-written file, and a folder's contents have no watch.
                if (moved) { g_files[i] = fresh[i]; thumb_forget(i); }
                continue;
            }
            if (!moved && !parse_all) continue;
            g_files[i] = fresh[i];
            take_launcher(i, &r->launch[i]);
            edited = 1;
        }
        if (edited) {
            WM_REDRAW();
            wm_damage_rect(0, 0, screen_w, screen_h);
        }
        reload_free(r);
        return 0;
    }
    thumbs_reset();   // indexed by the list that is about to change
    // Every slot, not just the current count: a shorter listing leaves
    // the old tail's strings to free.
    for (int i = 0; i < g_item_cap; i++) gui_app_entry_free(&g_launch[i]);
    for (int i = 0; i < n; i++) {
        g_files[i] = fresh[i];
        take_launcher(i, &r->launch[i]);
    }
    g_file_count = n;
    reload_free(r);
    return 1;
}

// Ask for a listing; RL_* say what its answer must do.
static int g_rl_ready;
static void ask_reload(int flags) {
    if (uworker_busy(&g_rl.job) || g_rl_ready) { g_rl_again |= flags | 0x100; return; }
    g_rl_flags = flags;
    g_rl.hidden = g_fo.hidden;
    g_rl.job.run = reload_run;
    uworker_submit(&g_rl.job);
}

// The first listing, at start: read here (it is not a frame yet).
static int desktop_files_reload_now(void) {
    g_rl.hidden = g_fo.hidden;
    reload_run(&g_rl.job);
    return reload_install(&g_rl, 1);
}

static void entries_reset(void);

// Each frame: a finished listing installed, unless a drag indexes the
// current one -- then it waits for the drag to end. TAKEN at once either
// way, so `gui sync` (which waits on worker jobs) never waits on a drag.
static void reload_poll(void) {
    if (uworker_take(&g_rl.job)) g_rl_ready = 1;
    if (!g_rl_ready || desktop_drag_active()) return;
    g_rl_ready = 0;
    int flags = g_rl_flags;
    if (reload_install(&g_rl, (flags & RL_PARSE) != 0) && (flags & (RL_ENTRIES | RL_PARSE)))
        entries_reset();
    if (g_rl_again) {
        int again = g_rl_again & ~0x100;
        g_rl_again = 0;
        ask_reload(again);
    }
}

static void save_position(int i) {
    home_col[i] = home_row[i] = -1;   // shown where it is saved from now on
    if (g_auto_arrange) return;   // nothing stays where it was put
    char value[16], *key = item_key(i);
    format_pos(value, icon_col[i], icon_row[i]);
    if (key) wm_conf_set(DESKTOP_CONF_PATH, key, value);
    free(key);
}

// Loads every icon's position from DESKTOP_CONF_PATH, defaulting to
// the default layout (top-to-bottom, wrapping into a new column at the
// bottom edge -- see below) for any app with no saved entry yet --
// keyed by app name (not registry index), so a registry reorder
// doesn't scramble saved positions. Runs once per boot; positions don't change except via a
// drag, which updates icon_col/icon_row directly, so there's nothing
// to invalidate this cache.
static int cell_taken(int col, int row, int exclude);

// The order icons are laid out in: folders first, as Explorer's, then
// by the desktop.sort_by key, ties by name. An insertion sort: a desktop
// holds a few dozen icons.
static int sort_before(int a, int b) {
    int da = item_is_dir(a) && !item_is_launcher(a), db = item_is_dir(b) && !item_is_launcher(b);
    if (da != db) return da;
    long long d = 0;
    if (g_sort_by == SORT_TYPE) {
        const char *ta = item_is_launcher(a) ? "App" : ufiletype_name(item_name(a), item_is_dir(a));
        const char *tb = item_is_launcher(b) ? "App" : ufiletype_name(item_name(b), item_is_dir(b));
        d = k_strcmp(ta, tb);
    } else if (g_sort_by == SORT_SIZE) {
        d = (long long)g_files[b].size - (long long)g_files[a].size;              // biggest first
    } else if (g_sort_by == SORT_DATE) {
        d = (long long)cal_rtc_to_epoch(&g_files[b].modified) - (long long)cal_rtc_to_epoch(&g_files[a].modified);   // newest first
    }
    if (d) return d < 0;
    return k_strcmp(item_name(a), item_name(b)) < 0;
}

static void sort_order(int *order, int n) {
    for (int i = 0; i < n; i++) {
        int j = i;
        while (j > 0 && sort_before(i, order[j - 1])) { order[j] = order[j - 1]; j--; }
        order[j] = i;
    }
}

static void desktop_load_positions(void) {
    if (positions_loaded) return;
    positions_loaded = 1;

    int n = item_count();

    // How many icons fit in one column before running off the bottom.
    // The default layout WRAPS into a second column rather than being a
    // single unbounded one: that used to be `icon_row[i] = i`, which was
    // fine while the registry held seven apps and silently walked icons
    // off the screen the moment it held eleven (the four ring-3
    // launchers). Icons past the edge are not just invisible -- they are
    // unclickable, so an app can be in the registry and unreachable from
    // the desktop with nothing to indicate why.
    int per_col = rows_that_fit();

    // TWO PASSES, AND THE ORDER IS THE POINT. This used to default every
    // icon to its index's cell and then overwrite that with a saved
    // position, which means a NEW icon's default cell could be one a
    // saved position already owns -- with nothing checking. A launcher
    // added from the Start menu landed ON TOP of another icon.
    //
    // Pass 1 places only what the user actually chose and parks the rest
    // OFF-GRID, so pass 2 can tell "not placed yet" from "placed at 0,0".
    for (int i = 0; i < n; i++) {
        icon_col[i] = icon_row[i] = -1; // off-grid: never drawn, never hit-tested
        home_col[i] = home_row[i] = -1;
        if (!item_visible(i)) continue;

        char value[16];
        if (g_auto_arrange) continue;   // packed in sort order, nothing kept where it was put
        char *key = item_key(i);
        int saved = key && wm_conf_get(DESKTOP_CONF_PATH, key, value, sizeof(value));
        free(key);
        if (!saved) continue;

        // "<col>,<row>" -- split on the comma, then let knum.h's bounded
        // parser handle each half. Stricter than the digit loops this
        // replaced: those accepted trailing junk ("3,4x" parsed as 3,4),
        // where this treats the whole field as malformed and leaves the
        // icon to pass 2, matching how every other config value behaves.
        const char *comma = k_strchr(value, ',');
        if (!comma) continue;

        uint64_t col = 0, row = 0;
        if (!k_parse_u64_n(value, (size_t)(comma - value), &col)) continue;
        if (!k_parse_u64(comma + 1, &row)) continue;

        icon_col[i] = (int)col;
        icon_row[i] = (int)row;
    }

    // Pass 2: everything with no saved cell takes the first FREE one in
    // the default column-major order -- Windows' rule for a new shortcut.
    // Bounded by the pigeonhole: n icons occupy at most n cells, so one
    // more slot than that is always free. Without memory for the sorted
    // order, the folder's own order places them.
    int *order = malloc((size_t)(n ? n : 1) * sizeof *order);
    if (order) sort_order(order, n);
    for (int o = 0; o < n; o++) {
        int i = order ? order[o] : o;
        if (!item_visible(i) || icon_col[i] >= 0) continue;
        for (int slot = 0; slot <= n; slot++) {
            int col = slot / per_col, row = slot % per_col;
            if (cell_taken(col, row, i)) continue;
            icon_col[i] = col;
            icon_row[i] = row;
            break;
        }
    }
    free(order);
    reflow_overflow();   // a saved cell this screen does not have, shown inside it
}

// --- the wallpaper ----------------------------------------------------
//
// A background image, read from the `desktop.wallpaper` setting and
// placed according to `WallpaperMode` (fill / fit). Image Viewer writes
// both; nothing else has to know about either.
//
// THE DESKTOP DECODES IT, IN RING 3, and that is the whole layering
// point: KWin and Mutter do not parse image formats -- their shell
// decodes a wallpaper through a toolkit and hands the compositor
// pixels. Here the desktop IS a ring-3 process, so it can simply call
// uimg_load(); the kernel gained nothing to parse and nothing to be
// exploited through (media/uimg.h has the argument in full).
//
// It is drawn through uui_image, the same widget Image Viewer uses.
// That is worth more than the few lines it saves: the fit maths, the
// centring, the cropping and -- the part that matters at this size --
// the CACHE of the scaled copy are one implementation. Rescaling
// 1280x720 on every desktop repaint would be a stutter that looks like
// the compositor's fault.
static struct uimg wallpaper_src;        // the decoded file, full size
static struct uui_image wallpaper_view;  // placement, and the scaled cache
static char wallpaper_name[SETTING_ABI_VALUE_MAX];
static char wallpaper_mode[16];
static int wallpaper_loaded;
static uint32_t g_background_gen;   // desktop_background_gen()
// `desktop.wallpaper.type` is colour: the picture stays loaded (a switch
// back costs no decode) but is not drawn.
static int g_plain_only;
static uint32_t g_plain_rgb = 0x183c5a;   // `desktop.background_colour`
// The decode in flight, and the stem last installed (or found missing).
// <dir>/<stem>/<W>x<H>.<ext>: the stem is a setting's value at most.
#define WALL_PATH_MAX (sizeof WALLPAPER_DIR + 2 * SETTING_ABI_VALUE_MAX + 16)

struct wall_job {
    struct uworker_job job;   // first: the worker hands this pointer back
    char name[SETTING_ABI_VALUE_MAX];
    int screen_w, screen_h;   // the screen the size is picked for
    char shown[WALL_PATH_MAX];// the file on screen now: picked again, not decoded again
    char path[WALL_PATH_MAX];
    int same;                 // the pick is `shown`: nothing to decode
    struct uimg img;
    int rc;
    const char *err;
    uint64_t ticks;
};
static struct wall_job wall_job;
static char g_wall_shown[SETTING_ABI_VALUE_MAX];
static char g_wall_file[WALL_PATH_MAX];   // the file g_wall_shown was decoded from
static int g_wall_for_w, g_wall_for_h;    // the screen it was picked for
static int g_wall_tried;
static void wall_run(struct uworker_job *j);
static void wall_install(void);
static void wall_poll(void);

// Reads the two settings and reloads only when something actually
// changed -- so this is safe to call on a generation bump, which fires
// for any write anywhere on the filesystem.
//
// IT ASKS THE SETTINGS REGISTRY, not the file. `wallpaper` and
// `wallpaper_mode` are registered settings (kernel/lib/wallpaper_config.c),
// so the registry knows their defaults and their legal values; reading
// /etc/desktop.conf directly here would mean a second copy of the
// default in a second place, and the two would disagree the first time
// either moved.
static void wallpaper_reload(void) {
    char name[sizeof wallpaper_name];
    char mode[sizeof wallpaper_mode];

    k_strlcpy(name, WALLPAPER_DEFAULT, sizeof name);
    k_strlcpy(mode, "fill", sizeof mode);
    // usetting_get(), NOT sys_setting(): these are DECLARED in
    // /etc/settings.d, and the syscall answers for the kernel's
    // settings alone -- it would read both as unset.
    char v[SETTING_ABI_VALUE_MAX];
    if (usetting_get("desktop.wallpaper", v, sizeof v) && v[0])
        k_strlcpy(name, v, sizeof name);
    if (usetting_get("desktop.wallpaper.mode", v, sizeof v) && v[0])
        k_strlcpy(mode, v, sizeof mode);

    // THE TYPE AND THE PLAIN COLOUR.
    char type[16] = "picture";
    if (usetting_get("desktop.wallpaper.type", v, sizeof v) && v[0])
        k_strlcpy(type, v, sizeof type);
    uint32_t plain = ulivewall_colour(
        usetting_get("desktop.background_colour", v, sizeof v) ? v : "blue");
    int plain_only = k_strcmp(type, "colour") == 0;
    if (plain != g_plain_rgb || plain_only != g_plain_only) {
        g_plain_rgb = plain;
        g_plain_only = plain_only;
        desktop_background_changed();
    }

    int name_changed = k_strcmp(name, wallpaper_name) != 0;
    int mode_changed = k_strcmp(mode, wallpaper_mode) != 0;
    if (!name_changed && !mode_changed) return;

    k_strlcpy(wallpaper_name, name, sizeof wallpaper_name);
    k_strlcpy(wallpaper_mode, mode, sizeof wallpaper_mode);
    g_background_gen++;

    // THE WHOLE DESKTOP IS NOW WRONG, so declare it rather than waiting
    // to be noticed. Honest scope: this makes the change PROMPT, not
    // correct -- the desktop is repainted on its own cadence anyway, so
    // a wallpaper set without this still appears, about a second later.
    // Measured, by removing these two lines and watching
    // tools/tests/gui/imgview_test.py stay green: the tool cannot tell the two
    // apart, and its comment says so rather than claiming a bug this
    // fixed.
    WM_REDRAW();
    wm_damage_rect(0, 0, screen_w, screen_h);

    // "fit" letterboxes the whole picture; "fill" covers the screen and
    // crops, which is what every desktop defaults to.
    uui_image_set_fit(&wallpaper_view,
                      k_strcmp(mode, "fit") == 0 ? UIMG_FIT_CONTAIN : UIMG_FIT_COVER);

    // A MODE CHANGE IS NOT A NEW PICTURE. uui_image_draw() derives the
    // drawn size from `fit` every frame and rescales its own cache, so
    // the same decoded source serves either mode -- decoding it again
    // would spend a whole JPEG to arrive at identical pixels, on the
    // thread that owes the next frame.
    if (!name_changed && wallpaper_loaded) return;

    if (!name[0]) {
        uui_image_set(&wallpaper_view, NULL);
        if (wallpaper_loaded) {
            uimg_free(&wallpaper_src);
            wallpaper_loaded = 0;
        }
        g_wall_shown[0] = '\0';   // a stem chosen again decodes again
        g_wall_file[0] = '\0';
        wm_logf("desktop: no wallpaper");
        return;
    }
    // THE FIRST PICTURE IS DECODED HERE, before the desktop's first frame
    // (a plain-colour flash between the splash and the picture otherwise);
    // every later one on the worker, the old picture shown meanwhile.
    if (!wallpaper_loaded && !g_wall_tried) {
        g_wall_tried = 1;
        k_strlcpy(wall_job.name, name, sizeof wall_job.name);
        wall_job.screen_w = screen_w;
        wall_job.screen_h = screen_h;
        wall_job.shown[0] = '\0';
        wall_run(&wall_job.job);
        wall_install();
    }
}

// THE DECODE, on the worker (base/uworker.h): the size the picture's
// folder has for this screen, else the stem tried in each format until
// one loads. Touches nothing but its job.
static void wall_run(struct uworker_job *j) {
    struct wall_job *w = (struct wall_job *)j;
    // THE FIRST FORMAT THAT LOADS: the value is the stem, as a ChoiceDir
    // in stem mode lists it, so the file may be any of these.
    static const char *const EXT[] = { "jpg", "gif", "png", "qoi" };
    uint64_t t0 = sys_ticks();
    w->rc = -1;
    w->same = 0;
    if (uwallpaper_path(WALLPAPER_DIR, w->name, w->screen_w, w->screen_h, w->path, sizeof w->path)) {
        // A NEW SCREEN SIZE OFTEN PICKS THE SAME FILE (1280x720 and 1366x768
        // both take 1920x1080's): the decoded one stays.
        if (k_strcmp(w->path, w->shown) == 0) {
            w->same = 1;
            w->rc = 0;
            w->err = "";
            w->ticks = 0;
            return;
        }
        w->rc = uimg_load(w->path, &w->img);
    }
    // A picture with no sizes is one file whatever the screen.
    if (w->rc < 0 && w->shown[0] && k_strncmp(w->shown, WALLPAPER_DIR "/", sizeof WALLPAPER_DIR) == 0) {
        const char *rest = w->shown + sizeof WALLPAPER_DIR;
        size_t n = k_strlen(w->name);
        if (k_strncmp(rest, w->name, n) == 0 && rest[n] == '.') {
            k_strlcpy(w->path, w->shown, sizeof w->path);
            w->same = 1;
            w->rc = 0;
            w->err = "";
            w->ticks = 0;
            return;
        }
    }
    for (unsigned e = 0; e < sizeof EXT / sizeof EXT[0] && w->rc < 0; e++) {
        k_snprintf(w->path, sizeof w->path, "%s/%s.%s", WALLPAPER_DIR, w->name, EXT[e]);
        w->rc = uimg_load(w->path, &w->img);   // a GIF's first frame: a picture is a still
    }
    // uimg_last_error() is one process-wide pointer: read it at once.
    w->err = w->rc < 0 ? uimg_last_error() : "";
    w->ticks = sys_ticks() - t0;
}

// On the WM's thread: the finished decode replaces the picture -- if it
// is still the one asked for.
static void wall_install(void) {
    struct wall_job *w = &wall_job;
    if (k_strcmp(w->name, wallpaper_name) != 0) {   // superseded: the next poll asks again
        if (w->rc >= 0) uimg_free(&w->img);
        return;
    }
    k_strlcpy(g_wall_shown, w->name, sizeof g_wall_shown);
    g_wall_for_w = w->screen_w;
    g_wall_for_h = w->screen_h;
    if (w->same) return;
    if (w->rc < 0 && w->shown[0] && wallpaper_loaded) {
        // A RE-PICK FOR A NEW SCREEN that failed keeps what is shown.
        wm_logf("desktop: wallpaper %s kept at %dx%d -- %s: %s", w->name,
                wallpaper_src.w, wallpaper_src.h, w->path, w->err);
        return;
    }
    k_strlcpy(g_wall_file, w->rc < 0 ? "" : w->path, sizeof g_wall_file);
    if (w->rc < 0) {
        // NOT fatal and NOT silent: the desktop falls back to its plain
        // colour and says why, because a background that quietly does
        // not appear is indistinguishable from a compositor bug.
        uui_image_set(&wallpaper_view, NULL);
        if (wallpaper_loaded) { uimg_free(&wallpaper_src); wallpaper_loaded = 0; }
        wm_logf("desktop: wallpaper %s not shown -- %s", w->path, w->err);
        desktop_background_changed();
        return;
    }
    uui_image_set(&wallpaper_view, NULL);
    if (wallpaper_loaded) uimg_free(&wallpaper_src);
    wallpaper_src = w->img;
    k_memset(&w->img, 0, sizeof w->img);
    wallpaper_loaded = 1;
    uui_image_set(&wallpaper_view, &wallpaper_src);
    desktop_background_changed();
    wm_logf("desktop: wallpaper %s %dx%d (%s) mode %s in %u ticks", w->name,
            wallpaper_src.w, wallpaper_src.h, w->path, wallpaper_mode, (unsigned)w->ticks);
}

// Every frame: take a finished decode, and ask for the picture the
// settings name when it is not the one shown.
static void wall_poll(void) {
    if (uworker_take(&wall_job.job)) wall_install();
    if (uworker_busy(&wall_job.job)) return;
    if (!wallpaper_name[0]) return;
    // A NEW SCREEN SIZE ASKS AGAIN: its picture may have a better size --
    // once it is drawn; a plain colour defers it. (A live background
    // does not: the picture is its fallback.)
    if (k_strcmp(wallpaper_name, g_wall_shown) == 0 &&
        ((screen_w == g_wall_for_w && screen_h == g_wall_for_h) || g_plain_only)) return;
    k_strlcpy(wall_job.name, wallpaper_name, sizeof wall_job.name);
    wall_job.screen_w = screen_w;
    wall_job.screen_h = screen_h;
    k_strlcpy(wall_job.shown, k_strcmp(wallpaper_name, g_wall_shown) == 0 ? g_wall_file : "",
              sizeof wall_job.shown);
    wall_job.job.run = wall_run;
    uworker_submit(&wall_job.job);
}

// `desktop.icon_size`, the same way: the registry knows the words, the
// desktop knows the pixels. A change repaints the whole desktop; saved
// cell positions are kept, since a cell is a (col, row) and not a pixel.
static void resort(void);

// Is the bin empty? Asked of the worker when the bin's folder moved.
static int g_bin_asking, g_bin_answer;
static void bin_run(void *ctx) {
    (void)ctx;
    g_bin_answer = ulistdir_any(wm_watch_path(WM_TOPIC_TRASH)) > 0;
}
static void bin_answered(void *ctx) {
    (void)ctx;
    g_bin_asking = 0;
    if (g_bin_answer == g_bin_full) return;
    g_bin_full = g_bin_answer;
    for (int i = 0; i < item_count(); i++) if (item_is_bin(i)) damage_icon_hl(i);
    WM_REDRAW();
}

// A small file written on the worker (base/uworker.h's uworker_call): a
// create, a write and a commit, each able to wait out the volume's lock.
// The folder poll lists the result when it lands.
struct file_write { char *path, *text; size_t len; };
static void file_write_run(void *ctx) {
    struct file_write *f = ctx;
    int fd = sys_open(f->path, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC);
    if (fd < 0) { wm_logf("desktop: cannot write %s", f->path); return; }
    if (sys_write(fd, f->text, f->len) != (int64_t)f->len) wm_logf("desktop: short write to %s", f->path);
    sys_close(fd);
}
static void file_write_done(void *ctx) {
    struct file_write *f = ctx;
    free(f->path); free(f->text); free(f);
}
// Takes `path` and `text` (heap strings) either way.
static void write_file_behind(char *path, char *text, size_t len) {
    struct file_write *f = path && text ? malloc(sizeof *f) : 0;
    if (f) { f->path = path; f->text = text; f->len = len; }
    if (!f || !uworker_call(file_write_run, file_write_done, f)) {
        wm_logf("desktop: no memory to write %s", path ? path : "a file");
        free(f); free(path); free(text);
    }
}

// TURNING THE BIN ON brings its entry back if it was deleted -- Windows'
// "Desktop icons" checkbox does the same. Only on the switch, never at a
// start, so a bin deleted with the switch on stays deleted.
static void bin_entry_restore(void) {
    for (int i = 0; i < item_count(); i++) if (item_is_bin(i)) return;
    static const char text[] = "Name=Recycle Bin\nExec=/bin/wm/apps/files\nIcon=trash-empty\nAppId=trash\n";
    write_file_behind(upath_join(DESKTOP_DIR, "trash.desktop"), strdup(text), sizeof text - 1);
}

// THE BIN'S LIMITS (base/utrash.h) are kept by `trash expire`, run from
// here -- the compositor deletes nothing itself: once at startup, every
// hour, when a limit changes, and a few seconds after the bin changes
// while one is set (Windows trims at the delete; GNOME's housekeeping
// sweeps on a timer).
#define EXPIRE_HOURLY (3600ull * USER_HZ)
#define EXPIRE_SETTLE (3ull * USER_HZ)
static struct utrash_limits g_bin_limits;
static uint64_t g_expire_due, g_expire_last;

static void expire_soon(uint64_t delay) {
    if (g_bin_limits.max_age_days || g_bin_limits.max_size_pct) g_expire_due = sys_ticks() + delay;
}

static void expire_poll(void) {
    uint64_t now = sys_ticks();
    if (g_expire_last && now - g_expire_last >= EXPIRE_HOURLY && !g_expire_due) expire_soon(0);
    if (!g_expire_due || now < g_expire_due) return;
    g_expire_due = 0;
    g_expire_last = now;
    char *const argv[] = { "/bin/trash", "expire", 0 };
    spawn_argv(argv);
}

static void limits_reload(void) {
    struct utrash_limits was = g_bin_limits;
    utrash_limits_get(&g_bin_limits);
    if (k_memcmp(&was, &g_bin_limits, sizeof was) != 0) expire_soon(USER_HZ);
}

static void arrange_reload(void) {
    static int loaded;
    char v[SETTING_ABI_VALUE_MAX];
    int sort = SORT_NAME, autoa = 0, show = 1, bin = 1;
    if (usetting_get("desktop.sort_by", v, sizeof v))
        sort = !k_strcmp(v, "type") ? SORT_TYPE : !k_strcmp(v, "size") ? SORT_SIZE
             : !k_strcmp(v, "date") ? SORT_DATE : SORT_NAME;
    if (usetting_get("desktop.auto_arrange", v, sizeof v)) autoa = !k_strcmp(v, "on");
    if (usetting_get("desktop.show_icons", v, sizeof v)) show = k_strcmp(v, "off") != 0;
    if (usetting_get("desktop.show_trash", v, sizeof v)) bin = k_strcmp(v, "off") != 0;
    if (loaded && bin && !g_show_trash) bin_entry_restore();
    if (sort == g_sort_by && autoa == g_auto_arrange && show == g_show_icons && bin == g_show_trash) return;
    // Any of them lays the icons out again: hidden icons were never placed.
    positions_loaded = 0;
    int resorted = loaded && sort != g_sort_by;
    loaded = 1;
    g_sort_by = sort;
    g_auto_arrange = autoa;
    g_show_icons = show;
    g_show_trash = bin;
    // A new order from anywhere -- the menu or System Settings -- is a sort.
    if (resorted) resort();
    WM_REDRAW();
    wm_damage_rect(0, 0, screen_w, screen_h);
}

// The File Manager's Folder Options (~/.config/files.conf), read again when /etc
// changes. Each option undoes only what it decides.
static void folder_opts_reload(int first) {
    struct ufolderopts was = g_fo;
    ufolderopts_load(&g_fo);
    if (first) return;
    if (g_fo.hidden != was.hidden) ask_reload(RL_ENTRIES);
    if (g_fo.thumbs != was.thumbs || g_fo.thumb_max_mb != was.thumb_max_mb) thumbs_reset();
    if (k_memcmp(&g_fo, &was, sizeof was) != 0) {
        WM_REDRAW();
        wm_damage_rect(0, 0, screen_w, screen_h);
    }
}

static void icon_size_reload(void) {
    char value[SETTING_ABI_VALUE_MAX];
    const char *word = "medium";
    if (usetting_get("desktop.icon_size", value, sizeof value) && value[0])
        word = value;
    if (k_strcmp(word, g_icon_size) == 0) return;
    k_strlcpy(g_icon_size, word, sizeof g_icon_size);
    g_icon_px = k_strcmp(word, "small") == 0 ? 32 :
                k_strcmp(word, "large") == 0 ? 64 : 48;
    thumbs_reset();   // made at the old size
    positions_loaded = 0;   // the saved cells again, pulled in for THIS size (reflow_overflow)
    WM_REDRAW();
    wm_damage_rect(0, 0, screen_w, screen_h);
}

const char *desktop_icon_size_word(void) { return g_icon_size; }

void desktop_rescale(void) {
    g_icon_size[0] = 0;   // the same word, made again at the new size
    icon_size_reload();
}

// Called once per frame from wm.c, beside the .desktop-entry poll and
// for the same reason: there is no inotify here, so a global generation
// counter is what says "something on disk changed, ask again". The idle
// cost is one compare.
void desktop_poll_config(void) {
    static uint64_t seen_gen;
    static int primed;
    uint64_t gen = wm_watch_config_gen() + wm_watch_gen(WM_TOPIC_DESKTOP);
    if (!primed) {
        primed = 1;
        seen_gen = gen;
        folder_opts_reload(1);
        limits_reload();
        expire_soon(10 * USER_HZ);   // past the boot's busiest seconds
        g_expire_last = sys_ticks();
        icon_size_reload();
        arrange_reload();
        wallpaper_reload();      // the first call is the initial load
        if (desktop_files_reload_now()) positions_loaded = 0;
        return;
    }
    // A new item, listed now: into rename, selected.
    if (g_rename_pending[0] && !desktop_drag_active()) {
        for (int i = 0; i < item_count(); i++)
            if (!item_is_launcher(i) && k_strcmp(g_files[i].name, g_rename_pending) == 0) {
                g_rename_pending[0] = '\0';
                rb_clear(&sel);
                rb_select(&sel, i, 1);
                begin_rename(i);
                break;
            }
    }
    // Thumbnails: when the list, the icon size or the cache changes.
    static uint64_t thumbs_gen;
    if (g_thumb_due && sys_ticks() >= g_thumb_due) { g_thumb_due = 0; g_files_epoch++; }
    uint64_t tg = wm_watch_gen(WM_TOPIC_THUMBS) + g_files_epoch;
    if (tg != thumbs_gen && !desktop_drag_active()) {
        thumbs_gen = tg;
        thumbs_refresh();
    }
    thumbs_poll();
    // The Recycle Bin's picture: is anything in it? One entry answers, on
    // the worker; bin_answered() repaints when it changed.
    static uint64_t bin_gen;
    uint64_t bg = wm_watch_gen(WM_TOPIC_TRASH);
    if (bg != bin_gen && !g_bin_asking) {
        bin_gen = bg;
        g_bin_asking = uworker_call(bin_run, bin_answered, 0);
        if (!g_expire_due) expire_soon(EXPIRE_SETTLE);
    }
    expire_poll();
    wall_poll();
    reload_poll();
    if (gen == seen_gen) return;
    seen_gen = gen;
    folder_opts_reload(0);
    limits_reload();
    icon_size_reload();
    arrange_reload();
    wallpaper_reload();
    // The folder, installed when no band or drag indexes the current list
    // -- the same rule the .desktop-entry reload follows (wm.c).
    ask_reload(RL_ENTRIES);
}

// Paints the background: the wallpaper if there is one, the plain colour
// otherwise. The plain colour is also what shows THROUGH a letterboxed
// ("fit") wallpaper, which is why it is the widget's own background
// rather than a separate fill.
static void draw_background(void) {
    const uint32_t *live = wm_bg_frame();
    if (live) {
        ugfx_blit(wm_surface(), 0, 0, screen_w, screen_h, live, screen_w);
        return;
    }
    if (wallpaper_loaded && !g_plain_only) {
        wallpaper_view.x = 0;
        wallpaper_view.y = 0;
        wallpaper_view.w = screen_w;
        wallpaper_view.h = screen_h;
        uui_image_draw(wm_surface(), &wallpaper_view);
        return;
    }
    ugfx_fill(wm_surface(), g_plain_rgb);
}

void desktop_draw_background_into(struct ugfx_surface *dst) {
    g_wm_surface_override = dst;
    ugfx_clear_clip_rect(dst);
    draw_background();
    g_wm_surface_override = 0;
}

uint32_t desktop_background_gen(void) { return g_background_gen; }

const char *desktop_wallpaper_shown(void) { return g_wall_shown; }

void desktop_background_changed(void) {
    g_background_gen++;
    WM_REDRAW();
    wm_damage_rect(0, 0, screen_w, screen_h);
}

// The rect a press or a band tests against: the centred icon box plus
// its label lines. One function, so drawing, hit-testing and the debug
// console's `gui icons` cannot disagree about where an icon is.
static void icon_box(const struct icon_grid *g, int i, int *x, int *y, int *w, int *h) {
    int cx, cy;
    icon_grid_cell_rect(g, icon_col[i], icon_row[i], &cx, &cy);
    *x = cx + icon_dx();
    *y = cy;
    *w = icon_px();
    *h = icon_px() + 4 + label_h();
}

// **THE SELECTION HIGHLIGHT'S RECT, IN ONE PLACE.** The fill and the
// damage both come from here, and they used not to: the fill was a
// literal in the draw loop and the damage used icon_box(), which is the
// HIT rect and is strictly inside the fill on all four sides. So every
// deselection left the overhang unpainted -- a blue outline around
// where the highlight had been, one row of it under every icon clicked
// past. Pre-existing; it surfaced while the proportional face was
// being measured, not because of it.
//
// Deliberately NOT icon_box() itself: that one is what a CLICK is
// tested against, and widening it would quietly enlarge every icon's
// target. One rect for one job, two jobs.
// Taken from a CELL'S TOP-LEFT rather than from an index, so the draw
// can pass a dragged icon's offset position and the damage the grid's,
// with one derivation of the size either way.
static void icon_hl_rect(int cell_x, int cell_y, int *x, int *y, int *w, int *h) {
    *x = cell_x + 2 + cell_pad();
    *y = cell_y - 4;
    *w = icon_col_w() - 4;
    *h = icon_px() + 4 + label_h() + 6;
}

// How many label lines `name` takes at the column's width, capped at
// DESKTOP_LABEL_LINES -- what `gui icons` reports, so a test can assert
// a long name WRAPPED rather than reading pixels.
static int label_lines(const char *name) {
    int max_w = icon_col_w() - 4;
    char line[64];
    const char *rest = name;
    int n = 0;
    while (*rest && n < DESKTOP_LABEL_LINES) {
        rest = uui_label_wrap_next(rest, max_w, line, sizeof line);
        n++;
    }
    return n;
}

// The caption: up to DESKTOP_LABEL_LINES word-wrapped lines centred
// under the icon, the last cut with ".." when the name runs on --
// KDE's and Windows' default. ".." rather than U+2026: the font is
// indexed from ASCII 32 (kernel/drivers/font_ttf.c), so an ellipsis
// glyph would draw as nothing. Clipped, always (docs/gui-guidelines.md).
// UNDERLINED under the pointer in single-click mode: the label is a link
// then, as in Explorer's "underline icon titles" mode.
static void draw_label(int cell_x, int label_y, const char *name, uint32_t fg, int underline) {
    int max_w = icon_col_w() - 4;
    int left = cell_x + 2 + cell_pad();
    char line[64];
    const char *rest = name;
    for (int n = 0; n < DESKTOP_LABEL_LINES && *rest; n++) {
        rest = uui_label_wrap_next(rest, max_w, line, sizeof line);
        int y = label_y + n * label_line_h();
        int last = (n == DESKTOP_LABEL_LINES - 1) && *rest;
        if (!last) {
            int tw = ugfx_text_width(line);
            int lx = tw < max_w ? left + (max_w - tw) / 2 : left;
            ugfx_draw_string_clipped_shadowed(wm_surface(), lx, y, max_w, line, fg);
            if (underline) ugfx_fill_rect(wm_surface(), lx, y + ugfx_char_h() - 1, tw < max_w ? tw : max_w, 1, fg);
            continue;
        }
        // More than fits: this line is cut two characters short and
        // marked, so a truncated caption reads AS truncated rather than
        // as a differently-named app.
        int ell = ugfx_text_width("..");
        int cut_w = max_w - ell;
        if (cut_w < ell) cut_w = ell;
        int tw = ugfx_text_width(line);
        if (tw > cut_w) tw = cut_w;
        int lx = left + (max_w - (tw + ell)) / 2;
        if (lx < left) lx = left;
        ugfx_draw_string_clipped_shadowed(wm_surface(), lx, y, cut_w, line, fg);
        ugfx_draw_string_clipped_shadowed(wm_surface(), lx + tw, y, ell, "..", fg);
        if (underline) ugfx_fill_rect(wm_surface(), lx, y + ugfx_char_h() - 1, tw + ell, 1, fg);
    }
}

int desktop_icon_geometry(int i, const char **name, int *x, int *y, int *w, int *h,
                          int *lines, const char **kind) {
    desktop_load_positions();
    if (!item_visible(i)) return 0;
    struct icon_grid g = current_grid();
    icon_box(&g, i, x, y, w, h);
    if (name) *name = item_label(i);
    if (lines) *lines = label_lines(item_label(i));
    if (kind) *kind = item_is_launcher(i) ? "app" : item_is_dir(i) ? "dir" : "file";
    return 1;
}

int desktop_icon_count(void) { return item_count(); }

// The artwork an icon is drawn with -- one answer for the draw loop and
// for `gui icons`, so a test reads what is painted.
const char *desktop_icon_art(int i) {
    if (!item_visible(i)) return "";
    if (item_is_bin(i)) return g_bin_full ? "trash-full" : "trash-empty";
    if (item_is_launcher(i)) return g_launch[i].icon;
    return ufiletype_icon(item_name(i), item_is_dir(i));
}

int desktop_drop_target(void) { return g_drop_on; }

int desktop_icon_preview(int i, int *peeks) {
    int n = 0;
    for (int k = 0; item_visible(i) && k < DESKTOP_PEEKS; k++) n += g_peek[i][k].px != 0;
    if (peeks) *peeks = n;
    return item_visible(i) && g_thumb[i].px != 0;
}

// --- thumbnails ------------------------------------------------------------

static int has_thumb_type(const char *name) {
    const char *t = ufiletype_icon(name, 0);
    return k_strcmp(t, "file-image") == 0 || k_strcmp(t, "file-video") == 0;
}

// A picture or a video the File Manager would show as itself: thumbnails
// on, and the file inside their size cap (ufolderopts).
static int wants_thumb(const struct ulist_entry *e) {
    return has_thumb_type(e->name) && ufolderopts_thumb_ok(&g_fo, e->size);
}

static void thumb_forget(int i) {
    uimg_free(&g_thumb[i]);
    for (int k = 0; k < DESKTOP_PEEKS; k++) uimg_free(&g_peek[i][k]);
    g_thumb_asked[i] = 0;
    g_thumb_changed[i] = sys_ticks();
    g_files_epoch++;
}

// Written in the last two seconds? Then a thumbnail made now could carry
// the SAME second as its source, and the cache's strictly-newer rule
// (media/uthumb.c) would refuse it for good -- so it waits.
static int too_fresh(const struct rtc_time *m) {
    struct rtc_time now;
    if (sys_gettime(&now) != 0) return 0;
    return cal_rtc_to_epoch(&now) < cal_rtc_to_epoch(m) + 2;
}

static void thumbs_reset(void) {
    for (int i = 0; i < g_item_cap; i++) {
        uimg_free(&g_thumb[i]);
        for (int k = 0; k < DESKTOP_PEEKS; k++) uimg_free(&g_peek[i][k]);
        g_thumb_asked[i] = 0;
        g_thumb_changed[i] = sys_ticks();   // a new list may hold a file still arriving
    }
    g_files_epoch++;
}

// The paths to ask /bin/thumb about at one size, grown as they are found.
struct thumb_asks {
    char **path;
    int n, cap;
};

static void ask_add(struct thumb_asks *a, const char *path) {
    char *copy = 0;
    if (a->n == a->cap) {
        int cap = a->cap ? a->cap * 2 : 16;
        char **p = realloc(a->path, (size_t)cap * sizeof *p);
        if (!p) goto none;
        a->path = p;
        a->cap = cap;
    }
    if (!(copy = strdup(path))) goto none;
    a->path[a->n++] = copy;
    return;
none:   // its item stays without a thumbnail until the list changes
    wm_logf("desktop: no memory to ask for the thumbnail of %s", path);
}

static void spawn_batch(char *const *argv, void *ctx) { (void)ctx; spawn_argv(argv); }

// ---- thumbnails, loaded on the worker ------------------------------------
//
// Every missing thumbnail the cache has now is loaded; the rest are asked
// of /bin/thumb ONCE per item and list -- its writes move the cache's
// watch, which brings this round again to load them. THE LOADS ARE THE
// WORKER'S (a QOI read each, and a folder's short listing): the frame
// snapshots what each item needs, and installs what came back only if the
// list is the one it snapshotted (g_files_epoch) -- else it asks again.
struct thumb_item {
    int i, dir, ask, settled;
    char *path;
    struct ulist_entry e;              // the item's entry, as listed
    unsigned peek_have;                // bit k: peek k is already shown
    struct uimg thumb;                 // out
    struct uimg peek[DESKTOP_PEEKS];   // out
    int asked, waiting;                // out
};
static struct thumb_job {
    struct uworker_job job;            // first: the worker hands this pointer back
    struct thumb_item *it;
    int n, px, peek_px, again;
    uint64_t epoch;
    struct ufolderopts fo;             // the Folder Options in force when asked
    struct thumb_asks want[2];         // out: paths for /bin/thumb, at each size
} g_tj;

static int wants_thumb_fo(const struct ufolderopts *fo, const struct ulist_entry *e) {
    return has_thumb_type(e->name) && ufolderopts_thumb_ok(fo, e->size);
}

static void thumbs_run(struct uworker_job *j) {
    struct thumb_job *t = (struct thumb_job *)j;
    for (int n = 0; n < t->n; n++) {
        struct thumb_item *it = &t->it[n];
        if (!it->dir) {
            if (uthumb_load_cached(it->path, &it->e.modified, t->px, &it->thumb) != 0 && it->ask)
                ask_add(&t->want[0], it->path);
            it->asked = it->ask;
            continue;
        }
        // A folder: its first pictures, by name, from one short listing.
        static struct ulist_entry kids[32];   // the worker's alone
        int m = ulistdir_first(it->path, kids, 32), got = 0;
        for (int k = 0; k < m && got < DESKTOP_PEEKS; k++) {
            if (kids[k].is_dir || !wants_thumb_fo(&t->fo, &kids[k])) continue;
            if (!t->fo.hidden && kids[k].name[0] == '.') continue;
            char *kid = upath_join(it->path, kids[k].name);
            if (!kid) continue;
            if ((it->peek_have & (1u << got)) ||
                uthumb_load_cached(kid, &kids[k].modified, t->peek_px, &it->peek[got]) == 0) {
                // shown, or loaded now
            } else if (too_fresh(&kids[k].modified)) {
                it->waiting = 1;
            } else if (it->ask) {
                ask_add(&t->want[1], kid);
            }
            free(kid);
            got++;
        }
        it->asked = it->ask && !it->waiting;
    }
}

static void thumbs_job_free(struct thumb_job *t) {
    for (int n = 0; n < t->n; n++) {
        uimg_free(&t->it[n].thumb);
        for (int k = 0; k < DESKTOP_PEEKS; k++) uimg_free(&t->it[n].peek[k]);
        free(t->it[n].path);
    }
    free(t->it);
    t->it = 0;
    t->n = 0;
    for (int s = 0; s < 2; s++) { paths_free(t->want[s].path, t->want[s].n); t->want[s] = (struct thumb_asks){ 0 }; }
}

static void thumbs_refresh(void) {
    if (uworker_busy(&g_tj.job)) { g_tj.again = 1; return; }
    uint64_t now = sys_ticks();
    g_thumb_due = 0;
    g_tj.it = calloc(g_file_count > 0 ? (size_t)g_file_count : 1, sizeof *g_tj.it);
    if (!g_tj.it) { wm_logf("desktop: no memory to refresh thumbnails"); return; }
    g_tj.n = 0;
    for (int i = 0; i < g_file_count; i++) {
        if (item_is_launcher(i)) continue;
        // Still changing: loaded if the cache has it, asked about later.
        int settled = now - g_thumb_changed[i] >= THUMB_SETTLE_TICKS &&
                      (item_is_dir(i) || !too_fresh(&g_files[i].modified));
        if (!settled && !g_thumb_asked[i]) g_thumb_due = now + THUMB_SETTLE_TICKS;
        if (!item_is_dir(i) && (g_thumb[i].px || !wants_thumb(&g_files[i]))) continue;
        if (item_is_dir(i) && g_peek[i][DESKTOP_PEEKS - 1].px) continue;
        char *path = item_path(i);
        if (!path) continue;
        struct thumb_item *it = &g_tj.it[g_tj.n++];
        it->i = i;
        it->dir = item_is_dir(i);
        it->settled = settled;
        it->ask = settled && !g_thumb_asked[i];
        it->path = path;
        it->e = g_files[i];
        for (int k = 0; k < DESKTOP_PEEKS; k++) if (g_peek[i][k].px) it->peek_have |= 1u << k;
    }
    if (!g_tj.n) { thumbs_job_free(&g_tj); return; }
    g_tj.px = icon_px();
    g_tj.peek_px = icon_px() * 9 / 20;
    g_tj.epoch = g_files_epoch;
    g_tj.fo = g_fo;
    g_tj.job.run = thumbs_run;
    uworker_submit(&g_tj.job);
}

// Each frame: what the worker loaded, into the items -- if the list is the
// one asked about -- and the misses asked of /bin/thumb.
static void thumbs_poll(void) {
    if (!uworker_take(&g_tj.job)) return;
    if (g_tj.epoch != g_files_epoch) {   // the list moved under it: ask again
        thumbs_job_free(&g_tj);
        thumbs_refresh();
        return;
    }
    uint64_t now = sys_ticks();
    for (int n = 0; n < g_tj.n; n++) {
        struct thumb_item *it = &g_tj.it[n];
        int i = it->i, shown = 0;
        if (it->thumb.px) { g_thumb[i] = it->thumb; k_memset(&it->thumb, 0, sizeof it->thumb); shown = 1; }
        for (int k = 0; k < DESKTOP_PEEKS; k++)
            if (it->peek[k].px && !g_peek[i][k].px) {
                g_peek[i][k] = it->peek[k];
                k_memset(&it->peek[k], 0, sizeof it->peek[k]);
                shown = 1;
            }
        if (shown) { damage_icon_hl(i); WM_REDRAW(); }
        // A folder's contents have no watch here: a picture still too new
        // to ask about is looked at again shortly.
        if (it->waiting) g_thumb_due = now + THUMB_SETTLE_TICKS;
        if (it->asked) g_thumb_asked[i] = 1;
    }
    // The item thumbnails, then the peeks: as many runs each as a
    // spawn's argument block needs (base/uargbatch.h).
    static char size[2][8];
    k_snprintf(size[0], sizeof size[0], "%d", g_tj.px);
    k_snprintf(size[1], sizeof size[1], "%d", g_tj.peek_px);
    for (int s = 0; s < 2; s++) {
        struct thumb_asks *a = &g_tj.want[s];
        char **items = a->n ? malloc((size_t)a->n * sizeof *items) : 0;
        if (items) {
            for (int j = 0; j < a->n; j++) items[j] = a->path[j];
            char *const head[] = { "/bin/thumb", "-q", "-s", size[s] };
            int runs = uargbatch(head, 4, items, a->n, spawn_batch, 0);
            wm_logf("desktop: asked /bin/thumb for %d thumbnail(s) at %s px in %d run(s)",
                    a->n, size[s], runs);
        }
        free(items);
    }
    thumbs_job_free(&g_tj);
    if (g_tj.again) { g_tj.again = 0; thumbs_refresh(); }
}

int desktop_icon_px(void) { return icon_px(); }

// A rectangle of `c` at `op` (255: opaque) -- a faded icon's frame.
static void fill_op(int x, int y, int w, int h, uint32_t c, uint8_t op) {
    if (op == 255) { ugfx_fill_rect(wm_surface(), x, y, w, h, c); return; }
    for (int r = 0; r < h; r++) ugfx_blend_hspan(wm_surface(), x, y + r, w, c, 0, op);
}

// A thumbnail in a thin white frame, centred in the icon's square -- a
// photograph laid on the desktop, Windows' and GNOME's look. A video
// carries a play mark. `op` below 255 fades the picture (a hidden file).
static void draw_thumb(const struct uimg *t, int x, int y, int px, int video, uint8_t op) {
    int tx = x + (px - t->w) / 2, ty = y + (px - t->h) / 2;
    fill_op(tx - 2, ty - 1, t->w + 4, t->h + 4, ugfx_rgb(0, 0, 0), op);
    fill_op(tx - 2, ty - 2, t->w + 4, t->h + 4, ugfx_rgb(255, 255, 255), op);
    ugfx_blit_alpha_faded(wm_surface(), tx, ty, t->w, t->h, t->px, t->w, op);
    if (video) {
        int r = px / 7, cx = tx + t->w / 2, cy = ty + t->h / 2;
        ugfx_fill_circle(wm_surface(), cx, cy, r, ugfx_rgb(20, 22, 28));
        int pts_x[3] = { cx - r / 3, cx - r / 3, cx + r / 2 };
        int pts_y[3] = { cy - r / 2, cy + r / 2, cy };
        ugfx_fill_polygon(wm_surface(), pts_x, pts_y, 3, ugfx_rgb(255, 255, 255));
    }
}

// A folder's peek: its first pictures, small and framed, laid across its
// front -- the folder still reads as a folder, and says what it holds.
static void draw_peeks(int i, int x, int y, int px, uint8_t op) {
    for (int k = 0; k < DESKTOP_PEEKS; k++) {
        const struct uimg *t = &g_peek[i][k];
        if (!t->px) continue;
        int tx = x + px / 2 - t->w / 2 + (k ? px / 6 : -px / 8);
        int ty = y + px / 2 - t->h / 3 + (k ? px / 12 : 0);
        fill_op(tx - 1, ty - 1, t->w + 2, t->h + 2, ugfx_rgb(255, 255, 255), op);
        ugfx_blit_alpha_faded(wm_surface(), tx, ty, t->w, t->h, t->px, t->w, op);
    }
}

void desktop_draw_background(void) { draw_background(); }

// Does x,y,w,h meet the surface's clip? An icon's glyphs, its glass and
// its label are composed before clipping discards them, so the icon
// pass asks first: a dragged window's damage rarely reaches the icons,
// and drawing all of them anyway was most of the desktop stage's time.
static int meets_clip(int x, int y, int w, int h) {
    struct ugfx_clip c;
    ugfx_clip_save(wm_surface(), &c);
    return !c.active || (x < c.x1 && y < c.y1 && x + w > c.x0 && y + h > c.y0);
}

void desktop_draw_icons(void) {
    desktop_load_positions();
    struct icon_grid g = current_grid();

    // White on the wallpaper whatever the theme: a label is drawn over a
    // picture, not a page, and UTHEME_WHITE is the theme's FIELD colour --
    // near-black in Dark, which smeared under the light shadow it picks.
    uint32_t label_fg = ugfx_rgb(255, 255, 255);
    uint32_t icon_fg = ugfx_rgb(230, 230, 235);

    // The primary follows the cursor; during a GROUP drag the other
    // selected icons follow it by the same pixel delta, drawn from where
    // the group started (their cells don't move until the drop commits).
    int gdx = 0, gdy = 0;
    if (group_drag && drag.active) {
        gdx = drag_px - drag_origin_px;
        gdy = drag_py - drag_origin_py;
    }

    for (int i = 0; i < item_count(); i++) {
        if (!item_visible(i)) continue;
        int x, y;
        if (drag.active && drag.index == i) {
            x = drag_px;
            y = drag_py;
        } else if (group_drag && drag.active && rb_is_selected(&sel, i)) {
            icon_grid_cell_rect(&g, drag_start_col[i], drag_start_row[i], &x, &y);
            x += gdx;
            y += gdy;
        } else {
            icon_grid_cell_rect(&g, icon_col[i], icon_row[i], &x, &y);
        }

        // The cell's x is the column's left; the icon sits centred.
        int cell_x = x;
        int px = icon_px();
        {   // the cell and its highlight, a few pixels more for the shadow
            int hx, hy, hw, hh;
            icon_hl_rect(cell_x, y, &hx, &hy, &hw, &hh);
            int x0 = hx < cell_x ? hx : cell_x, y0 = hy < y ? hy : y;
            int x1 = hx + hw > cell_x + g.cell_w ? hx + hw : cell_x + g.cell_w;
            int y1 = hy + hh > y + g.cell_h ? hy + hh : y + g.cell_h;
            if (!meets_clip(x0 - 4, y0 - 4, x1 - x0 + 8, y1 - y0 + 8)) continue;
        }
        x += icon_dx();

        int selected = rb_is_selected(&sel, i);
        int hovered = i == g_hover && !drag.active;
        int target = i == g_drop_on;   // a drag would land on it
        if (selected || hovered || target) {
            // The whole caption block, icon and both label lines, as on
            // Windows and KDE -- a highlight the width of the column.
            // The rect is icon_hl_rect()'s, so that what is PAINTED and
            // what is DAMAGED cannot drift apart. GLASS, Windows 11's:
            // white laid over the wallpaper, a rounded edge when
            // selected, so the picture still shows through.
            int hx, hy, hw, hh;
            icon_hl_rect(cell_x, y, &hx, &hy, &hw, &hh);
            uint8_t fill = target ? 80 : selected ? (hovered ? 72 : 56) : 28;
            uint8_t edge = target ? 200 : selected ? (hovered ? 160 : 140) : 28;
            uui_glass_round_rect(wm_surface(), hx, hy, hw, hh, ugfx_char_h() / 2,
                                 ugfx_rgb(255, 255, 255), fill, edge);
        }

        // A REAL ICON IF THERE IS ONE, the letter tile if there is not.
        // The picture is composited (it has an alpha channel and a
        // rounded outline), so it sits on the wallpaper rather than in a
        // rectangle of its own -- which is the entire reason icons
        // waited for a codec with alpha.
        // A launcher's own artwork; a file's is the File Manager's for
        // its type (ufiletype.h), so the two views of one folder agree.
        const struct uimg *ico = icon_get(desktop_icon_art(i), px);
        // A hidden file -- shown only under the Folder Options' hidden
        // files -- at half strength, as the File Manager washes it.
        uint8_t op = !item_is_launcher(i) && item_name(i)[0] == '.' ? 128 : 255;
        if (g_thumb[i].px) {
            draw_thumb(&g_thumb[i], x, y, px, k_strcmp(desktop_icon_art(i), "file-video") == 0, op);
        } else if (ico) {
            ugfx_blit_alpha_faded(wm_surface(), x, y, ico->w, ico->h, ico->px, ico->w, op);
            draw_peeks(i, x, y, px, op);
        } else {
            ugfx_fill_rect(wm_surface(), x, y, px, px, ugfx_rgb(60, 90, 130));
            ugfx_draw_rect(wm_surface(), x, y, px, px, icon_fg);

            // The entry's Icon= character, falling back to the name's
            // first letter -- which is what this drew before desktop
            // entries existed, so an entry with no Icon= looks exactly
            // as it did.
            char ic = item_is_launcher(i) ? g_launch[i].glyph : 0;
            char initial[2] = { ic ? ic : item_name(i)[0], '\0' };
            int gx = x + (px - ugfx_text_width(initial)) / 2;
            int gy = y + (px - ugfx_char_h()) / 2;
            ugfx_draw_string(wm_surface(), gx, gy, initial, icon_fg, ugfx_rgb(60, 90, 130));
        }

        // CLIPPED to the cell pitch, not drawn free-hand. current_grid()
        // deliberately uses a fixed column width rather than sizing to
        // the longest label (see its comment), and the consequence used
        // to be accepted as a cosmetic quirk because the desktop was one
        // column deep -- there was nothing to the right to run into.
        // With a second column it stops being cosmetic: "Calculator
        // (ring 3)" printed straight over its neighbour's label and both
        // became unreadable. This is the bug class
        // docs/gui-guidelines.md names first -- gfx_draw_string() does
        // not clip, so anything in a fixed box needs the _clipped()
        // form.
        // SHADOWED, for the same reason the watermark below is: an icon
        // label sits on a wallpaper, and the flat DESKTOP_BG it used to
        // blend its anti-aliasing against stopped being what is behind
        // it. Every desktop shadows or outlines these -- macOS, GNOME
        // and KDE shadow, Windows outlines -- because no single ink is
        // legible on every photograph a person might choose.
        if (i != g_rename) draw_label(cell_x, y + px + 4, item_label(i), label_fg,
                                      g_fo.single_click && hovered);
    }
    draw_rename();   // over the icons, under the band

    // Version watermark, bottom right -- what build am I looking at, at
    // a glance, the way Windows marks a preview build. Deliberately dim
    // (a few steps off the background rather than UTHEME_WHITE): it is
    // for the moment you go looking for it, and a bright string in the
    // corner of every screenshot would compete with the actual content.
    //
    // SAUNAOS_VERSION_FULL, not SAUNAOS_VERSION -- it carries the commit and
    // the -dirty marker, which is the whole reason to want it on screen
    // (api/version.h). Right-aligned from its own measured width, so it
    // stays anchored when the version string or the font size changes.
    //
    // The build DATE goes underneath, because the version string cannot
    // answer "am I still running yesterday's build?" -- a whole day of
    // dev builds share one commit-and-dirty marker. It comes from its
    // own generated header (build_date.h) rather than version.h, at day
    // granularity, so that it rebuilds THIS file and not the tree; see
    // tools/build/gen_version.sh.
    {
        // Arrays, not literals: a stamp in a merged string section moves other strings with every build
        // (base/ubuild.h, tools/checks/check_stamps.py).
        SAUNAOS_STAMP_ARRAY(line_version, "SaunaOS " SAUNAOS_VERSION_FULL);
        SAUNAOS_STAMP_ARRAY(line_built, "built " SAUNAOS_BUILD_DATE);
        const char *lines[2] = { line_version, line_built };
        // SHADOWED AND TRANSPARENT, because the backdrop is a
        // user-chosen photograph. This was a dim blue on a hardcoded
        // DESKTOP_BG, which was exactly right while the desktop was a
        // flat colour and wrong the day wallpapers arrived: over a
        // light wallpaper the ink had almost no contrast left, and
        // every anti-aliased edge carried a halo of a colour that was
        // no longer anywhere on screen. It read as a rendering fault
        // rather than as a deliberately quiet watermark.
        //
        // Still deliberately quiet -- a light grey rather than white,
        // and the shadow is what carries it over a light wallpaper. It
        // is for the moment you go looking for it; a bright string in
        // the corner of every screenshot would compete with the
        // content.
        uint32_t fg = ugfx_rgb(198, 210, 220);
        int line_h = ugfx_char_h() + 2;
        // Bottom line sits one line above the taskbar; the block grows
        // UPWARDS, so adding a third line later moves nothing.
        int base_y = (screen_h - taskbar_h) - line_h - 8;
        int widest = ugfx_text_width(lines[0]) > ugfx_text_width(lines[1])
                   ? ugfx_text_width(lines[0]) : ugfx_text_width(lines[1]);
        int skip = !meets_clip(screen_w - widest - 16, base_y - line_h - 4, widest + 16, 2 * line_h + 8);
        for (int i = 0; i < 2 && !skip; i++) {
            int w = ugfx_text_width(lines[i]);
            // Each line right-aligned on its own width, so the two stay
            // flush to the same edge whatever the font or the strings.
            ugfx_draw_string_clipped_shadowed(wm_surface(), screen_w - w - 12,
                                              base_y - (1 - i) * line_h,
                                              w, lines[i], fg);
        }
    }

    // The band LAST, so it sits above every icon it crosses. Drawing is
    // immediate-mode here, so z-order is call order -- the same rule
    // apps/ui's popups follow.
    //
    // Glass, as the selection is: a faint fill the icons show through
    // and a firmer edge -- Windows' and KDE's band.
    int bx, by, bw, bh;
    if (rb_rect(&sel, &bx, &by, &bw, &bh)) {
        uui_glass_round_rect(wm_surface(), bx, by, bw, bh, 0, ugfx_rgb(255, 255, 255), 40, 200);
    }
}

// A band counts as a drag for the reload guard's purposes: its selection
// is a set of REGISTRY indices, so a reload underneath one would leave
// the user having selected different icons than the ones they swept.
int desktop_drag_active(void) { return drag.active || sel.armed; }

void desktop_entries_changed(void) {
    // The folder again, every launcher re-read (an app the entry names may
    // have come or gone): installed by reload_poll(), which resets what
    // indexed the list once more if its names changed.
    ask_reload(RL_PARSE);
    entries_reset();
}

static void entries_reset(void) {
    g_hover = -1;
    start_store_load();     // an entry that just arrived has history to find
    // The icon cache is NOT dropped: an app list's new artwork arrives
    // decoded with the list (wm_apps_worker.c), and dropping it here made
    // every visible icon decode again on the frame.
    positions_loaded = 0;   // re-read from DESKTOP_CONF_PATH, keyed by name
    rb_clear(&sel);         // indices into a table that just changed
    group_drag = 0;         // its snapshot indexes the table that changed
    band_drawn = 0;
    last_click_index = -1;
    last_click_tick = 0;
    // EVERY CELL MAY HAVE CHANGED, so all of them are damage. Leaving it
    // to "a frame with no damage is a full repaint" lost whenever the
    // clock damaged its strip in the same frame: new icons went undrawn
    // and old ones stayed where they had been.
    wm_damage_rect(0, 0, screen_w, screen_h - taskbar_h);
    WM_REDRAW();
}

int desktop_icon_selected(int i) { return rb_is_selected(&sel, i); }

// Which icon (if any) is under (mx, my) -- shared by click and
// right-click handling so they can't disagree about hitboxes.
static int icon_hit_test(int mx, int my) {
    desktop_load_positions();
    struct icon_grid g = current_grid();
    for (int i = 0; i < item_count(); i++) {
        if (!item_visible(i)) continue;
        int x, y, w, h;
        icon_box(&g, i, &x, &y, &w, &h);
        if (uui_hit(x, y, w, h, mx, my)) return i;
    }
    return -1;
}

static void damage_icon_hl(int i) {
    if (i < 0 || i >= item_count() || !item_visible(i)) return;
    struct icon_grid g = current_grid();
    int cx, cy, x, y, w, h;
    icon_grid_cell_rect(&g, icon_col[i], icon_row[i], &cx, &cy);
    icon_hl_rect(cx, cy, &x, &y, &w, &h);
    wm_damage_rect(x, y, w, h);
}

void desktop_update_hover(int mx, int my, int on_desktop) {
    int now = (on_desktop && !drag.active && !sel.armed) ? icon_hit_test(mx, my) : -1;
    if (now == g_hover) return;
    damage_icon_hl(g_hover);
    damage_icon_hl(now);
    g_hover = now;
    WM_REDRAW();
}

int desktop_hovered_icon(void) { return g_hover; }

int desktop_link_hovered(void) { return g_fo.single_click && g_hover >= 0; }

// EVERY ICON WHOSE HIGHLIGHT CHANGED, damaged by rect. `redraw_pending`
// alone is not enough: it repaints the whole screen only in a QUIET
// frame, and the taskbar clock is damaging one most seconds, so a
// deselected icon kept its highlight painted while the selection said
// otherwise -- which reads as clicking icons ADDING to the selection.
static void damage_selection_change(const uint32_t *before) {
    if (!before) {   // no snapshot to compare: everything may have changed
        wm_damage_rect(0, 0, screen_w, screen_h);
        return;
    }
    struct icon_grid g = current_grid();
    for (int i = 0; i < item_count(); i++) {
        int was = (before[i / 32] >> (i % 32)) & 1u;
        if (was == !!rb_is_selected(&sel, i)) continue;
        if (!item_visible(i)) continue;
        int x, y, w, h;
        // THE HIGHLIGHT'S rect, not the hit rect: what changed on
        // screen is what was filled, and icon_box() is strictly inside
        // it -- damaging that left the overhang painted.
        int cx, cy;
        icon_grid_cell_rect(&g, icon_col[i], icon_row[i], &cx, &cy);
        icon_hl_rect(cx, cy, &x, &y, &w, &h);
        wm_damage_rect(x, y, w, h);
    }
}

// The selection as it stands, a bit an item, for damage_selection_change()
// -- free() it. NULL without memory, which that reads as "all changed".
static uint32_t *snapshot_selection(void) {
    int words = (item_count() + 31) / 32;
    uint32_t *out = calloc((size_t)(words ? words : 1), sizeof *out);
    if (!out) return 0;
    for (int i = 0; i < item_count(); i++)
        if (rb_is_selected(&sel, i)) out[i / 32] |= 1u << (i % 32);
    return out;
}

void desktop_handle_click(int mx, int my) {
    desktop_load_positions();
    int idx = icon_hit_test(mx, my);
    uint64_t now = sys_ticks();
    uint32_t *sel_before = snapshot_selection();

    // Modifiers come from the LIVE keyboard state -- a click carries
    // none of its own. Ctrl adds to the selection, Shift too (both are
    // "extend" on every desktop this imitates); plain replaces.
    uint8_t mods = wm_rawin_pointer_mods();
    enum rb_mode mode = (mods & (KEY_MOD_CTRL | KEY_MOD_SHIFT))
                        ? RB_ADD : RB_REPLACE;

    if (idx < 0) {
        // Empty space: start a band. The selection is NOT cleared here
        // -- rb_end() does it, and only if this turns out to be a click
        // rather than a drag. Clearing now would make the icons flicker
        // dark the instant a band starts, which is the opposite of what
        // the band is for.
        rb_begin(&sel, mx, my, mode);
        last_click_index = -1;
        WM_REDRAW();
        free(sel_before);
        return;
    }

    int launched = 0;
    // SINGLE CLICK OPENS on the release (desktop_update_drag), and only a
    // plain click: Ctrl and Shift still select, as in Explorer.
    g_click_opens = g_fo.single_click && mode == RB_REPLACE;
    if (!g_fo.single_click && idx == last_click_index && now - last_click_tick <= udclick_ticks()) {
        item_activate(idx);
        last_click_index = -1; // avoid a third click within the window re-triggering as a double
        launched = 1;
    } else {
        // Pressing an icon that is ALREADY part of the selection keeps
        // the whole selection, so a drag can move the group -- pressing
        // a SELECTED item must not collapse to it (that is what release
        // without a drag does, below). Pressing an UNSELECTED icon
        // replaces the selection with just it. A modifier always adds.
        if (mode == RB_REPLACE) {
            if (!rb_is_selected(&sel, idx)) { rb_clear(&sel); rb_select(&sel, idx, 1); }
        } else {
            rb_select(&sel, idx, 1);
        }
        last_click_index = idx;
        last_click_tick = now;
    }

    // Arm a potential drag too, regardless of which branch above ran --
    // a plain click (no movement before release) just re-commits the
    // icon to the cell it's already in via desktop_update_drag(), so
    // this doesn't change the select/double-click behavior above.
    struct icon_grid g = current_grid();
    int ix, iy;
    icon_grid_cell_rect(&g, icon_col[idx], icon_row[idx], &ix, &iy);
    icon_drag_start(&drag, idx, mx, my, ix, iy);
    drag_px = ix;
    drag_py = iy;

    // A group drag when the grabbed icon is one of several selected;
    // otherwise the ordinary single-icon path. Snapshot every icon's
    // cell so the group offsets from where it started (see the state
    // declarations). group_drag stays 0 after a double-click launch.
    drag_moved = 0;
    drag_origin_px = ix;
    drag_origin_py = iy;
    group_drag = (!launched && drag.active &&
                  rb_is_selected(&sel, idx) && rb_selected_count(&sel) > 1);
    if (group_drag) {
        for (int i = 0; i < item_count(); i++) {
            drag_start_col[i] = icon_col[i];
            drag_start_row[i] = icon_row[i];
        }
    }

    damage_selection_change(sel_before);
    free(sel_before);
    WM_REDRAW();
}

// Whether (col, row) already belongs to some OTHER icon (not `exclude`,
// the one currently being dropped) -- O(item_count()), fine
// at this scale (a handful of icons).
static int cell_taken(int col, int row, int exclude) {
    for (int i = 0; i < item_count(); i++) {
        if (i == exclude) continue;
        if (icon_col[i] == col && icon_row[i] == row) return 1;
        if (home_col[i] == col && home_row[i] == row) return 1;
    }
    return 0;
}

// Nearest cell to (col, row) not already occupied by another icon --
// searches outward ring by ring (Chebyshev distance) so dropping an
// icon onto an already-occupied cell settles it into an adjacent free
// one instead of the two silently overlapping. Ties within a ring
// resolve to whichever cell the scan order (top row of the ring,
// left to right) hits first -- not a strict Euclidean-nearest
// tiebreak, but close enough at icon-grid scale. Always terminates:
// n icons can occupy at most n cells, so a search out to that many
// rings is guaranteed to find a free one.
static void nearest_free_cell(const struct icon_grid *g, int col, int row,
                               int exclude, int *out_col, int *out_row) {
    if (!cell_taken(col, row, exclude)) { *out_col = col; *out_row = row; return; }

    for (int radius = 1; radius <= item_count(); radius++) {
        for (int dr = -radius; dr <= radius; dr++) {
            for (int dc = -radius; dc <= radius; dc++) {
                // Skip the interior -- already checked at a smaller radius.
                if (dc > -radius && dc < radius && dr > -radius && dr < radius) continue;
                int c = col + dc, r = row + dr;
                if (c < 0 || c >= g->cols || r < 0 || r >= rows_that_fit()) continue;
                if (!cell_taken(c, r, exclude)) { *out_col = c; *out_row = r; return; }
            }
        }
    }
    *out_col = col; *out_row = row; // unreachable in practice -- see comment above
}

// A CELL OFF THE SCREEN -- past the last column or below the last row
// above the taskbar, after a smaller resolution or bigger icons -- is
// SHOWN in the nearest free cell that fits, and NOT SAVED: the saved
// cell is the icon's home, and a later bigger screen puts it back there
// (KDE Plasma keeps positions per screen size; Windows moves them for
// good). Only a drag or a sort writes a position. The pull-in is worked
// out again from the saved cells at every reload, so the same size
// always shows the same layout.
static void reflow_overflow(void) {
    if (!positions_loaded) return;   // the default layout already fits
    struct icon_grid g = current_grid();
    int limit = rows_that_fit();
    for (int i = 0; i < item_count(); i++) {
        if (!item_visible(i) || icon_col[i] < 0) continue;
        if (icon_col[i] < g.cols && icon_row[i] < limit) continue;
        int col = icon_col[i] >= g.cols ? g.cols - 1 : icon_col[i];
        int row = icon_row[i] >= limit ? limit - 1 : icon_row[i];
        int fc, fr;
        nearest_free_cell(&g, col, row, i, &fc, &fr);
        home_col[i] = icon_col[i];
        home_row[i] = icon_row[i];
        icon_col[i] = fc;
        icon_row[i] = fr;
    }
}

// Extra top margin damage_icon_row()/desktop_update_drag() pad their
// strip by -- desktop_draw_icons()'s selection-highlight rect
// (icon_selected_bg) draws 4px ABOVE an icon's own y (`y - 4`, see
// desktop_draw_icons()), which a strip anchored exactly at y wouldn't
// otherwise cover, leaving a thin stale sliver of highlight behind
// mid-drag (found by actually dragging an icon and looking, not by
// inspection -- see docs/decisions.md).
#define DESKTOP_DRAG_DAMAGE_MARGIN 4

// Reports a dragged icon's footprint as scene damage -- a full-width
// horizontal strip covering [top, top+cell_h) rather than a tight box
// around the icon square itself, deliberately: a label can visually
// run past its own cell into a neighboring column (desktop.h's own
// top comment covers why that's an accepted quirk, not a bug), and a
// tight box would leave stale label pixels behind as it drags through
// that overflow. Cheap enough at this scale (a handful of icon rows,
// not the whole screen) not to matter.
static void damage_icon_row(const struct icon_grid *g, int y) {
    wm_damage_rect(0, y - DESKTOP_DRAG_DAMAGE_MARGIN, screen_w,
                   g->cell_h + DESKTOP_DRAG_DAMAGE_MARGIN);
}

// The items the band tests against: every icon on the desktop, at the
// rect the draw and the hit test already agree on. Indices are g_files
// indices, so rb_is_selected(i) needs no second mapping.
static int band_count(void *ctx) {
    (void)ctx;
    return item_count();
}

static void band_item_rect(void *ctx, int i, int *x, int *y, int *w, int *h) {
    (void)ctx;
    struct icon_grid g = current_grid();
    icon_box(&g, i, x, y, w, h);   // icon plus its label, as hit-tested
}

static const struct rb_ops BAND_OPS = { band_count, band_item_rect };

// Damage the union of where the band was drawn and where it is now.
// Damaging only the new rect leaves the old outline behind -- the WM
// repaints declared damage only (docs/gui-guidelines.md).
static void damage_band(void) {
    int nx, ny, nw, nh;
    int have_new = rb_rect(&sel, &nx, &ny, &nw, &nh);

    if (band_drawn) {
        wm_damage_rect(band_x - 1, band_y - 1, band_w + 3, band_h + 3);
    }
    if (have_new) {
        wm_damage_rect(nx - 1, ny - 1, nw + 3, nh + 3);
    }
    band_drawn = have_new;
    band_x = nx; band_y = ny; band_w = nw; band_h = nh;
}

static void item_activate(int i);

// Single-click mode's open, on the release of a plain click.
static void single_click_open(int i) {
    if (i < 0) return;
    uint64_t now = sys_ticks();
    // The second click of a double is the same gesture, not a second open.
    if (i == g_opened_index && now - g_opened_tick <= udclick_ticks()) return;
    g_opened_index = i;
    g_opened_tick = now;
    item_activate(i);
}

void desktop_update_drag(int mx, int my, uint8_t buttons) {
    // A band in progress takes precedence: it is only ever armed when
    // the press missed every icon, so the two can never both be live.
    if (sel.armed) {
        if (buttons & 0x1) {
            int before = rb_selected_count(&sel);
            rb_motion(&sel, mx, my, &BAND_OPS, 0);
            damage_band();
            // Icons highlight and un-highlight AS the band sweeps, which
            // means their own rects need repainting whenever the set
            // changes -- the band's own rect does not cover them.
            if (rb_selected_count(&sel) != before) {
                wm_damage_rect(0, 0, screen_w, screen_h - taskbar_h);
            }
            WM_REDRAW();
            return;
        }
        rb_end(&sel);
        damage_band();          // erase the outline
        wm_damage_rect(0, 0, screen_w, screen_h - taskbar_h);
        WM_REDRAW();
        return;
    }

    if (!drag.active) return;

    if (buttons & 0x1) {
        int old_py = drag_py;
        drag_px = mx - drag.grab_off_x;
        drag_py = my - drag.grab_off_y;
        // A few pixels of slop before a press counts as a drag rather
        // than a click -- a click on a grouped icon singles it out (on
        // release, below), so a shaky hand must not silently drag.
        if (!drag_moved) {
            int ddx = drag_px - drag_origin_px, ddy = drag_py - drag_origin_py;
            if (ddx * ddx + ddy * ddy > 9) {
                drag_moved = 1;
                // An icon leaving its cell is also a drag the
                // compositor can offer to a window: its files go in
                // the drag slot now (the selection, if it is in it).
                {
                    static struct uclip c;   // ignored by the staging calls
                    int n = add_selection(&c, drag.index, uclip_drag_begin);
                    if (n > 0 && uclip_drag_commit(&c)) wm_dnd_start_desktop(n);
                    else if (n < 0) wm_logf("desktop: the drag slot refused the selection");
                }
            }
        }
        struct icon_grid g = current_grid();
        if (group_drag) {
            // The group is spread across the desktop, not one strip;
            // repaint the whole icon area. Cheap at this scale (a handful
            // of icons) and always correct.
            wm_damage_rect(0, 0, screen_w, screen_h - taskbar_h);
        } else {
            int top = (old_py < drag_py ? old_py : drag_py) - DESKTOP_DRAG_DAMAGE_MARGIN;
            int bottom = (old_py > drag_py ? old_py : drag_py) + g.cell_h;
            wm_damage_rect(0, top, screen_w, bottom - top);
        }
        WM_REDRAW();
        return;
    }

    struct icon_grid g = current_grid();

    // A WINDOW TOOK THE DROP (wm_dnd.c), or an ICON did (a folder, an
    // app, the Recycle Bin): the icon goes back to its cell -- the drag
    // was not a rearrangement. The folder re-lists on its next poll.
    if (wm_dnd_took_drop() || (drag_moved && drop_desktop_drag())) {
        wm_damage_rect(0, 0, screen_w, screen_h - taskbar_h);
        icon_drag_end(&drag);
        group_drag = 0;
        WM_REDRAW();
        return;
    }
    desktop_drop_hover(-1, -1);   // a click, or a drop that was nobody's
    int open_now = g_click_opens && !drag_moved ? drag.index : -1;
    g_click_opens = 0;

    // Group drop: move every selected icon by the primary's cell delta,
    // then settle each into the nearest free cell so a group landing
    // partly off-grid or onto occupied cells fans out rather than
    // stacking. A release that never became a drag singles the primary
    // out of the group instead (the only way to click one icon out of a
    // marquee'd set).
    if (group_drag) {
        if (!drag_moved) {
            rb_clear(&sel);
            rb_select(&sel, drag.index, 1);
        } else {
            int pcol, prow;
            icon_drag_update(&drag, &g, mx, my, &pcol, &prow);
            int dcol = pcol - drag_start_col[drag.index];
            int drow = prow - drag_start_row[drag.index];
            // Clear the movers first so a member's OLD cell never blocks
            // another member's target during nearest_free_cell().
            for (int i = 0; i < item_count(); i++) {
                if (rb_is_selected(&sel, i)) { icon_col[i] = -1; icon_row[i] = -1; }
            }
            for (int i = 0; i < item_count(); i++) {
                if (!rb_is_selected(&sel, i)) continue;
                if (!item_visible(i)) continue;
                int wc = drag_start_col[i] + dcol;
                int wr = drag_start_row[i] + drow;
                if (wc < 0) wc = 0;
                if (wc >= g.cols) wc = g.cols - 1;
                if (wr < 0) wr = 0;
                if (wr >= rows_that_fit()) wr = rows_that_fit() - 1;   // never saved below the taskbar
                int fc, fr;
                nearest_free_cell(&g, wc, wr, i, &fc, &fr);
                icon_col[i] = fc;
                icon_row[i] = fr;
                save_position(i);
            }
        }
        wm_damage_rect(0, 0, screen_w, screen_h - taskbar_h);
        icon_drag_end(&drag);
        group_drag = 0;
        if (g_auto_arrange) positions_loaded = 0;
        WM_REDRAW();
        single_click_open(open_now);
        return;
    }

    int col, row;
    icon_drag_update(&drag, &g, mx, my, &col, &row);
    if (row >= rows_that_fit()) row = rows_that_fit() - 1;   // as a group's: never below the taskbar
    nearest_free_cell(&g, col, row, drag.index, &col, &row);
    damage_icon_row(&g, drag_py); // wherever it was last dragged to...
    // A pulled-in icon DRAGGED back onto the cell it is shown in was put
    // there on purpose: saved, so a bigger screen keeps it (a click is not
    // a drag and saves nothing).
    if (col != icon_col[drag.index] || row != icon_row[drag.index] ||
        (drag_moved && home_col[drag.index] >= 0)) {
        icon_col[drag.index] = col;
        icon_row[drag.index] = row;
        save_position(drag.index);
    }
    int fx, fy;
    icon_grid_cell_rect(&g, icon_col[drag.index], icon_row[drag.index], &fx, &fy);
    damage_icon_row(&g, fy); // ...and wherever it actually settled (the snap itself)
    icon_drag_end(&drag);
    if (g_auto_arrange) {   // back into its place in the order
        positions_loaded = 0;
        wm_damage_rect(0, 0, screen_w, screen_h - taskbar_h);
    }
    WM_REDRAW();
    single_click_open(open_now);
}

// --- the desktop's verbs: open, copy, cut, paste, delete, new folder ----
//
// THE DESKTOP DOES NO FILE WORK ITSELF. A copy or a move is `/bin/cp -r`
// or `/bin/mv` spawned with an argv, a delete is `/bin/trash put` (to the
// Recycle Bin; Shift+Delete is `/bin/rm -r`, for good), an open
// is `/bin/open` -- the compositor must not block on a file operation,
// and those programs already exist (docs/conventions/INDEX.md, "long
// work belongs in a child process"). Only mkdir is a syscall, because
// it is one.

// On the worker (wm_spawn.h): a spawn reads the program's file. A failure
// is logged naming it.
static void spawn_argv(char *const *argv) { wm_spawn_argv(argv, 0, 0, 0); }

// `prog opt path...` over every path, in as many runs as a spawn's
// argument block needs (base/uargbatch.h) -- a large selection would not
// fit one.
static void spawn_paths(const char *prog, const char *opt, desk_path *paths, int n) {
    if (n <= 0) return;
    char **items = malloc((size_t)n * sizeof *items);
    if (!items) {
        wm_logf("desktop: no memory to run %s over %d item(s)", prog, n);
        return;
    }
    for (int i = 0; i < n; i++) items[i] = paths[i];
    char *const head[] = { (char *)prog, (char *)opt };
    if (uargbatch(head, 2, items, n, spawn_batch, 0) < 0)
        wm_logf("desktop: %s: %s", prog,
                errno == ENAMETOOLONG ? "skipped a path too long to pass" :
                errno == E2BIG        ? "the environment leaves no room for any path" :
                                        "no memory to run it");
    free(items);
}

// A launcher opens through the registry when the application database
// has its AppId -- single-instance and geometry rules live there -- and
// runs its Exec= directly when it does not (a launcher can outlive its
// entry).
static void launch_entry(const struct gui_app_entry *e) {
    for (int k = 0; k < gui_app_registry_count; k++)
        if (k_strcmp(gui_app_registry[k].app_id, e->app_id) == 0) {
            open_app(&gui_app_registry[k]);
            return;
        }
    char *words, **argv = uopen_exec_argv(e->exec, NULL, &words);
    if (!argv) {
        wm_logf("desktop: could not run %s", e->exec);
        return;
    }
    spawn_argv(argv);
    free(argv);
    free(words);
}

// The Start menu's "Add to desktop": a launcher file in the folder, as
// KDE copies the .desktop into ~/Desktop. Written from the registry's
// fields rather than copied, since the registry keeps no source
// filename; the folder poll picks it up like any new file.
void desktop_add_launcher(const struct gui_app *a) {
    char *path, *text, glyph[2] = { a->icon, '\0' };
    if (asprintf(&path, "%s/%s.desktop", DESKTOP_DIR, a->app_id) < 0) return;
    int n = asprintf(&text, "Name=%s\nExec=%s\nIcon=%s\nAppId=%s\n",
                     a->name, a->exec_path, a->icon_name[0] ? a->icon_name : glyph, a->app_id);
    if (n < 0) { free(path); return; }
    write_file_behind(path, text, (size_t)n);
}

static void item_activate(int i) {
    if (!item_visible(i)) return;
    if (item_is_bin(i)) {
        // The bin is a place, not a program: the File Manager, open on it.
        char *const argv[] = { "/bin/wm/apps/files", "trash:/", "trash:/", 0 };
        spawn_argv(argv);
        return;
    }
    if (item_is_launcher(i)) { launch_entry(&g_launch[i]); return; }
    char *path = item_path(i);
    if (!path) return;
    if (item_is_dir(i)) {
        // A folder opens in the File Manager, both panes there.
        char *const argv[] = { "/bin/wm/apps/files", path, path, 0 };
        spawn_argv(argv);
    } else {
        // A file opens by its association (`/bin/open`, mimeapps.conf).
        char *const argv[] = { "/bin/open", path, 0 };
        spawn_argv(argv);
    }
    free(path);
}

// The selection's paths, for the clipboard and the verbs. A launcher is
// a file here like any other: cut, copied and deleted as one.
// Heap strings: free each (paths_free() for a malloc'd list).
static int selected_paths(desk_path *paths, int cap) {
    int n = 0;
    for (int i = 0; i < item_count() && n < cap; i++)
        if (rb_is_selected(&sel, i) && (paths[n] = item_path(i))) n++;
    return n;
}

// The selection's paths, sized to it; *n is how many. NULL with *n 0 for
// an empty selection, or with no memory (logged).
static desk_path *selection_paths(int *n) {
    int want = rb_selected_count(&sel);
    *n = 0;
    if (!want) return 0;
    desk_path *p = malloc((size_t)want * sizeof *p);
    if (!p) {
        wm_logf("desktop: no memory for %d selected path(s)", want);
        return 0;
    }
    *n = selected_paths(p, want);
    return p;
}

static void clip_begin_copy(struct uclip *c) { uclip_begin(c, UCLIP_COPY); }
static void clip_begin_cut(struct uclip *c)  { uclip_begin(c, UCLIP_CUT); }

// Starts `c` with `begin`, then adds the selection's paths -- or, when it
// is empty, or `icon` (>= 0) is not in it, that one icon's. Returns how
// many went in, or -1 when one could not (its path, or the clipboard's
// room): the set is then refused whole, never committed short.
static int add_selection(struct uclip *c, int icon, void (*begin)(struct uclip *)) {
    int n = 0;
    begin(c);
    if (icon < 0 || rb_is_selected(&sel, icon))
        for (int i = 0; i < item_count(); i++) {
            if (!rb_is_selected(&sel, i)) continue;
            char *path = item_path(i);
            int ok = path && uclip_add(c, path);
            free(path);
            if (!ok) return -1;
            n++;
        }
    if (n == 0 && icon >= 0) {
        char *path = item_path(icon);
        int ok = path && uclip_add(c, path);
        free(path);
        if (!ok) return -1;
        n = 1;
    }
    return n;
}

static void clip_put(int op) {
    static struct uclip c;
    int n = add_selection(&c, -1, op == UCLIP_CUT ? clip_begin_cut : clip_begin_copy);
    if (n == 0) return;
    if (n < 0 || !uclip_commit(&c)) {
        wm_logf("desktop: clipboard refused %d item(s)", rb_selected_count(&sel));
        crash_notice_info(op == UCLIP_CUT ? "Nothing was cut" : "Nothing was copied",
                          "The clipboard could not take the selected items.", "tb-copy", 0, 0);
    }
}
static void menu_copy(void *ctx) { (void)ctx; clip_put(UCLIP_COPY); }
static void menu_cut(void *ctx)  { (void)ctx; clip_put(UCLIP_CUT); }

// Paste's engine, over any loaded payload: the clipboard's (Paste,
// Ctrl+V) or the drag slot's (a drop from another window).
static void paste_from(const struct uclip *c, int op);

static void menu_paste(void *ctx) {
    (void)ctx;
    static struct uclip c;
    uclip_load(&c);
    int op = uclip_op(&c);
    if (op == UCLIP_NONE || uclip_kind(&c) != UCLIP_KIND_FILES) { uclip_free(&c); return; }
    paste_from(&c, op);
    uclip_free(&c);
    // A CUT IS SPENT BY THE PASTE, the File Manager's rule (fm_jobs.c).
    if (op == UCLIP_CUT) (void)uclip_clear();
}

// A drop from ANOTHER window onto the desktop background: the files in
// the drag slot move here, or copy with Ctrl (the toolkit's rule).
static int drop_onto_target(desk_path *paths, int n);

static int drop_here(const struct uclip *c) {
    if (uclip_count(c) <= 0 || uclip_kind(c) != UCLIP_KIND_FILES) return 0;
    if (g_drop_on >= 0) {
        desk_path *paths = malloc((size_t)uclip_count(c) * sizeof *paths);
        if (!paths) {
            wm_logf("desktop: no memory for a drop of %d item(s)", uclip_count(c));
            return 1;
        }
        int n = 0;
        for (int i = 0; i < uclip_count(c); i++)
            if (uclip_path(c, i) && (paths[n] = strdup(uclip_path(c, i)))) n++;
        int r = drop_onto_target(paths, n);
        paths_free(paths, n);
        return r;
    }
    int copy = (wm_rawin_pointer_mods() & KEY_MOD_CTRL) != 0;
    paste_from(c, copy ? UCLIP_COPY : UCLIP_CUT);
    return 1;
}

int desktop_drop_here(int mx, int my) {
    (void)mx; (void)my;
    static struct uclip c;
    uclip_drag_load(&c);
    int r = drop_here(&c);
    uclip_free(&c);
    return r;
}

// --- Undo: the desktop's last file operation --------------------------------
//
// Ctrl+Z, the background menu's Undo row, or the card the operation shows
// -- Explorer's single Undo over file operations. ONE operation, the
// latest: the File Manager keeps a journal (base/ufileundo.h); the desktop
// keeps what a toast can offer. Taking it back RUNS PROGRAMS, as doing it
// did -- the compositor touches no file -- and the way back from a thing
// that MADE something is the Recycle Bin, never a delete (Explorer's
// rule: undoing a copy recycles the copy).
enum { UNDO_NONE, UNDO_MOVE, UNDO_COPY, UNDO_TRASH, UNDO_RENAME, UNDO_CREATE };
#define UNDO_MAX 32
static struct {
    int kind, n;
    char *from[UNDO_MAX];            // where each was ("" for a CREATE); heap
    char *to[UNDO_MAX];              // where each is now; heap
    char label[96];                  // "Moved 3 items to Box"
    uint32_t seq;                    // moves with every operation kept
} g_undo;
static uint32_t g_undo_card_seq;     // the operation the Undo card announced

static void undo_begin(int kind) {
    for (int i = 0; i < g_undo.n; i++) { free(g_undo.from[i]); free(g_undo.to[i]); }
    g_undo.kind = kind;
    g_undo.n = 0;
    g_undo.label[0] = '\0';
}

static void undo_add(const char *from, const char *to) {
    if (g_undo.n >= UNDO_MAX) return;
    char *f = strdup(from ? from : ""), *t = strdup(to ? to : "");
    if (!f || !t) {
        free(f);
        free(t);
        wm_logf("desktop: no memory to keep an undo step");
        return;
    }
    g_undo.from[g_undo.n] = f;
    g_undo.to[g_undo.n] = t;
    g_undo.n++;
}

// Where `src` lands in folder `dir`: what a move or copy into it makes.
static void undo_add_into(const char *src, const char *dir) {
    char *to = upath_join(dir, k_path_basename(src));
    if (to) undo_add(src, to);
    free(to);
}

static void undo_run(void);

// The card's button takes back what the card SAID, or nothing: by the time
// it is pressed Ctrl+Z may have undone that, or a newer operation be kept.
static void undo_from_card(void) {
    if (g_undo.kind != UNDO_NONE && g_undo.seq == g_undo_card_seq) undo_run();
    else wm_logf("desktop: the Undo card's operation is gone; nothing undone");
}

static void undo_run(void) {
    static char *argv[UNDO_MAX + 3];
    int k = 0;
    if (g_undo.kind == UNDO_NONE || !g_undo.n) return;
    if (g_undo.kind == UNDO_MOVE || g_undo.kind == UNDO_RENAME) {
        for (int i = 0; i < g_undo.n; i++) {
            char *const mv[] = { "/bin/mv", g_undo.to[i], g_undo.from[i], 0 };
            spawn_argv(mv);
        }
    } else {
        // A copy or a new item goes to the bin; a delete comes back out,
        // named by where it was (`trash restore /path`, the latest delete).
        int back = g_undo.kind == UNDO_TRASH;
        argv[k++] = "/bin/trash";
        argv[k++] = back ? "restore" : "put";
        for (int i = 0; i < g_undo.n; i++) argv[k++] = back ? g_undo.from[i] : g_undo.to[i];
        argv[k] = 0;
        spawn_argv(argv);
    }
    wm_logf("desktop: undid \"%s\"", g_undo.label);
    g_undo.kind = UNDO_NONE;
}

// Keep it, saying what it was; `card` also offers it on a notice card --
// for what a person may not have meant (a drop, a delete), not for a
// rename they just typed.
static void undo_commit(const char *verb, const char *where, int card) {
    if (!g_undo.n) { g_undo.kind = UNDO_NONE; return; }
    const char *one = k_path_basename(g_undo.kind == UNDO_CREATE ? g_undo.to[0] : g_undo.from[0]);
    char what[72];
    if (g_undo.n == 1) k_strlcpy(what, one, sizeof what);
    else k_snprintf(what, sizeof what, "%d items", g_undo.n);
    if (where) k_snprintf(g_undo.label, sizeof g_undo.label, "%s %s to %s", verb, what, where);
    else k_snprintf(g_undo.label, sizeof g_undo.label, "%s %s", verb, what);
    g_undo.seq++;
    wm_logf("desktop: can undo \"%s\"", g_undo.label);
    // THE CARD IS SHOWN ONCE, EVER: on every move it was noise within a
    // minute (the maintainer, 2026-10-10). Once teaches that Undo exists;
    // Ctrl+Z and the menu's Undo row carry it after that, as Explorer's do.
    char seen[8];
    if (!card || (wm_conf_get(DESKTOP_CONF_PATH, "UndoCardShown", seen, sizeof seen) && seen[0] == '1')) return;
    wm_conf_set(DESKTOP_CONF_PATH, "UndoCardShown", "1");
    g_undo_card_seq = g_undo.seq;
    crash_notice_action(g_undo.label, "Ctrl+Z or the desktop menu's Undo takes it back",
                        "tb-undo", "Undo", undo_from_card);
}

static void menu_undo(void *ctx) { (void)ctx; undo_run(); }

// Is `path` directly inside folder `dir`?
static int path_in_dir(const char *path, const char *dir) {
    const char *base = k_path_basename(path);
    size_t dl = k_strlen(dir);
    return base > path && (size_t)(base - path - 1) == dl && k_strncmp(path, dir, dl) == 0;
}

static void paste_from(const struct uclip *c, int op) {
    undo_begin(op == UCLIP_CUT ? UNDO_MOVE : UNDO_COPY);
    for (int i = 0; i < uclip_count(c); i++) {
        char *src = (char *)uclip_path(c, i);   // argv takes char *; nothing writes it
        if (!src) break;
        // Already on the desktop: nothing to do, and `cp` onto itself
        // would be an error said in a log nobody reads.
        if (path_in_dir(src, DESKTOP_DIR)) continue;
        if (op == UCLIP_CUT) {
            char *const argv[] = { "/bin/mv", src, (char *)DESKTOP_DIR, 0 };
            spawn_argv(argv);
        } else {
            char *const argv[] = { "/bin/cp", "-r", src, (char *)DESKTOP_DIR, 0 };
            spawn_argv(argv);
        }
        undo_add_into(src, DESKTOP_DIR);
    }
    undo_commit(op == UCLIP_CUT ? "Moved" : "Copied", "the desktop", 1);
}

// --- dropping ONTO an icon ------------------------------------------------
//
// A folder takes the files (Ctrl copies), an app opens them, the Recycle
// Bin deletes them -- Explorer's targets and GNOME's (chosen 2026-10-10).
// Every drag that crosses the desktop is asked here, its own icons' and a
// window's files alike, so the two cannot answer differently. NOTHING
// HERE READS THE DISK: an app's Handles= is the registry's, read with
// the entries, and the drag's first path is what decides what it opens.

static int item_is_bin(int i) {
    return item_is_launcher(i) && k_strcmp(g_launch[i].app_id, "trash") == 0;
}

static const struct gui_app *launcher_app(int i) {
    for (int k = 0; k < gui_app_registry_count; k++)
        if (k_strcmp(gui_app_registry[k].app_id, g_launch[i].app_id) == 0) return &gui_app_registry[k];
    return 0;
}

// Is `i` being dragged itself? It is never its own target.
static int being_dragged(int i) {
    if (!drag.active) return 0;
    return i == drag.index || (rb_is_selected(&sel, drag.index) && rb_is_selected(&sel, i));
}

// The paths a drag carries: the desktop's own (the selection, or the one
// icon), else the drag slot a window filled.
// Heap strings, as selected_paths()'s.
static int drag_paths(desk_path *paths, int cap) {
    if (drag.active) {
        int n = rb_is_selected(&sel, drag.index) ? selected_paths(paths, cap) : 0;
        if (n == 0 && cap > 0 && (paths[0] = item_path(drag.index))) n = 1;
        return n;
    }
    static struct uclip c;
    uclip_drag_load(&c);
    int n = 0;
    for (int i = 0; i < uclip_count(&c) && n < cap; i++)
        if (uclip_path(&c, i) && (paths[n] = strdup(uclip_path(&c, i)))) n++;
    uclip_free(&c);
    return n;
}

static const char *ext_of(const char *path) {
    const char *base = k_path_basename(path), *dot = 0;
    for (const char *p = base; *p; p++) if (*p == '.') dot = p;
    return dot && dot != base ? dot : 0;
}

static int verb_for(int t, const char *first) {
    if (item_is_bin(t)) return DROP_BIN;
    if (item_is_launcher(t)) {
        const struct gui_app *a = launcher_app(t);
        const char *ext = ext_of(first);
        return a && a->handles && ext && uopen_ext_matches(a->handles, ext) ? DROP_OPEN : DROP_CANT;
    }
    if (item_is_dir(t)) return (wm_rawin_pointer_mods() & KEY_MOD_CTRL) ? DROP_COPY : DROP_MOVE;
    return DROP_NONE;
}

void desktop_drop_hover(int mx, int my) {
    static char *first;
    int t = mx < 0 ? -1 : icon_hit_test(mx, my);
    if (t >= 0 && being_dragged(t)) t = -1;
    // The payload's first path is read once per icon entered, not per move.
    if (t >= 0 && t != g_drop_on) {
        desk_path one[1];
        free(first);
        first = drag_paths(one, 1) == 1 ? one[0] : 0;
    }
    int verb = t >= 0 ? verb_for(t, first ? first : "") : DROP_NONE;
    if (verb == DROP_NONE) t = -1;
    if (t == g_drop_on && verb == g_drop_verb) return;
    damage_icon_hl(g_drop_on);
    damage_icon_hl(t);
    g_drop_on = t;
    g_drop_verb = verb;
    const char *name = t >= 0 ? item_name(t) : "";
    const char *ext = ext_of(first ? first : "");
    switch (verb) {
    case DROP_MOVE: k_snprintf(g_drop_label, sizeof g_drop_label, "Move to %s", name); break;
    case DROP_COPY: k_snprintf(g_drop_label, sizeof g_drop_label, "Copy to %s", name); break;
    case DROP_OPEN: k_snprintf(g_drop_label, sizeof g_drop_label, "Open with %s", name); break;
    case DROP_BIN:  k_snprintf(g_drop_label, sizeof g_drop_label, "Move to %s", name); break;
    case DROP_CANT:
        if (ext) k_snprintf(g_drop_label, sizeof g_drop_label, "%s can't open %s files", name, ext);
        else k_snprintf(g_drop_label, sizeof g_drop_label, "%s can't open this", name);
        break;
    default: g_drop_label[0] = '\0'; break;
    }
    WM_REDRAW();
}

const char *desktop_drop_label(void) { return g_drop_on >= 0 ? g_drop_label : 0; }

// A release over the target: do what its label said, then forget it.
// Returns 1 when the drop was the target's -- a refusal (CANT) included,
// so the icons go back to their cells rather than being rearranged.
static int drop_onto_target(desk_path *paths, int n) {
    int t = g_drop_on, verb = g_drop_verb;
    if (t < 0 || verb == DROP_NONE) return 0;
    damage_icon_hl(t);
    g_drop_on = -1;
    g_drop_verb = DROP_NONE;
    WM_REDRAW();
    if (verb == DROP_MOVE || verb == DROP_COPY) {
        char *dest = item_path(t);
        if (!dest) return 1;
        size_t dl = k_strlen(dest);
        undo_begin(verb == DROP_MOVE ? UNDO_MOVE : UNDO_COPY);
        for (int i = 0; i < n; i++) {
            // Not into itself, nor into a folder inside itself.
            size_t pl = k_strlen(paths[i]);
            if (k_strcmp(paths[i], dest) == 0) continue;
            if (dl > pl && k_strncmp(dest, paths[i], pl) == 0 && dest[pl] == '/') continue;
            char *const mv[] = { "/bin/mv", paths[i], dest, 0 };
            char *const cp[] = { "/bin/cp", "-r", paths[i], dest, 0 };
            spawn_argv(verb == DROP_MOVE ? mv : cp);
            undo_add_into(paths[i], dest);
        }
        wm_logf("desktop: %s %d item(s) to %s", verb == DROP_MOVE ? "moved" : "copied", n, dest);
        undo_commit(verb == DROP_MOVE ? "Moved" : "Copied", item_name(t), 1);
        free(dest);
    } else if (verb == DROP_OPEN) {
        const struct gui_app *a = launcher_app(t);
        int opened = 0;
        for (int i = 0; a && i < n && opened < 8; i++) {
            const char *ext = ext_of(paths[i]);
            if (!ext || !uopen_ext_matches(a->handles, ext)) continue;
            char *words, **argv = uopen_exec_argv(a->exec_path, paths[i], &words);
            if (!argv) continue;
            spawn_argv(argv);
            free(argv);
            free(words);
            opened++;
        }
        wm_logf("desktop: opened %d item(s) with %s", opened, item_name(t));
    } else if (verb == DROP_BIN) {
        undo_begin(UNDO_TRASH);
        for (int i = 0; i < n; i++) undo_add(paths[i], 0);
        spawn_paths("/bin/trash", "put", paths, n);
        wm_logf("desktop: %d item(s) to the Recycle Bin", n);
        undo_commit("Moved", "the Recycle Bin", 1);
    } else {
        wm_logf("desktop: %s refused the drop", item_name(t));
    }
    return 1;
}

// The release of the desktop's OWN icon drag, over an icon.
static int drop_desktop_drag(void) {
    if (g_drop_on < 0) return 0;
    int n = drag.active && rb_is_selected(&sel, drag.index) ? rb_selected_count(&sel) : 1;
    desk_path *paths = malloc((size_t)n * sizeof *paths);
    if (!paths) {
        wm_logf("desktop: no memory for a drop of %d item(s)", n);
        return 0;
    }
    n = drag_paths(paths, n);
    int r = drop_onto_target(paths, n);
    paths_free(paths, n);
    return r;
}

// Delete asks first, through the WM's own confirm dialog, and moves the
// items to the Recycle Bin; Shift+Delete deletes them for good. The paths
// are snapshotted when the dialog opens: the selection may change under it.
static desk_path *g_del_paths;   // selection_paths()'s
static int g_del_count;
static int g_del_forever;
static char *g_del_msg;           // the dialog borrows it until the next opens
static void delete_confirmed(void) {
    if (g_del_forever) spawn_paths("/bin/rm", "-r", g_del_paths, g_del_count);
    else spawn_paths("/bin/trash", "put", g_del_paths, g_del_count);
    if (!g_del_forever) {   // a delete for good has nothing to take back
        undo_begin(UNDO_TRASH);
        for (int i = 0; i < g_del_count; i++) undo_add(g_del_paths[i], 0);
        undo_commit("Moved", "the Recycle Bin", 1);
    }
    paths_free(g_del_paths, g_del_count);
    g_del_paths = 0;
    g_del_count = 0;
}
static void delete_selected(int forever) {
    g_del_forever = forever;
    paths_free(g_del_paths, g_del_count);   // a dialog cancelled earlier left its snapshot
    g_del_paths = selection_paths(&g_del_count);
    if (g_del_count == 0) return;
    // Folder Options' "Ask before moving to the Recycle Bin"; a delete for
    // good always asks, as in Explorer -- Undo cannot take it back.
    if (!forever && !g_fo.confirm_delete) { delete_confirmed(); return; }
    // Built aside and swapped in: an open dialog still reads the old one.
    char *msg = 0;
    int made;
    if (g_del_count == 1) {
        const char *shown = k_path_basename(g_del_paths[0]);
        for (int i = 0; i < item_count(); i++) if (rb_is_selected(&sel, i)) { shown = item_label(i); break; }
        made = asprintf(&msg, forever ? "Permanently delete %s?"
                                      : "Move %s to the Recycle Bin?", shown);
    }
    else
        made = asprintf(&msg, forever ? "Permanently delete %d items?"
                                      : "Move %d items to the Recycle Bin?",
                        g_del_count);
    if (made < 0) { wm_logf("desktop: no memory to ask about a delete"); return; }
    free(g_del_msg);
    g_del_msg = msg;
    confirm_dialog_open_labelled(g_del_msg, forever ? "Delete" : "Move", "Cancel",
                                 delete_confirmed, 0);
}
static void menu_delete(void *ctx) {
    (void)ctx;
    delete_selected(0);
}

// "New folder", then "New folder 2", ... -- Explorer's and Dolphin's
// naming. A syscall rather than a child: mkdir is one operation.

// "New folder", "New folder 2", ...: the first free name, made, renamed
// in place, and undoable (to the bin).
// The name found and the item made on the worker; the rename and the undo
// step on the frame once it is there.
struct make_job { int folder, ok; char *path; };
static void make_run(void *ctx) {
    struct make_job *m = ctx;
    const char *stem = m->folder ? "New folder" : "New text document";
    const char *ext = m->folder ? "" : ".txt";
    for (int n = 1; n < 100; n++) {
        char *path;
        int made = n == 1 ? asprintf(&path, "%s/%s%s", DESKTOP_DIR, stem, ext)
                          : asprintf(&path, "%s/%s %d%s", DESKTOP_DIR, stem, n, ext);
        if (made < 0) return;
        struct sys_stat st;
        if (sys_stat(path, &st) == 0) { free(path); continue; }
        if (m->folder) {
            m->ok = sys_mkdir(path) >= 0;
        } else {
            int fd = sys_open(path, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC);
            m->ok = fd >= 0;
            if (m->ok) sys_close(fd);
        }
        m->path = path;
        return;
    }
}
static void make_done(void *ctx) {
    struct make_job *m = ctx;
    if (m->ok) {
        k_strlcpy(g_rename_pending, k_path_basename(m->path), sizeof g_rename_pending);
        undo_begin(UNDO_CREATE);
        undo_add(0, m->path);
        undo_commit("Created", 0, 0);
    } else {
        wm_logf("desktop: could not make %s", m->path ? m->path : "a new item");
    }
    free(m->path);
    free(m);
}
static void make_new(int folder) {
    struct make_job *m = calloc(1, sizeof *m);
    if (m) m->folder = folder;
    if (!m || !uworker_call(make_run, make_done, m)) {
        free(m);
        wm_logf("desktop: no memory to make a new item");
    }
}
static void menu_new_folder(void *ctx) { (void)ctx; make_new(1); }
static void menu_new_text(void *ctx) { (void)ctx; make_new(0); }

static void menu_open_item(void *ctx) { item_activate((int)(intptr_t)ctx); }

static void bin_empty_confirmed(void) {
    char *const argv[] = { "/bin/trash", "empty", 0 };
    spawn_argv(argv);
    wm_logf("desktop: emptied the Recycle Bin");
}
// System Settings, on Storage > Recycle Bin.
static void menu_bin_settings(void *ctx) {
    (void)ctx;
    char *const argv[] = { "/bin/wm/system/settings", UTRASH_SET_AGE, 0 };
    spawn_argv(argv);
}
static void menu_empty_bin(void *ctx) {
    (void)ctx;
    confirm_dialog_open_labelled("Permanently delete everything in the Recycle Bin?", "Empty", "Cancel",
                                 bin_empty_confirmed, 0);
}

// --- rename in place ---------------------------------------------------
//
// F2 or the icon menu's Rename: the caption becomes a field -- the
// toolkit's uui_textbox, as the File Manager's in-place rename is -- and
// Enter or a click anywhere else commits, Esc abandons. A FILE is renamed
// (sys_rename refuses an existing name rather than replacing it); a
// LAUNCHER's caption is its Name= key, so that is what changes and the
// file keeps its name, its saved position and its AppId -- KDE's rule
// for a .desktop file on the desktop.
static char *g_rename_path;    // its path when the edit began (heap)
static struct uui_textbox g_rename_box;

static int rename_rect(int *x, int *y, int *w, int *h) {
    if (g_rename < 0 || !item_visible(g_rename)) return 0;
    struct icon_grid g = current_grid();
    int cx, cy;
    icon_grid_cell_rect(&g, icon_col[g_rename], icon_row[g_rename], &cx, &cy);
    *x = cx + 2 + cell_pad();
    *y = cy + icon_px() + 2;
    *w = icon_col_w() - 4;
    *h = ugfx_char_h() + 6;
    return 1;
}

static void damage_rename(void) {
    if (g_rename >= 0) damage_icon_hl(g_rename);
    WM_REDRAW();
}

static void begin_rename(int i) {
    if (i < 0 || !item_visible(i)) return;
    if (g_rename >= 0) damage_rename();
    char *path = item_path(i);   // built first: a failure leaves any rename as it was
    if (!path) return;
    free(g_rename_path);
    g_rename_path = path;
    g_rename = i;
    const char *text = item_is_launcher(i) ? g_launch[i].name : k_path_basename(g_rename_path);
    uui_textbox_release(&g_rename_box);
    uui_textbox_init_max(&g_rename_box, text, UUI_TEXTBOX_NAME_MAX);
    uui_textbox_set_active(&g_rename_box, 1);
    g_rename_box.border = UUI_ROLE(accent);
    // The NAME selected, not the extension -- the File Manager's rule.
    int n = (int)k_strlen(text), stem = n;
    const char *dot = k_strrchr(text, '.');
    if (!item_is_launcher(i) && !item_is_dir(i) && dot && dot != text) stem = (int)(dot - text);
    uui_textbox_select(&g_rename_box, 0, stem);
    damage_rename();
}

// A launcher's new caption: its Name= line rewritten, every other line
// kept as it was. Small files only -- a .desktop entry is a few lines.
static void rename_launcher_now(const char *path, const char *name) {
    static char in[1024], out[1200];   // the worker's alone
    int fd = sys_open(path, 0);   // read-only
    if (fd < 0) { wm_logf("desktop: cannot read %s", path); return; }
    int n = (int)sys_read(fd, in, sizeof in - 1);
    sys_close(fd);
    if (n <= 0 || n >= (int)sizeof in - 1) { wm_logf("desktop: %s unreadable or too long", path); return; }
    in[n] = '\0';
    int o = 0, done = 0;
    for (const char *line = in; *line; ) {
        const char *nl = k_strchr(line, '\n');
        int len = nl ? (int)(nl - line) : (int)k_strlen(line);
        if (!done && len >= 5 && k_strncmp(line, "Name=", 5) == 0) {
            o += k_snprintf(out + o, sizeof out - (size_t)o, "Name=%s\n", name);
            done = 1;
        } else if (o + len + 1 < (int)sizeof out) {
            k_memcpy(out + o, line, (size_t)len);
            o += len;
            out[o++] = '\n';
        }
        line = nl ? nl + 1 : line + len;
        if (o >= (int)sizeof out - 1) break;
    }
    if (!done) o += k_snprintf(out + o, sizeof out - (size_t)o, "Name=%s\n", name);
    if (o <= 0 || o >= (int)sizeof out) return;
    fd = sys_open(path, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC);
    if (fd < 0) { wm_logf("desktop: cannot write %s", path); return; }
    if (sys_write(fd, out, (size_t)o) != o) wm_logf("desktop: short write to %s", path);
    sys_close(fd);
}

// A RENAME ON THE WORKER: a launcher's Name= rewritten, or the item itself
// renamed; the undo step on the frame once it took.
struct rename_job { int launcher, ok; char *from, *to, *name; };
static void rename_run(void *ctx) {
    struct rename_job *r = ctx;
    if (r->launcher) { rename_launcher_now(r->from, r->name); r->ok = 1; return; }
    r->ok = sys_rename(r->from, r->to) >= 0;
}
static void rename_done(void *ctx) {
    struct rename_job *r = ctx;
    if (!r->launcher && !r->ok) wm_logf("desktop: rename to %s refused", r->name);
    else if (!r->launcher) {
        undo_begin(UNDO_RENAME);
        undo_add(r->from, r->to);
        undo_commit("Renamed", r->name, 0);
    }
    free(r->from); free(r->to); free(r->name); free(r);
}
// Takes `to` (a heap string, NULL for a launcher).
static void rename_behind(int launcher, const char *from, char *to, const char *name) {
    struct rename_job *r = calloc(1, sizeof *r);
    if (r) {
        r->launcher = launcher;
        r->from = strdup(from);
        r->to = to;
        r->name = strdup(name);
    }
    if (!r || !r->from || !r->name || !uworker_call(rename_run, rename_done, r)) {
        wm_logf("desktop: no memory to rename %s", from);
        if (r) { free(r->from); free(r->name); free(r); }
        free(to);
    }
}

static void end_rename(int commit) {
    if (g_rename < 0) return;
    int i = g_rename;
    damage_rename();
    g_rename = -1;
    uui_textbox_set_active(&g_rename_box, 0);
    const char *to = uui_textbox_text(&g_rename_box);
    if (!commit || !to[0] || k_strchr(to, '/')) return;
    if (item_is_launcher(i)) {
        if (k_strcmp(to, g_launch[i].name) == 0) return;
        rename_behind(1, g_rename_path, 0, to);
    } else {
        if (k_strcmp(to, k_path_basename(g_rename_path)) == 0) return;
        char *dst = upath_join(DESKTOP_DIR, to);
        if (!dst) return;
        rename_behind(0, g_rename_path, dst, to);
    }
    // Asked AFTER the rename: the worker runs them in that order.
    desktop_entries_changed();
    wm_damage_rect(0, 0, screen_w, screen_h - taskbar_h);
}

// A left click anywhere while a caption is being edited: on the field it
// places the caret (1, consumed); anywhere else it commits and the click
// goes on to do what it would have done (0) -- Explorer's behaviour.
int desktop_rename_click(int mx, int my) {
    if (g_rename < 0) return 0;
    int x, y, w, h;
    if (rename_rect(&x, &y, &w, &h) && uui_hit(x, y, w, h, mx, my)) {
        uui_textbox_set_geometry(&g_rename_box, x, y, w, h);
        uui_textbox_ops.press(&g_rename_box, mx, my, 0);
        damage_rename();
        return 1;
    }
    end_rename(1);
    return 0;
}

int desktop_renaming(void) { return g_rename; }

static void draw_rename(void) {
    int x, y, w, h;
    if (!rename_rect(&x, &y, &w, &h)) return;
    uui_textbox_set_geometry(&g_rename_box, x, y, w, h);
    uui_textbox_draw(wm_surface(), &g_rename_box);
}

static void menu_rename(void *ctx) {
    (void)ctx;
    for (int i = 0; i < item_count(); i++)
        if (rb_is_selected(&sel, i)) { begin_rename(i); return; }
}

// Properties: the Properties app with the path, one window per item --
// it is not single-instance, so two can be compared (properties.c).
// Capped, as Explorer is not: a band over forty icons should not open
// forty windows.
#define DESKTOP_PROPERTIES_MAX 4
static void menu_properties(void *ctx) {
    (void)ctx;
    desk_path paths[DESKTOP_PROPERTIES_MAX];
    int n = selected_paths(paths, DESKTOP_PROPERTIES_MAX);
    for (int i = 0; i < n; i++) {
        char *const argv[] = { "/bin/wm/apps/properties", paths[i], 0 };
        spawn_argv(argv);
        free(paths[i]);
    }
}

static void menu_refresh(void *ctx);

// The keyboard's half when no window has the focus: Ctrl+C / Ctrl+X /
// Ctrl+V, Delete, F2 (rename), F5 (refresh) and Alt+Enter (properties);
// and EVERY key while a caption is being edited. Returns 1 if the key
// was the desktop's.
int desktop_handle_key(int key, unsigned mods) {
    if (g_rename >= 0) {
        if (key == '\n' || key == '\r') end_rename(1);
        else if (key == 0x1B) end_rename(0);
        else uui_textbox_key_mods(&g_rename_box, key, mods);
        damage_rename();
        return 1;
    }
    if (key == KEY_DELETE) { delete_selected((mods & KEY_MOD_SHIFT) != 0); return 1; }
    if (key == KEY_F2) { menu_rename(0); return 1; }
    if (key == KEY_F5) { menu_refresh(0); return 1; }
    if ((key == '\n' || key == '\r') && (mods & KEY_MOD_ALT)) { menu_properties(0); return 1; }
    if (!(mods & KEY_MOD_CTRL)) return 0;
    if (key == 'c' || key == 'C' || key == 0x03) { menu_copy(0);  return 1; }
    if (key == 'x' || key == 'X' || key == 0x18) { menu_cut(0);   return 1; }
    if (key == 'v' || key == 'V' || key == 0x16) { menu_paste(0); return 1; }
    if (key == 'z' || key == 'Z' || key == 0x1A) { undo_run(); return 1; }
    return 0;
}

// --- the desktop's context menu ---------------------------------------
//
// Windows' and KDE's shape: Open > (the launchers), then the desktop's
// own verbs, then Icon size > with a tick on the current one, then the
// way to the settings page. Static rows because context_menu_open_at()
// only borrows the pointer for as long as the menu stays open.
//
// OVER AN ICON the menu is that icon's -- Open, Cut, Copy, Delete,
// a launcher being a file too -- and the click SELECTS it first (the rule every file
// manager has, docs/conventions/INDEX.md), so the verbs act on what was
// pointed at. That is the per-icon identity desktop.h's top comment
// once said was missing: a file has one, a launcher's is "open it".

static void launch_from_menu(void *ctx) {
    open_app((const struct gui_app *)ctx);
}

// Settings from the desktop's menu, written on the worker (wm_conf.h);
// `then` once it took -- the value is in the config cache by then.
static void set_then(int rc, void *ctx) {
    if (rc != SETTING_INVALID && ctx) ((void (*)(void))ctx)();
}
static void set_behind(const char *name, const char *value, void (*then)(void)) {
    if (then) wm_setting_set(name, value, set_then, (void *)then);
    else wm_setting_set(name, value, 0, 0);
}

static void set_icon_size(void *ctx) {
    // Reloaded once it is written, not on the next generation poll.
    set_behind("desktop.icon_size", (const char *)ctx, icon_size_reload);
}

// Refresh: re-read the entries and the folder, drop the icon cache,
// repaint. What F5 does on every desktop.
static void menu_refresh(void *ctx) {
    (void)ctx;
    desktop_entries_changed();
    wm_damage_rect(0, 0, screen_w, screen_h);
    WM_REDRAW();
}

// Sort by name: the default layout, re-derived and SAVED, so a desktop
// rearranged by hand goes back to columns in name order.
// A two-word setting flipped from its checkbox row.
static void menu_toggle(void *ctx) {
    const char *key = ctx;
    int on = !k_strcmp(key, "desktop.auto_arrange") ? g_auto_arrange : g_show_icons;
    set_behind(key, on ? "off" : "on", 0);
}

// Sort by: the order is the setting, and the icons are laid out in it
// again -- every cell the user chose forgotten, as Explorer's Sort by.
static void sort_now(void) {
    arrange_reload();   // a new key sorts there; the same key again sorts here
    resort();
}
static void menu_sort(void *ctx) {
    if (ctx) set_behind("desktop.sort_by", (const char *)ctx, sort_now);
    else sort_now();
}

static void resort(void) {
    for (int i = 0; i < item_count(); i++) {
        char *key = item_key(i);
        // An unset, not "": an empty value of the person's is none, so the
        // machine's old cell would show through; the unset's tombstone hides it.
        if (key) wm_conf_unset(DESKTOP_CONF_PATH, key);
        free(key);
    }
    positions_loaded = 0;
    desktop_load_positions();
    for (int i = 0; i < item_count(); i++)
        if (icon_col[i] >= 0) save_position(i);
    wm_damage_rect(0, 0, screen_w, screen_h);
    WM_REDRAW();
}

// The last row opens System Settings, found by its app id so a renamed
// entry still opens it, and called by the app's own name -- it opens the
// whole app, not a desktop page. Windows ("Personalize") and KDE
// ("Configure Desktop and Wallpaper") end their menu the same way.
static void menu_settings(void *ctx) {
    (void)ctx;
    for (int i = 0; i < gui_app_registry_count; i++) {
        const struct gui_app *app = &gui_app_registry[i];
        if (app->app_id && k_strcmp(app->app_id, "settings") == 0) { open_app(app); return; }
    }
    wm_logf("desktop: no System Settings entry to open");
}

// Open > groups the desktop's apps by their Start-menu folder (Category=),
// so the list has no cap to fall off -- it used to stop at sixteen and
// lose whatever sorted last. KDE's and Openbox's root menus are this shape.
#define DESKTOP_OPEN_CATS 12
#define DESKTOP_OPEN_APPS 48

static int build_open_menu(struct context_menu_item *cats, struct context_menu_item *apps) {
    int napps = gui_app_visible_count(GUI_SHOW_DESKTOP);
    if (napps > DESKTOP_OPEN_APPS) napps = DESKTOP_OPEN_APPS;
    static char cat_icons[DESKTOP_OPEN_CATS][24];
    int ncat = 0, k = 0;
    // Visible apps come sorted by (category, name), so a category is a run.
    for (int i = 0; i < napps; i++) {
        struct gui_app *app = gui_app_visible_at(GUI_SHOW_DESKTOP, i);
        const char *key = app->category ? app->category : "";
        if (ncat == 0 || k_strcmp(key, (const char *)cats[ncat - 1].ctx) != 0) {
            if (ncat == DESKTOP_OPEN_CATS) break;
            k_snprintf(cat_icons[ncat], sizeof cat_icons[ncat], "cat-%s", key);
            cats[ncat] = (struct context_menu_item){ .label = gui_app_cat_label_for(key),
                                                     .ctx = (void *)key, .sub = &apps[k],
                                                     .icon = cat_icons[ncat] };
            ncat++;
        }
        apps[k++] = (struct context_menu_item){ .label = app->name, .on_select = launch_from_menu,
                                                .ctx = (void *)app,
                                                .icon = app->icon_name[0] ? app->icon_name : 0 };
        cats[ncat - 1].sub_count++;
    }
    return ncat;
}

// Is there anything on the clipboard the desktop can paste? Asked when
// the menu opens, so Paste greys out instead of doing nothing.
static int can_paste(void) {
    static struct uclip c;
    uclip_load(&c);
    int can = uclip_op(&c) != UCLIP_NONE && uclip_kind(&c) == UCLIP_KIND_FILES;
    uclip_free(&c);
    return can;
}

void desktop_handle_right_click(int mx, int my) {
    static struct context_menu_item cats[DESKTOP_OPEN_CATS];
    static struct context_menu_item apps[DESKTOP_OPEN_APPS];
    static struct context_menu_item sizes[3];
    static struct context_menu_item items[16];
    int k = 0;
    if (g_rename >= 0) end_rename(1);

    int idx = icon_hit_test(mx, my);
    if (idx >= 0) {
        // The click selects the icon first, unless it is already in the
        // set -- right-clicking one of five must offer to act on five.
        if (!rb_is_selected(&sel, idx)) { rb_clear(&sel); rb_select(&sel, idx, 1); }
        WM_REDRAW();
        // The Recycle Bin alone is a place, not a file: Open and Empty.
        if (item_is_bin(idx) && rb_selected_count(&sel) == 1) {
            items[k++] = (struct context_menu_item){ .label = "Open", .on_select = menu_open_item,
                                                     .ctx = (void *)(intptr_t)idx,
                                                     .icon = UUI_VI_OPEN, .tint = UUI_VT_OPEN };
            items[k++] = (struct context_menu_item){ .label = "Empty Recycle Bin", .on_select = menu_empty_bin,
                                                     .icon = UUI_VI_EMPTY_BIN, .tint = UUI_VT_EMPTY_BIN,
                                                     .disabled = !g_bin_full };
            items[k++] = (struct context_menu_item){ .separator = 1 };
            items[k++] = (struct context_menu_item){ .label = "Recycle Bin settings...", .on_select = menu_bin_settings,
                                                     .icon = UUI_VI_SETTINGS, .tint = UUI_VT_SETTINGS };
            context_menu_open_at(mx, my, items, k);
            return;
        }
        // Windows 11's shape: the file verbs as a strip of buttons, then
        // the rows. Rename names one thing, so it greys out for several.
        int one = rb_selected_count(&sel) == 1;
        items[k++] = (struct context_menu_item){ .label = "Cut", .on_select = menu_cut, .strip = 1,
                                                 .icon = UUI_VI_CUT, .tint = UUI_VT_CUT, .accel = "Ctrl+X" };
        items[k++] = (struct context_menu_item){ .label = "Copy", .on_select = menu_copy, .strip = 1,
                                                 .icon = UUI_VI_COPY, .tint = UUI_VT_COPY, .accel = "Ctrl+C" };
        items[k++] = (struct context_menu_item){ .label = "Rename", .on_select = menu_rename, .strip = 1,
                                                 .icon = UUI_VI_RENAME, .tint = UUI_VT_RENAME, .accel = "F2",
                                                 .disabled = !one };
        items[k++] = (struct context_menu_item){ .label = "Delete", .on_select = menu_delete, .strip = 1,
                                                 .icon = UUI_VI_DELETE, .tint = UUI_VT_DELETE, .accel = "Del" };
        items[k++] = (struct context_menu_item){ .separator = 1 };
        items[k++] = (struct context_menu_item){ .label = "Open", .on_select = menu_open_item,
                                                 .ctx = (void *)(intptr_t)idx,
                                                 .icon = UUI_VI_OPEN, .tint = UUI_VT_OPEN };
        items[k++] = (struct context_menu_item){ .label = "Properties", .on_select = menu_properties,
                                                 .icon = UUI_VI_PROPERTIES, .tint = UUI_VT_PROPERTIES, .accel = "Alt+Enter" };
        context_menu_open_at(mx, my, items, k);
        return;
    }

    int ncat = build_open_menu(cats, apps);
    static const char *const words[3] = { "small", "medium", "large" };
    static const char *const labels[3] = { "Small", "Medium", "Large" };
    for (int i = 0; i < 3; i++) {
        sizes[i] = (struct context_menu_item){ .label = labels[i],
                                               .on_select = set_icon_size,
                                               .ctx = (void *)words[i],
                                               .checked = k_strcmp(g_icon_size, words[i]) == 0 };
    }

    static struct context_menu_item news[2], sorts[4];
    static char undo_label[112];
    news[0] = (struct context_menu_item){ .label = "Folder", .on_select = menu_new_folder,
                                          .icon = UUI_VI_NEW_FOLDER, .tint = UUI_VT_NEW_FOLDER };
    news[1] = (struct context_menu_item){ .label = "Text document", .on_select = menu_new_text,
                                          .icon = UUI_VI_NEW_FILE, .tint = UUI_VT_NEW_FILE };
    static const char *const sort_words[4] = { "name", "type", "size", "date" };
    static const char *const sort_labels[4] = { "Name", "Type", "Size", "Date modified" };
    for (int s2 = 0; s2 < 4; s2++)
        sorts[s2] = (struct context_menu_item){ .label = sort_labels[s2], .on_select = menu_sort,
                                                .ctx = (void *)sort_words[s2], .checked = g_sort_by == s2 };
    if (g_undo.kind != UNDO_NONE) k_snprintf(undo_label, sizeof undo_label, "Undo: %s", g_undo.label);
    else k_strlcpy(undo_label, "Undo", sizeof undo_label);

    items[k++] = (struct context_menu_item){ .label = "Open", .sub = cats, .sub_count = ncat,
                                             .icon = UUI_VI_OPEN, .tint = UUI_VT_OPEN };
    items[k++] = (struct context_menu_item){ .separator = 1 };
    items[k++] = (struct context_menu_item){ .label = "New", .sub = news, .sub_count = 2,
                                             .icon = UUI_VI_NEW_FILE, .tint = UUI_VT_NEW_FILE };
    items[k++] = (struct context_menu_item){ .label = "Paste", .on_select = menu_paste,
                                             .icon = UUI_VI_PASTE, .tint = UUI_VT_PASTE,
                                             .accel = "Ctrl+V", .disabled = !can_paste() };
    items[k++] = (struct context_menu_item){ .label = undo_label, .on_select = menu_undo,
                                             .icon = UUI_VI_UNDO, .tint = UUI_VT_UNDO,
                                             .accel = "Ctrl+Z", .disabled = g_undo.kind == UNDO_NONE };
    items[k++] = (struct context_menu_item){ .separator = 1 };
    items[k++] = (struct context_menu_item){ .label = "Refresh", .on_select = menu_refresh,
                                             .icon = UUI_VI_REFRESH, .tint = UUI_VT_REFRESH, .accel = "F5" };
    items[k++] = (struct context_menu_item){ .label = "Sort by", .sub = sorts, .sub_count = 4,
                                             .icon = "tb-sort", .tint = UTHEME_ACT_ARRANGE };
    items[k++] = (struct context_menu_item){ .label = "Icon size", .sub = sizes, .sub_count = 3,
                                             .icon = "tb-icons", .tint = UTHEME_ACT_VIEW };
    items[k++] = (struct context_menu_item){ .label = "Auto arrange icons", .on_select = menu_toggle,
                                             .ctx = (void *)"desktop.auto_arrange", .checked = g_auto_arrange };
    items[k++] = (struct context_menu_item){ .label = "Show desktop icons", .on_select = menu_toggle,
                                             .ctx = (void *)"desktop.show_icons", .checked = g_show_icons };
    items[k++] = (struct context_menu_item){ .separator = 1 };
    items[k++] = (struct context_menu_item){ .label = "System Settings", .on_select = menu_settings,
                                             .icon = UUI_VI_SETTINGS, .tint = UUI_VT_SETTINGS };
    context_menu_open_at(mx, my, items, k);
}
