#ifndef UAPP_INTERNAL_H
#define UAPP_INTERNAL_H

// uapp's units share this, and nothing else includes it -- an app sees
// ui/uapp.h. Split by concern, as userland/apps/system/toywm/ is:
//
//   uapp.c          the app: lifecycle, the event pump, the main window's
//                   events and frame, the compositor channel
//   uapp_window.c   ONE TOPLEVEL: the input routing and painting the main
//                   window and a dialog window share, and dialog windows
//   uapp_drag.c     file drags out of a window and into one
//   uapp_surface.c  a surface's buffers, presenting them, popup surfaces
//   uapp_reattach.c  the windows again, on the desktop after a crash
//   uapp_log.c      the layout log and the widget map `gui probe` reads
//
// EVERYTHING DECLARED HERE IS HIDDEN: it crosses files inside libui and
// is never exported, so an app's own `flush` or `g_surf` cannot collide
// with -- or interpose on -- the toolkit's.

#include "rt/sys.h"   // TWP messages, sys_win_request()
#include "ui/uui_anim.h" // a frame while something animates
#include "kpath.h"    // k_path_dirname/_basename -- a drag from another window
#include "ui/uapp.h"
#include <string.h>
#include <stdio.h>
#include "base/uchan.h"
#include "base/uwmchan.h"
#include "base/uregion.h"    // a present's damage, measured
#include "ui/uui_route.h"
#include "ui/uui_popup.h"   // the popup-surface provider, installed at open
#include "ui/uui_focus.h"   // desc.focus -- keyboard focus ring
#include "ui/uui_button.h"  // a lone button commits through on_action
#include "ui/uui_dialog.h"  // uapp_question_open()
#include "ui/uui_editmenu.h" // the right-click menu every text field gets
#include "ui/uui_ctxmenu.h"  // and a widget's own one (a table header's columns)
#include "keycombo.h"        // desc.on_command's accelerators
#include "ui/uui_menubar.h"   // ...and UUI_MENU_MAX_DEPTH, their branches'
struct uui_toolbar;
#include "base/ulog.h"        // uapp_log_layout()
#include "setting_abi.h" // desktop.layout_log -- the gate below
#include "base/usetting.h" // ...and the MERGED registry that can see it
#include <stdio.h>      // snprintf/vsnprintf, one layout line at a time
#include <stdarg.h>
#include "ui/utheme.h"
#include "ui/uui_caret.h"
#include "base/uappentry.h" // uapp_display_name()
#include "media/uclip.h"   // clip_poll() -- the clipboard is shared memory now
#include "base/udclick.h"  // udclick_reload() on WIN_EV_SETTING
#include <locale.h>
#include <time.h>       // tzset()

