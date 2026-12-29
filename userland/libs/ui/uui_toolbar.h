#ifndef UUI_TOOLBAR_H
#define UUI_TOOLBAR_H

#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_menubar.h" // UUI_MI_* -- see item_flags below
#include "ui/uui_tip.h"     // its tooltips, and UUI_TOOLTIP_DELAY_TICKS

#ifdef __cplusplus
extern "C" {
#endif

// uui_toolbar -- a strip of icon buttons under the menu bar.
//
// THE ITEMS ARE THE MENU'S COMMANDS, PRESENTED AGAIN. Win32's toolbar,
// Qt's QToolBar and GTK's all bind the same actions the menus commit
// (Qt literally hosts QActions), and this widget copies that shape the
// cheap way: an item carries a `code`, and enabled/checked state is
// ASKED through the SAME `item_flags(int code)` callback the menu bar
// uses -- one state source, two presenters, so a toolbar latch cannot
// disagree with its menu tick. A checked item draws PRESSED-IN
// (UUI_STATE_PRESSED's wash), the latched look every desktop uses for
// a view toggle.
//
// AN ICON IS A NAME (`icon_get()`), drawn at a font-derived size; a
// missing file leaves a plain button with no glyph rather than an
// error, the icon cache's own rule.
//
// TOOLTIPS RIDE THE APP'S TICK. A tooltip appears a moment after the
// pointer STOPS, which no input event announces -- something has to
// re-evaluate on time passing, and a widget cannot repaint the window.
// So hover only records when it started, and the app calls
// uui_toolbar_tick() from its on_tick, repainting when it returns 1 --
// or uapp does, for an app with desc.on_command (ui/uapp.h).
// An app that never ticks simply never shows tooltips; every button
// still works.
//
// THE TIP IS ITS OWN POPUP SURFACE when the compositor grants one
// (ui/uui_popup.h), so it can leave the window entirely -- and it is
// opened with NO GRAB, because a tooltip that took the pointer would
// swallow the click meant for the button beneath it. Without a surface
// it falls back to `draw_overlay`, drawn in-window and clamped to the
// window's edges, which is all it could ever do there.
//
// OVERFLOW, OPT-IN (`overflow = 1`): what does not fit collapses FROM
// THE END into a menu behind one more button at the right edge --
// QToolBar's extension button, the Windows 11 command bar's "See more",
// KDE's ActionToolBar. The menu is a uui_menubar opened as a context
// menu, its rows the hidden items' labels (or tips) and `accel`s, its
// ticks and greying from the SAME item_flags, so an item cannot be
// latched in the bar and unticked in the menu. A commit from the menu
// parks its code exactly as a button's does. A folded item reports a
// ZERO-WIDTH rect under the More button -- a UUI_TB_MENU item's popup,
// anchored at it, opens there -- and a layout must hand the strip its real
// width (UUI_FILL_W in a column) -- natural_size still asks for all of it.

struct uui_toolbar_item {
    const char *icon; // icon_get() name; NULL makes this a SEPARATOR
    const char *tip;  // tooltip text; NULL = no tooltip
    int code;         // reported on commit, and the item_flags key
    // A COMMAND BAR's button carries its word beside the icon -- Windows
    // 11's "New", "Sort", "View" -- and NULL keeps it icon-only. After
    // `code`, so a three-field initialiser still means what it did.
    const char *label;
    unsigned flags;   // UUI_TB_*
    // The key that does the same, shown beside the row when the item
    // has overflowed into the menu ("A", "Ctrl+R"). Bound by uapp for an
    // app with desc.on_command, as uui_menu_item's is; else a label only.
    const char *accel;
    // THE ICON'S COLOUR, drawn as a symbolic icon (ugfx_blit_tinted()):
    // 0 keeps the icon's own ink; a small number is a theme ACTION ROLE
    // (enum utheme_action -- what the command does); anything else is an
    // 0xAARRGGBB colour. A latched accent button draws it in the accent's
    // text colour instead.
    uint32_t tint;
};

// A chevron after the label: the button opens a menu. The toolbar only
// DRAWS it -- the app opens the popup under uui_toolbar_item_rect() when
// the code commits, as Explorer's "Sort" and "View" do.
#define UUI_TB_MENU 0x01
// This item and every one after it sit at the strip's RIGHT end.
#define UUI_TB_END  0x02
// A READOUT, not a button: `label` drawn as plain text, never hit, and
// never offered in the overflow menu. The label may point at a buffer
// the app rewrites ("speed 3"); the strip re-measures every draw.
#define UUI_TB_TEXT 0x04
// A HOSTED CONTROL, not a button: `code` is its index in the toolbar's
// `controls` (QToolBar::addWidget()). The strip places it -- set off from
// the buttons by two half-lines, a half-line from a neighbouring control,
// at most a button high and centred on the row, as wide as it asks or as
// its item's `main_size`/`main_cells` pins it (a text field, which asks
// for nothing), narrowed to fit before
// the right-hand group; one whose item has UUI_FILL_W (a text field) gives
// way first, to five lines' width, before any item folds -- and the router reaches it as the strip's child,
// so it draws, takes input and focus as it would anywhere. Never in the
// overflow menu: a folded one is hidden.
#define UUI_TB_CONTROL 0x08
// LINKED: a run of these sits in one capsule track, the latched one filled
// as a capsule inside it -- a view switch (grid | list), GNOME's linked
// buttons and Windows 11's segmented toggles, with icons and tooltips that
// uui_segmented has no room for. Set `accent_latch` for the accent fill,
// which then SLIDES to a newly latched item (off with `desktop.animations`).
#define UUI_TB_PILL 0x10

#define UUI_TOOLBAR_SEP { 0, 0, 0, 0, 0, 0, 0 }

// Rows the overflow menu can hold. Past it, the last items are unreachable.
#define UUI_TOOLBAR_MENU_MAX 24


struct uui_item;   // a hosted control (UUI_TB_CONTROL)

#define UUI_TB_SLIDE_MS 200
// Where a linked run's capsule is on its way: the item it goes to + 1 (0 none
// yet), and how far from it it started and stands, in pixels.
struct uui_toolbar_slide { int at, from, off; unsigned ms; unsigned long long t0; };

struct uui_toolbar {
    int x, y, w, h;

    const struct uui_toolbar_item *items; // caller-owned
    int count;

    // Asked per item, every draw and hit test; NULL means every item
    // is enabled and unlatched. Point it at the SAME function the menu
    // bar's item_flags uses.
    unsigned (*item_flags)(int code);
    // WHY the item with `code` is greyed, shown as its tooltip's second
    // line -- "Unmount it first" under "Delete the partition". Asked only
    // for a greyed item; NULL, or a NULL answer, adds no line. A greyed
    // button keeps its tooltip either way: Windows' and Qt's do.
    const char *(*why)(int code);

    int hot;      // hovered item, or -1; OWNED
    int tip_item; // the item the tooltip is for -- a greyed one too -- or -1; OWNED
    int armed;    // pressed item awaiting its release, or -1; OWNED

    // The commit, PARKED for uui_toolbar_take_code() -- the ops
    // release slot can only say "changed", the menu bar's arrangement.
    int committed;

    // The tooltip (ui/uui_tip.h), keyed by the hot item. Its popup is
    // opened WITHOUT a grab: a tooltip that took the pointer would eat
    // the click meant for the button it describes. OWNED.
    struct uui_tip tip;

    uint32_t bg, fg, border, tip_bg, tip_fg;   // UUI_COLOR_UNSET = the theme's; or a UUI_ROLE()
    // Icons at the text's height and no strip border -- for a toolbar
    // living inside a status bar. Set after init.
    int compact;
    // No strip edge, at the full height -- for a toolbar on a card of its
    // own (Paint's Select bar), whose edge is the card's. Set after init.
    int edgeless;
    // Latched items FILLED in the theme's accent with its text colour,
    // rather than washed pressed-in -- for a strip whose latches are a
    // selection to read at a glance (Shapes' scene and view toggles),
    // where the grey wash barely differs from the bar. Set after init.
    int accent_latch;
    // Every button's hover, press and latch drawn as a CAPSULE, for a strip
    // with no edge of its own -- a header row's. Unset, they take the
    // Controls corner, as a button does. Set after init.
    int round;

    // EXTRA ROOM ROUND the items, in pixels the app derives from the font:
    // for a window whose bar is its header. Not a rail's. Set after init.
    int pad;

    // The widest label its UUI_TB_MENU buttons will ever carry, for an app
    // that rewrites one ("Text", "Heading 1"): each keeps that room, so its
    // neighbours never move. NULL measures the label. Set after init.
    const char *widest_menu;

    // A RAIL: items stacked top to bottom, icon-only, a separator a
    // short horizontal rule, the border down the right and tooltips to
    // the right -- a paint program's tool strip, Qt's vertical
    // QToolBar. No overflow. Set after init.
    int vertical;

    // --- overflow (see the header comment); set after init ---------------
    int overflow;
    // The button the hidden items collapse behind: "tb-more" with the
    // tip "See more" by default. Hover and press report it as index
    // `count`. An app may relabel it ("View").
    struct uui_toolbar_item more;
    // OWNED: the menu, and the rows it was opened with.
    struct uui_menubar menu;
    struct uui_menu_item menu_items[UUI_TOOLBAR_MENU_MAX];
    int menu_press;   // the grab's press went to the open menu
    struct uui_toolbar_slide slide;   // OWNED: the first UUI_TB_PILL run's, kept by the draw
    int dmg_all;      // OWNED: the last motion moved something outside the strip (an in-window tip)

    // The UUI_TB_CONTROL items' widgets, caller-owned, indexed by their
    // `code`. Set after init; the strip then routes as a container. A
    // control the APP hides takes no room; one the strip folds is hidden
    // by the strip, and `folded` remembers which, so the app's own
    // `hidden` is never overwritten.
    struct uui_item *controls;
    int control_count;
    uint32_t folded;   // OWNED: bit i, control i is hidden by the strip
};

// The controls one strip may hold -- `folded`'s bits. The builder refuses more.
#define UUI_TOOLBAR_CONTROLS_MAX 32

void uui_toolbar_init(struct uui_toolbar *t,
                       const struct uui_toolbar_item *items, int count);

// The strip wants one row of buttons; width is every item side by side.
void uui_toolbar_natural_size(const struct uui_toolbar *t, int *out_w, int *out_h);
// The narrowest the strip can be with nothing folded, its UUI_FILL_W
// controls having given all they can: for a window's minimum.
int uui_toolbar_least_width(const struct uui_toolbar *t);

// Its height alone -- what an app laying out by hand asks, and ten
// of them wrapped natural_size() to answer it.
static inline int uui_toolbar_height(const struct uui_toolbar *t) {
    int h = 0;
    uui_toolbar_natural_size(t, 0, &h);
    return h;
}

// Item `i`'s rect, for tests and layout logs. Returns 0 past the end;
// `i == count` is the overflow button, and 0 while it is not shown.
int  uui_toolbar_item_rect(const struct uui_toolbar *t, int i,
                            int *x, int *y, int *w, int *h);

// How many leading items are in the strip; the rest are in the menu.
int  uui_toolbar_shown(const struct uui_toolbar *t);

// Where an IN-WINDOW overflow menu may go -- the window's content rect;
// uui_menubar_set_bounds()'s meaning. A menu granted its own popup
// surface ignores it.
void uui_toolbar_set_bounds(struct uui_toolbar *t, int x, int y, int w, int h);

// Item index at (cx, cy), or -1. Separators and disabled items are -1.
int  uui_toolbar_hit_item(const struct uui_toolbar *t, int cx, int cy);

// 1 when tooltip visibility changed and the app should repaint. Call
// from on_tick.
int  uui_toolbar_tick(struct uui_toolbar *t);

// The parked commit's code, or -1. Taken once and cleared, so a
// redraw cannot replay a command.
int  uui_toolbar_take_code(struct uui_toolbar *t);

struct uui_widget_ops;
extern const struct uui_widget_ops uui_toolbar_ops;

#ifdef __cplusplus
}
#endif

#endif
