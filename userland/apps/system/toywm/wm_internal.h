#ifndef WM_INTERNAL_H
#define WM_INTERNAL_H

#include "wm.h"
#include "base/uappreg.h"
#include "win_proto.h" // WIN_EV_*/struct win_event -- client windows, see wm_client.c
#include "ui/ugfx.h"   // the screen surface every drawing call targets
#include "base/uregion.h"   // struct urect: wm_workarea(), wm_dock_area()
#include <stdint.h>

// --- the screen ------------------------------------------------------
//
// The ring-0 WM drew through `gfx_*`, which had ONE implicit target: the
// framebuffer, reached through a file-global in gfx.c. A ring-3
// compositor owns its back buffer explicitly (M41's R1), so every
// drawing call names the surface it draws into -- which is also what
// lets the same `uui_*` widget serve a window client and the desktop.
//
// One screen per process, initialised once by wm_render_init(). It is a
// global rather than threaded through every call because it genuinely is
// process-wide state, and threading a surface pointer through 169 call
// sites and every helper between them would be noise that says nothing.
extern struct ugfx_screen g_wm_screen;
// WIN_EV_SCREEN: re-map the grant and re-lay out for the new size (wm.c).
void wm_screen_changed(void);
// A mode borrowed for the front fullscreen window, or given back
// (wm_screenmode.c): once per loop, before a frame. wm_screen_adopt() takes
// the screen's new size with every window but a fullscreen one left alone.
void wm_screenmode_update(void);
void wm_screenmode_ask(int idx, int w, int h, int hz, int any);
int  wm_screen_adopt(void);
// THE DESKTOP'S OWN SIZE, which screen_w and screen_h are not while a game's
// mode is on screen: what every window but the game's is placed and sized by.
void wm_desk_size(int *w, int *h);
void wm_screenmode_end(void);           // give it back now, before what is laid out next
void wm_screenmode_forget(void);        // somebody else set the screen's mode
int  wm_screenmode_defers_layout(void); // 1: a mode is borrowed, and the layout is made after it
int  wm_dialog_owner_index(int i);      // the window an owned dialog belongs to, or -1
void wm_layout_changed(void); // the usable area moved: relay windows and the grid
// What the theme makes the chrome measure: WM_TITLEBAR_H and the two borders.
struct wm_chrome_size { int bar, frame, fixed; };
struct wm_chrome_size wm_chrome_size(void);
void wm_chrome_changed(struct wm_chrome_size was); // every window keeps its page's size
void wm_scale_changed(int was, int now);   // `display.scale` moved: windows grow by now/was

// The drawable. Written as an accessor rather than a bare
// `&g_wm_screen.back` at each site so the indirection stays greppable
// and a future second surface (an off-screen compose target, say) is one
// function to change rather than 169.
// The scene's back buffer -- or, while a ghost is being snapshotted
// (wm_anim.c), the ghost's own buffer, so the chrome code draws there
// without knowing.
extern struct ugfx_surface *g_wm_surface_override;
static inline struct ugfx_surface *wm_surface(void) {
    return g_wm_surface_override ? g_wm_surface_override : &g_wm_screen.back;
}
// Draws `ghost`'s chrome and content into `dst` at the ghost's
// own x/y (0, 0 for a snapshot). wm_render.c.
void wm_render_window_into(struct ugfx_surface *dst, struct window *ghost, int focused);

// Private to the window manager's own files (wm.c / wm_input.c /
// wm_render.c / start_menu.c) -- never included from outside apps/wm/,
// and NOT part of wm.h's public API. This is what makes the wm.c split
// honest about what it is: none of these are independent modules,
// they're the same tightly-coupled single-threaded event loop as
// before, just organized into separate files by concern (state +
// lifecycle + entry point / input handling / rendering / the Start
// menu popup) for readability. All of them still share the mutable
// state below directly.
//
// If you're adding a new file under apps/wm/, this is the header it
// needs; if you're adding a new *app* (a window's contents), you want
// wm.h instead -- see kernel/shell/README.md.

// How many window slots exist at startup. NOT a limit: the table grows
// on demand (wm_windows_reserve()), so the only ceiling on open windows
// is memory, the way it is on a real desktop -- Windows bounds windows
// by per-process USER handle quotas in the thousands, and X11 by a
// 29-bit resource id. This used to be a hard `#define MAX_WINDOWS 6`,
// and the seventh window was refused: politely for a ring-3 client
// (a create request that fails, which the protocol allows) and SILENTLY
// for anything opened from the Start menu, which simply did nothing.
//
// Sized so the common case never reallocates at all.
#define WM_WINDOWS_INITIAL 8
// Keys handled per frame at most -- two pumps' worth, so a burst drains
// in a frame or two and a flood still lets the frame finish.
#define WM_KEYS_PER_FRAME 64

// Taskbar/title-bar button sizing -- derived from the current font
// (gfx_char_w/h) rather than fixed pixel constants; see the git history
// entries on why fixed sizes went stale once the font became
// runtime-selectable. Used by both wm_input.c (hit-testing these exact
// regions) and wm_render.c (drawing them), which is why they live here
// instead of being static in just one of those files.
#define WIN_LABEL_MAX_CHARS 14 // how many chars of a window's title a menu row of the strip's lists holds

// A new window's place in OPEN order, stamped into `open_seq` where it
// is created. windows[] is z-order and changes on every raise; the
// taskbar lists by this instead, so a click cannot move its button.
uint32_t wm_next_open_seq(void);
// The next number handed out is past `seq`, which a kept window has (wm_keep.c).
void wm_open_seq_past(uint32_t seq);
// A window of `pid`'s. THE DESKTOP'S OWN HELPERS (wm_helper.h) NUMBER THEIRS
// ABOVE WM_SEQ_APPS_MAX: they are there before the apps are back after a
// restart, and one that took a low number had some app lose its place on the
// taskbar. Never renumber a window instead: struct wm_ref finds it by this.
#define WM_SEQ_APPS_MAX 0x3fffffffu
uint32_t wm_open_seq_for(int pid);
// The window stamped `seq`, as an index into windows[] NOW, or -1. The
// way to hold a window across a frame: an index is reused by the next
// close_window(), which compacts the array.
int wm_window_by_seq(uint32_t seq);
// The program path a window's `app_identity` was interned from; "" for none.
const char *wm_identity_path(int identity);


// The window menu (Minimize/Restore, Maximize, Fullscreen, Close) for
// windows[idx] at (mx, my) -- the title bar's right-click, and the
// taskbar button's.
void wm_open_window_menu(int idx, int mx, int my);
// The same, from the window's taskbar button: its app's jump list
// (taskbar_jumplist.h), or for a window no entry claims the window menu
// with Pin to / Unpin from taskbar.
void wm_open_taskbar_window_menu(int idx, int mx, int my);
// windows[idx] is closing: drop the window menu if it is that window's.
void wm_window_menu_forget(int idx);
// The window menu's rows for windows[idx], into `items`; how many. The
// controls (Minimize to Forget Saved Position, at most 7), and Close with
// "Close all N windows" when the app has more (at most 2). Every row
// names the window last asked for, so one menu holds one window's.
struct context_menu_item;
int wm_window_ops_rows(int idx, struct context_menu_item *items);
int wm_window_close_rows(int idx, struct context_menu_item *items);
// "Close all N windows" for windows[idx]'s app, into `item`: 1, or 0 when
// the app has no other window. Names the window as the rows above do.
int wm_app_close_all_row(int idx, struct context_menu_item *item);

// Tell the clients a focus change, by identity -- see wm.c.
void wm_focus_sync(void);
// windows[idx] was just created: sync, and tell it if it is NOT focused.
void wm_focus_created(int idx);

