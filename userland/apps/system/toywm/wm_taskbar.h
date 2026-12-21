#ifndef WM_TASKBAR_H
#define WM_TASKBAR_H

// The height the strip may take, and what it is with nothing written.
// **THE BOUNDS ARE THE DECLARATION'S TWIN** -- desktop.conf's
// [taskbar.height] carries the same Min/Max/Step/Default, because
// that is what bounds a value arriving from System Settings or a hand
// edit. These are what the code clamps with; change both together.
//
// A PIXEL CONSTANT, not font-derived: the two tiers' fonts do not share
// a line height, and a formula gave 36 on one side and 40 on the other.
// 48 is Windows 11's; KDE's is 44.
//
// This is the BAR's thickness. `taskbar_thick` (wm_internal.h) is the BAND
// the strip reserves, which is the bar plus TASKBAR_FLOAT_GAP while
// `desktop.taskbar.float` is on -- see struct taskbar_geom.
#define TASKBAR_H_MIN  24
#define TASKBAR_H_MAX  96
#define TASKBAR_H_STEP 2
#define TASKBAR_H_DEFAULT 48

// A SIDE strip's width, `desktop.taskbar.width` -- its own setting, so a
// column keeps its width when the strip moves to a row and back (the
// height above is a row's thickness, and a column's ROW length). The same
// twin rule: desktop.conf's [taskbar.width] carries these bounds. The
// default is the height's, so a column starts as the icon column.
#define TASKBAR_W_MIN  32
#define TASKBAR_W_MAX  480
#define TASKBAR_W_DEFAULT 48

// THE STRIP'S GEOMETRY AND ITS RULES, toywm's half of the taskbar. The
// buttons, the pins and the Start button are the DESKTOP SHELL'S
// (deskshell's taskbar*.c, docs/design/deskshell-design.md "The taskbar
// (stage 4)"): it lays them out and draws them on a surface of its own over
// the band (wm_shellbar.h). What stays here is what the rest of toywm needs
// of the strip: the settings, the band and the panel inside it, the work area
// it reserves, which windows it lists and which belong to one app, what a
// click on a button does to a window, the lists a group's or the overflow
// button's click opens, the pins' store, and the numbers' timer while Super
// is held. The tray, the clock and the show-desktop strip are toywm's too
// (wm_tray.h), past tray_left().

#include "wm.h"
#include "base/uregion.h"   // struct urect: the band

// The icon size a tray item is capped near: the 64 px masters stay sharp to 200%.
#define TASKBAR_ICON_MAX ugfx_px(32)

// The strip's height with `desktop.taskbar.height` unset -- the
// declaration's twin above, NOT a font formula: the
// two rings' fonts do not share a line height.
int taskbar_default_h(void);

