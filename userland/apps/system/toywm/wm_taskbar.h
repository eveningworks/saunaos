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

// The taskbar strip's LAYOUT, computed in one place and read by both
// wm_render.c (drawing the buttons) and wm_input.c (hit-testing them).
//
// It used to be neither: `win_btn_w()` returned a constant and each of
// the three call sites walked the windows itself, marching `bx` right by
// a fixed step. With enough windows open the last buttons ran off the
// screen edge and under the clock -- the reported bug -- and any fix
// applied to one of the three walks would have silently disagreed with
// the other two. A layout a caller cannot recompute differently is the
// point of this file.
//
// WHAT IT DOES, and it is Windows' behaviour rather than an invention:
// buttons take their natural width while they fit, SHRINK toward a
// font-derived floor as more windows open, and once even the floor will
// not fit, windows of the same application COLLAPSE into one button
// carrying a count. Clicking a collapsed button opens a list of its
// windows (Windows' jump list; KDE Plasma's grouped-task popup).
// `desktop.taskbar.combine` moves that point -- always, when full (the
// above), never -- as Windows 11's "Combine taskbar buttons" does. Past
// it, the buttons that do not fit go behind an OVERFLOW button at the
// end of the row, a count that opens a list of them (Windows 11's
// overflow flyout), rather than being drawn off-screen, which is the
// failure this file exists to end. A second row is the
// obvious next step and is deliberately not taken -- the band's
// thickness is what the work area, the Start menu's anchor, the
// context-menu clamp and every damage rect derive from, a SETTING
// (`desktop.taskbar.height`) adopted through taskbar_poll_config() and
// relaid through wm_layout_changed().
//
// GROUPING KEY: `struct window.app_id` -- the client's own name for what
// its window IS ("notepad"), which is why every uapp now sets one. A
// window with no app_id (a client that declared none) groups by its client pid instead, so it can never be
// merged with an unrelated window that also said nothing.

#include "wm.h"
#include "base/uregion.h"   // struct urect: the band

// One button on the strip. `first` is the index into windows[] of the
// group's frontmost member -- the one a plain click acts on -- and
// `count` is how many windows the button stands for (1 for an
// ungrouped button).
struct taskbar_button {
    // The icon NAME to draw in this button, or NULL. Borrowed from the
    // app registry, which outlives one frame's layout.
    const char *icon;
    int x, w;
    int first;
    int count;
    int elided;          // the label was cut short to fit
    // The open_seq of the window that STARTS this button (the group's
    // lowest-ranked member) -- stable while the button exists, whichever
    // member is in front. What a drag and a glide follow.
    uint32_t key;
    int dragging;        // this button is under the pointer in a drag; x follows it
    int above;           // a window it stands for is Always on Top: the pin
    char label[32];
    // A PINNED APP THAT IS NOT RUNNING (start_store.h's taskbar list):
    // `first` is -1 and `count` 0, the button is its icon alone, and a
    // click launches it. NULL on a window's button.
    const struct gui_app *pin_app;
    int pinned;          // a pin, or a window of a pinned app: a drag reorders the pins
    // WHAT ITS APPS SAID (WIN_REQ_TASKBAR_PROGRESS, _BADGE), over every
    // window it stands for: the worst state (error, paused, normal, then
    // busy), the mean per mille of those with a fraction, the counts summed.
    int progress, permille, app_badge;
    // A WINDOW IT STANDS FOR ASKS FOR ATTENTION (wm_attention.c): from
    // when the newest such mark was set, which the flashing counts from.
    int attention;
    uint64_t attention_ns;
};

// The Always on Top pin's size on a labelled button, which the label
// leaves room for: the strip's text height.
int taskbar_pin_size(void);
// Where the pin is drawn on button `b` at `x` -- the right end of a
// labelled one, the icon's top-left corner on an icons-only one -- or 0
// when no window it stands for is on top. The renderer and `gui taskbar`.
int taskbar_pin_rect(const struct taskbar_button *b, int x, int *px, int *py, int *size);

// THE GROUP COUNT on an icons-only button (`desktop.taskbar.buttons` =
// icons) that stands for two or more windows: the badge's rect when the
// button is drawn at `x`, and its text ("3", "9+") in `num`. 0 for a
// labelled strip, whose label carries the count instead, or a single
// window. One function, so the renderer and `gui taskbar` agree.
//
// AN APP'S OWN COUNT (`app_badge`) TAKES THAT CORNER, on either strip --
// a labelled one draws it at the button's right end, the label leaving
// it room -- and the group's count moves to the tooltip. Returns 2 for
// an app's count, 1 for a group's, 0 for none.
int taskbar_badge_rect(const struct taskbar_button *b, int x,
                       int *bx, int *by, int *bw, int *bh, char *num, int cap);