// ATTENTION AND FOCUS STEALING PREVENTION (wm_attention.c).
// windows[idx], just appended, may take the focus or is moved below the
// focused window and marked: returns its index now.
int wm_focus_admit(int idx);
// Mark or clear windows[idx] (an owned dialog marks its owner); a window
// in front is not marked.
void wm_attention_set(int idx, int on);
int wm_ppid_of(int pid);   // -1 for a pid that is gone
// windows[f] has the focus: its mark, and its owner's, end.
void wm_attention_focused(int f);
int wm_attention_any(void);
// A process the desktop just launched: its windows (and its children's)
// may take the focus for a while.
void wm_attention_launched(int pid);
// May `pid` have the keyboard now: wm_focus_admit()'s rule, for a window
// already open.
int wm_may_take_focus(int pid);
// A launcher's token to pass on, refused (0) to a process that may not take
// the focus itself; and the one it started spending it (WIN_REQ_ACTIVATION_*).
int wm_activation_grant(int pid, char token[WIN_ACTIVATION_TOKEN_LEN]);
void wm_activation_redeem(int pid, const char *token);
// The settings: desktop.taskbar.attention, _.colour, _.show and
// desktop.windows.focus_stealing (wm_taskbar.c reads them).
enum wm_attn_look { WM_ATTN_FLASH, WM_ATTN_STAY, WM_ATTN_KEEP, WM_ATTN_OFF };
enum wm_attn_colour { WM_ATTN_AMBER, WM_ATTN_ACCENT, WM_ATTN_RED };
enum wm_focus_steal { WM_STEAL_NORMAL, WM_STEAL_OFF, WM_STEAL_STRICT };
void wm_attention_configure(enum wm_attn_look look, enum wm_attn_colour colour, int reveal,
                            enum wm_focus_steal level);
enum wm_attn_colour wm_attention_colour(void);
// A mark brings a hidden taskbar out: one is set, it is drawn, and the setting says so.
int wm_attention_reveals(void);

// Minimize, and restore to what the window was before -- maximized
// stays maximized. Every minimize and restore goes through these two;
// a bare `state = WIN_NORMAL` forgets a maximized window's state.
void wm_window_minimize(int i);
void wm_window_unminimize(int i);
// Maximized, or minimized from maximized -- the window's restore-to state.
int wm_window_maximized(const struct window *w);
void wm_set_maximized(int i, int on);   // WIN_REQ_WINDOW_STATE's; a repeat is a no-op
int btn_size(void);

// THE RESIZE BORDER IS MOSTLY OUTSIDE THE WINDOW, which is how
// Windows and KWin make it big without spending window pixels on it
// (SM_CXPADDEDBORDER; KWin's resize-only border). The frame keeps 2
// rows; the other 8 hang over whatever is behind.
//
// The inside number is small ON PURPOSE. The top edge lies over the
// title bar, so every row it claims stops dragging the window -- at 8
// the corner reached 16 rows into a 23-row bar and the diagonal came up
// at the bar's own MIDPOINT. Outside costs nothing, so that is where
// the target lives.
//
// **THE OUTSIDE BAND STEALS FROM WHATEVER IS BEHIND IT**, including
// another window's content, and that is the bargain every desktop with
// an invisible border makes. It is bounded two ways: a window that
// cannot be resized has no band at all (wm_find_resize_zone()), and the
// band is only consulted where the topmost window at that point has
// one.
#define RESIZE_OUTSIDE ugfx_px(8)   // at 100%; `display.scale` multiplies
// A theme's wide border is all of it a handle.
#define RESIZE_INSIDE  (utheme_frame_w(0) > ugfx_px(2) ? utheme_frame_w(0) : ugfx_px(2))

// Along the perpendicular axis, how far from a corner BOTH its edges
// are live -- measured inward from the frame, with the outside band on
// top of it, so a corner is about 16x16 of aimable target.
#define RESIZE_CORNER  ugfx_px(8)

// WHICH EDGES A RESIZE IS DRAGGING, as a mask. This is the shape
// Wayland's xdg_toplevel.resize_edge uses (and _NET_WM_MOVERESIZE
// before it): four edges, and a corner is two of them at once, so the
// code below never enumerates eight cases.
#define WM_EDGE_LEFT   0x1
#define WM_EDGE_RIGHT  0x2
#define WM_EDGE_TOP    0x4
#define WM_EDGE_BOTTOM 0x8
#define MIN_CONTENT_W 120
#define MIN_CONTENT_H 80

// The shared state every file in apps/wm/ reads and mutates directly --
// defined (without `static`) in wm.c, declared `extern` here. See the
// comment above for why this is deliberately not hidden behind
// accessor functions: it's one event loop's state, not a boundary
// between independently-reasoned-about components.
// windows[] is ACTIVATION order (0 = back, window_count - 1 = focused);
// the drawn order is wm_stacking()'s. EACH WINDOW IS ITS OWN ALLOCATION:
// a raise or a close moves pointers, never the windows, so a
// `struct window *` stays the same window for as long as it is open.
//
//   - **An INDEX moves on every raise and close.** Use one within a
//     call; across frames hold a `struct wm_ref` (below), which names
//     the window and answers NULL once it has gone -- X11's XID shape.
//   - A closed window is freed at the top of the next loop iteration
//     (wm_windows_reap()), so a pointer taken within this one stays
//     readable -- but says `open == 0`.
extern struct window **windows;
extern int window_count;

// Makes room for at least `n` windows, growing the table if needed.
// Returns 0 only if the allocation failed, which is the ONLY reason a
// window can now be refused.
//
// Call it before appending; `windows` may be a different pointer
// afterwards, and windows[window_count] is then an allocated window the
// caller clears and fills before window_count++.
int wm_windows_reserve(int n);
// Frees the windows close_window() retired since the last call -- the
// top of wm_run()'s loop, where nothing holds one.
void wm_windows_reap(void);

// A window held ACROSS FRAMES: its open_seq, 0 for none. A struct so
// that `windows[ref]` and `ref >= 0` do not compile -- every use goes
// through a resolver, and a closed window resolves to nothing.
struct wm_ref { uint32_t seq; };
#define WM_REF_NONE ((struct wm_ref){ 0 })
static inline struct wm_ref wm_ref_of(const struct window *w) {
    return (struct wm_ref){ w ? w->open_seq : 0 };
}
static inline int wm_ref_is(struct wm_ref r, const struct window *w) {
    return r.seq && w && w->open_seq == r.seq;
}
static inline int wm_ref_set(struct wm_ref r) { return r.seq != 0; }
// The index the window has NOW, or -1 when none is held or it has gone.
int wm_ref_idx(struct wm_ref r);
struct window *wm_ref_get(struct wm_ref r);   // NULL likewise

// --- the pointer, drawn somewhere that is not the back buffer ---------
//
// Both exist for WIN_REQ_SCREENSHOT and are two halves of one question:
// is the pointer in the frame that was captured? With a software cursor
// it is, and _erase() takes it back out; on the hardware cursor plane it
// is not, and _into() puts it in. See wm_screenshot.c.
// Leaves one client's windows out of the next rendered frame, so a
// screenshot tool can stay out of its own picture (WIN_SHOT_NO_SELF).
// Set it, render, capture, clear it, repaint -- wm_screenshot.c.
void wm_render_hide_pid(int pid);
int  wm_render_hidden_pid(void);