// FOUR INDEPENDENT SETTINGS, as Plasma keeps them (Windows has only the
// alignment): what a window button shows -- `desktop.taskbar.buttons`,
// labelled | icons; where the buttons sit -- `desktop.taskbar.align`,
// left | center; where Start sits -- `desktop.start.position`, left |
// center; and whether the panel floats -- `desktop.taskbar.float`. One
// layout function places every combination (the desktop shell's
// tb_layout()); toywm reads them for the ground, the tray and the strip's
// own menu, and taskbar_geom() below is the panel both draw in.
enum taskbar_buttons {
    TASKBAR_BUTTONS_LABELLED,  // icon and title -- the DEFAULT
    TASKBAR_BUTTONS_ICONS,     // the icon alone, larger; the title is the tooltip's
};
enum taskbar_buttons taskbar_buttons(void);
// What the strip DRAWS: icons alone when the setting says so or the strip
// is a column too narrow for a label. Ask this, not taskbar_buttons().
int taskbar_icons_only(void);
// A WIDE COLUMN: a side strip with room across it for an icon and a few
// characters -- the tray then packs its icons side by side and the clock
// keeps its seconds. Geometry alone; `desktop.taskbar.buttons` does not
// enter into it.
int taskbar_wide_column(void);
// THE ROWS LAYOUT: a wide column with labelled buttons -- every button,
// a pin with no window too, is a row of icon and name (Windows 10's and
// Plasma's wide side panels). A button's `w` is then its ROW's length
// along the column, and its label is fitted to the column's width.
int taskbar_rows(void);
// The column's width this frame, scaled: `desktop.taskbar.width`, or the
// live width while its edge is dragged (wm_taskbar_resize.c).
int taskbar_col_w(void);
// The narrowest column that is wide (taskbar_wide_column()), scaled.
int taskbar_wide_min(void);
// The thickness a drag of the edge sets, scaled, live -- a column's width
// or a row's height, by the edge; `pending` once it is written, which
// holds it until the write has taken. 0 says the write has taken (or was
// refused): the next poll reads the setting again.
void taskbar_thick_set(int t, int pending);
int taskbar_align_centered(void);
int taskbar_start_centered(void);  // the Start MENU opens centred when this is
int taskbar_float_on(void);
// `desktop.taskbar.locked`, on by default as Windows' "Lock the taskbar"
// is: the strip's edge does not resize (taskbar_resize_zone() is 0).
// Dragging buttons to reorder them is not locked, as it is not there.
int taskbar_locked(void);

// The strip's colours -- `desktop.taskbar.theme` (dark | light), apart
// from the window theme because Windows and KDE both let the panel be
// dark over light windows. `accent` follows utheme's, lightened on dark
// so an indicator three pixels tall still reads.
struct taskbar_palette {
    uint32_t bar, edge, hover, focus, focus_edge, text, dim, accent, running;
    // `edge` again as 0xRRGGBB, for `gui taskbar --json`: a test
    // comparing screenshot pixels cannot know the surface's format.
    uint32_t edge_rgb, bar_rgb, text_rgb;
};
const struct taskbar_palette *taskbar_palette(void);
int taskbar_dark(void);

// How far a floating panel stands off the screen's edges.
#define TASKBAR_FLOAT_GAP ugfx_px(8)

// WHICH SCREEN EDGE THE STRIP IS ON: `desktop.taskbar.position`. KDE's
// panels go on any edge; Windows 11 took the choice away again. On a side
// edge the strip is a COLUMN -- buttons stacked, the tray and clock at its
// foot; icons only until it is widened (taskbar_rows()) -- and
// taskbar_vertical() says so.
enum taskbar_edge {
    TASKBAR_EDGE_BOTTOM,   // the DEFAULT
    TASKBAR_EDGE_TOP,
    TASKBAR_EDGE_LEFT,
    TASKBAR_EDGE_RIGHT,
};
enum taskbar_edge taskbar_edge(void);
int taskbar_vertical(void);

// WHETHER THE STRIP STAYS: `desktop.taskbar.visibility`, KDE's three
// modes (Windows has only the first two). Both hiding modes RESERVE
// NOTHING -- a maximized window fills the screen, as on both systems --
// and slide the band off its edge, leaving a sliver that reveals it.
enum taskbar_visibility {
    TASKBAR_VIS_SHOW,       // always there -- the DEFAULT
    TASKBAR_VIS_AUTOHIDE,   // hidden unless the pointer, Super, a popup or a flash wants it
    TASKBAR_VIS_DODGE,      // ... and also shown while no window overlaps its band
};
enum taskbar_visibility taskbar_visibility(void);
// What the strip takes out of the work area: taskbar_thick, or 0.
int taskbar_reserved(void);
// How far the band is slid off its edge right now: 0 shown, up to all
// but a sliver while auto-hidden (wm_taskbar_hide.c).
int taskbar_slide(void);
int taskbar_sliding(void);   // a slide is in flight: a frame still to come
void taskbar_set_visibility(enum taskbar_visibility v);
// Once a frame: whether the strip should be on screen, and the slide's
// next step; and when the WM must wake for either.
void taskbar_autohide_poll(void);
void taskbar_autohide_step(void);
int taskbar_autohide_wait_ms(void);
void taskbar_autohide_rescale(void);