// The running pill's thickness (and a progress bar's): 3 px at 48.
int taskbar_pill_h(void);

// THE PROGRESS BAR where button `b` drawn at `x` has its running pill --
// across the icon on an icons-only strip, along the bottom of a labelled
// one -- or 0 when no window it stands for reports progress.
int taskbar_progress_rect(const struct taskbar_button *b, int x,
                          int *px, int *py, int *pw, int *ph);
// The busy sweep's segment inside that bar, from the frame clock.
void taskbar_busy_segment(int px, int pw, int *sx, int *sw);
// A sweep is on the strip: frames every TASKBAR_BUSY_FRAME_MS (-1 none),
// and the step that damages its buttons once one is due.
int  taskbar_busy_wait_ms(void);
void taskbar_busy_step(void);

// Fills `out` with the strip's current buttons, left to right, and
// returns how many were written. Never writes more than `max`, and
// never places a button that would cross into the tray.
//
// RECOMPUTED ON EVERY CALL rather than cached: it depends on the window
// list, the live font metrics and the tray's width, and a cache would be
// a fourth thing that can disagree with the other three.
int taskbar_layout(struct taskbar_button *out, int max);

// taskbar_layout() into the caller's own buffer `*b`, `*cap` long, grown
// first to one button per window (base/ugrow.h) -- every caller keeps one
// static pair, since a button array is too big for a ring-3 stack. Out
// of memory lays out into what it had: the rest go behind the overflow
// button, which is never a lost window.
int taskbar_layout_grown(struct taskbar_button **b, int *cap);

// The button window `idx` is shown on -- its own, or its group's -- as a
// screen rect; 0 when the strip has no room for it. What a minimize
// shrinks toward (wm_anim.h).
int taskbar_button_rect_for(int idx, int *x, int *y, int *w, int *h);

// The icon column inside a taskbar button: its edge length in pixels.
// Two callers must agree on it -- wm_render.c draws the icon and this
// file's make_label() has to reserve the same width, or a label is
// truncated for a column that is not there, or worse runs under one
// that is. The same "one geometry calculation per widget" rule
// uui_scrollbar.h states.
//
// WHICH icon is not a taskbar question and no longer lives here: a
// title bar asks it too, so it is wm_window_icon_name() in wm.c.
int taskbar_icon_size(void);
#define TASKBAR_ICON_MAX ugfx_px(32)   // the 64 px masters stay sharp to 200%

// A labelled button's padding either side, and the gap between its icon
// and label. win_btn_w(), make_label() and the renderer all count from
// these, so the drawn text starts where the layout reserved it.
// All three are at 100% and follow `display.scale` (ugfx_px()).
#define TB_PAD      ugfx_px(12)
#define TB_ICON_GAP ugfx_px(8)

// The strip's height with `desktop.taskbar.height` unset -- the
// declaration's twin above, NOT a font formula: the
// two rings' fonts do not share a line height.
int taskbar_default_h(void);

// HOW THE START BUTTON LOOKS: the word, the mark, or both --
// `desktop.start.button`, an enum DECLARED in
// desktop.conf's [start.button]. XFCE's Whisker Menu offers this
// same three-way (Icon / Title / Icon and title) and KDE's launcher the
// same choice against an icon-only default; a boolean cannot express
// `both`, which is what Windows 95 through 7 shipped.
//
// IT LIVES HERE BECAUSE THE STRIP'S GEOMETRY DEPENDS ON IT. The Start
// button's width is derived from what is inside it (start_btn_w() in
// wm_render.c), and everything else on the strip starts to the right of
// that -- so the mode has to be one answer three files agree on, the
// same rule the icon column above states.
enum start_button_mode {
    START_BUTTON_TEXT,   // "Start" alone
    START_BUTTON_ICON,   // the mark alone, KDE Plasma's -- the DEFAULT
    START_BUTTON_BOTH,   // mark then word, Windows 95's
};
enum start_button_mode taskbar_start_mode(void);

// The mark's edge length inside the Start button, or 0 when this mode
// draws no mark. Same "one geometry calculation" rule as
// taskbar_icon_size(), and the same reason: wm_render.c blits at it and
// start_btn_w() reserves it.
int start_icon_size(void);