void wm_render_cursor_into(struct ugfx_surface *dst, int ox, int oy);
int  wm_render_cursor_erase(struct ugfx_surface *dst, int ox, int oy);
// The pointer's current shape on its own, 0xAARRGGBB into `px` (at most
// `cap` pixels), with its hotspot: what a remote viewer draws itself.
// 0 if it does not fit.
int  wm_render_cursor_image(uint32_t *px, int cap, int *w, int *h, int *hx, int *hy);

extern int screen_w, screen_h;
// The taskbar band's THICKNESS -- across the strip, whichever edge it is
// on (wm_taskbar.c owns it). Never subtract it from a screen edge by
// hand: the strip may be on any edge and may reserve nothing.
extern int taskbar_thick;

// WHERE THINGS GO, in two rectangles (wm_taskbar.c), the shape of X11's
// _NET_WORKAREA and a layer-shell panel's exclusive zone:
//  - wm_workarea(): the screen less what the taskbar RESERVES -- where a
//    window maximizes, snaps and is clamped, and the icon grid lies.
//    All of the screen while the strip auto-hides or dodges windows.
//  - wm_dock_area(): the screen less the strip's BAND, reserved or not --
//    where a popup docks and is clamped, so the Start menu opened over an
//    auto-hidden strip still clears it.
void wm_workarea(struct urect *r);
void wm_dock_area(struct urect *r);
// Damages the work area: the desktop and every window, not the strip.
void wm_damage_workarea(void);

// The Start menu popup itself (open/closed state, hover/flash, the app
// list + system actions) now lives in its own start_menu.h/.c -- see
// that header, which every apps/wm/ file that needs it includes
// directly, same as this one.

// Set by a system action (currently just "Exit to shell") to ask
// wm_run()'s main loop to return to the calling shell -- checked right
// after click handling, same place Esc used to be checked before it
// moved to a Start menu item.
extern int wm_exit_requested;
// What the process exits with once it has: 0, or INITCTL_EXIT_SIGN_OUT
// for the Leave page's Sign out (base/uinitctl.h).
extern int wm_exit_code;
// Started as `toywm --greeter` (users D2b): the login screen alone -- no
// apps, no tray, no privd agent.
extern int wm_greeter;

extern struct wm_ref dragging; // the window being moved by its title bar
extern int drag_off_x, drag_off_y;
extern int drag_press_x, drag_press_y;   // where that drag's press was

extern struct wm_ref resizing; // the window being resized by an edge
extern int resize_edges;   // WM_EDGE_* mask, the edges this drag moves
extern int resize_start_mx, resize_start_my;
extern int resize_start_w, resize_start_h;
// The LEFT and TOP edges move the window as well as size it, so the
// drag has to remember where it started from -- deriving it from the
// live x/y accumulates the rounding every clamp does.
extern int resize_start_x, resize_start_y;
// The pointer as wm_update_drag_resize() last saw it, for a drag a client
// starts (WIN_REQ_MOVE_START) rather than a press toywm handled itself.
extern int wm_ptr_x, wm_ptr_y;
extern uint8_t wm_ptr_buttons;
void wm_begin_move(int i, int mx, int my);
void wm_begin_resize(int i, int edges, int mx, int my);
void wm_drag_cancel(int x, int y, int w, int h);   // the drag undone, the window put back there

// The interactive resize's ask (see wm.c): the window it is with.
extern struct wm_ref resize_asked;
extern int resize_want_w, resize_want_h;
extern int resize_sent_w, resize_sent_h;
extern int resize_inflight;
extern uint64_t resize_sent_tick;
extern unsigned resize_asks;

// The outline a drag is showing, and which drag style is in force --
// see wm.c. wm_render.c reads the rect; wm_input.c owns the rest.
extern struct wm_ref drag_outline_win;
extern int drag_outline_x, drag_outline_y, drag_outline_w, drag_outline_h;
extern int move_outline_mode;
extern int resize_outline_mode;
extern int resize_auto;
extern unsigned resize_lag_ms;
// THE LAST MAXIMIZE OR RESTORE, timed from the click (wm_input.c): to
// the client's present at the new size, and to the frame that showed it.
// The split is the point -- the client's repaint and the compositor's
// frame are different suspects. `gui state` reports both.
extern unsigned max_present_ms, max_shown_ms, max_count;   // count: completed
void wm_maximize_presented(int idx);   // the present that adopts the size
void wm_maximize_frame_done(void);     // after a rendered frame

// The client has PRESENTED a frame at the size it was asked for: send
// the next proposal if the drag has moved on. Called from wm_client.c's
// present handler -- see wm_resize_shown() on why not from the ack.
void wm_resize_shown(int idx, int size_changed);

// The window whose content took the press, so the drag's moves and the release reach it (wm_input.c's
// wm_handle_left_click() arms it, wm_update_drag_resize() drives it).
extern struct wm_ref content_pressed;

// Which BUTTON bits are held on content_pressed: whichever armed it (the
// left, the right, the middle, a thumb button) and every other pressed
// while it lasts -- wherever the pointer is then (wm_press_join()). The
// press ends when the last of them goes up; one going up before is a
// MOUSE_UP naming those still held. Without it a right-click forwarded
// to a client (see wm_handle_right_click()) would arm a press that
// nothing could ever release, and a chord's left button would never come
// up. Meaningless while content_pressed is -1.
extern int content_pressed_btn;
// Where that press went down, in screen pixels: a drag the client hands
// over (WIN_REQ_MOVE_START) is measured from HERE, as xdg_toplevel.move
// is from its press -- the pointer has travelled since by the time the
// request arrives, and the window trailed it by that much.
extern int content_press_x, content_press_y;

// Title-bar minimize/maximize/close buttons: Windows/KDE-style delayed
// commit. Mouse-down on one of these ARMS it (title_btn_armed_win/kind)
// and shows a pressed visual -- the actual action (minimize/maximize/
// close) only fires on mouse-up while the cursor is STILL over that
// same button; dragging off before releasing cancels it with no effect,
// same as any real desktop's title-bar buttons. See wm_input.c's
// wm_update_title_btn_press() (drives all of this each tick, mirrors
// wm_update_drag_resize()'s content_pressed handling) and
// wm_render.c's draw_window_chrome().
//
// WM_REF_NONE for "none armed". title_btn_armed_kind: 0=minimize, 1=maximize,
// 2=close. title_btn_pressed_active is whether the cursor is currently
// over the armed button (drives the pressed-vs-unpressed visual while
// held, same "hot" concept as ui_button_group's `pressed` field).
extern struct wm_ref title_btn_armed_win;
extern int title_btn_armed_kind;
extern int title_btn_pressed_active;

// Hover highlight shown when nothing's armed -- which window/button (if
// any) is under the cursor right now, recomputed fresh every tick from
// the live mouse position (wm_update_title_hover()), the same "derive
// live, don't persist a stale answer" approach as the Start menu's own
// hover. None (and kind -1) when the cursor isn't over any title-bar button, or
// while a button is armed (the press visual takes over then -- see
// above).
// The window whose CONTENT area the cursor is currently over. Distinct from title_hover_win above (that one
// tracks the title BAR's own buttons, which the WM draws itself): this
// exists only so the WM knows which app to tell when the cursor leaves,
// since an app can't notice that on its own. See wm_update_content_hover().
extern struct wm_ref content_hover_win;

extern struct wm_ref title_hover_win;
extern int title_hover_kind;
// TITLE-BAR TABS extend the kinds above: 3 a tab (selects on PRESS, as
// Explorer's do), 4 a tab's close box, 5 the new-tab button (both
// armed, committed on release). Which tab: title_tab_idx.
extern int title_tab_idx;

