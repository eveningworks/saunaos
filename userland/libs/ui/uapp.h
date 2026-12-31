#ifndef UAPP_H
#define UAPP_H

#include <pthread.h>
#include <stdint.h>
#include "ui/ugfx.h"
#include "ui/uui_button_group.h"
#include "ui/uui_layout.h"
#include "ui/uui_stdcmd.h"   // the UUI_CMD_* an on_command app switches on

#ifdef __cplusplus
extern "C" {
#endif

// uapp -- Toykit's application layer: describe your app, supply
// callbacks, and let the library own the window handshake and the event
// loop.
//
// WHAT THIS REPLACES, AND WHY
// ---------------------------
// Every TWP client used to hand-write the same three things: the
// create/title/present/destroy handshake (with a byte-at-a-time struct
// zero and a bounded copy loop for the title), a `for(;;)` around a
// `switch (ev.type)` with the same five arms, and a `draw(); present();`
// pair at every site that changed anything. In winclient.c that was
// roughly 55 of 141 lines before the app did anything of its own, and
// the mouse arms were near-identical between Calculator, Notepad and
// Shapes -- including the comment explaining them, re-typed each time.
//
// That is the same duplication crt0.asm and libsys already removed one
// layer down, where twenty programs each hand-rolled a syscall.
//
// THE PROPERTY WORTH THE ABSTRACTION
// ----------------------------------
// **Every callback is optional and the library has a defined default
// for every event.** That is what lets TWS gain a feature without every
// app being edited: a new event type arrives as a new optional callback
// plus a default, and an app that has never heard of it keeps working.
// The alternative -- what exists today -- is that shipping an event
// means editing every client's switch by hand, which is precisely why
// WIN_EV_RESIZE has been defined in TWP since the protocol was written
// and is still never sent.
//
// It is the same optional-slot vtable as the kernel's `display_driver`
// capabilities and `ui_focus_ops`, so it is not a new idiom to learn.
//
// WHAT THIS IS NOT
// ----------------
// A client-side library over TWP messages, and nothing more. It adds no
// syscalls and must not: the whole bet in abi/win_proto.h is that TWS
// can move to ring 3 as a transport swap, and a convenience layer that
// reached around the protocol would quietly cash that in.
//
// It also does not absorb the widgets. `on_draw` hands you a surface
// and the mouse callbacks hand you content-relative coordinates --
// exactly what uui_* already takes -- so the two compose without either
// knowing about the other, and a client that wants widgets without this
// framework (or this framework without widgets) can have either.

struct uapp;
struct uui_focus;   // ui/uui_focus.h -- desc.focus is a pointer, so a
                    // forward decl keeps that header out of every app.

// Behaviour, declared to TWS at open. Absent = the defaults: a
// fixed-size window. Declared rather than inferred -- the server does
// not guess resizability from a window's size (abi/win_proto.h).
#define UAPP_RESIZABLE 0x01
// This app draws WRITE-ONLY -- it stores every pixel of every frame and
// never reads its surface back (a game's scaler, a video decoder). While
// fullscreen the compositor may then lend it the display's own buffers,
// which are write-combining memory (docs/design/scanout-design.md). A widget
// app must not set this: blending reads the destination.
#define UAPP_SCANOUT   0x04
// This app draws its OWN frame -- title bar, border, buttons -- and the
// compositor draws none (WIN_HINT_NO_DECOR, xdg-decoration's client-side
// mode). It then starts moves and resizes itself, uapp_move_start(), from
// a press in what it drew. The taskbar button and Alt+F4 stay the WM's.
#define UAPP_NO_DECOR  0x10
// The window opens in the middle of the screen, not the cascade
// (WIN_HINT_CENTRED) -- for a question with no window to stand beside.
#define UAPP_CENTRED   0x20
// A FIXED-SIZE window the window menu may still put fullscreen
// (WIN_HINT_FULLSCREEN): it draws its own picture into the screen's size,
// on_resize then seeing uapp_fullscreen() say so.
#define UAPP_FULLSCREEN 0x80

// Only one copy of this app at a time. With this set (and an `app_id`
// given), uapp_run() asks TWS whether a window already carries that id
// BEFORE it opens one: if so it raises that window and this process
// exits 0 without ever appearing on screen, and if not it opens
// normally and registers the id.
//
// The DECISION is here, in the app, on purpose. A launcher launches
// (base/uappreg.h's exec_path), because the desktop cannot know
// whether a second copy is meaningful -- two Notepads editing two files
// are useful and two Task Managers are not. An app that leaves this
// unset behaves exactly as every app did before it existed.
//
// Note what this is NOT: a lock. Two copies started in the same instant
// can both find nothing and both open -- see WIN_REQ_ACTIVATE's known
// gap. It is the pattern real desktops use for launching, not a
// mutual-exclusion primitive to build on.
#define UAPP_SINGLE_INSTANCE 0x02

// This app POLLS: on_tick runs on every pass of the loop, which yields
// rather than blocks, so the process is runnable for as long as it
// lives. For a program that keeps its own clock inside on_tick -- DOOM
// sleeps there to hold 35 Hz -- and nothing else: everything that
// merely animates is woken by a timer (`tick_ms`). Win32's PeekMessage
// game loop is the same opt-in. uapp's own; never sent to TWS.
// on_tick's rate when the app names no tick_ms: 30 frames a second,
// what most of the screensavers chose for themselves.
#define UAPP_TICK_DEFAULT_MS 33

#define UAPP_POLL 0x100

// NO WINDOW YET: uapp_run() starts the loop with no toplevel, and the app
// opens it with uapp_open_toplevel() when it has one -- GApplication's
// shape, a process whose windows come later. Until then a
// uapp_window_open() window is UNOWNED (WIN_DIALOG_NO_OWNER: centred, a
// taskbar button of its own), and on_tick runs on uapp's own clock.
// w16 runs a 16-bit program this way: its start-up message boxes come
// before its main window. uapp's own; never sent to TWS.
#define UAPP_NO_TOPLEVEL 0x200

// on_release for EVERY button that comes up, a chord's first ones
// included -- not just once, when the last does. For an app keeping its
// own model of what is held (w16, a game); it tells which came up from
// `buttons`, the ones still down. uapp's own; never sent to TWS.
#define UAPP_EVERY_RELEASE 0x400

// uapp_open() leaves the C locale alone (GTK's gtk_disable_setlocale()):
// a C program starts in "C" until it calls setlocale() itself, and one
// ported from elsewhere -- SDL's -- counts on it. uapp's own; never sent
// to TWS.
#define UAPP_NO_SETLOCALE 0x800
// A HOVER REPAINTS ONLY WHAT IT CHANGED: the router's rect for the items
// whose hover moved (their `damage` op, else their bounds), as a partial
// frame (uapp_redraw_rect()) -- a pointer crossing a sidebar costs a row,
// not the window. An item with an overlay and no damage op, an open popup
// or a held button (but for a widget whose `damage` answers for one, ui/uui_widget.h)
// still repaints the whole window. Opt-in: an app's
// on_draw must paint correctly under a partial frame's clip.
#define UAPP_HOVER_PARTIAL 0x1000
// on_draw STORES EVERY PIXEL ITSELF, so nothing is cleared under it --
// Qt's WA_OpaquePaintEvent. For an app that repaints often (a saver, a
// video, an emulated screen): without it each frame is written twice. No
// use to an app with widgets or a layout, whose ground is always painted.
// UAPP_SCANOUT implies it. uapp's own; never sent to TWS.
#define UAPP_OPAQUE 0x2000

// The content size of an app that names none, in character cells.
#define UAPP_DEFAULT_COLS 60
#define UAPP_DEFAULT_ROWS 16

// The drawing context handed to on_draw. Carries the surface AND the
// theme defaults, which is what takes ugfx_draw_string()'s six
// arguments down to three for the common case.
struct uapp_draw {
    struct ugfx_surface *surface;
    uint32_t fg, bg;
};

struct uapp_desc {
    const char *title;

    // WHICH APP OF THIS PROGRAM the window is, for a program that is
    // several (w16 names each Win16 program, Crash Reports its modes).
    // NULL for the rest, which is most: toywm keys a window's remembered
    // size and its desktop entry on the program's PATH, and adds this
    // as ":<app_id>" when it differs from the program's file name -- so
    // two programs can never collide on it, whatever they declare
    // (wm_app_key()). Truncated at WIN_APP_ID_LEN.
    const char *app_id;

    // The content, laid out. With this set the library sizes the window
    // from the layout's natural size, re-runs the layout whenever the
    // window's size is known, and draws it -- so an app with nothing
    // custom to paint needs no on_size and no on_draw at all.
    //
    // The library clears the window to the theme background, draws the
    // layout, and only then calls on_draw -- so app-specific painting
    // goes on top of the widgets rather than under them, and an app
    // never has to remember to clear.
    struct uui_layout *layout;

    // Initial CONTENT size, for an app not using a layout. Either a
    // fixed pair, or -- preferred, and the same reasoning as the
    // kernel's gui_app::default_size() -- a callback that derives it
    // from the font, so a window is sized for the font it opens under.
    // Precedence is on_size, then layout, then w/h; all three run AFTER
    // the font is available. A side none of them gives is
    // UAPP_DEFAULT_COLS or UAPP_DEFAULT_ROWS.
    int w, h;
    void (*on_size)(int *w, int *h);
    // ...or in CHARACTER CELLS, Win32's dialog units: cells_w advances
    // of 'n' by cells_h lines, worked out once the font is loaded. What a
    // .ui file's `size=` sets (ui/uui_builder.h). Between on_size and the
    // layout in the precedence above.
    int cells_w, cells_h;

    // Where on screen. 0/0 -- the default -- takes TWS's own cascade
    // rather than stacking every client on the origin, which is
    // WIN_REQ_CREATE's own meaning for those fields, not an invention
    // here.
    int x, y;

    // How often on_tick should run, in milliseconds. The library arms a
    // TWS timer and BLOCKS in between, so the app is woken exactly as
    // often as it asked to be. Pick the rate the app actually needs: a
    // clock or a process list wants 500-1000, an animation 16-33.
    //
    // 0 IS UAPP_TICK_DEFAULT_MS, a frame rate's worth -- not the polling
    // loop it used to be, which woke the process a hundred times a
    // second whatever it wanted. Polling is UAPP_POLL, asked for by name.
    //
    // Ignored without an on_tick, which is the only thing it drives.
    unsigned tick_ms;

    // UAPP_* behaviour flags, plus the smallest content size this app
    // will accept (0 = no opinion). Sent to TWS as hints once the
    // window exists.
    unsigned flags;
    int min_w, min_h;

    // Handed back to every callback via uapp_state(). The library never
    // looks inside it.
    void *state;

    // The widgets this app declares, and the ONLY thing it has to do to
    // get working mouse input. The library hit-tests them, delivers
    // press/motion/release/wheel, and holds a pointer GRAB so a drag
    // keeps reaching the widget that started it (ui/uui_route.h).
    //
    // **An app with these writes no input code.** Before they existed
    // the toolkit routed exactly one widget type -- see `buttons` below
    // -- so Calculator wrote none while UI Demo hand-dispatched
    // twenty-one calls, and a widget an app forgot to forward was
    // simply dead with nothing to notice it.
    //
    // The same `struct uui_item` array a uui_layout takes, so an app
    // that lays out with the toolkit passes the array it already has,
    // and one that places widgets itself (UI Demo, so its coordinates
    // stay documented for tests) declares the array and no layout.
    struct uui_item *widgets;
    int widget_count;

    // A widget changed. `id` is the one the app put on that item, and
    // `reason` is the input that caused it (enum uui_reason: press,
    // motion, release, wheel). MOTION arrives only while a button is
    // HELD -- a hover is the widget's business -- unless the item set
    // UUI_TRACK_HOVER. A lone button never reports here: see on_action. The app reads the new VALUE from the
    // widget itself -- uui_dropdown_selected(), cb.checked,
    // list.selected -- so this stays one callback and a switch rather
    // than a callback pointer stapled to every widget struct.
    void (*on_widget)(struct uapp *a, int id, int reason);

    // Optional: a button group the library routes the mouse to. With
    // this set, press/motion/release are handled for you and a control
    // that COMMITS (pressed and released on the same button) arrives as
    // on_action. That keeps docs/gui-guidelines.md's
    // press-then-commit-on-release rule in one place instead of
    // re-implemented per app -- the same argument ui_textview.h makes
    // about scrolling having been copy-pasted into three apps until the
    // third copy shipped a scrollbar that drew and did nothing.
    struct uui_button_group *buttons;

    // Optional: a keyboard FOCUS ring over this app's focusable widgets.
    // With this set, uapp click-updates it on a press and routes keys
    // through it (Tab moves focus, everything else goes to the focused
    // widget) BEFORE on_key -- exactly as it routes the mouse through
    // `widgets`, so an app hand-rolls no uui_focus_click/uui_focus_key.
    // A SEPARATE list from `widgets` on purpose: the tab order and the
    // z-order are not the same, and a focusable carries a cut-down
    // `_focus_ops`. on_key still fires for any key the ring did not take,
    // and after a key the ring DID take (so an app can re-read the
    // focused widget's new value, the same way it reacts to on_widget).
    struct uui_focus *focus;

    // --- callbacks. ALL optional; NULL is not a special case. --------

    // After the window exists and the first draw is about to happen.
    void (*on_open)(struct uapp *a);
    // UAPP_NO_TOPLEVEL: the loop is up, with no window yet.
    void (*on_start)(struct uapp *a);

    // A control COMMITTED -- a lone uui_button in `widgets` (released
    // while armed, or Space/Enter on it), or one in `buttons` -- with
    // that button's code. A command is never an on_widget call: a lone
    // button's press, hover and drag-off reach the app not at all.
    void (*on_action)(struct uapp *a, int code);

    // Repaint the content. With widgets or a layout declared, this runs
    // BENEATH them -- the library clears first, calls this, then paints
    // the widgets on top. That order is what makes an app's own
    // `ugfx_fill()` harmless: it can wipe its backdrop and never the
    // widgets. (UI Demo shipped completely blank because the opposite
    // order let its on_draw erase everything, and a 35-check suite
    // passed it -- every check read the app's log, and the widgets were
    // live, hit-testable and invisible.)
    //
    // With no widgets and no layout the ground is painted for you all the
    // same, unless UAPP_OPAQUE says this stores every pixel.
    void (*on_draw)(struct uapp *a, struct uapp_draw *d);

    // Painting that must land ON TOP of the widgets -- a readout over a
    // canvas, a drag ghost. Separate from on_draw rather than a flag on
    // it, so "above or below the widgets" is never ambiguous at the call
    // site.
    void (*on_draw_over)(struct uapp *a, struct uapp_draw *d);

    // THE SESSION FONT CHANGED (`fontface`, `fontsize`). By the time
    // this runs the toolkit has already re-mapped both weights and
    // re-run the layout, so an app needs this only if it CACHED
    // something measured from the font -- a column width, a wrapped
    // line count, its own window size. Most apps do not, which is why
    // this is optional and why the toolkit handles the event whether or
    // not an app implements it (ui/uapp.h's usual deal: an app that has
    // never heard of fonts still behaves correctly when one changes).
    void (*on_font)(struct uapp *a);

    // THE CLIPBOARD WAS REPLACED, by this app or any other (`op` is a
    // UCLIP_* -- media/uclip.h -- and `serial` changes on every set). Same deal as
    // on_font: an app that has never heard of it behaves correctly
    // anyway, and one that draws a pending cut needs to stop drawing it
    // the moment somebody else copies. The payload is NOT here -- ask
    // with media/uclip.h if you want it, which most apps never will.
    void (*on_clipboard)(struct uapp *a, int op, unsigned serial);

    // A SETTING CHANGED, somewhere -- this app, System Settings, `config`
    // (WIN_EV_SETTING; like Windows' WM_SETTINGCHANGE it does not say
    // which). The toolkit has already re-read what it owns (the zone,
    // the formats, the theme's corners); an app that SHOWS a setting
    // re-reads its own here, instead of polling it from on_tick.
    void (*on_setting)(struct uapp *a);

    void (*on_key)(struct uapp *a, int key, unsigned mods);

    // A key came UP. `key` is the code its PRESS produced, so a client
    // that recorded `key` on the way down can clear the same one --
    // pressing W, then Shift, then releasing W reports 'w', not 'W'
    // (abi/win_proto.h's WIN_EV_KEY_UP).
    //
    // **MOST APPS MUST NOT WANT THIS.** Text entry, menu shortcuts and
    // every widget in the toolkit act on the press; an app that also
    // acted on the release would do everything twice. This is for an app
    // holding a MODEL of what is currently held down -- a game, a
    // drag-modifier, a push-to-talk -- which is why it is a separate
    // callback an app opts into rather than a flag on on_key that every
    // existing handler would suddenly start seeing.
    //
    // The four modifier keys arrive here and in on_key as KEY_SHIFT,
    // KEY_CTRL, KEY_ALT and KEY_ALTGR (api/keyboard.h); they produce no
    // character, so they reach an app no other way.
    //
    // An unmatched release is POSSIBLE and must be tolerated: the WM
    // claims some presses as shortcuts (Super, Alt+F4) and delivers the
    // release regardless, the same shape an X11 grab produces. Ignoring
    // an up you have no down for is the correct handling.
    void (*on_key_up)(struct uapp *a, int key, unsigned mods);

    // KEYS BY POSITION, for a game: the evdev keycode (abi/input_keys.h),
    // 1 down / 0 up, KEY_MOD_* after the change. Setting it is what asks
    // the compositor for them (WIN_HINT_PHYS_KEYS). They come IN ADDITION
    // to on_key/on_key_up, so an app reading both acts on one. No
    // autorepeat; and on focus loss no releases come for keys still held
    // -- the app treats on_focus(0) as all of them up.
    void (*on_phys_key)(struct uapp *a, int keycode, int down, unsigned mods);

    // Content-relative, in pixels. `buttons` is offered these first;
    // these still fire, so an app can mix routed controls with its own
    // hit-testing (Shapes' checkbox, Notepad's text area).
    // on_press hears EVERY button, `buttons` the one pressed. on_release
    // hears the press END -- once, when the LAST button comes up, for a
    // press the app was given (not one the edit menu took) -- so a stroke
    // is not ended by a chord's other button (UAPP_EVERY_RELEASE asks for
    // each one).
    void (*on_press)(struct uapp *a, int x, int y, unsigned buttons);
    void (*on_release)(struct uapp *a, int x, int y, unsigned buttons);
    void (*on_motion)(struct uapp *a, int x, int y, unsigned buttons);

    // Wheel notches: + is up/away, - is down/toward. An app with
    // scrollable content wants this; one without can ignore it.
    void (*on_wheel)(struct uapp *a, int notches);

    // Keyboard focus arrived (1) or left (0). Most apps do not need
    // this: the library records it and repaints, so an app that draws
    // its caret with uapp_focused() needs no callback at all.
    void (*on_focus)(struct uapp *a, int focused);

    // UAPP_SINGLE_INSTANCE: WHAT THIS COPY WAS STARTED TO SHOW, a text of
    // the app's own ("system.timezone", a path); NULL or "" for nothing in
    // particular. With the app already open this copy only exits, so an
    // argument it alone read is lost: the OPEN copy's on_asked() gets the
    // text instead, its window raised already. It acts as if the person had
    // chosen that there: unsaved changes ask, and a question that is open
    // (uapp_question_open()) is not talked over.
    const char *ask;
    void (*on_asked)(struct uapp *a, const char *what);

    // The window was resized -- the library has already reallocated the
    // buffer, rebuilt the surface and re-run the layout before calling
    // this. Most apps need nothing here, which is the point: **an app
    // with a layout and no on_resize resizes correctly**, because the
    // layout was re-run for it.
    void (*on_resize)(struct uapp *a, int w, int h);

    // Return 0 to REFUSE the close; the default accepts. Refusing
    // politely is not the same problem as a client that never answers,
    // which is TWS's to solve (see docs/roadmap/roadmap.md's M41).
    //
    // **AN APP THAT ASKS ON CLOSE IGNORES A CLOSE WHILE IT IS ASKING**:
    // the compositor may send one twice (Alt+F4 twice, a second Close
    // all, the Leave page), and a single close has already brought a
    // WM-visible modal forward. Start with `if (uapp_question_open(a)) return 0;`
    // -- the answer already showing decides. ONE DELIBERATE EXCEPTION:
    // ui/uui_document.h turns a close under ONE document's question (a
    // Notepad tab's) into the window's, so that answer carries the close
    // on. A document app's on_close is uui_document_close_all(). Without an on_close the close is
    // ACCEPTED -- unless a uui_dialog is open IN the window, which uapp
    // refuses for it; a separate chooser window guards no data. A close
    // on_close refused with a question open -- in the window, or a window
    // of its own (ui/uui_document.h's) -- asks the compositor to bring the
    // window forward (WIN_REQ_ACTIVATE_OWN) -- granted only for a single
    // close, so a batch still raises nothing.
    int (*on_close)(struct uapp *a);

    // Called on a cadence; repaints if it returns 1. The loop BLOCKS
    // and TWS wakes it on a timer every `tick_ms` (UAPP_TICK_DEFAULT_MS
    // when 0), which is what an app with a rate (a clock, a game's
    // second hand) wants. Only with UAPP_POLL does the loop POLL --
    // call this once per pass and yield -- which is what an animation
    // with no natural rate needs, and which costs a scheduling slot for
    // as long as the app lives.
    int (*on_tick)(struct uapp *a);

    // Something this program posted to ITSELF arrived -- see
    // uapp_post(). `a0`/`a1` are whatever the poster put there;
    // repaints if it returns 1.
    //
    // **THE POSTER IS USUALLY A WORKER THREAD**, and this callback runs
    // on the MAIN one, which is the entire point: the worker produces a
    // result and posts, and the widget tree is only ever touched here.
    int (*on_user)(struct uapp *a, int a0, int a1);

    // A click on one of the window's TITLE-BAR TABS (uapp_set_tabs()):
    // `tab` its index (-1 for the new-tab button), `action` WIN_TAB_*.
    // The app decides what happens and answers with uapp_set_tabs().
    void (*on_tab)(struct uapp *a, int tab, int action);
    // One of them was dragged from place `from` to `to`: move it in the app's
    // own arrays (ui/uui_tabdrag.h) and call uapp_set_tabs() BEFORE RETURNING.
    // Not calling it refuses, and the tab goes back; so does no handler.
    void (*on_tab_move)(struct uapp *a, int from, int to);

    // The answer to a notification this program sent (ui/unotify.h):
    // `action` an action's index, WIN_NOTIFY_CLICKED or WIN_NOTIFY_CLOSED.
    void (*on_notify)(struct uapp *a, uint32_t id, int action);

    // AN EVENT THE TOOLKIT DOES NOT ANSWER, for a program with a role of
    // its own -- the desklet host's WIN_EV_DESKLET_ADD. Nonzero redraws.
    // NULL ignores them, as every app always has.
    int (*on_event)(struct uapp *a, const struct win_event *ev);

    // THE WINDOW WENT OUT OF SIGHT (1) or came back (0): minimized, or
    // the desktop behind a text VT (WIN_EV_SUSPENDED, Wayland's
    // `suspended`). For an app that ANIMATES -- stop the frames, keep
    // collecting data -- and asks uapp_suspended() when it re-arms. Last
    // in the struct, so a program built before it keeps its layout.
    void (*on_suspend)(struct uapp *a, int suspended);

    // While uapp_lock_pointer() is in force: the pointer moved by (dx, dy)
    // screen pixels, and stayed where it is. After on_suspend for the same
    // reason.
    void (*on_rel_motion)(struct uapp *a, int dx, int dy);

    // --- COMMANDS: one door for every way a command is given ----------
    // (docs/design/app-commands-design.md; Win32's WM_COMMAND shape, an int
    // per command.) With on_command set, uapp does the routing an app used
    // to write by hand, and an app without it behaves exactly as before:
    //
    // - a lone button's commit, and `buttons`' -- on_action is then
    //   NEVER called, so a converted app moves its cases here;
    // - every menu bar and toolbar anywhere in `widgets`: its commit comes
    //   here and never to on_widget; uapp sets its popups' bounds to the
    //   window, ticks the toolbar's tooltip (arming a timer if the app has
    //   no on_tick) and gives it `item_flags`. A bar with no id is given one;
    // - a KEY, offered in this order: an open popup; an open menu, F10 to
    //   open one and Ctrl+M (below), never over another popup; the focused widget (a text field keeps Ctrl+C and Home); the
    //   ACCELERATORS -- every menu row's and toolbar item's `accel`, parsed
    //   by api/keycombo.h at open, a DISABLED command's key -- or one in a
    //   DISABLED submenu -- swallowed and nothing done; then on_key. Alt+F4, Alt+Tab and Super are the
    //   compositor's and never bound, though a row may still say them;
    // - THE ONE BAR: a toolbar item with code UUI_CMD_MENU (`command=menu`
    //   in a .ui file) folds the first menu bar behind it, Ctrl+M shows it
    //   again, and the choice is kept in <app_id>.conf (ui/uui_onebar.h) --
    //   so it needs app_id. on_command never sees either reserved code.
    // - THE STANDARD COMMANDS (ui/uui_stdcmd.h; a .ui row's `std=`): their
    //   UUI_CMD_* come here like any code, but for three uapp carries out
    //   and never delivers -- UUI_CMD_QUIT closes the window as Alt+F4
    //   does (on_close asked); UUI_CMD_ABOUT opens the About window (the
    //   Start-menu entry's name and icon, `about` or its Comment=, the
    //   build from /etc/os-release); UUI_CMD_KEYS opens the shortcut list,
    //   made from the accelerators above, so a key and its listing cannot
    //   disagree. An app with its own About uses its own code.
    // - RECENT FILES: a menu row `std=recent` is a submenu uapp keeps
    //   filled with the files this app opened (ui/uui_recent.h, read as a
    //   menu opens). A file's row arrives here as UUI_CMD_RECENT_0 + i --
    //   its path uui_recent_path(uapp_recent(a), code), or
    //   uui_document_command() opens it -- and Clear list is carried out.
    //   The app records what it opens and saves: uui_recent_add(). THE
    //   ROW IS WRITTEN (its `sub` pointed at the files): a C table holding
    //   one must not be const.
    void (*on_command)(struct uapp *a, int code);
    // Each command's UUI_MI_* state, asked per draw and before a key fires.
    unsigned (*item_flags)(int code);
    // A KEY THE APP'S OWN CONTENT WANTS BEFORE THE ACCELERATORS -- Qt's
    // ShortcutOverride: asked after the focused widget declined it and
    // before the table above, 1 sending it straight to on_key. For what
    // uapp cannot see as a focused widget: a document the app draws itself
    // (Notepad's text keeps Delete, which Edit > Delete's row names) or a
    // field on the app's own focus ring. NULL: the table always goes first.
    int (*wants_key)(struct uapp *a, int key, unsigned mods);
    // The About window's one line (a .ui window's `about=`); NULL takes the
    // Start-menu entry's Comment=.
    const char *about;
};

// The ordinary path: open, run until closed, clean up. Returns the
// process exit status -- pass it straight back from main().
int uapp_run(const struct uapp_desc *desc);

// THE PROGRAM OWNS THE LOOP: uapp_run() taken apart, for code that calls
// in rather than being called -- a port's own main loop (SDL's
// SDL_PollEvent), X11's XPending and Win32's PeekMessage shape. Drawing
// is unchanged: on_draw paints whatever is dirty, inside uapp_pump().
// Main thread only, as every uapp call but uapp_post().
//
// uapp_open: 1 with `*out` set, 0 when there is no compositor or the
// window could not open (UAPP_NO_TOPLEVEL opens none). It does not do
// uapp_run()'s single-instance or widget-id checks.
int uapp_open(struct uapp **out, const struct uapp_desc *desc);
// Handles every queued event and paints what is dirty, waiting for the
// first at most `timeout_ms` (0 never waits; -1 waits as long as it
// takes). How many events it handled -- 0 when the wait ran out -- or -1
// once the app has quit: uapp_quit(), or the compositor gone (checked
// even when it does not wait, so a program that only polls hears too).
int uapp_pump(struct uapp *a, int timeout_ms);
// Closes the toplevel and its popups. The exit status uapp_quit() set.
int uapp_close(struct uapp *a);
// Whether there is a desktop to open windows on -- before uapp_open(),
// for a program that would rather do without one (SDL falls back to a
// headless driver, as its X11 driver does without $DISPLAY).
int uapp_has_desktop(void);

// --- a DIALOG WINDOW: a second toplevel of this process ---------------
//
// A real window -- chrome, a title, a close button, dragged and stacked
// like any other -- OWNED by this app's main window: centred on it,
// always above it, and with no taskbar button of its own. Win32's owned
// dialog, xdg_toplevel's set_parent, X11's WM_TRANSIENT_FOR. The
// compositor's half is abi/win_proto.h's WIN_REQ_DIALOG;
// docs/decisions.md ("A file chooser is a window of its own") has why
// this exists beside ui/uui_dialog.h rather than instead of it.
//
// **IT IS NOT ui/uui_dialog.h.** That one is a modal drawn INSIDE the
// app's own window, which is the right answer for a question that fits
// there ("Save changes?"). This is for a dialog that wants more room
// than its owner has.
//
// It has its own widget array, its own router and its own focus ring:
// a second content area, not a second view of the first. Everything
// else -- reaping, the ping, the font change, the clipboard -- is the
// process's and is already running.
//
// ONE LEVEL: a dialog cannot open a dialog. The compositor refuses it,
// because the owner chain is what modality is resolved against -- except
// over a window of an app with no main window (UAPP_NO_TOPLEVEL), which
// is a toplevel in all but name: `desc.owner` names it.
struct uapp_window;

// The owner takes no input while this is up; a press on it raises this
// instead. Leave it off for a peer window -- a palette, a find bar.
#define UAPP_WIN_MODAL 0x01
// The window draws its OWN frame (WIN_HINT_NO_DECOR), as UAPP_NO_DECOR
// does for the main window: w16's dialogs, in Windows 3.1's frame.
#define UAPP_WIN_NO_DECOR 0x02
// The user may resize it, never below the size it opened at; its layout
// follows (a list given UUI_FILL_H grows). The Options window's.
#define UAPP_WIN_RESIZABLE 0x04
// PLACED at desc.place_x/y from the owner's content origin (the screen's for a
// window of a client with no toplevel), and kept there as the owner moves --
// abi/win_proto.h's WIN_REQ_DIALOG_PLACE. Without it the compositor centres it.
#define UAPP_WIN_PLACED 0x08
// No shadow round it (WIN_HINT_NO_SHADOW): w16's 3.1 windows over its main one.
#define UAPP_WIN_NO_SHADOW 0x10
// SEE-THROUGH: its pixels are straight ARGB, 0 where nothing was drawn -- for a
// window the compositor blends (the desktop shell's surfaces). Every frame is
// painted TWICE, over black and over white, so on_draw paints the same thing
// both times and never a ground of its own.
#define UAPP_WIN_ALPHA 0x20
// What a widget changed is all that is repainted, UAPP_HOVER_PARTIAL's rule.
#define UAPP_WIN_PARTIAL 0x40
// Files can be dragged out of it and into it, as the main window's always can;
// a drop arrives as on_widget(id, UUI_REASON_DROP), uapp_window_drag() its files.
#define UAPP_WIN_FILE_DRAGS 0x80

struct uapp_desklet {
    int x, y;
    struct win_desklet_card card;
    unsigned flags;
};

struct uapp_window_desc {
    const char *title;
    int w, h;              // CONTENT size; derive it from the font
    unsigned flags;        // UAPP_WIN_*
    int min_w, min_h;      // UAPP_WIN_RESIZABLE's floor; 0 is the size it opens at
    int place_x, place_y;  // UAPP_WIN_PLACED's offset
    // A DESKLET FROM ITS FIRST FRAME (uapp_window_desklet()'s arguments): the
    // open shows that frame, and a window made a desklet after it has been
    // seen opening in the middle of the screen. Read during the open only.
    const struct uapp_desklet *desklet;
    // The window this one belongs to: NULL for the app's main window (none
    // in a UAPP_NO_TOPLEVEL app: unowned, with a taskbar button of its
    // own). Else a window of such an app -- an SDL program's message box
    // over the game it stops. A dialog's dialog is refused.
    struct uapp_window *owner;

    // The content. `widgets` is routed AND drawn, exactly as
    // uapp_desc.widgets is; `layout` (optional) places them, run at the
    // window's full content rect whenever the size is known.
    struct uui_item *widgets;
    int widget_count;
    struct uui_layout *layout;
    struct uui_focus *focus;

    void *state;           // uapp_window_state()

    void (*on_widget)(struct uapp_window *w, int id, int reason);
    // A lone uui_button committed: its code. uapp_desc.on_action's rule.
    void (*on_action)(struct uapp_window *w, int code);
    void (*on_key)(struct uapp_window *w, int key, unsigned mods);
    // A key came up while this window had the focus: uapp_desc.on_key_up's rule (straight to the
    // window, never the focus ring; an up with no down is ignored).
    void (*on_key_up)(struct uapp_window *w, int key, unsigned mods);
    // Keys by position and the focus coming and going: uapp_desc.on_phys_key's and on_focus's
    // rules -- setting on_phys_key asks for them, and on_focus(0) is every held key up.
    void (*on_phys_key)(struct uapp_window *w, int keycode, int down, unsigned mods);
    void (*on_focus)(struct uapp_window *w, int focused);
    // Wheel notches the window's widgets did not take: uapp_desc.on_wheel's rule (+ is up).
    void (*on_wheel)(struct uapp_window *w, int notches);
    // The user asked for it to go away (the X, Alt+F4, the window
    // menu). NULL closes it; a handler that wants to refuse simply does
    // not call uapp_window_close(), which is uapp_desc.on_close's rule.
    void (*on_close)(struct uapp_window *w);
    // A PLACED window the person dragged: its new offset from the owner's content.
    void (*on_placed)(struct uapp_window *w, int x, int y);
    // A RESIZABLE window the person resized, or ANY window going into or
    // out of fullscreen: its new content size, the buffer already made for
    // it -- uapp_desc.on_resize's rule. Not called for uapp_window_resize(),
    // the program's own.
    void (*on_resize)(struct uapp_window *w, int width, int height);
    // A press of any button but the PRIMARY -- the secondary when the
    // shared edit menu did not take it, the middle, the two side buttons
    // (WIN_MOUSE_BTN_SIDE, _EXTRA) -- with `buttons` the one pressed
    // (`up` 0); then its release (`up` 1, `buttons` the ones STILL down,
    // 0 unless another was held). A context menu opens on the release --
    // uui_menubar_open_at()'s rule.
    void (*on_button)(struct uapp_window *w, int x, int y, unsigned buttons, int up);

    // A window that DRAWS ITS OWN PIXELS, as uapp_desc.on_draw: called each
    // frame before its widgets are drawn over. And the PRIMARY button,
    // after the widgets have seen it: its press, and its release (with
    // `buttons` the ones still down) -- other buttons are on_button's.
    // NULL for a widget dialog, which is most.
    void (*on_draw)(struct uapp_window *w, struct uapp_draw *d);
    // After its widgets and anything the toolkit draws in it (an open
    // menu's own widget) -- uapp_desc.on_draw_over's rule: the last word on
    // every pixel. The desklet host's ARGB is made here, so a pixel the
    // toolkit wrote cannot reach the screen as a transparent hole.
    void (*on_draw_over)(struct uapp_window *w, struct uapp_draw *d);
    void (*on_press)(struct uapp_window *w, int x, int y, unsigned buttons);
    void (*on_motion)(struct uapp_window *w, int x, int y, unsigned buttons);
    void (*on_release)(struct uapp_window *w, int x, int y, unsigned buttons);
    // The pointer left the window. NULL for most: only a program keeping
    // its own idea of where the pointer is (SDL's mouse focus) needs it.
    void (*on_leave)(struct uapp_window *w);
    // While uapp_window_lock_pointer() is in force: the pointer moved by
    // (dx, dy) screen pixels, and stayed where it is.
    void (*on_rel_motion)(struct uapp_window *w, int dx, int dy);

    // What the layout log calls this window (ui/uui_describe.h's
    // vocabulary). Set it and the toolkit emits the report itself each
    // frame -- a dialog has no on_draw for an app to call
    // uapp_log_layout() from, and a window a test cannot ask about is
    // one a test has to guess pixels at. NULL logs nothing.
    const char *log_prefix;

    // Anything the widget walk cannot say, added to the same block --
    // uapp_desc.on_draw's uapp_logf_layout() calls, for a window whose
    // content has no on_draw of its own. Runs inside the gate, so it
    // costs nothing when the log is off.
    void (*on_log_layout)(struct uapp_window *w);

    // THE DEFAULT BUTTON (OK, Set, Save -- the dialog's answer): an Enter
    // the focus ring did not take commits it, as a click would, unless it is
    // disabled -- so Enter in a field answers the dialog, Windows' DM_GETDEFID
    // and Qt's QPushButton::setDefault. A focused button keeps its own Enter.
    // One of `widgets`; NULL for a window with no single answer.
    const struct uui_button *default_button;

    // Out of sight (1) or back (0): uapp_desc.on_suspend's rule, for this
    // window. The toolkit draws nothing on its own for it; what is drawn
    // meanwhile is still presented.
    void (*on_suspend)(struct uapp_window *w, int suspended);

    // THE START MENU'S WINDOW (1, WIN_DIALOG_SHELL), THE TRAY CARDS' (2,
    // WIN_DIALOG_SHELL_CARD), A POP-UP'S (3, WIN_DIALOG_SHELL_TOAST), THE
    // TASKBAR'S (4, WIN_DIALOG_SHELL_BAR) OR THE DESKTOP'S ICONS' (5,
    // WIN_DIALOG_SHELL_DESK), granted to the desktop shell alone:
    // hidden as it opens, shown by the compositor with the frame after its
    // READY (a pop-up's: after uapp_shell_toast(); the taskbar's: from its
    // first frame of the band's size, WIN_EV_SHELL_BAR; the desktop's the same,
    // WIN_EV_SHELL_DESK).
    int shell;

    // THE CANCEL BUTTON: an Esc the focus ring did not take, nor an open
    // popup, is a click on it, unless it is disabled -- Windows' IDCANCEL,
    // Qt's reject(). Close, in a window with only that: the same button as
    // `default_button`. One of `widgets`; NULL when Esc means something more
    // particular, which is then on_key's (tools/checks/check_dialog_esc.py
    // refuses a dialog with neither).
    // Last, so a program built before it keeps its layout; what lies past the
    // end of ITS desc is only ever compared with `widgets`, never followed.
    const struct uui_button *cancel_button;
};

// Opens it. `desc` is COPIED, so it may be a compound literal; the
// widget array and the layout are the caller's and must outlive the
// window, the same ownership rule every widget here follows. Returns
// NULL if the compositor refused or no slot is free.
struct uapp_window *uapp_window_open(struct uapp *a, const struct uapp_window_desc *desc);

// UAPP_NO_TOPLEVEL's window, opened now from the desc as it is NOW (its
// title, size and flags may have been filled in since uapp_run()); 1 when
// it opened, 0 when the compositor refused or it is already open.
int uapp_open_toplevel(struct uapp *a);
int uapp_has_toplevel(const struct uapp *a);
void uapp_window_close(struct uapp_window *w);
int  uapp_window_is_open(const struct uapp_window *w);
void uapp_window_redraw(struct uapp_window *w);
// ...a part of it (uapp_redraw_rect()'s rule), and uapp_drag() for a window's drag.
void uapp_window_redraw_rect(struct uapp_window *w, int x, int y, int rw, int rh);
int  uapp_window_drag_active(const struct uapp_window *w);
struct uui_drag;
const struct uui_drag *uapp_window_drag(const struct uapp_window *w);
int  uapp_window_suspended(const struct uapp_window *w);   // per its on_suspend
void *uapp_window_state(struct uapp_window *w);
struct uapp *uapp_window_app(struct uapp_window *w);
int uapp_window_width(const struct uapp_window *w);
int uapp_window_height(const struct uapp_window *w);
// Its title, re-sent to the compositor. The string is copied.
void uapp_window_set_title(struct uapp_window *w, const char *title);
// The pointer's shape over this window: uapp_set_cursor()'s, for a
// window that is not the toplevel (WIN_CURSOR_NONE hides it).
void uapp_window_set_cursor(struct uapp_window *w, int cursor);
// FULLSCREEN, as uapp_set_fullscreen() for the main window: the whole
// screen, no frame, no taskbar, until asked again with `on` = 0 or it
// closes. Its size follows the compositor's proposal (on_draw sees it in
// uapp_window_width/height); a window that is not RESIZABLE takes it too.
void uapp_window_set_fullscreen(struct uapp_window *w, int on);
// The pointer to (x, y) in the window's content: uapp_set_pointer() for a
// window of its own -- only while it has the focus and the point is in it.
void uapp_window_set_pointer(struct uapp_window *w, int x, int y);
// A POINTER LOCK (abi/win_proto.h's WIN_REQ_POINTER_LOCK): while the
// window has the focus the pointer is held and every movement arrives at
// desc.on_rel_motion instead; it is suspended while the focus is
// elsewhere. Hide the cursor yourself. 0 lets go.
void uapp_window_lock_pointer(struct uapp_window *w, int on);
// A secondary window sized by its program (a dialog that grows, Windows' MoveWindow): its next frame
// is presented at width x height and the compositor adopts it -- a resize sends nothing, as
// uapp_resize()'s does not. 0 when its buffer could not be made.
int uapp_window_resize(struct uapp_window *w, int width, int height);
// UAPP_WIN_NO_DECOR only: hand the drag of the press in progress to the
// compositor, as uapp_move_start() does for the main window -- a dialog
// whose caption the program draws.
void uapp_window_move_start(struct uapp_window *w, unsigned edges);
// Places it -- UAPP_WIN_PLACED's offset, from now on (Windows' MoveWindow on a popup).
void uapp_window_place(struct uapp_window *w, int x, int y);
// A DESKLET (abi/win_proto.h's WIN_REQ_DESKLET): a widget on the desktop,
// its pixels ARGB -- granted to the desklet host alone. `card` is where its
// card is in the window and (x, y) where that card goes on the screen. Opened
// as one by its desc's `desklet`; this moves it. `flags`: WIN_DESKLET_*. A
// frame equal to the one on screen is not presented.
void uapp_window_desklet(struct uapp_window *w, const struct uapp_desklet *p);
// The part of the screen clear of the taskbar (WIN_REQ_WORK_AREA), the whole
// screen when the compositor cannot be asked: what a maximized window fills,
// or with `popup` where a popup is placed -- a margin inside it, and clear of
// a taskbar that hides itself too. A round trip: not once a frame.
void uapp_work_area(int popup, int *x, int *y, int *w, int *h);
// The desklet host's edit mode, asked of the compositor (WIN_REQ_DESKLET_EDIT):
// 1 on, 0 off. Heard back as WIN_EV_DESKLET_EDIT, through uapp_desc.on_event.
void uapp_desklet_edit(int on);
// The desklet host has no desklet left, having handled `adds` adds
// (WIN_REQ_DESKLET_IDLE). Answered, or not, with WIN_EV_DESKLET_QUIT.
void uapp_desklet_idle(int adds);
// The shell's two answers to WIN_EV_SHELL_START (through uapp_desc.on_event),
// for opening `serial`: the menu is laid out in `w` and the frame this asks
// for is the one to show; and the menu is done with, close it.
struct win_shell_ground;
void uapp_shell_start_ready(struct uapp_window *w, uint32_t serial, const struct win_shell_ground *g);
void uapp_shell_start_done(uint32_t serial);
// ...and to WIN_EV_SHELL_CARD, for its cards' surface (`shell` 2): READY with
// the card it shows, so the frame after it is the opening's; DONE; SHOWS, it
// turned to another card (a page of Quick Settings).
void uapp_shell_card_ready(struct uapp_window *w, uint32_t serial, int card);
void uapp_shell_card(int what, uint32_t serial, int card);
// ...and for a pop-up's surface (`shell` 3): the frame after this shows card
// `id` of the published view (0: none, hidden now), with its close box r[0]
// and buttons r[1..4] in the surface, w 0 for none.
void uapp_shell_toast(struct uapp_window *w, uint32_t id, const int r[5][4]);
// What its rows and buttons ask of the compositor (WIN_REQ_SHELL_*): `what`
// is WIN_SHELL_*, `app` gui_app_hash(), the rect the row's in the window.
void uapp_shell_row(int what, uint32_t app, int name, int x, int y, int w, int h);
void uapp_shell_act(int what);
void uapp_shell_settings(int what, const char *text);
// A change to the notifications the compositor keeps (WIN_REQ_SHELL_NOTIFY):
// `what` is WIN_SHELL_NOTE_*, `arg` a row's id or the switch.
void uapp_shell_notify(int what, uint32_t arg);
// What the taskbar asks about a window (WIN_REQ_SHELL_WIN): `what` is
// WIN_SHELL_WIN_*, `seq` the window's open_seq (base/uwinview.h).
void uapp_shell_win(int what, uint32_t seq);
// ...and where its button is: `first` on the first of a set, which drops
// the set before.
void uapp_shell_win_rect(uint32_t seq, int first, int x, int y, int w, int h);
// ANY OF ITS ASKS, whole: `what` WIN_SHELL_WIN_*, `b` and `c` as that names
// them, the rect in the strip's band.
void uapp_shell_win_ask(int what, uint32_t b, int c, int x, int y, int w, int h);

// ANSWER A DIAGNOSTIC as `name` (base/udiag.h's udiag_serve(), asked each
// time this program's loop wakes), for state only this program has -- what
// its tests read. `answer` runs on the main thread.
struct diag_msg;
void uapp_serve_diag(const char *name, int (*answer)(const struct diag_msg *ask, char *out, int cap));
// Brought forward with the focus -- granted only while this program has the focus (one of its
// windows is the focused one), so it moves the focus among its own windows and never steals it.
// One-way: nothing says whether it was granted. uapp_activate() is the main window's.
void uapp_window_activate(struct uapp_window *w);
void uapp_activate(struct uapp *a);
// Popups opened between these two are anchored in `w` -- what the library does itself while it hands
// `w` an event -- for one opened later, from a post (w16 shows a second window's menu once its
// program has heard WM_INITMENUPOPUP). _end() takes what _begin() returned.
unsigned uapp_window_popup_begin(struct uapp_window *w);
void uapp_window_popup_end(unsigned prev);

// --- from inside a callback ------------------------------------------

// Wake this program's own event loop, carrying two numbers.
// `desc.on_user` receives them on the MAIN thread. Returns 0, or -1 if
// the queue is full.
//
// **THIS IS THE ONE CALL IN TOYKIT A WORKER THREAD MAY MAKE**, and the
// rule around it is the same one every real toolkit has: AppKit is
// main-thread-only, Qt widgets are main-thread-only, GTK the same. A
// worker computes into memory it owns and then posts; it must never
// touch a widget, `ugfx_*`, or the window buffer, because the main
// thread may be drawing from either at that instant.
//
// Two numbers rather than a pointer because the event is a MESSAGE --
// fixed-layout and readable in a log, the same reason the protocol
// spells events out field by field. A worker with a result bigger than
// that puts it somewhere both threads agreed on and posts an index.
int uapp_post(struct uapp *a, int a0, int a1);

// WORK THIS PROGRAM DOES AWAY FROM ITS FRAME -- a thread decoding, a
// child it waits on, a file operation -- said while it runs, so a test's
// `gui sync` (WIN_EV_SYNC) is answered only once it is done: Espresso's
// IdlingResource. A count, callable from any thread; end() as often as
// begin(). A post a worker queued (uapp_post) and a uworker job in
// flight count by themselves -- mark only what neither covers, the span
// from starting the work to its post. Nothing reads it but a test's sync;
// uapp_busy_begin(), the wait cursor, counts here too.
void uapp_work_begin(struct uapp *a);
void uapp_work_end(struct uapp *a);

// AN APP'S OWN ANSWER to "is everything caught up?", for work the toolkit
// cannot see at all -- an emulated program's message queue (w16). Asked
// at the sync check, on the main thread: nonzero when idle. A thread that
// goes idle calls uapp_kick() so the loop asks again. NULL removes it.
void uapp_set_idle_check(struct uapp *a, int (*idle)(void *arg), void *arg);
void uapp_kick(struct uapp *a);

// A ONE-SHOT BACKGROUND JOB'S THREAD, counted as work (uapp_work_begin)
// from here until `fn` returns -- after its last uapp_post(), which is
// then counted until handled -- so a test's sync waits for the job. What
// pthread_create() answers; `out` NULL starts it detached. Not for a
// thread that runs for the program's life (a reader): that is never done.
int uapp_thread_start(struct uapp *a, pthread_t *out, void *(*fn)(void *arg), void *arg);

// A BLOCKING CALL OFF THE FRAME, ITS ANSWER ON IT: `work(arg)` runs on a
// worker thread (uapp_thread_start()), and `done(a, rc, err, arg)` then
// runs on the MAIN thread with what it returned and the errno it left --
// for a call that waits on a person, privd's prompt (base/upriv.h), which
// would otherwise freeze the window into "Not Responding". The toolkit
// handles the hand-back itself; `on_user` never sees it. 0, or an errno
// when the thread could not start (nothing runs).
int uapp_run_then(struct uapp *a, int (*work)(void *arg), void *arg,
                  void (*done)(struct uapp *a, int rc, int err, void *arg));

// Marks the content dirty. The loop draws and presents ONCE before it
// next blocks, so a mouse drag crossing three buttons costs one present
// rather than three, and an app can call this from as many places as it
// likes without thinking about it. Apps stop containing the phrase "and
// don't forget to present".
void uapp_redraw(struct uapp *a);

// A PARTIAL REPAINT: only (x, y, w, h) of the content changed -- a chart's
// plot that moved a pixel. The frame starts as a copy of the one on
// screen, is clipped to the union of every rect asked for, and draws
// only the widgets that reach into it -- GTK's buffer-age repaint. Any
// uapp_redraw() or event that repaints wins and the frame is whole.
// For a widget that changes ON ITS OWN, often; an input-driven change
// keeps calling uapp_redraw().
void uapp_redraw_rect(struct uapp *a, int x, int y, int w, int h);

// A BUTTON'S DROP-DOWN MENU, Qt's QPushButton::setMenu: opens `src`'s rows
// at (x, y) in the window whose click is being handled -- call it from that
// click's on_action, with the button's bottom-left corner. A row runs
// through src->run; `target_id` hears a change when run() answers 1.
struct uui_ctxmenu_src;
void uapp_popup_menu(const struct uui_ctxmenu_src *src, int target_id, int x, int y);

// THE APP'S OWN RIGHT-CLICK MENU: `items` (n rows, which must outlive the
// menu -- a static table, or a .ui file's) at (x, y) in the main window,
// greyed and ticked by desc.item_flags, the pick reaching desc.on_command
// as a menu bar's does -- or on_action in an app without on_command.
// Win32's TrackPopupMenu, whose pick is the owner's WM_COMMAND. Open it on
// the secondary RELEASE (uui_menubar_open_at()'s rule); the keys go to it
// while it is up, and the next right-click closes it and is the app's --
// a menu there instead, Explorer's and Dolphin's.
struct uui_menu_item;
void uapp_context_menu(struct uapp *a, const struct uui_menu_item *items, int n, int x, int y);
// 1 while that menu (or any widget's own, ui/uui_ctxmenu.h) is open.
int uapp_context_menu_is_open(void);

// Logs `<prefix>: layout <name> x y w h` for each NAMED item (uui_item
// .name) with a `bounds` op, then whatever the widget's own `describe`
// op adds -- the geometry a test drives the app by, in the vocabulary
// ui/uui_describe.h states. Walks `.layout` and `.widgets`, entering
// containers. Call it from on_draw, after the app has placed anything
// it places by hand. Content-relative. An app adds only what no widget
// knows (a board it draws itself) through uapp_logf_layout().
void uapp_log_layout(struct uapp *a, const char *prefix);

// The same report for ONE widget the app owns outside its arrays -- a
// menu bar an app with hand-drawn chrome routes itself (Minesweeper).
// Same vocabulary, so a test helper written for the walk reads it.
void uapp_log_widget(struct uapp *a, const char *prefix, const char *name,
                     const struct uui_widget_ops *ops, const void *widget);

// One extra layout line, for an app whose report says something the
// widget walk above cannot -- a cursor cell, a pane rect it draws
// itself. Subject to the SAME gate and the same per-frame dedupe, which
// is the whole reason it exists rather than each app calling ulog()
// directly: a line written straight to the log is one this cannot
// suppress, and it was ~20 such lines a frame that made `dmesg` useless
// and `dmesg -w` a feedback loop.
//
// Include the trailing newline; the block is emitted verbatim.
void uapp_log_layout_line(const char *line);

// The formatted form of the same thing, and what an app's own
// `log_layout()` should call instead of ulogf(). Same gate, same
// per-frame dedupe.
void uapp_logf_layout(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

// Whether layout logging is on (`desktop.layout_log`, read once): the gate
// for a report too long for the per-frame block, written with ulogf().
int uapp_layout_log_on(void);

// Draw and present NOW, if anything is dirty, instead of waiting for
// the loop to come round. For a handler that is about to BLOCK and
// wants what it has already produced on screen first -- Terminal echoes
// the command line, flushes, and only then runs the shell, which can
// take seconds. Without this the echo would appear after the command it
// echoed.
//
// Not the normal way to paint: uapp_redraw() and let the loop coalesce.
// Reach for this only when something long is about to happen inside a
// callback.
void uapp_flush(struct uapp *a);

// Is the app asking something: a MODAL window of its own up (a chooser,
// an Options dialog), or a uui_dialog open anywhere in its widgets or
// layout, containers entered? What an app that asks on close checks
// first (see uapp_desc.on_close). The _inwindow_ half is the uui_dialog
// alone -- what uapp's own default refuses on.
int uapp_question_open(struct uapp *a);
int uapp_inwindow_question_open(struct uapp *a);

// The Recent files list behind a `std=recent` menu row (uapp_desc's
// on_command), or NULL when the window has none.
struct uui_recent *uapp_recent(struct uapp *a);

// The KEY_MOD_* bits held, as of the event being handled -- what a
// handler with no `mods` of its own asks (a widget's wheel: Ctrl+wheel
// zooms). Qt's QGuiApplication::keyboardModifiers().
unsigned uapp_keyboard_mods(void);

// THE KEY THIS APP PASTES WITH, for a paste clipboard history (Super+V)
// asks for (abi/win_proto.h's WIN_EV_PASTE): the toolkit presses it as if
// typed. Ctrl+V unless set -- `key` as the keyboard sends it, so Ctrl+V
// is 0x16 with KEY_MOD_CTRL (api/keyboard.h); Terminal's Ctrl+Shift+V is
// 0x16 with KEY_MOD_CTRL | KEY_MOD_SHIFT.
void uapp_set_paste_key(int key, unsigned mods);

void uapp_quit(struct uapp *a, int status);

// --- launching another program ----------------------------------------
//
// **A CHILD NOBODY WAITS FOR IS A ZOMBIE, AND IT IS VISIBLE.** A process
// that exits stays SCHED_ZOMBIE until somebody polls it (scheduler.h),
// so an app that spawns a program and forgets it leaves a row in `ps`
// and in Task Manager for the rest of the session -- which is what the
// File Manager did for every file it opened.
//
// Spawn through these and the toolkit polls them, on the event loop,
// with sys_waitpid_NOHANG -- never the blocking sys_waitpid(), which
// would park the whole app until the child exited. The desktop learned
// this the hard way and carries the same table (userland/apps/system/toywm/wm.c); this
// is that, for every other app.
//
// Reaping happens on any event, and every client is PINGED on a cadence
// (abi/win_proto.h), so an idle app still reaps within a ping rather
// than waiting for somebody to touch its window.
//
// `arg` is ONE argument, carried whole -- a path with spaces in it stays
// one path -- or NULL for none.
//
// Returns the pid, or negative -- the caller still reports a failed
// launch, because only it knows what it was trying to start.
int uapp_spawn(struct uapp *a, const char *path, const char *arg);

// Call right before starting a program and QUITTING: the new one may then
// take the keyboard though its parent is gone (base/uactivation.h). Not for
// an app that stays open, whose children may already.
void uapp_hand_over(void);

// Opens a URL -- base/uopen.h's uopen_url(): http(s) in the Web Browser,
// file: in the file's own opener -- and has `a` reap what it started.
// The pid, or negative for a scheme nothing opens or a failed spawn.
int uapp_open_url(struct uapp *a, const char *url);

// A PROGRAM THE COMPOSITOR STARTS for this one, which may not start one itself (a sandbox without
// `proc`): argv NULL-terminated, argv[0] the program. The compositor's policy decides what it
// starts (abi/win_proto.h, WIN_REQ_LAUNCH) -- a Win16 program for w16, and any program (argv[0]
// alone) for a root client, started as the person at the desktop. The pid, or a
// negative errno (EPERM refused).
int uapp_launch(struct uapp *a, char *const argv[]);

// The same tracking for a pid obtained some other way -- uopen_path(),
// where choosing the program is the library's job and starting it is
// FULLSCREEN: the whole screen, no chrome, no taskbar, until asked
// again with `on` = 0 or the window closes. The compositor answers
// with a resize proposal; the app adopts it as it adopts any other --
// a fixed-size app too, which then draws its own picture into it.
// ASKED IN on_open, before the window has been shown, the first frame
// waits for that proposal, so the window first appears fullscreen.
// With UAPP_SCANOUT the compositor may also lend the display's buffers
// (WIN_EV_SCANOUT) -- the toolkit switches surfaces and presents by
// flip on the app's behalf, and the app notices nothing.
void uapp_set_fullscreen(struct uapp *a, int on);

// THE SCREEN MODE its fullscreen picture is made for, which the screen then
// has while this window is fullscreen and in front (WIN_REQ_SCREEN_MODE) --
// `hz` 0 for the display's pick, w = 0 for none. `any`: on any display that
// takes it, else only on a CRT. The screen's new size arrives as a resize; a
// mode the display refuses changes nothing.
void uapp_set_screen_mode(struct uapp *a, int w, int h, int hz, int any);

// THE WINDOW'S OWN BUTTONS, for an app drawing its frame (UAPP_NO_DECOR)
// -- xdg_toplevel.set_minimized / set_maximized. A maximize or restore
// comes back as a resize proposal, on_resize then seeing
// uapp_maximized() say which; a minimized window is restored from the
// taskbar. A fixed-size window is never maximized.
void uapp_minimize(struct uapp *a);
void uapp_set_maximized(struct uapp *a, int on);
// Always on Top, asked for (Win32's HWND_TOPMOST). The user can change it
// from the window menu too, and the app is not told: keep no state on it.
void uapp_set_above(struct uapp *a, int on);
// The pointer put at (x, y) of the window's content -- honoured only while
// the window has the focus and the point is inside it (WIN_REQ_SET_POINTER).
void uapp_set_pointer(struct uapp *a, int x, int y);
// A POINTER LOCK on the main window: uapp_window_lock_pointer()'s, the
// motion arriving at desc.on_rel_motion. Hide the cursor yourself. 0 lets go.
void uapp_lock_pointer(struct uapp *a, int on);
int  uapp_maximized(const struct uapp *a);    // as the last proposal said

// Ask the compositor for a notice about `path`, a file this app just
// made (WIN_REQ_NOTICE): `kind` a WIN_NOTICE_*, `flags` WIN_NOTICE_F_*.
// The card belongs to the compositor and outlives the app. 0 when it
// could not be sent (no compositor, or a path too long for the pieces).
int uapp_notice(struct uapp *a, int kind, unsigned flags, const char *path);

// THE TASKBAR BUTTON -- Windows' ITaskbarList3 progress and Unity's
// LauncherEntry count, for the main window (abi/win_proto.h's
// WIN_REQ_TASKBAR_PROGRESS, _BADGE). `state` a WIN_PROGRESS_*, `per_mille`
// 0..1000 (ignored for NONE and BUSY); a count of 0 takes the badge
// away. Sent only on a change, so calling it per chunk costs nothing.
void uapp_taskbar_progress(struct uapp *a, int state, int per_mille);
void uapp_taskbar_badge(struct uapp *a, int count);
// ONE MORE THING FINISHED (a copy, a download): counted on the badge,
// over uapp_taskbar_badge()'s, while the window is NOT focused, and
// cleared when it next is -- a phone's "new since you looked".
void uapp_taskbar_finished(struct uapp *a);
// THE BUTTON FOLLOWS A TRANSFERS LIST (ui/uui_transfers.h) from now on:
// the running, paused and queued rows' mean fraction (BUSY where none
// knows its size, PAUSED when nothing runs), and each row turning DONE
// is a uapp_taskbar_finished(). The progress is the list's from then on;
// NULL stops following. The list's items and count are read every pass
// of the loop, so the app keeps them current, minimized or not.
struct uui_transfers;
void uapp_taskbar_follow(struct uapp *a, const struct uui_transfers *t);
// THE APP WANTS THE USER (abi/win_proto.h's WIN_REQ_ATTENTION) -- Win32's
// FlashWindowEx: while none of its windows has the focus, its taskbar
// button flashes and stays lit, and a hidden taskbar comes out, until the
// user brings it forward. Nothing when it is already in front.
void uapp_request_attention(struct uapp *a);

// The toolkit's channel to the compositor, for a library that needs one
// and must not open a second (the compositor serves one connection per
// process, the one named after its pid). NULL when there is no compositor. media/ushot.h.
struct uchan_client;
struct uchan_client *uapp_wmchan(void);

// Replaces the routed-and-drawn widget set, for an app with more than
// one mode. The array is the caller's and must outlive the swap; a
// count of 0 draws and routes nothing, which is what a full-window
// canvas mode wants. `uapp_desc.layout` is separate -- set its own
// `count` to 0 beside this, or it keeps drawing.
void uapp_set_widgets(struct uapp *a, struct uui_item *items, int count);
int  uapp_fullscreen(const struct uapp *a);   // as last asked for, or as the last proposal said
int  uapp_scanout(const struct uapp *a);      // drawing the display's own buffer right now

// one call inside it.
void uapp_track_child(struct uapp *a, int pid);
// TABS IN THE TITLE BAR, drawn by the compositor (win_proto.h's
// WIN_REQ_TABS): `n` labels, `active` the chosen one; n = 0 takes them
// away and the title shows again. Clicks arrive as desc.on_tab. Sends a
// request, and one per tab that differs from the last call, so call it
// when the tabs CHANGE, not per frame.
// 1 when all were sent, 0 when the channel refused one.
int uapp_set_tabs(struct uapp *a, const char *const *labels, int n, int active);
// Each tab's icon (WIN_TAB_ICON_*, | WIN_TAB_F_MODIFIED), sent with the NEXT uapp_set_tabs().
// Unset tabs keep the folder every tab had before.
void uapp_set_tab_icons(struct uapp *a, const int *icons, int n);
int uapp_set_title(struct uapp *a, const char *title);

// The name a person knows this app by: the Name= of the desktop entry
// its app_id names (/usr/wm/applications/<app_id>.desktop), else its
// first title -- what "Opened in" says in Recent (base/urecent.h).
void uapp_display_name(const struct uapp *a, char *out, int cap);

// Name the WIN_CURSOR_* for this window's content area. THE ESCAPE
// HATCH: a widget declares its own shape (uui_widget_ops.cursor) and
// the toolkit sets it for you. This is for surfaces that are not
// widgets -- Notepad's document, the Terminal's grid.
//
// A STATE, not an event: call it on every motion INCLUDING to set it
// back, or an app that only sets TEXT on the way in keeps the I-beam
// over its own toolbar. Repeats send nothing. Runs after the widget
// tree, so an app has the last word over its own window.
void uapp_set_cursor(struct uapp *a, int cursor);

// Define pointer image `id` (0 .. WIN_CURSOR_IMAGE_IDS-1) of this client's
// own, for uapp_set_cursor(a, WIN_CURSOR_IMAGE(id)): w x h straight-alpha
// ARGB, at most WIN_CURSOR_IMAGE_MAX a side, the hotspot inside it, and
// `invert` (w*h bytes, or NULL) nonzero where a pixel turns the screen
// under it to its complement -- a Windows cursor's XOR. Wayland's
// wl_pointer.set_cursor plus that. A ROUND TRIP: it returns once the
// compositor has the pixels (0), or -1. Defining an id again replaces it,
// and a pointer showing it changes at once.
int uapp_cursor_image(struct uapp *a, int id, int w, int h, int hot_x, int hot_y,
                      const uint32_t *argb, const uint8_t *invert);

// UAPP_NO_DECOR only: hand the drag of the press in progress to the
// compositor -- edges 0 moves the window, WIN_EDGE_* bits resize it from
// those edges (xdg_toplevel.move/.resize). Call it from on_press; the
// app then hears its button come up, and nothing more of this drag.
void uapp_move_start(struct uapp *a, unsigned edges);

// The drag in progress, or -- inside on_widget(id, UUI_REASON_DROP) --
// the one that just dropped. NULL for neither. What a drop handler
// reads to learn the source widget, the count and the copy/move bit;
// the TARGET widget records where (uui_fileview_drop_target(),
// uui_tree_drop_id()).
const struct uui_drag *uapp_drag(struct uapp *a);
int uapp_drag_active(struct uapp *a);   // a drag is in flight right now

// The press being handled landed on a POPUP (a dropdown's list, a menu):
// it is that popup's owner's, so an app moving keyboard focus on a click
// (uui_focus_click()) leaves focus alone for it.
int uapp_press_on_popup(struct uapp *a);

// Bracket a blocking stretch: the busy pointer, then whatever was there
// before. The toolkit remembers, because "restore to what" is a
// question every app would otherwise answer differently and wrongly.
//
// Say so BEFORE going quiet. The request reaches the compositor through
// the kernel, so it lands even while this process is not pumping its
// queue -- but only if it was sent first. DOES NOT NEST.
//
// The WM raises the busy pointer by itself once a window stops
// answering pings, so this is for work that is slow ON PURPOSE and
// finishes: it says "working", where the WM's says "not responding".
// Stop the compositor consuming global shortcuts while this window has
// the focus, so the app receives them as ordinary keys. For BINDING a
// shortcut and essentially nothing else -- see abi/win_proto.h, and note
// that it lapses automatically when the window loses the focus.
void uapp_inhibit_shortcuts(struct uapp *a, int on);

// A POLLING app (UAPP_POLL) with nothing to animate for a
// while -- a game's launcher before the game runs -- parks in the
// blocking wait like any other app until this is cleared, and on_tick
// is not called meanwhile. Sleeping inside on_tick instead delays every
// event behind the sleep.
void uapp_poll_pause(struct uapp *a, int paused);

// A new interval for the app's tick timer, counted from NOW -- an
// animation whose frames each name their own delay re-arms after every
// one. Returns 0, changing nothing, for a UAPP_POLL app or for 0 ms;
// set a long interval to slow down, not 0.
int uapp_set_tick(struct uapp *a, unsigned ms);

void uapp_busy_begin(struct uapp *a);
void uapp_busy_end(struct uapp *a);

// Asks the WM to close every window owned by `pid` -- the POLITE way to
// end another process, which it may refuse. Returns how many windows were
// asked, 0 if that pid has none (yet: an app on its way back to a restarted
// desktop has none either), -1 with no answer. See sys_kill() for the half
// that cannot be refused.
int uapp_request_close_pid(struct uapp *a, int pid);

// Ask TWS for a different content size. Returns 0 if it refused, in
// which case nothing changed. Called for you when TWS proposes one;
// public because an app may also want to resize itself.
int uapp_resize(struct uapp *a, int w, int h);
// The smallest content size a person may drag this window to, in place of
// desc.min_w/min_h, for one whose content changes what it needs -- a side
// panel shown and hidden (xdg_toplevel.set_min_size). From on_open on. It
// moves nothing by itself: a window now too small is uapp_resize()'s.
void uapp_set_min_size(struct uapp *a, int w, int h);
void *uapp_state(struct uapp *a);

// Does this window have keyboard focus? An app drawing a caret should
// ask -- an unfocused window showing one claims to be taking input that
// is going somewhere else. Starts true: a window is frontmost the
// moment it is created.
int uapp_focused(const struct uapp *a);
// Is the window out of sight (uapp_desc.on_suspend)? Starts false.
int uapp_suspended(const struct uapp *a);
int uapp_width(const struct uapp *a);
int uapp_height(const struct uapp *a);

// --- drawing ----------------------------------------------------------

struct ugfx_surface *uapp_surface(struct uapp_draw *d);
// A line of text in the theme's colours, cut at the window's right edge.
// Text in a box of its own is ugfx_draw_string_clipped().
void uapp_text(struct uapp_draw *d, int x, int y, const char *s);
// ...in the middle of the `w` pixels from `x`, or against their right end.
void uapp_text_centred(struct uapp_draw *d, int x, int y, int w, const char *s);
void uapp_text_right(struct uapp_draw *d, int x, int y, int w, const char *s);

// --- the step API, and why it came back --------------------------------
//
// uapp_open()/uapp_pump()/uapp_close() existed once and were removed:
// the design predicted Terminal would need to drive its own loop, and
// Terminal turned out to need only uapp_flush() -- to PAINT at a moment
// of its choosing -- so the hatch had no caller. It came back for SDL
// (docs/design/sdl-design.md), which genuinely owns its loop: an SDL program
// calls SDL_PollEvent from its own while, and SDL's video driver pumps
// uapp from there. Anything that only needs to paint early still wants
// uapp_flush(), not this.

#ifdef __cplusplus
}
#endif

#endif