// THE BAND: the strip's rectangle on screen this frame -- `taskbar_thick`
// across, the whole screen along. While auto-hidden it slides off its
// edge, so it can lie partly off-screen. Every hit test of the strip is
// against the band (taskbar_band_hit()), never the drawn panel.
void taskbar_band(struct urect *r);
int taskbar_band_hit(int mx, int my);
// The band's slice from `pos` for `len` ALONG the strip, as a screen
// rectangle. A button's x and w (struct taskbar_button) are along the
// strip: screen x on a row, screen y on a column.
void taskbar_slice_rect(int pos, int len, int *x, int *y, int *w, int *h);
// Where a menu for the thing at `pos` along the strip opens from: the
// band's inner edge there, so the menu opens away from the screen edge.
void taskbar_menu_anchor(int pos, int *x, int *y);
// Places a (w, h) popup for the thing at `pos` for `len` along the strip:
// centred on it, `lift` pixels off the strip, clamped by wm_popup_place().
void taskbar_popup_place(int pos, int len, int w, int h, int lift, int *x, int *y);

// WHERE THE STRIP IS DRAWN, inside the band.
//
// **THE BAND NEVER CHANGES WITH THE PANEL'S SHAPE**: the work area,
// maximized windows and every popup's clamp stay put while a floating
// panel deflates to fill the band -- which it does whenever a window is
// maximized, as Plasma 6's does. And every HIT test uses the band, not
// the panel, so the screen's edge still hits the button beside it
// (Fitts's law; the gap beyond a floating panel is not the desktop).
//
// The panel is (px, py, pw, ph). A button's box ACROSS the strip is
// btn_y/btn_h on a horizontal strip and btn_x/btn_w on a vertical one
// (`btn_x`/`btn_w` then; `btn_y`/`btn_h` still name the across-extent
// for code that reads it as a thickness -- see taskbar_geom()).
//
// On a COLUMN `btn_h` is a button's length ALONG it (the row's height,
// from `desktop.taskbar.height`), while `btn_w` is its width across,
// from the column's: the two differ once the column is widened.
struct taskbar_geom {
    int px, py, pw, ph;   // the panel
    int radius;           // its corners; 0 when it fills the band
    int btn_y, btn_h;     // every button's box across the strip: y/h on a row
    int btn_x, btn_w;     // ... and x/w on a column
    int btn_r;            // and its corners
};
void taskbar_geom(struct taskbar_geom *g);

// Super+N: the shell is asked to do what a click on its Nth button does
// (0-based, pins counted, strip order).
void taskbar_activate_nth(int n);
// THE NUMBERS WHILE SUPER IS HELD, after a rest: told of Super's edges and
// polled each frame; the shell is told to draw them (WIN_STRIP_NUMBERS).
void taskbar_super_held(int down);
void taskbar_numbers_poll(void);
int taskbar_numbers_wait_ms(void);
int taskbar_numbers(void);
int taskbar_floating(void);   // drawn detached right now (set, and not deflated)
int taskbar_bar_h(void);      // `desktop.taskbar.height`, clamped

// The Start button's box, as the shell last laid it out (RECTS' START; the
// panel's start until it has). Its HIT rect is this widened to the band's
// height -- and to the screen's corner when the button is the first thing
// on the strip.
void taskbar_start_rect(int *x, int *y, int *w, int *h);
void taskbar_start_hit_rect(int *x, int *y, int *w, int *h);

// What a plain click on a window's button does: restore it, recover it
// from off-screen, minimize it if it is focused, else raise it. The
// peek card's click does the same (wm_peek.c), and the shell's CLICK.
void taskbar_activate(int i);
// Is windows[i] one the strip lists (no menu, no dialog, drawn)? And do
// two windows belong to one app? The strip's rules, for the Alt+Tab
// switcher, which lists what the strip lists, and the shell's view.
int taskbar_lists_window(int i);
int taskbar_same_app(int a, int b);
// The strip changed for a reason it cannot see -- a window just
// presented its first frame, which is what lists its button. Damages the
// band so the next present carries it; see wm_client.c's first frame.
void taskbar_damage(void);