extern int redraw_pending;
// ANOTHER VIRTUAL TERMINAL HAS THE SCREEN (WIN_EV_VT, Ctrl+Alt+F2..F4):
// the scanouts are a scratch page, so no frame is drawn, and the idle
// clock stands still -- the person is busy at the text VT. Coming back
// owes a FULL frame. wm.c's wm_vt_shown().
extern int wm_vt_hidden;
void wm_vt_shown(int on);
// ASK FOR A FRAME, SAYING WHERE: every site does it through this, so a
// frame that ends up a FULL-SCREEN repaint (no damage reported) is
// charged to the sites that asked for it -- `gui frames` lists them, the
// audit's instrument for "a whole frame where a rect would do". The
// first such site cost the File Manager its drag (wm_dnd.c).
#define WM_REDRAW() wm_redraw_at(__FILE__, __LINE__)
void wm_redraw_at(const char *file, int line);
void wm_redraw_charge(int has_damage);   // wm_render_frame(), once a frame
// Window damage is SHRUNK by a margin for the next `n` rendered frames
// (wm_render.c) -- the damage sweep's positive control, reached as
// `gui damage shrink <n>`.
void wm_damage_shrink(int n);
int  wm_damage_shrink_px(void);   // the inset to apply now, 0 when the lever is off

// Accumulates (x, y, w, h) into the pending scene-damage region
// wm_render_frame() will clip its next repaint to -- see wm_render.c's
// damage-region compositor (docs/decisions.md) and gfx_set_clip_rect()
// (gfx.h), which is what actually enforces it once wm_render_frame()
// applies the accumulated region as the active clip. Safe to call from
// anywhere in apps/wm/ any number of times before the next
// wm_render_frame() -- rects just accumulate into a single bounding
// box, the same "good enough, not a real rect list" tradeoff gfx.c's
// own dirty-pixel tracking already makes. Does NOT set redraw_pending
// itself -- callers still need to do that separately (or already do,
// for the same event); this only narrows WHERE the next repaint
// touches, not WHETHER one happens. Defined in wm_render.c.
void wm_damage_rect(int x, int y, int w, int h);
// A window's whole title bar: the border above it, then the bar's
// WM_TITLEBAR_H rows. Damaged as (y, WM_TITLEBAR_H) the bar's
// last row was never repainted -- where the active title-bar tab joins
// the window, so a tab switch left the old tab's join behind.
void wm_damage_titlebar(const struct window *w);
int  wm_damage_pending(void);   // damage recorded since the last frame

// Window lifecycle -- defined in wm.c, used by wm_input.c (opening from
// the Start menu, closing via the title-bar X).
void bring_to_front(int idx);
// bring_to_front() plus this window's dialogs, promoted above it. See
// wm.c for why the two are separate.
void raise_with_dialogs(int idx);
// The topmost TOPLEVEL (never a popup), or -1; and the window a key to
// that toplevel actually reaches -- its topmost popup, if it has one.
int wm_focus_index(void);
int wm_focus_drawn_index(void);   // ...of the windows on the screen: one yet to draw its first frame passed over
int wm_key_target(int focus);

// STACKING ORDER IS NOT windows[] ORDER. windows[] is ACTIVATION order
// (the focused toplevel is the last), and stacking is that order sorted
// into layers -- normal, then Always on Top, then a focused fullscreen
// window, then popups; a dialog in its owner's layer. KWin's layers.
// wm_stacking() is windows[] indices, BOTTOM FIRST, window_count of them;
// anything asking "what is on top HERE" walks it, anything asking "which
// window is active" keeps windows[]. Valid until windows[] next changes;
// `pos`, when given, gets the inverse -- pos[i] is windows[i]'s place.
const int *wm_stacking(const int **pos);
// Always on Top, set or cleared: restacks and repaints. Logs the change.
void wm_set_above(int idx, int above);
void open_app(const struct gui_app *app);
// The same launch by one of the entry's other command lines (a task's
// Exec=), with `path` where its %f is, or last -- NULL for none.
void open_app_line(const struct gui_app *app, const char *line, const char *path);
void close_window(int idx);

// ASK a window to close, the way a user asking it to would: a ring-3
// client gets WIN_EV_CLOSE and answers for itself. **Every user-facing close goes through here** -- the
// title bar's X, the context menu's Close, and Alt+F4 -- so that a
// client's veto (uapp's on_close) holds whichever one the user reached
// for. It did not, before this existed: the context menu called
// close_window() straight, which tore a client's window down behind the
// process's back and skipped its handshake entirely.
//
// close_window() remains the unconditional teardown, for the WM's own
// use and for a client that has agreed (WIN_REQ_DESTROY).
//
// A SINGLE close (the X, Alt+F4, the window menu, the taskbar) of a
// window with a WM-VISIBLE MODAL dialog first brings it forward
// (wm_bring_forward()): the app ignores a close while it asks, and that
// dialog is the answer to "why did it not close?". A prompt drawn INSIDE
// a window is invisible to the WM; the CLIENT that refuses for one asks
// to be brought forward (WIN_REQ_ACTIVATE_OWN), which the WM grants only
// for a single close sent within the last few seconds. A BATCH close
// (Close all, the Leave page, End Task) uses wm_request_close_quiet():
// no raise, no focus change, and its own list names what stayed.
void wm_request_close(int idx);
void wm_request_close_quiet(int idx);

// Unminimize, make reachable, raise with its dialogs, repaint: what every
// "Show it" does (the overflow list, a notice card, the Leave page).
void wm_bring_forward(int idx);
// The desktop entry windows[idx] belongs to (its program's path and
// sub-app), or NULL -- the taskbar's pins match on it.
struct gui_app;
const struct gui_app *wm_window_entry(int idx);
const struct gui_app *wm_entry_of_key(const char *key);   // ...by a window's app_key

// End Task (WIN_REQ_CLOSE_PID): every non-popup window of `pid`, asked
// quietly, each once, its DIALOGS before their owners. Returns how many
// were asked.
int wm_end_task(int pid);

// --- client liveness (apps/wm/wm_client.c) ---------------------------
//
// How long an unanswered ping means "not responding". At the PIT's
// 100Hz the default is 3 seconds -- long enough that an app doing a
// slow disk read is not slandered, short enough that a user who has
// just pressed Alt+F4 is not left wondering. Windows uses 5s before
// ghosting a window; KDE's is comparable.
//
// A VARIABLE, not a constant, so `gui pingtimeout <ticks>` can move it
// -- the same shape as `gui watchdog <ms>`, and for a related reason.
// It is a TEST lever rather than a user setting: tools/tests/gui/forcequit_test.py
// waits out this timeout about ten times, which made it the slowest tool
// in the suite and therefore the suite's whole wall-clock floor. The
// timeout's VALUE is not what that tool is testing (its own docstring
// already treats raising it as a positive control), so nothing is lost
// by shortening it there and ~30 seconds is gained.
//
// Deliberately not a registered setting: it has no user-facing meaning
// worth a Control Panel row, and a persisted value would silently
// change how the desktop treats a slow app on every later boot.
#define WM_PING_TIMEOUT_DEFAULT 300
extern int wm_ping_timeout_ticks;
// The input backlog's cap in events (wm_client.c's waiting line), and
// how much a client has waiting now -- `gui evline` and `gui windows`.
extern int wm_ev_line_cap;
int wm_client_ev_backlog(int pid);

// HOW OFTEN EVERY CLIENT IS ASKED, not just one being closed. Without a
// cadence `not_responding` only ever appeared during a close attempt,
// which is the one moment a hang is least surprising -- and left the
// busy cursor with nothing to fire on.
//
// The cost is one wakeup per client per interval: a ping is an event,
// and an event wakes a client blocked in sys_wait_event(). 2s against
// the 30ms a Terminal already ticks at. Worst-case detection is
// interval + timeout, since a window is only asked once the previous
// answer has landed.
#define WM_PING_INTERVAL_DEFAULT 200