// FOUR INDEPENDENT SETTINGS, as Plasma keeps them (Windows has only the
// alignment): what a window button shows -- `desktop.taskbar.buttons`,
// labelled | icons; where the buttons sit -- `desktop.taskbar.align`,
// left | center; where Start sits -- `desktop.start.position`, left |
// center; and whether the panel floats -- `desktop.taskbar.float`. One
// layout function places every combination (taskbar_layout()), and it
// and the draw function ask taskbar_geom() below, so none of them is a
// second taskbar.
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
// A button's box on screen when it is at `pos` along the strip (its own
// x, or taskbar_draw_x() while it glides).
struct taskbar_button;
void taskbar_button_box(const struct taskbar_button *b, int pos, int *x, int *y, int *w, int *h);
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

// Super+N: what a click on the Nth button (0-based, pins counted, strip
// order) does. 0 when there is no such button.
int taskbar_activate_nth(int n);
// THE NUMBERS WHILE SUPER IS HELD: told of Super's edges, polled each
// frame, and the badge's box on button `index` drawn at `x` (0: none).
void taskbar_super_held(int down);
void taskbar_numbers_poll(void);
int taskbar_numbers_wait_ms(void);
int taskbar_numbers(void);
struct taskbar_button;
int taskbar_number_rect(const struct taskbar_button *b, int index, int x,
                        int *bx, int *by, int *bw, int *bh);
int taskbar_floating(void);   // drawn detached right now (set, and not deflated)
int taskbar_bar_h(void);      // `desktop.taskbar.height`, clamped

// The Start button's box (btn_y/btn_h tall). Its HIT rect is this
// widened to the band's height -- and to the screen's left edge when
// the button is the leftmost thing on the strip.
void taskbar_start_rect(int *x, int *y, int *w, int *h);
void taskbar_start_hit_rect(int *x, int *y, int *w, int *h);

// What the pointer is over on the strip: a windows[] index (a group's
// front member), TASKBAR_HOVER_START, or -1. Updated on pointer motion
// from wm.c; a change damages the band. Also arms the panel tooltip
// with a window's full title where the button does not show it (the
// icon-only style, or a label cut short).
#define TASKBAR_HOVER_START (-2)

// What a plain click on a window's button does: restore it, recover it
// from off-screen, minimize it if it is focused, else raise it. The
// peek card's click does the same (wm_peek.c).
void taskbar_activate(int i);
// Is windows[i] one the strip lists (no menu, no dialog, drawn)? And do
// two windows belong to one app? The strip's rules, for the Alt+Tab
// switcher, which lists what the strip lists.
int taskbar_lists_window(int i);
int taskbar_same_app(int a, int b);
// The strip changed for a reason it cannot see -- a window just
// presented its first frame, which is what lists its button. Damages the
// band so the next present carries it; see wm_client.c's first frame.
void taskbar_damage(void);

// DRAG TO REORDER: a press on a window button ARMS it and a release on
// it activates (Windows acts on release too); moving 4px first -- the
// SM_CXDRAG default -- makes it a drag instead, the button following
// the pointer while the others glide aside, and the release commits the
// order into `task_rank`. For the rest of the session only, as Windows
// keeps an order only for pinned apps. ALSO: while a cross-window drag
// (wm_dnd) rests on a button, that window comes forward, so the drop
// can land in it. Every tick, from wm.c.
void taskbar_update_press(int mx, int my, uint8_t buttons);
int taskbar_drag_state(int *armed, int *dragging);   // `gui taskbar --json`
uint32_t taskbar_armed_key(void);                    // the pressed button's key, or 0

// Where button `b` is DRAWN this frame: its layout x, glided there over
// a short tween when its slot changes (`desktop.animations` off: at
// once). Hit tests use the layout x; only drawing asks this.
int taskbar_draw_x(const struct taskbar_button *b);
// 1 while any button is still gliding -- the strip needs another frame.
int taskbar_gliding(void);
// How many frames have drawn a glide since the desktop started. A 150 ms
// glide can begin and end between two samples of taskbar_gliding(); a
// counter cannot miss one.
uint32_t taskbar_glide_frames(void);
// draw_taskbar() calls this after drawing the buttons: it notes whether
// a glide is still in flight.
void taskbar_glide_frame_done(void);
// THE GLIDE IS PACED LIKE A GHOST, one frame per WM_ANIM_FRAME_MS. Asking
// for the next frame from the draw made the loop's wait 0, so the WM
// rendered back to back for the whole glide and the clients got no CPU:
// a maximize's new-size frame waited out the 150 ms. The loop caps its
// wait at taskbar_glide_wait_ms() (-1: nothing gliding) and, after the
// wait, taskbar_glide_step() damages the strip once the frame is due.
int  taskbar_glide_wait_ms(void);
void taskbar_glide_step(void);
void taskbar_update_hover(int mx, int my, uint8_t buttons);
int taskbar_hover(void);

