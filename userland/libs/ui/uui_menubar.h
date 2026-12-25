#ifndef UUI_MENUBAR_H
#define UUI_MENUBAR_H

#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_primitives.h"
#include "ui/uui_widget.h"

#ifdef __cplusplus
extern "C" {
#endif

// uui_menubar -- a menu bar with nested pull-down menus, the control
// Windows and KDE both put across the top of an application window.
//
// THE MENU IS A STATIC TREE, DECLARED, NOT BUILT
// ----------------------------------------------
// Toykit has no allocator, so there is no uui_menu_add(). A menu is
// const arrays that point at each other, which nests to any depth and
// reads like the menu looks:
//
//     static const struct uui_menu_item recent[] = {
//         UUI_MENU("notes.txt", CMD_R0, 0),
//         UUI_MENU("todo.txt",  CMD_R1, 0),
//     };
//     static const struct uui_menu_item file[] = {
//         UUI_MENU("New",       CMD_NEW,  "Ctrl-N"),
//         UUI_MENU("Open...",   CMD_OPEN, "Ctrl-O"),
//         UUI_SUBMENU_CODE("Recent", recent, CMD_RECENT),
//         UUI_MENU_SEP,
//         UUI_MENU("Exit",      CMD_EXIT, "Esc"),
//     };
//     static const struct uui_menu_item bar[] = {
//         UUI_SUBMENU("File", file),
//         UUI_SUBMENU("Edit", edit),
//     };
//     uui_menubar_init(&g_menu, bar, 2);
//
// A commit arrives as the item's `code`, from uui_menubar_release() or
// uui_menubar_key() -- the same shape uui_button_group_release() already
// has, so an app routes both through one act_on(code).
//
// STATE IS ASKED FOR, NOT STORED IN THE TREE
// ------------------------------------------
// Whether "Save" is greyed out or "Word wrap" is ticked changes as the
// document does, and the tree is const. So there is no flags field to
// keep in sync: set `item_flags` and the widget ASKS, per item, every
// time it draws or hit-tests. That is GTK's action-state model rather
// than Win32's EnableMenuItem(), and it means an app can never forget to
// update the menu -- there is nothing to update.
//
// WHERE THE POPUP GOES
// --------------------
// On Windows a popped-up menu is a real HWND of the built-in #32768
// class, positioned in SCREEN coordinates and constrained against the
// monitor work area; on KDE it is a Qt::Popup toplevel, which under
// Wayland is an xdg_popup with a positioner the compositor resolves. In
// both, the menu is its own surface and may extend far outside the
// window that owns it.
//
// Each open level here is such a surface (ui/uui_popup.h): the widget
// hands the compositor the anchor -- a title, a row, the cursor -- and
// the side it prefers, and is told where the popup landed, in the same
// content coordinates every rect here is already in. So `level[].x/y`
// mean what they always did, hit-testing and `describe` are untouched,
// and only draw_level() moves: it paints into the popup's own surface
// with the level's origin subtracted.
//
// WITH NO PROVIDER -- no compositor popup, or a refusal -- the level is
// drawn inside the window instead, placed by the same flip/slide/clamp
// against the BOUNDS RECTANGLE the caller supplies
// (uui_menubar_set_bounds), which is the window's content area. That is
// the whole of the fallback, and it is the behaviour every menu here had
// until the surface existed.

// --- an item -----------------------------------------------------------

struct uui_menu_item {
    // NULL makes this a SEPARATOR. Nothing else about the item is read.
    const char *label;

    // Right-aligned reminder text ("Ctrl+O"). The widget does not bind it;
    // uapp does, for an app with desc.on_command (ui/uapp.h), so the label
    // and the key are one source of truth -- an older app handles the key
    // itself and this is only its label. On a SUBMENU
    // it is the branch's current value ("Speed  Auto >"), drawn before the
    // arrow; point it at the app's own buffer to keep it current.
    const char *accel;

    // Delivered to the app on commit. A submenu may carry one too, so
    // `item_flags` can grey out a whole branch (an empty Recent list) --
    // it is never committed, only queried.
    int code;

    // Non-NULL makes this a SUBMENU. `sub_count` is its length.
    const struct uui_menu_item *sub;
    int sub_count;

    // --- optional, after `sub_count` so every positional initialiser
    // above keeps its meaning --------------------------------------------

    // The row's icon, an icon_get() name drawn in the gutter, and its
    // colour -- uui_toolbar_item's `tint` exactly: 0 keeps the icon's own
    // ink, a small number is a theme ACTION ROLE (what the command does),
    // anything else an 0xAARRGGBB. A tick, when the item is checked, takes
    // the gutter instead.
    const char *icon;
    uint32_t tint;
    unsigned style; // UUI_MIS_*

    // A ROW BUTTON -- Windows' jump-list pin: an icon at the row's right
    // end, drawn while the row is hot, its name `btn_tip` under it while
    // the pointer is on it. A click there commits `btn_code` instead of
    // `code`; the keyboard never reaches it, so the same command belongs
    // somewhere a key does too.
    const char *btn_icon;
    int btn_code;
    const char *btn_tip;
};

// What `item_flags` may return. Absent = an ordinary enabled item.
#define UUI_MI_CHECKED  0x01 // draws a tick in the left gutter
#define UUI_MI_DISABLED 0x02 // greyed, unhittable, skipped by the arrows

// THE COMMAND STRIP: an icon-only button in a row across the menu's top
// -- Windows 11's Cut/Copy/Rename/Delete. Only a LEADING run of items may
// carry it; the hovered button names itself in a tip under the strip,
// since an icon alone is not a label. Its own `icon` is required.
#define UUI_MIS_STRIP 0x01
// A SECTION CAPTION ("Recent Files", "Tasks" -- Windows' jump list,
// QMenu::addSection): grey, in the bold face, shorter than a row, and
// never hovered, selected or committed -- the arrows and a letter step
// over it as over a separator. Its `code` is never asked about.
#define UUI_MIS_HEADER 0x02
// THE ACCEL SLOT IS A NOTE, not a key: drawn where a key is, dimmed, and
// never bound or listed as one (Recent files' folder beside each name).
#define UUI_MIS_NOTE 0x04

#define UUI_MENU(label_, code_, accel_) { (label_), (accel_), (code_), 0, 0, 0, 0, 0, 0, 0, 0 }
#define UUI_MENU_ICON(label_, code_, accel_, icon_, tint_) \
    { (label_), (accel_), (code_), 0, 0, (icon_), (tint_), 0, 0, 0, 0 }
#define UUI_MENU_SEP                    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }
#define UUI_MENU_HEADER(label_)         { (label_), 0, -1, 0, 0, 0, 0, UUI_MIS_HEADER, 0, 0, 0 }
#define UUI_SUBMENU(label_, arr_) \
    { (label_), 0, 0, (arr_), (int)(sizeof(arr_) / sizeof((arr_)[0])), 0, 0, 0, 0, 0, 0 }
#define UUI_SUBMENU_CODE(label_, arr_, code_) \
    { (label_), 0, (code_), (arr_), (int)(sizeof(arr_) / sizeof((arr_)[0])), 0, 0, 0, 0, 0, 0 }

// How many popups may be open at once -- the bar's own row is not one of
// them, so this is the nesting depth BELOW a title. 5 is past anything a
// sane menu does and costs one small array.
#define UUI_MENU_MAX_DEPTH 5

struct uui_menu_level {
    const struct uui_menu_item *items;
    int count;
    int x, y, w, h;   // content coordinates, whichever surface it is drawn on
    int hot;      // highlighted row, or -1
    int parent;   // index in the level above that opened this one
    int surf;     // its popup surface (ui/uui_popup.h), or 0 = in-window
    // A LEVEL TALLER THAN IT MAY BE SCROLLS (Win32's and GTK's menus):
    // `scroll` set, an arrow strip at the top and bottom, and the rows
    // from `top` (an index past the strip) shown between them.
    int scroll, top;
};

struct uui_menubar {
    // The bar strip itself.
    int x, y, w, h;

    const struct uui_menu_item *items;
    int count;

    // -1 when closed, else the index of the open title.
    int open_root;
    int hot_root;  // hovered title, or -1

    struct uui_menu_level level[UUI_MENU_MAX_DEPTH];
    int depth;     // open popups; 0 when closed

    // Where an IN-WINDOW popup is allowed to be -- the fallback when no
    // popup surface is granted. See the header comment.
    int bx, by, bw, bh;
    int bounds_set;    // set_bounds() called: an in-window level is capped at bh
    int px, py;        // the pointer's last motion, which level a wheel turns

    // Asked per item; NULL means every item is enabled and unticked.
    unsigned (*item_flags)(int code);

    // A title or submenu is ABOUT TO OPEN: called with its row's code
    // before its rows are read -- Qt's QMenu::aboutToShow, where a menu
    // filled at run time (ui/uui_recent.h) is brought up to date. It may
    // repoint a submenu row's `sub` and `sub_count` (in a table it owns,
    // KEEPING IT A SUBMENU: an open level's rows were measured with it)
    // and change the flags it will answer -- nothing else of an open level.
    void (*about_to_show)(int code);

    // The code a commit produced, for the ROUTED path only -- see
    // uui_menubar_ops below. -1 when there is nothing waiting.
    int committed;

    // FOLDED into a toolbar's ≡ (uui_menubar_open_folded() below): the
    // strip takes no room, draws nothing and has no titles to hit.
    int folded;
    struct uui_menu_item *fold_items;   // the ≡ popup's rows, grown on open
    int fold_cap;
    // Set by uui_onebar_load(): Ctrl+M is this bar's, so uapp gives it to
    // an app without on_command BEFORE the focused widget (it arrives as
    // Enter's 0x0D, which a focused button would take as a press).
    int onebar;

    // Every colour defaults to UUI_COLOR_UNSET and resolves at draw time:
    // the popup's from ui/uui_popup.h's card, so every menu matches.
    uint32_t bar_bg, fg, popup_bg, hot_bg, border, accel_fg, disabled_fg;
};

void uui_menubar_init(struct uui_menubar *m, const struct uui_menu_item *items,
                       int count);

// Row `index`'s button at `level` (absolute, as uui_menubar_item_rect()),
// 1 when it has one in view. And whether the pointer is on a hot row's
// button at `level` -- what a caller tracking hover repaints on.
int uui_menubar_row_button_rect(const struct uui_menubar *m, int level, int index,
                                int *x, int *y, int *w, int *h);
int uui_menubar_button_hot(const struct uui_menubar *m, int level);

// The strip's rect. Popup bounds default to it if never set, which is
// almost never what you want -- call set_bounds too.
void uui_menubar_set_geometry(struct uui_menubar *m, int x, int y, int w, int h);
void uui_menubar_set_bounds(struct uui_menubar *m, int x, int y, int w, int h);

// Preferred minimum for the strip: every title side by side. Width 0
// would be wrong here -- a bar narrower than its titles clips them.
void uui_menubar_natural_size(const struct uui_menubar *m, int *out_w, int *out_h);
// Its height alone -- what an app laying out by hand asks, and ten
// of them wrapped natural_size() to answer it.
static inline int uui_menubar_height(const struct uui_menubar *m) {
    int h = 0;
    uui_menubar_natural_size(m, 0, &h);
    return h;
}

// The strip. Draw it with the rest of the window's chrome.
// The size a menu row's icon is drawn at, under the spacing setting now
// in force -- what to decode a menu's icons at ahead of its first open.
int uui_menubar_icon_px(void);

void uui_menubar_draw(struct ugfx_surface *s, const struct uui_menubar *m);

// **Call this AFTER every other widget has drawn.** Drawing is
// immediate-mode, so z-order is call order -- the same rule
// uui_dropdown_draw_popup() states, and the same bug if ignored: the
// menu is painted over by whatever draws next.
void uui_menubar_draw_popup(struct ugfx_surface *s, const struct uui_menubar *m);

// --- input -------------------------------------------------------------
//
// A menu bar OPENS ON PRESS. That is the documented exception to
// docs/gui-guidelines.md's press-then-commit-on-release rule, and it is
// how Windows, KDE, macOS and GTK all behave: pressing a title shows its
// menu immediately, and you may then either release and click an item,
// or keep the button held and release over the item you want. The COMMIT
// still happens on release, which is the half of the rule that protects
// the user -- pressing "Exit" and dragging off it does nothing.

int uui_menubar_is_open(const struct uui_menubar *m);

// 1 if the point is on the bar or on any open popup. An app uses this to
// keep a click that dismisses a menu from also landing on the text
// underneath.
int uui_menubar_hit(const struct uui_menubar *m, int cx, int cy);

// Opens, switches or dismisses. Returns 1 if it consumed the press --
// including the click-outside that dismisses an open menu, which the
// menu owns rather than letting fall through (same rule as the
// dropdown's).
int uui_menubar_press(struct uui_menubar *m, int cx, int cy);

// Tracks the highlight and auto-opens submenus on hover, as every real
// menu does. Returns 1 if anything changed and the app should repaint.
// Pass it motion with or without a button held: a menu bar behaves the
// same either way once it is open, which is what makes press-drag-release
// work.
int uui_menubar_motion(struct uui_menubar *m, int cx, int cy);

// The committed item's code, or -1 for "nothing committed" -- released
// over a separator, a disabled item, a submenu parent, a title, or
// outside. Committing closes the whole chain.
int uui_menubar_release(struct uui_menubar *m, int cx, int cy);

// Keyboard navigation: F10 opens the bar, arrows walk it (Left/Right
// across titles and out of/into submenus, Up/Down over items, skipping
// separators and disabled rows; Home/End to the first and last), Enter
// or Space commits, Esc closes one level, and a letter jumps to the next
// item starting with it -- a scrolling level brings the highlight into view --
// activating immediately if it is the only match, which is what Windows
// does.
//
// Returns 1 if the key was consumed. **`*out_code` is ALWAYS written**:
// the committed code, or -1 for "nothing committed" -- the same sentinel
// uui_menubar_release() returns, so the mouse path and the keyboard path
// mean the same thing by the same value. A caller therefore never
// initialises it and never chooses a sentinel, which is what a command
// numbered 0 used to depend on: it worked with the mouse and silently
// did nothing from the keyboard.
//
// There are deliberately NO Alt+letter mnemonics. Alt does not reach an
// app as a modifier in this OS -- it arrives terminal-style as an ESC
// prefix (api/keyboard.h), so Alt-F is ESC then 'f', which is
// indistinguishable from the Esc that has to close the menu. F10 is
// Windows' own second binding for the same job and has no such ambiguity.
int uui_menubar_key(struct uui_menubar *m, int key, int *out_code);

// The wheel over an open level that scrolls (see struct uui_menu_level):
// three rows a notch, at the last motion's position. 1 if it moved.
int uui_menubar_wheel(struct uui_menubar *m, int notches);

// Closes everything. For an app that opens a dialog and wants the menu
// out of the way.
void uui_menubar_close(struct uui_menubar *m);

// --- as a CONTEXT MENU -------------------------------------------------
//
// Opens a free-floating popup of `items` with its top-left at (x, y),
// flipped/slid/clamped against the same bounds rect as any other popup.
// Everything below the bar -- hit-testing, hover, submenus, the
// keyboard, `item_flags`, the commit -- is the code already here.
//
// ONE WIDGET FOR BOTH, because Qt's QMenu and GTK's GtkPopoverMenu are
// one class serving a bar's dropdown and `exec(pos)` alike, and two
// implementations of "a menu" drift in exactly the ways a user notices:
// different padding, a different tick gutter, arrows that work in one
// and not the other.
//
// **USE A SEPARATE INSTANCE, initialised with `count == 0`.** A context
// menu has no bar strip, and sharing one instance with a real menu bar
// would mean Left/Right walking out of the context menu into the bar's
// titles. With no titles there is nothing to walk to and the arrows
// correctly do nothing.
//
// **OPEN IT ON THE SECONDARY RELEASE, NOT THE PRESS** -- Win32's
// WM_RBUTTONUP, and here it is not a preference: `uui_router_release()`
// runs for EVERY button, so a menu opened during the press would be
// handed that same gesture's release and commit whichever row landed
// under the cursor. The menu bar's open-on-press exception
// (docs/gui-guidelines.md) is about the PRIMARY button and does not
// carry over.
void uui_menubar_open_at(struct uui_menubar *m, const struct uui_menu_item *items,
                          int count, int x, int y);

// As a BUTTON'S MENU: below the anchor rect (a toolbar button's), its
// left edge on the button's -- unless that would run past the right edge
// of the bounds (uui_menubar_set_bounds(), the window): then its RIGHT
// edge is on the button's, opening leftwards (Windows 11's and GNOME's ☰
// at a window's right end). The popup provider still flips it at the
// SCREEN's edges. Same rules as open_at() otherwise.
void uui_menubar_open_below(struct uui_menubar *m, const struct uui_menu_item *items,
                            int count, int ax, int ay, int aw, int ah);

// As a SUBMENU OF SOMETHING ELSE'S ROW: beside the anchor rect, its first row
// level with it, flipped to the other side at the screen's edge.
void uui_menubar_open_beside(struct uui_menubar *m, const struct uui_menu_item *items,
                             int count, int ax, int ay, int aw, int ah);
// A submenu's arrow in that box, as a menu's row draws one: for such a row.
void uui_menu_draw_arrow(struct ugfx_surface *s, int x, int y, int w, int h, int hot, uint32_t fg);

// --- FOLDED: the menu bar behind a toolbar's ≡ --------------------------
//
// KDE's hamburger menu (KHamburgerMenu): the bar is hidden and its menus
// open from a button at the toolbar's right end, File, Edit, View as
// submenus of one popup that ends with "Show the menu bar  Ctrl+M".
// THE BAR'S OWN INSTANCE OPENS IT, so a command chosen there reaches the
// app through uui_menubar_take_code() or uui_menubar_key() exactly as
// from the bar. Left and Right never walk out of it into the hidden
// titles, and F10 does nothing while folded. ui/uui_onebar.h is the app's
// half: the saved choice, Ctrl+M, and the button.
//
// The "Show the menu bar" row commits UUI_MENU_SHOW_BAR, ticked while
// the bar shows -- the menu bar never flips itself, because the window
// has to be laid out again and the choice saved.
#define UUI_MENU_SHOW_BAR 0x7FFF0001
// The ≡ button's own code: `command=menu` in a .ui file, a reserved word.
// uapp opens the folded bar under it for an app with on_command (ui/uapp.h).
#define UUI_CMD_MENU      0x7FFF0002

void uui_menubar_set_folded(struct uui_menubar *m, int folded);
void uui_menubar_open_folded(struct uui_menubar *m, int ax, int ay, int aw, int ah);

// --- geometry, for tests and for an app that reports its layout --------
//
// docs/gui-guidelines.md: a GUI test asks the app where things are.
// These are what makes that possible for a control whose rectangles are
// computed at open time and depend on what is nested where.
// Each returns 1 and fills the rect, or 0 if that thing is not present.

// --- as a routed widget ------------------------------------------------
//
// Every call above is the HAND-ROUTED interface, which Notepad uses: the
// app owns its own on_press/on_motion/on_release and calls into the menu
// from them. That works for an app whose other controls are hand-drawn.
//
// **AN APP WITH ROUTED WIDGETS NEEDS THIS TABLE INSTEAD**, and not for
// tidiness: a popup drops down OVER whatever is below the bar, and the
// router runs before an app's own on_press, so a click on the File
// menu's first item would ALSO land on the widget underneath it. That is
// the problem `uui_widget_ops.overlay_active` exists to solve -- a
// widget claiming an overlay is offered every press first, with no hit
// test -- and this table declares it. The popup is drawn from
// `draw_overlay`, which uui_router_draw() runs after every widget's
// `draw`, so the z-order comes out right with nothing for the app to
// order by hand.
//
// A commit still has to reach the app. The ops `release` slot returns
// only "did anything change", so the code is parked and the app takes it
// when the router names this widget through uapp_desc.on_widget.
// TAKEN ONCE and cleared: a redraw must not replay a command.
int uui_menubar_take_code(struct uui_menubar *m);

extern const struct uui_widget_ops uui_menubar_ops;

int uui_menubar_title_rect(const struct uui_menubar *m, int index,
                            int *x, int *y, int *w, int *h);
int uui_menubar_popup_rect(const struct uui_menubar *m, int level,
                            int *x, int *y, int *w, int *h);
int uui_menubar_item_rect(const struct uui_menubar *m, int level, int index,
                           int *x, int *y, int *w, int *h);
int uui_menubar_depth(const struct uui_menubar *m);

// A menu row's height and its card's padding (the hover pill's inset)
// under a `desktop.menu_spacing` word -- NULL for the one in force -- so a
// picture of a menu, Settings' spacing cards, measures as menus do.
void uui_menu_spacing_metrics(const char *spacing, int *row_h, int *air_px);

#ifdef __cplusplus
}
#endif

#endif