// How long the frame loop is willing to sleep with nothing else due, in
// milliseconds. This is the cadence of everything the compositor owes
// that NOBODY SENDS IT AN EVENT FOR: the tray clock, the client pings,
// the /etc generation polls, the Start menu's click flash, reaping a
// launched process.
//
// 100 ms rather than a frame time because none of that is animation --
// the clock renders whole seconds, the pings are on a 2 s cadence, and a
// generation poll is one integer compare. Anything that IS animation
// arrives as an event (input) or as a client timer, and the wait is
// clamped to the nearer of those.
#define WM_IDLE_WAIT_MS 100

extern int wm_ping_interval_ticks;

void wm_client_ping(struct window *win);
// `gui sync` (wm_debug_windows.c): WIN_EV_SYNC with `serial` to `win`'s client.
// 1 when its inbox took it.
int wm_client_send_sync(const struct window *win, uint32_t serial);

// TWP over a channel (base/uwmchan.h): open it at startup, pump it AFTER
// the event queue every frame, and wait through it so a client's message
// and a kernel event both defeat the same park.
void wm_client_chan_open(void);
int  wm_client_chan_ready(void);
void wm_client_chan_pump(void);
void wm_client_chan_wait(int timeout_ms);

// Remember a pid this desktop launched, so wm_run() reaps its slot when
// it exits. See wm.c -- without this a Start-menu launch leaked a
// scheduler slot per open/close and the desktop stopped launching
// anything after four.
void wm_track_launched(int pid);
// wm_launch.c: WIN_REQ_LAUNCH's pieces from client `pid`; 1 with *reply when the last came and
// was refused. One it started is answered later, by wm_client_launch_answer() (wm_client.c).
int wm_launch_piece(int pid, int a, const char *text, int *reply);
void wm_client_launch_answer(int conn, int pid);
int wm_pid_is_program(int pid, const char *path);   // spawned from exactly `path` (the kernel says)
void wm_launch_forget(int pid);

// Read back the launch table: slot i's pid (0 = free), and how many
// slots there are. Only wm_debug_windows.c's `gui state` uses these.
int wm_launched_pid(int slot);
int wm_launched_max(void);

// Once per frame. Delivers WIN_EV_TIMER to each client whose repeating
// timer (TWP's WIN_REQ_TIMER) has come due, which is what lets a client
// animate or refresh on a schedule while BLOCKING in between instead of
// polling.
// The earliest armed client timer, in sys_monotonic_ns(), or 0 for none -- the frame
// loop's wait is clamped to it. See wm_client_next_timer_due().
uint64_t wm_client_next_timer_due(void);

void wm_client_check_timers(void);
// wm_client.c's buffer handling, for wm_background.c's surface, which is
// a struct window kept OUT of windows[].
int wm_client_map_buf(struct window *win, int b, uint32_t gen, int w, int h);
void wm_client_unmap(struct window *win);
void wm_client_release_buf(struct window *win, int b);
struct win_event;
int wm_client_push_event(int pid, const struct win_event *ev);
// Was `pid` spawned from `exec`? (QUERY_PROCPATH -- never its say-so.)
int wm_pid_exec_is(int pid, const char *exec);
// Re-sends the state events a client's inbox had no room for last time.
// Once per frame, after the timers.
void wm_client_flush_pending(void);
// The ping round trip, microseconds: the last, the worst, and the mean
// over `n` answers since the desktop started. What tools/tests/sweep/ping_rtt.py
// reads through `gui compositor --json`.
void wm_client_ping_stats(unsigned long long *last_us, unsigned long long *max_us,
                          unsigned long long *avg_us, unsigned *n);
// The same round trip in TSC cycles: comparable across two builds on
// one host, and finer than the clocksource under an emulator, where
// the ns figure is quantised to a 10 ms tick.
void wm_client_ping_cycles(unsigned long long *last, unsigned long long *max,
                           unsigned long long *avg);
// What a FRAME cost, microseconds: the last, the worst and the mean over
// `n`, plus the mean in TSC cycles. `full` picks the bucket -- a
// full-screen repaint or a damage-limited one, which differ by more than
// an order of magnitude, so there is no combined figure on purpose. See
// wm_render.c for what is deliberately not counted.
void wm_frame_stats(int full, unsigned long long *last_us, unsigned long long *max_us,
                    unsigned long long *avg_us, unsigned long long *avg_cyc, unsigned *n);
void wm_frame_stats_reset(void);
// Percentiles of the bucket's last frames (wm_render.c's FRAME_RING), and
// how many frames since the reset ran past one refresh.
struct wm_frame_pct { unsigned n, p50, p90, p99, over, budget_us; };
void wm_frame_percentiles(int full, struct wm_frame_pct *out);

const struct wmwd_dist *wm_client_ping_dist(void);
void wm_client_ping_reset(void);

// Once per frame. Returns the index of a window that has just gone
// unresponsive while being asked to close (the only case worth a
// dialog), or -1.
int wm_client_check_liveness(void);

// Last frame's damage rect, for wm_debug_windows.c's `gui state`. w/h <= 0
// means "no damage reported -- full-screen repaint".
void wm_debug_damage(int *out_x, int *out_y, int *out_w, int *out_h);

// How many SCENE repaints have happened -- wm_render_frame() calls, not
// the cheap cursor-only path. `gui state` reports it so a test can tell
// "this input repainted something" from "the pointer sprite moved".
uint32_t wm_scene_frames(void);
// The tray clock's updates so far (wm.c), each of which asks for a frame.
unsigned wm_clock_ticks(void);
// Frame pacing (wm.c): passes that owed a frame and waited for the
// refresh, and the mode `gui pacing` switches for a comparison.
#define WM_PACING_OFF     0   // a frame whenever there is a change
#define WM_PACING_REFRESH 1   // at most one a refresh, phase unknown
#define WM_PACING_VBLANK  2   // ...started just before the vblank, where the display says
unsigned wm_frames_paced(void);
int wm_pacing(void);
void wm_set_pacing(int mode);
void wm_set_pacing_hz(int hz);   // a refresh to pace to in place of the monitor's; 0: the monitor's

// What the display showed (wm.c), where QUERY_VBLANK is known: frames
// shown, frames REPLACED before a vblank showed them, and the LAG from
// a change being owed to the vblank that shows it, since `gui
// compositor reset`.
struct wm_vblank_stats {
    int known;
    unsigned period_us, render_us;
    unsigned shown, dropped;
    unsigned lag_n, lag_p50, lag_p99;   // us
};
void wm_vblank_stats(struct wm_vblank_stats *out);
void wm_vblank_stats_reset(void);

// Windows DRAWN, and CULLED -- skipped because the opaque windows above
// them left nothing of them visible in the frame's damage (wm_render.c's
// visible regions) -- in the last scene frame and since `gui compositor
// reset`, over `frames` frames. A window outside the damage is neither.
struct wm_cull_stats {
    unsigned drawn, culled, drawn_total, culled_total, frames;
    // The desktop stage: its wallpaper passes and the pixels they drew.
    unsigned desk_passes;
    unsigned long long desk_px_drawn;
    // The two copies most of a frame is: client pixels into the back
    // buffer, and the back buffer to the display.
    unsigned long long client_px, present_px;
    // Frames composed less than one refresh after the one before: the
    // display latches only the newest (mailbox), so these are work the
    // panel never shows -- what pacing to the vblank would save.
    unsigned frames_soon;
};
void wm_cull_stats(struct wm_cull_stats *out);
void wm_note_client_px(unsigned long long n);
// Client presents whose damage list named nothing on screen, since boot
// (wm_client.c): each drew NO frame.
unsigned wm_client_presents_unchanged(void);
// ...and presents that asked for a frame while damaging nothing of their
// own, i.e. a full repaint charged to a present. None should.
unsigned wm_client_presents_full(void);