// Re-reads `desktop.taskbar.height`, `_style`, `_theme` and
// `desktop.start.button` if anything on the filesystem has changed, and
// every frame re-asks whether a floating panel should deflate. Called once per frame from wm.c, beside desktop_poll_config()
// and for the same reason -- there is no inotify here, so a generation
// counter is what says "ask again". The idle cost is one compare.
void taskbar_poll_config(void);
void taskbar_rescale(void);   // `display.scale` moved: re-read the height now

// How many windows the last taskbar_layout() could not give a button --
// the ones behind the overflow button. Nonzero only when even the floor
// width (and, when combining, grouping) does not fit them.
int taskbar_hidden(void);

// WHEN WINDOWS OF ONE APP SHARE A BUTTON: `desktop.taskbar.combine`.
enum taskbar_combine {
    TASKBAR_COMBINE_FULL,     // only when the floor width does not fit -- the DEFAULT
    TASKBAR_COMBINE_ALWAYS,   // one button per app from the first window
    TASKBAR_COMBINE_NEVER,    // one per window; past the floor, the overflow button
};
enum taskbar_combine taskbar_combine(void);

// THE OVERFLOW BUTTON, after the last window button while anything is
// hidden: its x and width from the last layout, and how many windows it
// stands for (0 = there is none). Its press opens their list on release.
int taskbar_overflow(int *x, int *w);
// ITS ONE SET OF METRICS, read by the layout (w) and the renderer (where
// the chevron and the count go): font-derived, and `w` holds the widest
// label it draws ("99+").
struct taskbar_ovf_metrics {
    int w;        // the whole button
    int pad;      // either side of the content
    int k, v;     // the chevron's half-width and half-height
    int gap;      // between the chevron and the count
};
void taskbar_overflow_metrics(struct taskbar_ovf_metrics *m);
// The count as the button shows it: "7", or "99+" past 99.
void taskbar_overflow_label(char *buf, int cap, int hidden);
int taskbar_overflow_menu_open(void);
int taskbar_overflow_armed(void);   // pressed, not yet released
#define TASKBAR_HOVER_OVERFLOW (-3)
// A pinned app with no window: its registry index, below every other token.
#define TASKBAR_HOVER_PIN(reg) (-16 - (reg))

// Listed windows of windows[idx]'s application, idx included; 0 when
// idx itself has no button (a dialog, a popup). What "Close all N
// windows" counts -- and taskbar_close_app() asks every one of them to
// close (close_batch.h).
int taskbar_app_windows(int idx);

// PINNED APPS (start_store.h's `taskbar` list): the menu row's label for
// `app` -- "Pin to taskbar" or "Unpin from taskbar", what the click will
// do -- and the toggle itself, which repaints the strip.
struct gui_app;
const char *taskbar_pin_label(const struct gui_app *app);
void taskbar_pin_toggle(void *app);   // a context_menu_item's on_select
// Exactly these pins, in this order (`gui pins set`, for a test).
void taskbar_pins_set(const char *const *ids, int n);
void taskbar_close_app(int idx);

// A left PRESS at (mx, my) inside the taskbar's window-button area.
// Returns 1 if a button claimed it -- which ARMS it: the click itself
// (a grouped button's window list, or raise/minimize) happens on the
// release, unless the pointer moved far enough to make it a drag. See
// taskbar_update_press().
int taskbar_handle_click(int mx, int my);

// Same, for a right click: opens the per-window context menu, the group
// list for a collapsed button, the Start button's tools menu, or the
// empty strip's own menu (taskbar_menu.h). The tray takes none.
int taskbar_handle_right_click(int mx, int my);

// A middle press at (mx, my) on the strip: a button's app opens a NEW
// window, as Shift+click does (Windows and KDE both). 1 if it landed on
// the strip at all -- the strip is chrome, and no window beneath it
// hears the press.
int taskbar_handle_middle_click(int mx, int my);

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