#ifdef __cplusplus
extern "C" {
#endif


#define UAPP_HIDDEN __attribute__((visibility("hidden")))

#define UAPP_CALL_TIMEOUT_MS 1000
#define UAPP_LAUNCH_TIMEOUT_MS 10000   // WIN_REQ_LAUNCH: answered once the program has started

// THE CLIENT'S OWN WINDOW MEMORY. A buffer is a named shm object this
// process creates and GRANTS to the compositor, which opens the name
// itself -- the kernel neither allocates it nor maps it. The name
// identifies the slot; the object in it is replaced on a resize, and
// the old one stays alive under whoever still maps it until they let go
// (docs/design/winserver-ring3-design.md, stage 5).
#define UAPP_BUFS WIN_CLIENT_BUFS

// ONE SURFACE THE COMPOSITOR SHOWS: the toplevel window in slot 0, a
// popup (ui/uui_popup.h) in any other. Indexed by SLOT, which is also
// the `window` every event names and the number in the buffer's shm
// name -- one number, three uses, nothing to keep in step.
struct uapp_surf {
    int used;
    int id;   // its slot, for one past UAPP_SLOTS_FIXED (slot_of())
    void *px[UAPP_BUFS];
    uint64_t px_bytes[UAPP_BUFS];
    // WHAT EACH BUFFER IS CURRENTLY SIZED FOR. **NOT derivable from
    // px_bytes**, which is page-rounded: a one-pixel width change usually
    // leaves the rounded length identical, so a comparison on bytes
    // reports a real resize as "nothing to do" -- and the server then
    // holds the old width while the client draws at the new one, which
    // the compositor blits as a diagonal shear.
    int px_w[UAPP_BUFS], px_h[UAPP_BUFS];
    // WHICH OBJECT IS BEHIND EACH BUFFER'S NAME. The name is the slot and
    // never changes; the object under it is replaced on every resize,
    // and this is how the compositor knows to re-open. **THE CREATOR
    // COUNTS IT** -- the kernel used to, from a message the client had
    // to remember to send, which is one record too many for a fact only
    // this side can observe.
    uint32_t px_gen[UAPP_BUFS];
    // WHICH BUFFER THE COMPOSITOR IS READING. The surface handed out
    // always points at the OTHER one -- see present(). 0 until the first
    // present, and 0 forever for a single-buffered surface.
    int front;
    // WHICH BUFFERS THE COMPOSITOR MAY STILL BE READING: presented and
    // not yet handed back by WIN_EV_BUF_RELEASE (wl_buffer.release).
    // Drawing into one of those put half-painted frames on screen. `back`
    // is the one drawn into, chosen when a frame starts (surf_back()),
    // -1 between frames -- choosing at present time would always find
    // the previous front still busy and take the third buffer.
    int busy[UAPP_BUFS];
    unsigned long long busy_seq[UAPP_BUFS];  // present order
    // A PARTIAL FRAME'S RECT (uapp_redraw_rect()), w > 0: everything else
    // is the front buffer copied, so it IS the damage -- declared, exact
    // by construction, with no compare. 0: measure it (present_damage()).
    int part_x, part_y, part_w, part_h;
    int back;
    unsigned long long stall_ms;  // when no buffer was free; 0 otherwise
    int w, h;
    struct ugfx_surface surface;  // the back buffer, sized w x h
    int dirty;                    // a popup: drawn into since its last present
    // A POPUP'S PLACE relative to the toplevel's content origin, from
    // the compositor's reply -- what turns popup-local input back into
    // the coordinates every widget hit-tests in (ui/uui_popup.h).
    int ox, oy;
    // WHICH WINDOW THIS POPUP BELONGS TO. A dialog window is its own
    // toplevel with its own router (uapp_window_open), so a dropdown
    // inside one anchors its popup to THAT surface and its input must
    // go back to THAT router -- routing it to the main window's would
    // hit-test the press against a different window's widgets.
    uint32_t parent;
    void (*done)(void *owner);    // the widget to tell when the compositor dismisses it
    void *owner;
};

// ONE TOPLEVEL -- the main window, or a dialog window (uapp_window_open):
// what both ARE, so a frame and an input event take ONE path whichever
// it is. Two paths drifted: popups were presented on the main window's
// frame only, and a dropdown in a dialog over an idle app never showed.
// Qt's QDialog is a top-level QWidget like the main window; GTK keeps a
// list of equal GtkWindows. What differs -- the main window's draw
// hooks, its button group, drag and drop -- wraps these, never copies.
struct uapp_top;
struct uapp_top_ops {
    // A widget did something: on_action for a lone button's commit, else
    // on_widget (tell_app's rule, which both kinds of window keep).
    void (*tell)(struct uapp_top *t, int id, int reason, int committed);
    // A key, after the widgets have had it (on_key).
    void (*key)(struct uapp_top *t, int key, unsigned mods);
};
struct uapp_top {
    uint32_t slot;              // the window its events name; a closed dialog's is 0
    struct uui_router router;
    struct uui_focus *focus;    // the app's focus ring, or NULL
    int dirty;                  // something asked for a repaint since the last present
    // The last cursor position seen, because a WHEEL event carries
    // notches and no coordinates -- and "which widget is under the
    // cursor" is the only sane answer to where a wheel goes.
    int mouse_x, mouse_y;
    // The WIN_CURSOR_* last named, so a repeat is dropped -- motion
    // names one on every move.
    int cursor;
    int hears;                  // the app has an on_widget: a focused key is reported
    // The caret last reported (WIN_REQ_CARET_RECT): a frame that moves it sends.
    int caret_sent, caret[4];
    // The key being handed to ops->key was used by the focused widget
    // first (top_key()): the default button leaves such an Enter alone.
    int key_taken;
    // A PARTIAL REPAINT: the union of what asked for one (top_redraw_rect()),
    // [x0,x1) x [y0,y1); `part` = one is owed. `dirty` (a whole frame)
    // outranks it. `part_ok`: what a widget changed may be one
    // (UAPP_HOVER_PARTIAL, UAPP_WIN_PARTIAL).
    int part_ok, part, part_x0, part_y0, part_x1, part_y1;
    // The open menu alone is owed: it stands on surfaces of its own, and this
    // window under it has nothing new (top_menu_changed()). A second window's.
    int menu;
    const struct uapp_top_ops *ops;
};
extern const struct uapp_top_ops APP_OPS, WIN_OPS;   // uapp_window.c

// desc.on_command's state, built at open (uapp_cmd.c): the menu bars and
// toolbars in `widgets`, and the accelerators their rows' `accel` bind.
// `branch`: the codes of the submenus it sits in, asked too -- a greyed
// branch greys its rows' keys. `from`: the toolbar it is an item of.
struct uapp_accel {
    struct keycombo combo;
    int code, nbranch, branch[UUI_MENU_MAX_DEPTH];
    const struct uui_toolbar *from;
};
// One line of the shortcut list (UUI_CMD_KEYS): a row's label, the menu
// title it lives under, its keys in ui/uui_keysheet.h's spelling. Every
// row with an accel, a compositor's key (Exit's Alt+F4) included, so the
// list says what the menus say.
struct uapp_keyrow {
    const char *label, *menu;   // the menu tree's, which outlives the window
    char keys[KEYCOMBO_TEXT_MAX * 2];
    int code;
};
struct uapp_cmds {
    struct uui_item **menus, **bars;   // menu bars', toolbars' items
    int nmenu, menu_cap, nbar, bar_cap;
    struct uapp_accel *accels;
    int naccel, accel_cap;
    struct uui_menubar *onebar;        // folded behind a toolbar's UUI_CMD_MENU, or NULL
    struct uui_toolbar *onebar_tb;     // the toolbar that ≡ is on
    struct uapp_keyrow *rows;          // the shortcut list, in menu order
    int nrow, row_cap;
    struct uui_recent *recent;         // a std=recent row's files, or NULL
};

struct uapp {
    struct uapp_top top;        // FIRST: uapp_of() casts back from it
    const struct uapp_desc *desc;
    uint32_t window;
    int has_top;                // the toplevel is open (UAPP_NO_TOPLEVEL opens it late)
    int w, h;
    int drag_exported;          // a FILES drag was announced to the compositor (WIN_REQ_DRAG_START)
    int press_heard;            // on_press heard part of the press now held (on_release's pairing)
    // The last WIN_REQ_DRAG_FEEDBACK sent, so a held pointer sends none.
    int fb_sent, fb_acc, fb_copy;
    char fb_text[64];
    // The TOPLEVEL's back buffer -- a copy of TOPLEVEL->surface kept
    // here because every draw callback is handed `&a->surface` and the
    // two are refreshed together in present() and uapp_resize().
    struct ugfx_surface surface;
    int shown;    // presented at least once, so the compositor maps it
    // THE FIRST FRAME HELD for a fullscreen request made before it, until
    // the compositor's size proposal (or this deadline, in ms). xdg-shell's
    // initial configure: otherwise the window appears at its desc size for
    // a frame and then jumps, which a screensaver shows as a black flash.
    unsigned long long hold_until_ms;
    int focused;  // keyboard focus, per WIN_EV_FOCUS
    int suspended; // out of sight, per WIN_EV_SUSPENDED
    int running;
    int status;
    int timer_armed; // TWS accepted a WIN_REQ_TIMER, so on_tick arrives
                     // as an event and the loop can block
    int recording;   // uapp_inhibit_shortcuts() is held: the focused widget hears every key first
    int poll_paused; // uapp_poll_pause(): park in the blocking wait instead
    unsigned tick_ms; // on_tick's interval; 0 for UAPP_POLL or no on_tick
    int tick_local;   // TWS declined the timer: uapp_run() keeps the time
    uint64_t tick_due_ms;

    // Pointer routing (ui/uui_route.h) is top.router: empty unless the
    // app declared widgets, so an app that does its own hit-testing is
    // untouched. uapp_set_cursor() drops a no-op through top.cursor.
    int cursor_before_busy;
    // While a motion is being dispatched: the cursor it has settled on so
    // far, sent once when it ends. -1 when not in a motion. Without it the
    // tree's arrow and an app's I-beam over the same spot were BOTH sent
    // on every move.
    int motion_cursor;
    int fullscreen;    // as last asked for, or as the window menu's proposal said
    int mode_w, mode_h, mode_hz, mode_any;   // uapp_set_screen_mode()'s, sent again to a new compositor
    int fs_asked;      // a request not yet answered: a proposal in the other state is older than it
    int maximized;     // the last WIN_EV_RESIZE's WIN_RESIZE_MAXIMIZED
    // The lease (WIN_EV_SCANOUT): the toplevel draws into the display's
    // buffer at WIN_FB_VADDR + lease_back * WIN_FB_BUFFER_STRIDE and
    // presents with WIN_REQ_FB_PRESENT, which answers the next back.
    int lease_on;
    uint32_t lease_pitch;
    int lease_count, lease_back;
    // THE TASKBAR BUTTON (uapp_taskbar.c): what the app wants shown, what
    // the compositor was last sent, and the transfers list it follows.
    int tb_state, tb_permille, tb_badge;
    int tb_sent_state, tb_sent_permille, tb_sent_badge;
    const struct uui_transfers *tb_follow;
    int tb_done_seen;   // the followed list's DONE rows, last pass
    int tb_away;        // finished while not focused (uapp_taskbar_finished())
    int attn_asked;     // attention asked since it was last in front: asked once per absence
    struct uapp_cmds cmds;   // desc.on_command's routing (uapp_cmd.c)
    int min_w, min_h;   // uapp_set_min_size()'s; 0 is the desc's
    char *title;        // as last set, to say again to the next desktop. OWNED
};

// THE COMMANDS (uapp_cmd.c): every routed path to desc.on_command.
// The tick a toolbar's tooltip needs when the app has no on_tick: a tip
// waits half a second, so a tenth is fine-grained enough.
#define UAPP_TIP_TICK_MS 100
UAPP_HIDDEN int  uapp_cmd_wants_tick(const struct uapp_desc *desc);
UAPP_HIDDEN void uapp_cmd_open(struct uapp *a);
UAPP_HIDDEN void uapp_cmd_commit(struct uapp *a, int code);
UAPP_HIDDEN int  uapp_cmd_tell(struct uapp *a, int id);
UAPP_HIDDEN int  uapp_cmd_menu_key(struct uapp *a, int key, unsigned mods);
UAPP_HIDDEN int  uapp_cmd_onebar_key(struct uapp *a, int key, unsigned mods);
UAPP_HIDDEN int  uapp_cmd_key(struct uapp *a, int key, unsigned mods);
UAPP_HIDDEN int  uapp_cmd_tick(struct uapp *a);
UAPP_HIDDEN void uapp_cmd_bounds(struct uapp *a);
// The three standard commands uapp carries out (uapp_std.c; ui/uui_stdcmd.h).
UAPP_HIDDEN void uapp_std_about(struct uapp *a);
UAPP_HIDDEN void uapp_std_keys(struct uapp *a);
// The name the app is known by: its Start-menu entry's Name=, else its title.
UAPP_HIDDEN void uapp_std_name(const struct uapp *a, char *out, int cap);
// The close WIN_EV_CLOSE asks for, on_close consulted: `from_wm` 1 for the
// compositor's own, which may ask to bring the window forward (uapp.c).
UAPP_HIDDEN void uapp_close_asked(struct uapp *a, int from_wm);

// Sends the taskbar button's state if it changed, after following the
// transfers list -- every pass of the loop, painted or not, since a
// minimized window paints nothing and is the one whose button matters.
UAPP_HIDDEN void uapp_taskbar_sync(struct uapp *a);


struct uapp_window {
    struct uapp_top top;    // FIRST: window_of() casts back from it; top.slot 0 = closed
    struct uapp *app;
    struct uapp_window_desc desc;
    int fullscreen;         // uapp_window_set_fullscreen(): its resize proposals adopted whatever the flags
    int windowed_w, windowed_h;   // a FIXED window's size before fullscreen, given back after; 0 = none
    int focused;            // per its own WIN_EV_FOCUS: the app is in front (uapp_taskbar.c)
    int suspended;          // per its own WIN_EV_SUSPENDED
    int desklet;            // uapp_window_desklet() was called: an equal frame is not presented
    uint32_t owner_slot;    // the window it was opened over, or WIN_DIALOG_NO_OWNER
    char *title;            // as last set, to say again to the next desktop. OWNED
};

// --- uapp.c ----------------------------------------------------------------
UAPP_HIDDEN extern struct uapp g_app;
UAPP_HIDDEN extern struct uchan_client g_wmchan;
UAPP_HIDDEN int  wmchan(void);
#define WMCHAN_SEND_WAIT_MS 500
UAPP_HIDDEN int  comp_pid(void);
UAPP_HIDDEN int  wmchan_send(uint32_t type, uint32_t window, int aa, int bb, int cc, const char *text);
// A title or tab label of any length up to WIN_TEXT_MAX: one message when
// it fits, else in pieces (c: WIN_TEXT_PIECE, abi/win_proto.h).
UAPP_HIDDEN int  wmchan_send_text(uint32_t type, uint32_t window, int aa, int bb, const char *text);
UAPP_HIDDEN int  wmchan_call(uint32_t type, uint32_t window, int aa, int bb, int cc,
                             const char *text, int fail);
UAPP_HIDDEN int  wmchan_call_ms(uint32_t type, uint32_t window, int aa, int bb, int cc,
                                const char *text, int fail, int timeout_ms);
UAPP_HIDDEN int  wmchan_send_damage(uint32_t type, uint32_t window, int aa, int bb, int cc,
                                    const char *text, const struct win_damage *dmg);
UAPP_HIDDEN void clamp_to_screen(int *w, int *h);
// What the compositor is told of the toplevel after its create: title,
// behaviour, tick, tabs.
UAPP_HIDDEN void uapp_declare(struct uapp *a);
UAPP_HIDDEN void uapp_dispatch(struct uapp *a, const struct win_event *ev);
// No button is held, no drag or sync is under way: the compositor that
// would have ended them is gone.
UAPP_HIDDEN void uapp_input_forget(struct uapp *a);
// `*to` becomes a copy of `s`; unchanged when there is no memory for one.
UAPP_HIDDEN void text_keep(char **to, const char *s);

// --- uapp_reattach.c ---------------------------------------------------------
// The compositor is gone: waits for the next and opens every window on it
// again. 0 when none came, or this app is not to follow (it is then closed).
UAPP_HIDDEN int  uapp_reattach(struct uapp *a);
// The close made up for a desktop that did not come back was sent. Cleared
// by one that does after all: the next loss is asked about again.
UAPP_HIDDEN extern int g_gone_asked;
// A WIN_REQ_CURSOR argument the compositor knows: a shape, or an image id.
static inline int cursor_valid(int cursor) {
    return (cursor >= 0 && cursor < WIN_CURSOR_COUNT) ||
           (cursor >= WIN_CURSOR_IMAGE_BASE && cursor < WIN_CURSOR_IMAGE(WIN_CURSOR_IMAGE_IDS));
}

// --- uapp_surface.c ----------------------------------------------------------
// A CLIENT'S SURFACES -- the toplevel (slot 0), its dialogs and popups --
// as many as it opens: the compositor grows its own list and the wire's
// window id is 32 bits. **A SLOT NEVER MOVES**: an app holds a dialog's
// struct uapp_window and a widget its popup's surface, so the first
// UAPP_SLOTS_FIXED are static and each past them is allocated once and
// kept. SURF(i)/DLG(i) reach slot i; g_nslots is how many exist.
#define UAPP_SLOTS_FIXED 8
UAPP_HIDDEN extern int g_nslots;
UAPP_HIDDEN struct uapp_surf *uapp_surf_at(int i);
UAPP_HIDDEN struct uapp_window *uapp_dlg_at(int i);
#define SURF(i) (*uapp_surf_at((int)(i)))
#define DLG(i)  (*uapp_dlg_at((int)(i)))
// A free slot past the toplevel, growing both tables when none is; -1
// out of memory.
UAPP_HIDDEN int uapp_slot_free(void);
UAPP_HIDDEN int uapp_dlg_grow(int n);   // uapp_window.c: DLG() holds `n`
#define TOPLEVEL (&SURF(0))
UAPP_HIDDEN extern uint32_t g_popup_parent;
UAPP_HIDDEN extern uint32_t g_press_slot;
UAPP_HIDDEN extern struct win_event g_press_up;
UAPP_HIDDEN extern int g_release_owed;
UAPP_HIDDEN extern unsigned g_btn_held, g_btn_released;   // uapp.c's note_buttons()
UAPP_HIDDEN extern const struct uui_popup_ops g_popup_ops;
UAPP_HIDDEN int  slot_of(const struct uapp_surf *s);
UAPP_HIDDEN int  buf_make(struct uapp_surf *s, int buf, int w, int h);
UAPP_HIDDEN int  bufs_create(struct uapp_surf *s, int w, int h);
UAPP_HIDDEN void bufs_release(struct uapp_surf *s);
UAPP_HIDDEN struct ugfx_surface *surf_back(struct uapp_surf *s);
// The frame on screen copied into the back buffer AROUND (x, y, w, h),
// which the partial frame (uapp_redraw_rect()) paints whole; 0 when there
// is no frame of this size to copy.
UAPP_HIDDEN int surf_seed_back(struct uapp_surf *s, int x, int y, int w, int h);
UAPP_HIDDEN int  surf_present(struct uapp_surf *s);
UAPP_HIDDEN int  surf_unchanged(const struct uapp_surf *s);
UAPP_HIDDEN void present_popups(uint32_t parent);
UAPP_HIDDEN void popup_close(void *ctx, int id);
UAPP_HIDDEN void popup_dismissed(int id);
UAPP_HIDDEN void cursor_images_again(void);   // every uapp_cursor_image(), to a new compositor

// --- uapp_window.c -----------------------------------------------------------
UAPP_HIDDEN struct uapp_window *dlg_for(uint32_t slot);
UAPP_HIDDEN void dlg_flush(struct uapp_window *w);
// Asks for the dialog's window in slot_of its surface, then tells what it is.
UAPP_HIDDEN int  dlg_create(struct uapp_window *w, int slot, int timeout_ms);
UAPP_HIDDEN void dlg_declare(struct uapp_window *w, int slot);
UAPP_HIDDEN void dlg_dispatch(struct uapp_window *w, const struct win_event *ev);
// Logs why a window did not open; answers 0, the failure to hand back.
UAPP_HIDDEN int  no_window(const char *title, const char *why);
UAPP_HIDDEN void top_paint(struct uapp_top *t, struct ugfx_surface *s, struct uui_layout *layout,
                           struct uapp *a, struct uapp_window *dlg, uint32_t ground);
// What the router's last input changed, owed as a partial frame when it is
// bounded and the window allows one, else as a whole one; and a rect asked for.
UAPP_HIDDEN void top_changed(struct uapp_top *t);
UAPP_HIDDEN void top_redraw_rect(struct uapp_top *t, int x, int y, int w, int h);
// A partial frame begun, if one can be: the shown frame in the back buffer
// round the rect. 0: paint the whole. Either way nothing is owed any more.
UAPP_HIDDEN int top_part_begin(struct uapp_top *t, struct uapp_surf *s, int may, struct ugfx_clip *r);
UAPP_HIDDEN void top_key(struct uapp_top *t, const struct win_event *ev);
UAPP_HIDDEN void top_press(struct uapp_top *t, int x, int y, unsigned kmods);
UAPP_HIDDEN void top_motion(struct uapp_top *t, int x, int y, unsigned held, unsigned kmods);
UAPP_HIDDEN void top_release(struct uapp_top *t, int x, int y);
UAPP_HIDDEN int  top_secondary(struct uapp_top *t, int x, int y, int up);
UAPP_HIDDEN int  top_middle(struct uapp_top *t, int x, int y, int up);
UAPP_HIDDEN int  top_routes(const struct uapp_top *t);
UAPP_HIDDEN int  top_wheel(struct uapp_top *t, int notches);
UAPP_HIDDEN void tell_app(struct uapp *a, int id, int reason, int committed);
UAPP_HIDDEN int  ids_unique(const struct uui_router *r, const char *who);
UAPP_HIDDEN int  buttons_heard(const struct uui_router *r, int has_on_action, const char *who);

// --- uapp_drag.c -------------------------------------------------------------
// `was`: a drag was on in `t` before this input reached the router.
UAPP_HIDDEN void drag_moved(struct uapp *a, struct uapp_top *t, int was);
UAPP_HIDDEN int  drag_released(struct uapp *a, struct uapp_top *t, int was);   // the id dropped on, 0 for none
UAPP_HIDDEN int  drag_escaped(struct uapp *a, struct uapp_top *t, int key);    // 1: the key ended one
UAPP_HIDDEN int  drag_from_outside(struct uapp *a, struct uapp_top *t, const struct win_event *ev);   // as released
UAPP_HIDDEN void drag_forget(struct uapp *a, struct uapp_top *t);

// --- uapp_log.c --------------------------------------------------------------
UAPP_HIDDEN extern int g_log_seen_n;
UAPP_HIDDEN int  layout_log_enabled(void);
UAPP_HIDDEN void layout_log_flush(int src);
UAPP_HIDDEN void log_items(const char *prefix, struct uui_item *items, int count);
UAPP_HIDDEN void wmap_sync(struct uapp *a);
UAPP_HIDDEN void wmap_forget(void);   // nothing is sent yet: a new compositor
// What a drag cost, and where the thumbs are: a test's evidence, logged only
// under desktop.layout_log (tools/tests/gui/drag_sweep_test.py reads both).
// WHAT THE FRAMES COST, cumulative per process (flush() adds each): how
// many, how many partial, the time from the frame's start to its present,
// and the pixels repainted -- a partial frame's rect, else the window.
struct paint_stat { unsigned frames, partial; unsigned long long ns, worst_ns, px; };
UAPP_HIDDEN extern struct paint_stat g_paint_stat;
struct drag_rec { int on, motions, told; unsigned long long worst_ns, total_ns;
                  unsigned *us; int us_cap;    // each motion's cost, for the median
                  struct paint_stat p0; };     // the frames' totals at the press
UAPP_HIDDEN extern struct drag_rec g_drag_rec;
UAPP_HIDDEN void drag_rec_press(void);
UAPP_HIDDEN void drag_rec_motion(unsigned long long ns);
UAPP_HIDDEN void drag_rec_release(void);
UAPP_HIDDEN void paint_stat_add(unsigned long long ns, unsigned long long px, int partial);
UAPP_HIDDEN void thumbs_log(void);

#ifdef __cplusplus
}
#endif

#endif