// Damage verification (debug): render every frame twice and report any
// pixel the damage-limited pass got wrong. See wm_render.c's own
// comment for the bug class it exists to catch. Off by default.
// Call when a GUI session starts: forces the next frame to be a full
// repaint rather than damage-limited. See wm_render.c.
void wm_render_reset(void);

void wm_damage_verify_set(int on);
void wm_damage_verify_skew(int ms);   // a pause before the check's render, 0..100; off clears it
int  wm_damage_verify_skew_ms(void);
int  wm_damage_verify_enabled(void);

// The title-bar button layout (minimize/maximize/close rects) -- needed
// by wm_input.c to hit-test clicks against and by wm_render.c to draw
// them, so it can't be static to either file. Defined in wm_render.c
// since it's fundamentally a layout/drawing computation.
// `size` is the GLYPH's square; `w`x`h` is what is hit and painted --
// the same square for discs, the bar's full height for rectangles.
// The size windows[...] is heading to: its w/h, or for a client that has
// not yet presented a proposed size, that proposal plus chrome. What a
// restore rect is taken from (wm_input.c).
void wm_window_heading_size(const struct window *w, int *ww, int *hh);

struct btn_rects { int min_x, max_x, close_x, y, w, h; };
struct btn_rects title_buttons(const struct window *win);
// The narrowest window whose bar holds its icon and three buttons.
int title_least_w(void);
// A point on a window's caption buttons: 0 minimize, 1 maximize, 2
// close, -1 none. THE ONE HIT TEST -- hover, press, release and `gui
// probe` -- which is not title_buttons()'s drawn rects (wm_input.c).
int title_btn_at(const struct window *w, int mx, int my);

// A window's title-bar TABS, laid out ONCE for drawing, hit-testing and
// `gui windows --json` -- three callers that must not disagree.
//
// WHAT DOES NOT FIT SCROLLS: tabs first .. first + shown - 1 are in the bar,
// the active one always among them, and an arrow stands at an end with more
// beyond it (its w is 0 with none). An arrow IS the tab just past that end,
// for the hit test and the hover alike -- a click selects it, and it scrolls
// into view.
struct tab_rects {
    int n, first, shown;
    int x0, w, step, y, h;          // tab i, when shown, is at x0 + (i - first) * step
    int close_dx, close_y, close_size;
    int prev_x, next_x, arrow_w;    // arrow_w 0: every tab fits
    int new_x, new_y, new_size;     // the "+" after the last tab
};
void title_tabs(const struct window *win, struct tab_rects *t);
static inline int title_tab_shown(const struct tab_rects *t, int i) {
    return i >= t->first && i < t->first + t->shown;
}
static inline int title_tab_x(const struct tab_rects *t, int i) { return t->x0 + (i - t->first) * t->step; }
// Tell the client a tab was clicked (WIN_EV_TAB).
void wm_client_send_tab(struct window *win, int tab, int action);

// The app icon at the FAR LEFT of a title bar -- Windows' system-menu
// icon, KWin's and XFWM's window-menu button. Returns the
// decoded picture (borrowed from icon_cache.h -- never freed, never
// held across an icon_cache_invalidate()) and fills the square it
// occupies, or NULL when this window shows none.
//
// ONE FUNCTION FOR BOTH BECAUSE DRAWN AND CLICKABLE MUST BE THE SAME
// RECT. wm_render.c blits what this returns and wm_input.c hit-tests
// what it filled in, so an icon that fails to decode (Crash Test ships
// with no file on purpose) yields no rect either -- rather than a
// clickable square with nothing in it, which is what a separate
// "where would it go" helper would have produced.
struct uimg;
const struct uimg *title_icon(int idx, int *out_x, int *out_y, int *out_size);

// Which .desktop icon name a window's app_id resolves to, or NULL --
// see wm.c. The taskbar and the title bar both ask.
const char *wm_window_icon_name(int idx);
const char *wm_window_icon_name_of(const struct window *w); // by app_id, no index
const char *wm_window_app_name_of(const struct window *w);  // "Notepad", or NULL

// Which resize cursor (if any) to show -- WM_CURSOR_H/V are the
// straight-edge cases (one edge alone), and the two DIAG kinds are the
// corners, one per diagonal axis. wm_render.c draws the
// matching hand-drawn icon; wm.c's wm_run() loop doesn't care about
// this, it's purely a rendering decision made each frame from
// wm_find_resize_zone()/the active resizing state below.
// The first four are the compositor's own conclusion from geometry it
// owns; TEXT and WAIT are a CLIENT'S request (WIN_REQ_CURSOR), and WAIT
// is also raised by the WM itself for a window that stopped answering.
// Two lists on purpose -- a client may not name a resize shape.
// WM_CURSOR_DIAG is the \ diagonal (top-left/bottom-right corners);
// WM_CURSOR_DIAG2 is the / one. Appended rather than inserted -- these
// are mapped to theme-file indices by name in cursor_theme.c, and the
// two orders are deliberately not assumed to match. HAND is a client's
// (a link); MOVE is the WM's own window drag; NOT_ALLOWED is a drag
// over somewhere that takes no drop (wm_dnd_refused_at()). CROSSHAIR is
// a client's (Screenshot choosing a region), and so are GRAB/GRABBING
// (a pannable view, Image Viewer's).
enum wm_cursor_kind { WM_CURSOR_NORMAL, WM_CURSOR_H, WM_CURSOR_V, WM_CURSOR_DIAG,
                       WM_CURSOR_TEXT, WM_CURSOR_WAIT, WM_CURSOR_DIAG2,
                       WM_CURSOR_HAND, WM_CURSOR_MOVE, WM_CURSOR_NOT_ALLOWED,
                       WM_CURSOR_CROSSHAIR, WM_CURSOR_GRAB, WM_CURSOR_GRABBING, WM_CURSOR_NONE,
                       WM_CURSOR_CLIENT };   // a client's own image (wm_cursor_image.c)

// A client's own pointer image (WIN_REQ_CURSOR_IMAGE), copied out of its
// shm object. `serial` is new at every definition, so a redefined id is a
// different shape to the sprite and the plane. wm_cursor_image.c.
struct wm_cursor_img {
    int pid, id;
    uint32_t serial;
    int w, h, hot_x, hot_y;
    uint32_t *argb;   // w*h straight alpha
    uint8_t *inv;     // w*h, 1 where the pixel inverts the screen
    int inverts;      // any inv[] set: the hardware plane cannot show it
};
const struct wm_cursor_img *wm_cursor_img_find(int pid, int id);
int  wm_cursor_img_define(int pid, int id);   // 0, or -1 refused
void wm_cursor_img_client_gone(int pid);
// The image the pointer's shape last resolved to, when that was
// WM_CURSOR_CLIENT (wm_render.c); the plane reads it in wm_hwcursor_sync().
const struct wm_cursor_img *wm_render_client_cursor(void);