// The windows strip-listed after the first `rank`, in rank order: the next
// one's windows[] index, `*rank` moved to its rank; -1 at the end.
int taskbar_next_in_order(uint32_t *rank);

// Re-reads the strip's settings if anything on the filesystem has changed,
// and every frame re-asks whether a floating panel should deflate. Called
// once per frame from wm.c, beside desktop_poll_config() and for the same
// reason -- there is no inotify here, so a generation counter is what says
// "ask again". The idle cost is one compare.
void taskbar_poll_config(void);
void taskbar_rescale(void);   // `display.scale` moved: re-read the height now

// WHEN WINDOWS OF ONE APP SHARE A BUTTON: `desktop.taskbar.combine` -- the
// shell's layout reads it; toywm's strip menu shows it.
enum taskbar_combine {
    TASKBAR_COMBINE_FULL,     // only when the floor width does not fit -- the DEFAULT
    TASKBAR_COMBINE_ALWAYS,   // one button per app from the first window
    TASKBAR_COMBINE_NEVER,    // one per window; past the floor, the overflow button
};
enum taskbar_combine taskbar_combine(void);

// THE LISTS A BUTTON'S LEFT CLICK OPENS, anchored at `pos` along the strip:
// a group's windows (windows[first] one of them), with Pin and Close all;
// and the windows behind the overflow button, by open_seq in strip order.
void taskbar_open_group_menu(int first, int pos);
void taskbar_open_overflow_menu(const uint32_t *seqs, int n, int pos);
int taskbar_overflow_menu_open(void);
// THE ORDER A DRAG ON THE STRIP MADE (the shell's ORDER), one button at a
// time in the new order: window `seq`'s -- its app's every window with
// `group` -- ranked after the ones before it. `first` starts an order, and
// `last` ends it: every strip window still ranked before the new order (behind
// the overflow button, or not listed for now) is ranked after it, or it would
// sort first.
void taskbar_order_button(uint32_t seq, int group, int first, int last);

// Listed windows of windows[idx]'s application, idx included; 0 when
// idx itself has no button (a dialog, a popup). What "Close all N
// windows" counts -- and taskbar_close_app() asks every one of them to
// close (close_batch.h).
int taskbar_app_windows(int idx);

// PINNED APPS (ustartstore.h's `taskbar` list): the menu row's label for
// `app` -- "Pin to taskbar" or "Unpin from taskbar", what the click will
// do -- and the toggle itself. Every change is told to the shell.
struct gui_app;
const char *taskbar_pin_label(const struct gui_app *app);
void taskbar_pin_toggle(void *app);   // a context_menu_item's on_select
// Exactly these pins, in this order (`gui pins set`, for a test).
void taskbar_pins_set(const char *const *ids, int n);
void taskbar_close_app(int idx);

// DRAG THE STRIP'S INNER EDGE to resize it -- Windows 10's unlocked
// taskbar, Plasma's panel edge. Only an UNLOCKED strip that is shown; the
// gap inside its band at the desktop side is the handle (a resize pointer
// there). A column's width follows the pointer, snapping to the icon
// column below the wide minimum, and a row's height within
// [TASKBAR_H_MIN, TASKBAR_H_MAX]; the release writes
// `desktop.taskbar.width` or `.height` and relays the work area once.
// wm_taskbar_resize.c.
int taskbar_resize_zone(int mx, int my);
int taskbar_resize_begin(int mx, int my);              // 1: the press is the edge's
void taskbar_resize_update(int mx, int my, uint8_t buttons);   // every tick, from wm.c
int taskbar_resizing(void);

#endif