// Finds which window (if any) the point (mx, my) is over a resize edge
// of -- the same topmost-window-wins hit-testing wm_handle_left_click()
// uses to decide whether a click starts a resize, factored out so
// wm_render.c can ask the identical question each frame to pick a
// cursor (hovering, not clicking). Skips minimized/maximized windows
// and any app with resizable == 0 (see uappreg.h), same as the click
// handler. Returns the window index, or -1 if the point isn't over a
// resize zone of any window; on a hit, *out_edges is a WM_EDGE_* mask,
// two bits set at a corner. Defined in wm_input.c.
int wm_find_resize_zone(int mx, int my, int *out_edges);

// The shape that would be DRAWN at (mx, my) right now -- frame, client
// and overlay rules all applied. For `gui state`, so a test can ask what
// a client's WIN_REQ_CURSOR actually resolved to instead of trying to
// recognise a 15x21 sprite in a screenshot.
enum wm_cursor_kind wm_cursor_kind_at(int mx, int my);

// wm_input.c's entry points, called from wm.c's wm_run() loop.
void wm_handle_left_click(int mx, int my);
void wm_update_drag_resize(int mx, int my, uint8_t buttons);

// Resize a client window with no pointer involved -- `gui resize`, and
// the only way a test can drive a resize. See wm_input.c.
void wm_resize_client(int idx, int w, int h);

// Pulls a window back somewhere its title bar can be grabbed, if it is
// no longer reachable at all -- off the side, or entirely behind the
// taskbar, both of which dragging deliberately allows. A window that is
// merely hanging off an edge is left alone. See the definition.
// Returns 1 if it actually moved the window (i.e. it was unreachable),
// 0 if it was already fine and nothing changed.
int wm_ensure_reachable(int idx);

// Right-click dispatch (see context_menu.h) -- closes whatever popup is
// already open, then opens whichever context menu (if any) fits
// (mx, my)'s target: a Start menu row, a taskbar app button, a window,
// or the desktop background. A right-click over the taskbar's Start
// button or empty taskbar space shows nothing (no real action to offer
// there yet). Defined in wm_input.c.
void wm_handle_right_click(int mx, int my);
struct gui_app;
void wm_start_row_menu(struct gui_app *app, int mx, int my);   // Start's right-click menu for a row
// The middle and thumb buttons' PRESS, delivered to the client under
// the pointer and to nothing else -- see the definition. Their release
// ends the press it armed (wm_update_drag_resize()).
void wm_handle_thumb_button(int mx, int my, unsigned btn);
// Buttons newly down (`downs`) while a press is held on a client: they
// join it (implicit grab). Returns the ones it took, which the WM's own
// handlers must not also see. Defined in wm_input.c.
unsigned wm_press_join(int mx, int my, unsigned downs, uint8_t buttons);
// Arm the content press on windows[fi] for `bit`, or join the one there.
void wm_press_arm(int fi, unsigned bit, int mx, int my);

// Drives title_btn_pressed_active while a title-bar button is armed,
// and fires its action on release if the cursor's still over it -- see
// title_btn_armed_win's own comment above for the full contract. A
// no-op when nothing's armed (title_btn_armed_win == -1).
void wm_update_title_btn_press(int mx, int my, uint8_t buttons);
// A MIDDLE CLICK ON A TITLE-BAR TAB CLOSES IT, as every browser's does: the
// press on a tab arms it (1 when one did), the release on the same tab sends
// the client the WIN_TAB_CLOSE its close box sends -- the app decides.
int  wm_title_tab_middle_press(int mx, int my);
void wm_title_tab_middle_update(int mx, int my, uint8_t buttons);

// Sends a move to whichever window's content area the cursor is over, and (-1,-1) to the one it just left. No-op while any
// button is held or a press/drag is armed -- the press visual owns the
// drawing then, exactly as wm_update_title_hover() steps aside for
// title_btn_armed_win.
void wm_update_content_hover(int mx, int my, uint8_t buttons);
// The window a wheel notch at (mx, my) goes to, an index or -1: the one
// UNDER THE POINTER, focused or not -- Windows 10's and KDE's rule, and
// what Wayland's pointer focus gives. Three exceptions: a press in
// progress keeps the wheel with its window, a locked pointer and an open
// client menu keep it with the focused one.
int wm_wheel_target(int mx, int my);
int wm_point_on_desktop(int mx, int my);  // nothing on top of the desktop there

// Recomputes title_hover_win/kind from the live mouse position -- a
// no-op while a button is armed (title_btn_armed_win >= 0), since the
// press visual takes priority then. Sets redraw_pending when the hot
// button actually changes, same contract as uui_button_group_press().
void wm_update_title_hover(int mx, int my);

// wm_render.c's entry points, called from wm.c's wm_run() loop: a full
// scene repaint, and a cheap cursor-only-moved repaint (see
// wm_render_cursor_move()'s own comment in wm_render.c for why that split
// exists).
void wm_render_frame(int mx, int my);
// The last frame drew the taskbar (nothing full-screen over it).
int wm_taskbar_drawn(void);
void wm_render_cursor_move(int mx, int my);

// THE FRAME'S CLOCK: uui_anim_now_ns(), pinned by wm_render_frame() for
// the whole frame, so every render of it sees one instant -- the damage
// verifier draws a frame two or three times and compares them -- and the
// real clock between frames. Anything the WM DRAWS from the time reads
// this, never sys_monotonic_ns(); libui's widgets already do.
uint64_t wm_frame_ns(void);

// Has the shape changed since it was last drawn? A client answers a
// motion event frames later, so the shape moves while the mouse is
// still -- and the cheap path above only runs on a move. A COMPARISON,
// not a dirty flag somebody has to remember to set.
int wm_cursor_shape_changed(int mx, int my);

// wm_client.c -- the WM acting as the window server for ring-3 clients.
// Claims the compositor role (kernel/proc/win_role.c), which gates the framebuffer grant and raw
// input delivery. Returns 1 on success, 0 if refused -- another process
// may already hold it. See wm_client.c.
int wm_claim_compositor(void);
// A HAND OVER (`on` 1) -- a sign-in or a sign-out: when this desktop goes,
// the screen keeps its last frame until the next one draws, rather than the
// console; 0 takes it back. WIN_ROLE_HANDOVER.
void wm_compositor_handover(int on);

// One client-request event, turned back into the callback the ring-0
// kernel used to make. Returns 1 if it was a client request, 0 if the
// event was something else (raw input, which wm_rawin.c owns).
int wm_client_handle_event(const struct win_event *ev);

// Runs one pending `gui` command, if any. Called once per frame --
// POLLED rather than event-driven, so a busy client cannot flood the
// diagnostic channel out of a lossy queue. See wm_client.c.
void wm_client_poll_debug(void);
// Tell every client its font moved (WIN_EV_FONT) -- for a republish the
// kernel did not announce, such as `display.scale` (a ring-3 setting).
void wm_client_font_changed(void);

void wm_client_init(void);
void wm_client_shutdown(void);

// What this desktop leaves in `pid`'s ring for the next (wm_keep.h); NULL
// for a process with none. `_at`: the i-th client's, 0 past the last.
struct wmchan_keep;
struct wmchan_keep *wm_client_keep(int pid);
int wm_client_keep_at(int i, struct wmchan_keep **out);

// The window's size from its content's, with the frame it has now.
void wm_client_content_size(struct window *win, int w, int h);

// 1 once this window has a ring-3 client's pixel buffer to show.
int wm_client_is_client_window(const struct window *win);

// Composites a client window's buffer into its content area, under the
// content clip (wm_render.c's paint_window()).
void wm_client_draw(const struct window *win);

// Deliver input to a client. No-ops for a non-client window, so call
// sites can stay branch-free where that reads better. `type` for the
// mouse one is a WIN_EV_MOUSE_* value; coordinates are screen
// coordinates and get converted to window-relative inside.
void wm_client_send_key(struct window *win, int key, unsigned mods);
void wm_client_send_key_up(struct window *win, int key, unsigned mods);
// WIN_EV_PASTE: clipboard history's "paste what is on the clipboard now".
void wm_client_send_paste(struct window *win);
void wm_client_send_asked(struct window *win, int pid);   // WIN_EV_ASKED: a second copy, `pid`, gave way to it
void wm_client_route_phys_key(int keycode, int down, unsigned mods);
void wm_client_send_mouse(struct window *win, int type, int x, int y, unsigned buttons);
// Any input event for `win`'s client, in line behind what it has not taken.
struct win_event;
void wm_client_send_input(struct window *win, const struct win_event *ev);
void wm_client_send_close(struct window *win);

// Tell a client its window gained (1) or lost (0) keyboard focus.
void wm_client_send_focus(struct window *win, int focused);
// After anything that can hide or show a window -- a minimize, a
// restore, a VT switch, a composed frame: tells each client window whose
// WIN_EV_SUSPENDED state changed (minimized, a desklet wholly covered, or
// every window while another VT has the screen).
void wm_client_update_suspended(void);

// THE POPUP GRAB (abi/win_proto.h's WIN_REQ_POPUP). `owner` is the pid
// whose popup is topmost, or 0 when none is up. `route` says where a
// press at (mx, my) lands for that owner: 1 = in one of its popups,
// 2 = in the content of another of its windows, 0 = anywhere else --
// and 0 is what `dismiss` is for, which closes every popup of the pid
// and tells it with WIN_EV_POPUP_DONE.
// --- dialog windows (abi/win_proto.h's WIN_REQ_DIALOG, wm.h) ---------
//
// `wm_dialog_blocker` is the index of the MODAL dialog that owns
// windows[idx]'s input, or -1 -- what a press on a blocked window is
// redirected to. `wm_dialog_of` walks an owner's dialogs, modal or not,
// from index `after` (pass -1 to start). `wm_dialogs_raise` promotes
// every dialog of one owner above it.
int wm_dialog_blocker(int idx);
int wm_dialog_of(int idx, int after);
void wm_dialogs_raise(int pid, uint32_t owner_win);
// Placed dialogs (WIN_REQ_DIALOG_PLACE) kept at their offsets: once a wm_run() loop.
void wm_dialogs_follow(void);

int wm_client_popup_owner(void);
int wm_client_popup_route(int owner, int mx, int my);
void wm_client_popups_dismiss(int owner);

// Deliver wheel notches to a client (WIN_EV_WHEEL).
void wm_client_send_wheel(struct window *win, int notches);
void wm_client_send_desklet_placed(struct window *win);   // where its card is, owed if it must be

// Propose a content size to a client (WIN_EV_RESIZE). A proposal, not a
// command -- see wm_client.c and abi/win_proto.h.
void wm_client_send_resize(struct window *win, int w, int h);
// The lease, told to the client (WIN_EV_SCANOUT): on with the grant's
// pitch, scanout count and first back index, or off.
void wm_client_send_scanout(struct window *win, int on, uint32_t pitch, int count, int back);

// Fullscreen: enter or leave, for a resizable window (wm_input.c).
void wm_set_fullscreen(int i, int on, int asked);   // asked: the client's own request
int  window_has_chrome(const struct window *win);

// wm_scanout.c -- the lease policy. Called once per rendered frame;
// while it says the display is leased the compositor draws nothing.
void wm_scanout_update(void);
int  wm_scanout_active(void);
int  wm_scanout_lessee(void);   // the pid, or 0
void wm_scanout_client_presented(int pid);   // an ex-lessee's pages may come off
// The topmost toplevel is fullscreen and has adopted the screen's size:
// nothing under it -- wallpaper, taskbar, other windows -- is drawn or
// clickable (wm_render.c).
int  wm_top_covers_screen(void);
int  wm_desklet_covered(int i);   // windows[i], a desklet, has no pixel on screen

// wm_watchdog.c -- the slow-frame watchdog. Times one loop iteration by
// phase and logs anything over the threshold. Read that file's top
// comment before changing where the phases are marked: it measures only
// the work AFTER the frame's `hlt`, which is what makes "nothing logged
// during a visible freeze" a real answer (the stall is below us) rather
// than a missing measurement.
// wm_hwcursor.c -- the hardware cursor plane (WIN_REQ_FB_CURSOR).
// sync() per resolved shape: 1 = the plane shows the pointer and the
// software sprite must not draw; 0 = software's turn (no plane, a
// shape the plane cannot hold, or the request failed). invalidate()
// after a theme or size change; active() is what the last sync said.
int  wm_hwcursor_available(void);
int  wm_hwcursor_sync(enum wm_cursor_kind kind);
int  wm_hwcursor_active(void);
void wm_hwcursor_invalidate(void);
void wm_hwcursor_hide(void);

// wm_render.c: the built-in arrow's coverage masks, for the plane --
// the only built-in shape that exists as masks rather than draw calls.
void wm_builtin_arrow_masks(const unsigned char **outline,
                             const unsigned char **fill,
                             int *w, int *h, int *stride);

// A latency distribution, in microseconds. Bucket i counts values in
// [2^i, 2^(i+1)) us; the last one is everything above. A log2 histogram
// resolves a percentile only to a factor of two, which is the right
// trade here -- the question this answers is idle-vs-loaded, and those
// differ by orders of magnitude (Android's gfxinfo framestats buckets
// for the same reason). The reader interpolates inside a bucket.
#define WMWD_BUCKETS 22
struct wmwd_dist {
    uint32_t n;
    uint64_t sum_us;
    uint64_t max_us;
    uint32_t bucket[WMWD_BUCKETS];
};
void wmwd_dist_add(struct wmwd_dist *d, uint64_t us);

void wmwd_park_begin(uint32_t asked_ms); // called immediately before the wait
void wmwd_frame_begin(void);
void wmwd_phase(const char *name);
void wmwd_frame_end(void);
void wmwd_set_threshold_ms(uint32_t ms); // 0 disables the LOG, not the counters
uint32_t wmwd_threshold_ms(void);
uint32_t wmwd_slow_frames(void);
uint32_t wmwd_peak_ms(void);
void wmwd_reset(void);                   // counters only; the threshold stays
const struct wmwd_dist *wmwd_work(void);  // per-frame work
const struct wmwd_dist *wmwd_wake(void);  // how late the wait returned
// What frame WORK spent waiting rather than working, from the kernel's
// delay totals for this thread (abi/proc_info.h): parked on the disk, on
// a kernel lock, and runnable with the CPU elsewhere -- and how many
// filesystem calls it made at all (the io watch, PR_SET_IOWATCH), which a
// frame must not: a cached one is still one that could have waited.
struct wmwd_waits { uint64_t disk_us, lock_us, runq_us, fs_calls; };
const struct wmwd_waits *wmwd_waits_total(void);  // every frame since reset
const struct wmwd_waits *wmwd_waits_peak(void);   // the slowest frame's
// THE IO WATCH ON THIS THREAD (PR_SET_IOWATCH, kernel/iowatch.h), from the
// first frame on: start-up may read, a frame may not. `iowatch:` lines in
// dmesg name each call the frame still makes.
void wm_iowatch_start(void);
int wm_iowatch_on(void);
int wmwd_trace(int on);    // `gui frameio trace on|off`: log each phase's calls; the state now

// THE SIZED BOLD FACES (ugfx_font_hero() and its siblings) built on the
// worker and installed between frames -- at start-up and after a font change.
void wm_fonts_prepare(void);

#endif
