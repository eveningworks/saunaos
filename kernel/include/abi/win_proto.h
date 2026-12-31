#ifndef WIN_PROTO_H
#define WIN_PROTO_H

#include <stdint.h>

// **TWP -- the Toy Window Protocol.** This file IS the protocol: every
// message between a client and the compositor, and what the compositor
// and its clients ask of the kernel. Shared by ring 0 and ring 3, as
// syscall_abi.h is.
//
// TWS, the Toy Window Server, is its implementation: toywm, a ring-3
// process (userland/apps/system/toywm/wm_client.c). Toykit
// (userland/libs/ui/) is the client library apps use instead of speaking
// it by hand. A protocol with a name is one that can be versioned
// (docs/decisions.md, "The GUI stack has names: TWP, TWS and Toykit").
//
// **A MESSAGE FORMAT, NOT A SET OF SYSCALL SIGNATURES**: what a message
// says outlives how it is carried. The compositor began in ring 0 and
// moved to ring 3 with no message changing its meaning. A client's
// requests and events ride its own shared-memory channel to toywm
// (base/uwmchan.h), and the kernel holds no window. SYS_WIN_REQUEST
// carries only what ring 0 alone can answer -- the compositor ROLE
// (kernel/proc/win_role.c), the framebuffer grant and its lease, the
// hardware pointer, the font every client maps -- and SYS_WAIT_EVENT is
// the compositor's own queue of raw input and the kernel's notices.

#define WIN_EV_NONE       0
#define WIN_EV_KEY        1 // a: key code (api/keyboard.h), mods: KEY_MOD_*
                            // A PRESS. Autorepeat arrives as more of
                            // these, exactly as a terminal would send
                            // them. See WIN_EV_KEY_UP for the other
                            // edge, and why it is a separate type.
#define WIN_EV_MOUSE_MOVE 2 // a, b: position, window-relative
#define WIN_EV_MOUSE_DOWN 3 // a, b: position; mods: button bits -- 0x1
                            // primary (left), 0x2 secondary (right).
                            //
                            // BOTH BUTTONS REACH A CLIENT, inside its
                            // CONTENT area only: the frame, the title
                            // bar and the taskbar keep the WM's window
                            // menu on a right-click, and the content
                            // belongs to the app. Same split as
                            // Windows, X11 and Wayland. A MOVE while a
                            // button is held carries that button's bit,
                            // and the UP that ends the press carries 0
                            // (the buttons now down, not the one that
                            // was released). A DOWN carries the button
                            // just pressed, not the others held -- a
                            // client wanting the whole set keeps it.
                            // EVERY button pressed while a press lasts
                            // goes to the window that has it, wherever
                            // the pointer is (the implicit grab), so
                            // the set a client keeps is the true one.
                            //
                            // Toykit acts on 0x1 alone -- a secondary
                            // press never arms a widget or moves the
                            // focus -- and passes every button through
                            // to uapp_desc.on_press, because only the
                            // app knows what a right-click means to it.
                            //
                            // AND THE KEYBOARD MODIFIERS RIDE ALONG,
                            // shifted up by WIN_MOUSE_MODS_SHIFT. A
                            // click carries none of its own otherwise,
                            // and Ctrl+click / Shift+click are the
                            // multi-select idiom every desktop uses --
                            // so a client that had to reconstruct the
                            // modifier state from key events would be a
                            // third place for it to drift, and would be
                            // wrong the moment the window lost focus
                            // mid-chord. X11 puts both in one `state`
                            // word and Win32 puts MK_CONTROL beside the
                            // button flags in `wParam`; Wayland is the
                            // outlier that makes the client track it.
                            // Use WIN_MOUSE_BUTTONS()/WIN_MOUSE_MODS().
#define WIN_EV_MOUSE_UP   4 // a, b: position; mods: button bits
// Splitting a mouse event's `mods`. The low byte is the BUTTON mask
// (0x1 primary, 0x2 secondary, 0x4 middle); the next byte is the
// KEY_MOD_* bits held at the time. Both are bytes because both already
// were -- this widens no field and no struct.
// The button bits carried in the low byte, matching what the kernel's
// input core reports (kernel/input.h). SIDE and EXTRA are the thumb
// buttons; they are named for the POSITION because what they MEAN is
// the app's decision -- Wayland delivers evdev codes and lets the
// client decide, Windows delivers XBUTTON1/2 and it is Explorer that
// reads them as navigation.
//
// X11 calls these 8 and 9 because it spent buttons 4..7 on the wheel.
// This protocol does not: the wheel is WIN_EV_WHEEL, so the bits sit
// where evdev puts them and nothing had to be renumbered.
#define WIN_MOUSE_BTN_PRIMARY   0x1
#define WIN_MOUSE_BTN_SECONDARY 0x2
#define WIN_MOUSE_BTN_MIDDLE    0x4
#define WIN_MOUSE_BTN_SIDE      0x8
#define WIN_MOUSE_BTN_EXTRA     0x10

#define WIN_MOUSE_MODS_SHIFT 8
#define WIN_MOUSE_BUTTONS(m) ((unsigned)(m) & 0xFFu)
#define WIN_MOUSE_MODS(m)    (((unsigned)(m) >> WIN_MOUSE_MODS_SHIFT) & 0xFFu)

#define WIN_EV_CLOSE      5 // the server wants this window gone
#define WIN_EV_RESIZE     6 // a, b: PROPOSED content size -- a configure,
                            // not a command. See below. mods: the
                            // window's state, as xdg_toplevel.configure
                            // carries it -- WIN_RESIZE_MAXIMIZED, which a
                            // client drawing its own frame (WIN_HINT_
                            // NO_DECOR) needs to draw Restore, no border;
                            // WIN_RESIZE_FULLSCREEN, which tells a client
                            // the person put fullscreen from the window
                            // menu that the screen's size is its to take.
#define WIN_RESIZE_MAXIMIZED 0x1u
#define WIN_RESIZE_FULLSCREEN 0x2u
#define WIN_EV_WHEEL      8 // a: notches, + = up/away, - = down/toward.
                            // mods: KEY_MOD_* held (Ctrl+wheel zooms).
                            // Sent to the window UNDER THE POINTER, which
                            // may not have the focus and gets none by it.
// A TEST'S ROUND TRIP: a: a serial the client echoes in WIN_REQ_SYNC_DONE
// once every event queued before it is handled AND the frame they caused
// has been presented -- Wayland's wl_display.sync, carried to the client
// a test is driving. Sent only by the debug console's `gui sync`; uapp
// answers it, and a client that ignores it is waited out.
#define WIN_EV_SYNC      46
// A NOTIFICATION'S ANSWER (WIN_REQ_NOTIFY): a: its id; b: the action
// pressed, 0..WIN_NOTIFY_ACTIONS-1, or WIN_NOTIFY_CLICKED (the card's
// body or its history row) or WIN_NOTIFY_CLOSED (dismissed; timing out into
// the history is no answer, but one with no row there -- a transient -- is
// closed when its card goes, or at once when none is shown). freedesktop's
// ActionInvoked and NotificationClosed, one event.
#define WIN_EV_NOTIFY    47
#define WIN_NOTIFY_CLICKED (-1)
#define WIN_NOTIFY_CLOSED  (-2)
#define WIN_EV_PING       9 // a: an opaque serial the client must echo
                            // back in WIN_REQ_PONG, unchanged.
                            //
                            // LIVENESS, and the reason it is a protocol
                            // message rather than something the server
                            // can work out for itself: a client that has
                            // stopped pumping its event queue is
                            // indistinguishable, from the outside, from
                            // one that is simply idle. Both draw
                            // nothing and send nothing. So the server
                            // asks, and a client that cannot answer is
                            // wedged.
                            //
                            // This is xdg_shell's ping/pong and ICCCM's
                            // _NET_WM_PING, and it exists for the same
                            // reason both of those do: without it the
                            // only honest thing a compositor can say
                            // about an unresponsive window is nothing.
                            //
                            // A client never writes ping-handling code:
                            // uapp answers it inside the loop, which is
                            // exactly the property that made every
                            // callback optional (ui/uapp.h). An app
                            // wedged in its OWN callback therefore
                            // fails to answer, which is correct -- it
                            // really is not responding.
// --- raw input, for the registered compositor only --------------------
//
// Everything above is POST-routing: the server has already decided which
// window an event belongs to and made the coordinates window-relative. A
// compositor is the thing that makes that decision, so it needs the
// stream from BEFORE it -- screen coordinates, no focus, no hit-testing.
//
// These go only to the pid registered with WIN_REQ_SET_COMPOSITOR, and
// `window` is meaningless on all three (there is no window yet; that is
// the point).
//
// **The mouse is LEVEL STATE, not edges.** The kernel does not
// synthesise press/release events, because it does not have any: the
// PS/2 driver exposes an absolute clamped position plus a button
// bitmask, and today's WM derives edges by diffing against its own
// previous sample. Handing the compositor the same level state it would
// have read itself keeps one differ instead of two, and keeps this
// event honest about what the hardware actually reports. A compositor
// diffs it exactly as wm.c does.
//
// Sent only when something CHANGED (position or buttons). The WM loop
// runs on every timer tick, so an unconditional push would overflow a
// 32-deep queue within a fraction of a second and report constant drops
// while the user did nothing at all.
// A KEY CAME UP. `a` is the code its PRESS produced and `mods` is the
// modifier state after the change (api/keyboard.h's key event stream).
//
// **A SEPARATE EVENT TYPE, NOT A FLAG ON WIN_EV_KEY.** A client written
// before this existed keeps working unchanged -- it never asked for this
// type and simply never sees one -- where a flag on the press would have
// made every existing client start receiving events it would decode as
// presses. That is the same promise uapp.h makes about optional
// callbacks, kept at the protocol layer where it has to be kept.
//
// WHY IT EXISTS: without it a client can only know a key was struck,
// never that it is HELD, and "is W down?" is the whole input model of a
// game. X11 sends KeyPress/KeyRelease, Wayland's wl_keyboard.key carries
// a pressed/released state (and wl_keyboard.enter hands a client the set
// already held), and Windows sends WM_KEYDOWN/WM_KEYUP -- press-only was
// this protocol's outlier, and text entry stays press-driven regardless,
// which is why this is an addition rather than a change.
//
// **THE FOUR MODIFIER KEYS ARRIVE ON BOTH EDGES** -- KEY_SHIFT, KEY_CTRL,
// KEY_ALT, KEY_ALTGR as WIN_EV_KEY and WIN_EV_KEY_UP -- because they
// produce no character and so have never produced an ordinary key event
// at all. Nothing else changes: a modifier still rides with the key it
// modified, and an app that only reads `mods` is unaffected.
// THE DESKTOP'S VIRTUAL TERMINAL LEFT THE SCREEN (a = 0) OR CAME BACK
// (a = 1) -- Ctrl+Alt+F2..F4 and F1 (kernel/vt.h). To the compositor
// only. While away, its scanouts are a scratch page (what it draws lands
// nowhere and a present is a no-op), its pointer and key presses go to
// the text VT, and the hardware cursor is hidden; releases of keys it saw
// pressed still arrive. Back, the scanouts and the rotation are as they
// were, and the next frame must be a FULL one. logind's PauseDevice and
// ResumeDevice, which a Wayland compositor gets on a VT switch.
#define WIN_EV_VT        49
// `window`: one of the client's toplevels; a: 1 SUSPENDED, 0 back. THE
// WINDOW CANNOT BE SEEN -- minimized, or the desktop is behind a text VT
// (WIN_EV_VT) -- so drawing it is wasted: stop what only animates, keep
// what collects data. A STATE, sent on a change, the latest one again
// if the inbox was full. xdg_toplevel's `suspended` state (xdg-shell
// v6). A window under other windows is NOT suspended -- except a DESKLET
// (WIN_REQ_DESKLET) wholly covered by them. Every window starts awake.
#define WIN_EV_SUSPENDED 52
// `window`: the focused toplevel. PASTE NOW: clipboard history (Super+V)
// has just put the chosen entry on the clipboard, and asks the window to
// paste it as its own Paste command would. No payload -- the clipboard
// holds it. The toolkit answers with the window's paste key
// (ui/uapp.h's uapp_set_paste_key(); Ctrl+V unless the app says
// otherwise), never the compositor: Terminal's is Ctrl+Shift+V, and a
// Ctrl+V typed at it would be the byte 0x16. A client that does not know
// the event leaves the entry on the clipboard for a paste of its own.
#define WIN_EV_PASTE     53
// `window`: the app's one window, just raised (or its button lit) for a
// second copy of the app (WIN_REQ_ACTIVATE); a: that copy's pid. WHAT IT
// WAS STARTED TO SHOW IS NOT HERE: the toolkit finds it in a file of the
// person's own, by that pid (ui/uapp.h's `ask`). Sent whether there is
// one or not. Windows' WM_COPYDATA to the first instance, GApplication's
// `open`.
#define WIN_EV_ASKED     65
#define WIN_EV_SCREEN    32 // a: width, b: height. THE SCREEN CHANGED
                           // SIZE (`config set resolution`). The
                           // compositor re-maps its framebuffer grant
                           // (WIN_REQ_FB_MAP again: the old addresses
                           // stay mapped, so a blit in flight lands on
                           // a page rather than a fault) and re-lays
                           // out; a client needs nothing, since its
                           // window is resized through WIN_EV_RESIZE
                           // like any other.
// 31 is UNUSED. It was WIN_EV_CLIPBOARD, broadcast when the kernel
// held the clipboard; the clipboard is a ring-3 service now
// (userland/libs/base/uclip_page.h) and a client reads its serial out of
// shared memory instead. The number is left dead rather than reused,
// so an old client cannot mistake a new event for it.

#define WIN_EV_USER      30 // a, b: whatever the CLIENT put there. Never
                            // carried by anyone but the client itself:
                            // a worker thread posts it into its own
                            // process's loop (ui/uapp.h's uapp_post),
                            // which is how a finished worker wakes a
                            // main thread parked on its inbox. Qt's
                            // postEvent, GTK's g_idle_add, Win32's
                            // PostMessage, and the eventfd a Wayland
                            // client puts in its poll set are all this.
                            // The COMPOSITOR never sends one.
#define WIN_EV_KEY_UP    27
// A DRAG FROM ANOTHER WINDOW IS OVER THIS ONE. The compositor sends
// these to the window under a held pointer while some client (or the
// desktop) has declared a drag with WIN_REQ_DRAG_START; the payload is
// in the clipboard page's DRAG SLOT (media/uclip.h). a, b: content-
// relative pointer; mods: KEY_MOD_* held (Ctrl = copy). DRAG_LEAVE
// clears a highlight; DROP is the release over this window. Within
// its own window a client sees none of these -- its toolkit's own
// session runs on MOUSE_MOVE as before. Wayland's wl_data_device
// enter/motion/leave/drop, without the type negotiation.
#define WIN_EV_DRAG_OVER  34
#define WIN_EV_DRAG_LEAVE 35
#define WIN_EV_DROP       36
// The compositor has leased this client the display's scanouts (a = 1)
// or taken them back (a = 0). With a = 1: b = the byte pitch, mods =
// scanout count | (first back index << 8); the buffers are at
// WIN_FB_VADDR + i * WIN_FB_BUFFER_STRIDE, the client's window is the
// whole screen, and it presents with WIN_REQ_FB_PRESENT. With a = 0 the
// client goes back to its own buffers and WIN_REQ_PRESENT.
#define WIN_EV_SCANOUT    37
// PUSHED CONFIGURATION. The kernel queues both to the compositor only;
// the compositor FORWARDS SETTING to every client (a = 0), which is how
// an app follows a change of timezone or region (ui/uapp.c).
// FSWATCH: a: the watch id SYS_FS_WATCH returned. Something changed AT
// that path or, for a directory, directly inside it -- which one is not
// said; re-read what the watch was for. SETTING: a setting changed from
// anywhere (a: the registry generation, low 31 bits). Both are COALESCED
// in the queue -- one pending per watch, one SETTING -- so a program
// writing all day costs one event, not a backlog. inotify's watch
// descriptors and Windows' WM_SETTINGCHANGE, delivered where the
// compositor already waits. a == WIN_FSWATCH_OVERFLOW (0, never an id)
// means MORE watches fired than the queue names one by one: re-read
// what EVERY watch was for -- inotify's IN_Q_OVERFLOW.
#define WIN_EV_FSWATCH    38
#define WIN_FSWATCH_OVERFLOW 0
#define WIN_EV_SETTING    39
#define WIN_EV_POPUP_DONE 33 // `window`: a popup of this client the compositor
                             // DISMISSED -- a press landed outside every
                             // surface of the client's. It is already off the
                             // screen; the client releases its buffers and
                             // closes whatever the popup was showing. Never
                             // sent for a popup the client destroyed itself.

#define WIN_EV_RAW_MOUSE 10 // a, b: SCREEN position; mods: button bits
                            // (bit0 = left, bit1 = right), level state.
#define WIN_EV_RAW_KEY   11 // a: key code (api/keyboard.h), mods:
                            // KEY_MOD_*. Pre-focus: no window has been
                            // chosen yet.
// The pre-focus counterpart of WIN_EV_KEY_UP, for a registered
// compositor: a key came up, and no window has been chosen yet.
// Modifier PRESSES arrive as WIN_EV_RAW_KEY, since the byte stream the
// ordinary raw keys come from cannot carry them.
#define WIN_EV_RAW_KEY_UP 28
// Every key edge BY POSITION, for a registered compositor
// (api/keyboard.h's keyboard_try_get_physical()): a = the evdev keycode
// (abi/input_keys.h), b = 1 press / 0 release, mods = KEY_MOD_* after it.
// No autorepeat, and a modifier changes nothing about the key reported.
#define WIN_EV_RAW_KEY_PHYS 40
// The same, delivered to the focused window when it set
// WIN_HINT_PHYS_KEYS -- IN ADDITION to WIN_EV_KEY/KEY_UP, never instead:
// text entry and shortcuts stay on those. SDL's scancode beside its text
// event, Windows' WM_KEYDOWN beside WM_CHAR, Wayland's wl_keyboard.key.
// A window that loses focus gets no releases for keys still held; it
// treats WIN_EV_FOCUS a=0 as all of them coming up, as a Wayland client
// does wl_keyboard.leave.
#define WIN_EV_KEY_PHYS 41

// THE COMPOSITOR HAS STOPPED READING A BUFFER: `window` the surface, a:
// the buffer index, b: its generation, mods: the sequence of the PRESENT
// being released (WIN_REQ_PRESENT's c; 0 from a compositor that sends
// none). Wayland's wl_buffer.release. A release can arrive late -- one
// the inbox refused is re-sent -- so a client matches the sequence too:
// the same buffer at the same generation may have been presented again. Sent
// when a present makes another buffer the front, which is the moment the
// old one can no longer be read (the compositor is single-threaded, so
// no composite is in flight then). A client draws only into a buffer it
// has not presented since its last release -- drawing into one the
// compositor may still be reading is a half-painted frame on screen.
#define WIN_EV_BUF_RELEASE 42

// A CLICK ON ONE OF THIS WINDOW'S TITLE-BAR TABS (WIN_REQ_TABS). a: the
// tab's index, -1 for the new-tab button. b: WIN_TAB_*. The compositor
// draws the tabs and decides nothing: the client owns what a tab is,
// and answers with a new WIN_REQ_TABS.
#define WIN_EV_TAB 43
#define WIN_TAB_SELECT 0
#define WIN_TAB_CLOSE  1
#define WIN_TAB_NEW    2
// Dragged to another place: b = WIN_TAB_MOVE | to << WIN_TAB_MOVE_SHIFT, sent
// once, at the drop. The compositor shows the new order at once; the client
// answers with EVERY tab again, moved or not, and that is the order.
#define WIN_TAB_MOVE   3
#define WIN_TAB_MOVE_SHIFT 8
#define WIN_TAB_ACTION_MASK 0xFF

#define WIN_EV_RAW_WHEEL 12 // a: notches, + = up/away, - = down/toward.
                            // Separate from RAW_MOUSE because the
                            // driver's wheel is a read-and-reset
                            // accumulator, not part of the level state.

// a, b: relative motion since the last, in screen pixels (after speed and
// acceleration, never clamped at an edge) -- sent only while the
// compositor holds the pointer with WIN_REQ_RAW_MOTION, for a pointer
// lock. Coalesced by summing. An absolute device (a tablet) sends none.
#define WIN_EV_RAW_REL 50

// 13 -- WIN_EV_DEBUG_OUT, retired with the channel (abi/diag_abi.h).
// **15-20 ARE RETIRED, NOT FREE.** They were the compositor's side of a
// client's life: CREATED, PRESENT, DESTROYED, TITLE, HINTS, RESIZED.
// Every one of them now travels on the client's own channel
// (userland/libs/base/uchan.h) with its payload, which is what let stage 6
// delete the kernel's window table -- an event carrying `a: pid` and
// nothing else only works while ring 0 holds the window it refers to.
//
// A number reused here would land an old client's event on a different
// message, the same reason 19 below and abi/syscall_abi.h's holes exist.
// Retired 2026-09-09 with the table; recorded here 2026-09-20, when a
// session looking for work in this subsystem found six live-looking
// opcodes that nothing sends and nothing handles.
//
// The originals, for anyone reading an old capture: 15 CREATED (a: pid),
// 16 PRESENT (a: pid, b: front index -- it carried the frame's own size,
// which is why a resize was invisible), 17 DESTROYED (a: pid; the pixels
// outlived it, since the compositor's mapping held the reference --
// wl_buffer.release), 18 TITLE, 19 HINTS, 20 RESIZED (a: pid, b: w,
// mods: h).
// **21-23 ARE RETIRED, NOT FREE**, with 15-20 above and for the same
// reason: 21 PONG (a: pid, b: the serial echoed back), 22 TIMER (a: pid,
// this window's timer is due) and 23 CLOSE (a: pid, close every window
// it owns -- the desktop's own "quit that app"). All three are channel
// messages now.
#define WIN_EV_FONT      26 // No payload. THE FONT CHANGED -- a different
                           // face, or a different size. Call
                           // ugfx_font_init() again (the mapping is at a
                           // fixed address and re-mapping over it is a
                           // no-op in effect, so this needs no unmap),
                           // re-derive any layout measured from the cell,
                           // and repaint.
                           //
                           // Broadcast to EVERY window, the compositor's
                           // included, because font size is the one
                           // setting this whole UI is derived from --
                           // window chrome, the taskbar, icon pitch and
                           // every widget's natural size all come out of
                           // gfx_char_w()/gfx_char_h(). Without it a
                           // client keeps the metrics it mapped at
                           // startup and the Appearance setting appears
                           // to do nothing until the desktop restarts.
                           //
                           // This is what Wayland's wl_output scale
                           // change and X11's XSETTINGS notification are
                           // for; the shape is deliberately theirs --
                           // the server does not re-lay-out anybody, it
                           // says the metrics moved and each client
                           // decides what that means for it.
// 25 -- WIN_EV_CLIENT_DEBUG, retired: a provider is woken through its
// WAKEWORD now, which a service with no window also has.
// **29 IS RETIRED, NOT FREE.** It was CURSOR (a: pid, b: the
// WIN_CURSOR_* shape) -- the one event that carried its value rather
// than saying "re-read", because WIN_REQ_WINDOW_INFO had no return slot
// left. Both are gone: the shape rides the channel with the rest of the
// presentation state.
// 24 WAS WIN_EV_CLIENT_ACTIVATE, and is RETIRED rather than reused. It
// told the compositor which window the kernel had decided to raise for
// a single-instance app's twin. The kernel could only decide that while
// it kept an identity per window, and it does not (stage 6a) -- the
// question and the raise are both the compositor's now, over the
// channel. The number stays spent: a client built against an older
// header must not find a live event where it expects that one.

#define WIN_EV_TIMER     14 // This window's repeating timer is due. No
                            // payload: a client that wanted to know the
                            // time can ask, and putting one here would
                            // be a second clock to disagree with
                            // SYS_TICKS.
                            //
                            // The point of it is what a client does
                            // BETWEEN two of these: it blocks in
                            // SYS_WAIT_EVENT. Without a timer the only
                            // way to animate or to refresh on a
                            // schedule was to poll -- run the loop,
                            // yield, run it again -- which wakes a
                            // process 100 times a second to do work it
                            // wanted to do twice. Task Manager was the
                            // worked example (see docs/roadmap/roadmap.md).
                            //
                            // ONE timer per window, not a set of them.
                            // A client wanting several derives them
                            // from one short interval, exactly as an
                            // app does on top of a single frame clock;
                            // a general timer service is a bigger
                            // feature than anything here needs.

#define WIN_EV_FOCUS      7 // a: 1 = this window gained keyboard focus,
                            // 0 = lost it.
                            //
                            // Sent because a client cannot otherwise
                            // tell: it sees keys only when focused, but
                            // "no keys have arrived" is indistinguishable
                            // from "the user is thinking". An app that
                            // draws a CARET has to know -- an unfocused
                            // window showing one claims to be taking
                            // input that is going somewhere else.

// Fixed 24-byte layout, no padding on x86-64, no pointers -- so the
// same bytes work unchanged whether they are copied out by a syscall or
// read straight out of a shared ring by the client.
struct win_event {
    uint32_t type;      // WIN_EV_*
    uint32_t window;    // which of this client's windows: 0 is the
                        // toplevel a uapp opens, higher slots its popups
    int32_t  a;         // type-dependent, see the WIN_EV_* comments
    int32_t  b;
    uint32_t mods;      // KEY_MOD_* / button bits, per event type
    uint32_t reserved;  // must be 0; keeps the struct 8-byte aligned
                        // and leaves room to grow without a size change
};

// ---------------------------------------------------------------------
// Client -> server requests
// ---------------------------------------------------------------------
//
// The other direction of the protocol, and deliberately the same shape:
// one typed message, not one syscall per operation. That is what keeps
// the client/server boundary a protocol rather than an API -- add an
// operation and it is a new message type, carried by the same
// transport, with no new kernel entry point and nothing for a future
// userspace server to re-plumb.

#define WIN_REQ_CREATE  1 // a: width, b: height; c: WIN_HINT_NO_DECOR or 0;
                           // d: 0. The frame is said HERE as well as in
                           // WIN_REQ_HINTS, because a remembered size is
                           // proposed at the create: a client-framed
                           // window learned of later was asked for one
                           // the title bar's height too small first.
                           // `text`: this window's APP ID, or "" for
                           // none (see WIN_REQ_ACTIVATE).
                           // `window` IN is the SLOT the client
                           // picked (0 up, any number), whose buffer
                           // objects it has already created and granted;
                           // OUT it is the window's id, which is that
                           // slot. Refused if the slot is taken.                           //
                           // The app id rides CREATE rather than being
                           // a message of its own so that a window can
                           // never exist without it: an id registered a
                           // moment later leaves a gap in which a second
                           // copy of the same program asks "is anyone
                           // there?" and is told no. `text` was unused
                           // by CREATE, so this costs no bytes.
#define WIN_REQ_PRESENT 2 // `window`: which one. The client has finished
                           // drawing into its BACK buffer; make it the
                           // front one and composite it.
                           //
                           // **RETURNS THE NEW FRONT INDEX** (0 or 1),
                           // or a negative errno. The client draws into
                           // the other one from here on. A                           // single-buffered window (its second
                           // allocation failed) always answers 0, so a
                           // client needs no special case for it.
                           //
                           // The swap happens HERE rather than when the
                           // compositor gets round to reading, because
                           // a client must know which buffer is safe to
                           // draw into the moment this returns.
#define WIN_REQ_DESTROY 3 // `window`: which one. Closes it; the
                           // client's buffer objects are its own to
                           // unlink.
#define WIN_REQ_TITLE   4 // `window`: which one; the title comes from
                           // the request's `text` field, a long one in
                           // pieces (c: WIN_TEXT_PIECE).
#define WIN_REQ_HINTS   6 // How this window should BEHAVE. a: WIN_HINT_*
                           // flags, b/c: minimum content w/h (0 = the
                           // server's floor). Sent once after create,
                           // and re-sendable if an app changes its mind.
                           //
                           // Behaviour is DECLARED, not inferred: the
                           // server does not guess "resizable" from a
                           // window's size or its title. Same principle
                           // as fs_ops.caps and display_driver's
                           // capability bits.
#define WIN_REQ_RESIZE  7 // a/b: requested content w/h, c: which BUFFER
                           // the client has already rebuilt at that
                           // size (-1 for "you choose"). On success a/b
                           // come back as the size actually granted.
                           //
                           // The client replaces the object BEFORE
                           // sending this, and names which one it
                           // replaced: both sides deriving it from
                           // `front` disagree the moment a present
                           // lands in between.                           //
                           // A client resizes ITSELF. The server never
                           // reallocates a buffer underneath a running
                           // client; it asks, with WIN_EV_RESIZE, and
                           // this is the answer. See that event.
#define WIN_REQ_SYNC_DONE 47 // a: the serial from WIN_EV_SYNC, sent after the
                             // present that followed it (or at once when
                             // nothing was left to draw). Toolkit-only.
#define WIN_REQ_PONG    8 // a: the serial from WIN_EV_PING, echoed back
                           // unchanged. The answer to a liveness check;
                           // see that event. Sent by the toolkit, not
                           // by application code.
#define WIN_REQ_SET_COMPOSITOR 9 // a: 1 = claim the compositor role,
                           // 0 = release it. No other fields.
                           // 2 = HAND OVER: the holder will go soon and
                           // another compositor follows (a sign-in, a
                           // sign-out), so whenever the role is next
                           // cleared -- a release, a SIGTERM -- the
                           // screen keeps this one's last frame, as it
                           // is, until the next claims it (or
                           // VGA_HOLD_S passes); 3 = not after all.
                           // The holder's alone; answers 1.
                           //
                           // The way IN to win_server.h's compositor
                           // registration, which existed with nothing
                           // able to call it. A registered compositor
                           // may map other processes' window buffers
                           // and receives the raw input stream
                           // (WIN_EV_RAW_*) the WM consumes today.
                           //
                           // A MESSAGE rather than a syscall of its
                           // own, because that is this protocol's whole
                           // bet -- see the header comment. That costs
                           // one exception, made in two places and
                           // worth knowing about: every other request
                           // is refused outright when no compositor
                           // holds the role (win_syscalls.c's
                           // win_server_any() gate, and
                           // win_server_request()'s own), and this one
                           // must work without one -- it is what
                           // claims the role. Gating it behind one
                           // would make it permanently unreachable at
                           // exactly the point it matters.
                           //
                           // A CLAIM WHILE ANOTHER LIVE COMPOSITOR
                           // HOLDS THE ROLE IS REFUSED (answers 0) --
                           // DRM master's EBUSY: a second toywm took
                           // the screen and the desktop faulted on its
                           // revoked framebuffer. Two exceptions: the
                           // holder armed WIN_ROLE_HANDOVER (init starts
                           // the next desktop as it stops this one), or
                           // the claim is WIN_ROLE_TAKE, a test's
                           // stand-in evicting the desktop on purpose --
                           // refused to a caller that could not signal
                           // the holder.
                           // A claim that succeeds revokes every mapping
                           // the previous holder had; dying releases it
                           // (win_server_client_gone()).
#define WIN_ROLE_HANDOVER 2   // WIN_REQ_SET_COMPOSITOR's a: hand over (above)
#define WIN_ROLE_STAY     3   // ...and taken back
#define WIN_ROLE_TAKE     4   // ...claim, evicting a live holder (tests' stand-ins)
#define WIN_REQ_FONT    5 // `window` IN: the weight wanted, 0 = regular,
                           // 1 = bold (WIN_FONT_REGULAR/WIN_FONT_BOLD).
                           // Maps that weight of the desktop's ACTIVE
                           // font read-only into the client at
                           // win_font_vaddr(weight) and fills in the
                           // metrics:
                           // a = glyph width, b = glyph BITMAP height,
                           // c = glyph count, d = the byte offset of
                           // glyph 0 within the mapping (the data does
                           // not necessarily start on a page boundary,
                           // so glyph 0 lives at the mapping base + d,
                           // not at the base).
                           // `window` OUT = the LINE PITCH.
                           //
                           // **`b` AND `window` ARE DIFFERENT NUMBERS
                           // AND CONFUSING THEM IS SILENT.** `b` is how
                           // many rows a glyph's coverage map has, so it
                           // is the stride between cells and the ONLY
                           // one win_glyph_offset() may be given -- pass
                           // the pitch and every glyph past the first is
                           // read from the wrong offset. `window` is how
                           // far apart two lines sit, which is what
                           // LAYOUT wants and what ugfx_char_h()
                           // returns.
                           //
                           // They differ because a glyph bitmap is
                           // taller than its line: the cell extends
                           // below the baseline far enough to hold a
                           // descender, while the pitch stays at the
                           // terminal-like height everything is laid out
                           // against. See struct font_atlas in
                           // api/font_face.h. For the BAKED font the two
                           // are equal -- its bitmaps were rasterized
                           // squeezed at build time, so it still clips.
                           //
                           // A font belongs to the SESSION, not to one
                           // window -- which is why `window` was free
                           // to become the weight. It is the one
                           // request whose `window` field never named
                           // a window.
                           //
                           // **A BOLD REQUEST NEVER FAILS FOR WANT OF A
                           // BOLD FILE.** A family with none gets its
                           // regular outlines emboldened (font_face.c,
                           // ttf_embolden) -- what GDI does, and what
                           // Cairo and DirectWrite fall back to. A
                           // client cannot tell, and does not need to.
                           // What DOES fail is asking for bold with no
                           // face loaded at all: the BAKED font has one
                           // weight, so the request returns 0 and the
                           // client keeps drawing regular.
                           //
                           // WHY THE SERVER HANDS OVER THE FONT rather
                           // than each client carrying its own: the
                           // baked glyph data is ~11,800 lines of
                           // tables (kernel/drivers/font_ttf.c), so a
                           // copy per client is both large and, worse,
                           // free to drift from the desktop's -- a
                           // client would keep rendering at the old
                           // size after `font_size` changed. One
                           // read-only mapping of the kernel's own
                           // data keeps every client's text identical
                           // to the desktop's by construction.
                           //
                           // READ-ONLY is load-bearing: this maps
                           // pages out of the kernel image itself, so
                           // a writable mapping would let any client
                           // scribble on kernel .rodata.
                           //
                           // `mods` OUT carries the byte offset of the
                           // ADVANCE table within the mapping, or 0
                           // when there is none (the baked tables carry
                           // no advances -- every cell is `a` wide).
                           // 0 is unambiguous because a table can never
                           // START the mapping: the glyph data does.
                           //
                           // **THE KERN TABLE IS DERIVED, NOT
                           // RETURNED.** A runtime atlas lays its three
                           // sections back to back in a fixed order --
                           // glyphs, advances, kern -- so the kern
                           // matrix begins at `mods + c` and there is
                           // no field for it. That order is ABI (see
                           // struct font_atlas in api/font_face.h);
                           // reordering the blob silently hands every
                           // client the wrong table rather than failing.
                           // `mods == 0` means no advances AND no kern.
                           // win_font_kern_offset() below is the one
                           // place that arithmetic is written down.

#define WIN_REQ_CLOSE_PID  12 // a: the pid whose window(s) should be
                           // ASKED to close. With `b` 1 it is answered:
                           // `a`, how many were asked, 0 if that pid has
                           // none. 0 from an app older than the answer,
                           // whose next call would take it for its own.
                           //
                           // Task Manager's "End Task": the polite half
                           // of ending a process, as against SYS_KILL's
                           // immediate one. It goes through the server
                           // rather than being a syscall because the
                           // decision is the WINDOW MANAGER's -- it runs
                           // the same wm_request_close() the X button
                           // and Alt+F4 use, so a client may refuse it
                           // exactly as it may refuse those, and there
                           // is no fourth path that could drift from
                           // them (repeating that check is precisely how
                           // the context menu once drifted into seizing
                           // windows instead of asking).
                           //
                           // Unprivileged, like SYS_KILL and for the
                           // same reason -- and strictly weaker than it,
                           // since the target may decline.

#define WIN_REQ_ACTIVATE   13 // `text`: the caller's app id, "" for none.
                           // "Is a window of MY app already open?" If
                           // one is, raise it (un-minimizing it if
                           // needed), give it focus, and return 1.
                           // Return 0 if not. A caller that may not take
                           // the focus still gets 1, and the window's
                           // button lights instead. (Raising ONE OF MY OWN
                           // windows is WIN_REQ_ACTIVATE_OWN, below.)
                           //
                           // **THE PROGRAM IS NOT THE CALLER'S TO NAME.**
                           // An app id ALONE once decided this, so two
                           // apps declaring the same one raised each
                           // other's windows -- and since a "yes" means
                           // "my twin is up, exit now", the second app
                           // simply never appeared. The program comes
                           // from the caller's own SPAWN PATH, a fact it
                           // cannot influence; the app id only picks
                           // which app OF that program (one binary can
                           // be several: Retro Launcher's calls window
                           // is not Retro Launcher), matched as each
                           // window's path-and-id key (toywm's
                           // wm_app_key()).
                           //
                           // **IT TRAVELS ON THE CHANNEL, NOT THROUGH
                           // THE KERNEL** (userland/libs/base/uwmchan.h), and
                           // it is the one channel message with a reply.
                           // The compositor owns the window list, so it
                           // is the party that can answer; it learns
                           // which program a pid is from QUERY_PROCPATH.
                           // The kernel answered this for one stage,
                           // which is why it kept an identity per
                           // window at all -- see
                           // docs/design/winserver-ring3-design.md's stage 6a.
                           //
                           // The caller's own windows are skipped, or
                           // every single-instance app would refuse its
                           // own first window.
                           //
                           // SINGLE INSTANCE, and the reason it is the
                           // CLIENT that decides: a launcher launches
                           // (see base/uappreg.h's exec_path), because
                           // the desktop cannot know whether a second
                           // copy of a program is meaningful -- two
                           // Notepads editing two files are useful and
                           // two Task Managers are not. So a program
                           // that wants to be alone asks first, and
                           // exits quietly if the answer is yes. A
                           // program that says nothing keeps today's
                           // behaviour exactly.
                           //
                           // This is the named-mutex-plus-raise pattern
                           // every desktop ends up with (Windows'
                           // CreateMutex + SetForegroundWindow, GTK's
                           // GApplication uniqueness, Qt's
                           // QtSingleApplication) rather than anything
                           // novel -- the raise is the half that makes
                           // it feel correct instead of merely refusing
                           // to start.
                           //
                           // Addressed to an app id rather than to one
                           // of the caller's own windows, so like
                           // WIN_REQ_CLOSE_PID it skips the ownership
                           // lookup and is unprivileged. The worst a
                           // caller can do with it is raise a window
                           // the user can already click on.
                           //
                           // KNOWN GAP, and it is a real one: nothing
                           // serialises the ask against the create, so
                           // two copies launched in the same instant can
                           // both be told "nobody there" and both open.
                           // That needs the id to be CLAIMED by the ask
                           // rather than merely queried -- worth doing
                           // if it ever bites, and not worth the extra
                           // state until then, since every launch path
                           // here is a human clicking a menu.

#define WIN_REQ_FB_MAP     15 // No inputs. Maps the real linear
                           // framebuffer WRITABLE into the caller at
                           // WIN_FB_VADDR and fills in its geometry:
                           // a = width, b = height, c = pitch in
                           // BYTES, d = bits per pixel. On return
                           // `mods` = how many SCANOUT buffers were
                           // mapped (1, or 2 on a display that can
                           // flip), buffer i at WIN_FB_VADDR + i *
                           // WIN_FB_BUFFER_STRIDE, and `window` = the
                           // index of the BACK buffer -- the one to
                           // draw into next. With one buffer both are
                           // trivially 1 and 0, and the screen belongs
                           // to the session, not to a window.
                           //
                           // REFUSED unless the caller is the
                           // registered compositor (WIN_REQ_SET_
                           // COMPOSITOR). A grant tied to a role,
                           // revoked when the role is dropped or the
                           // process dies -- never a map any process
                           // may ask for, which is what its retired
                           // predecessor SYS_GUI_INIT was.
                           //
                           // The mapping is WRITE-COMBINING. Writes
                           // coalesce into burst transfers; reads are
                           // full uncached round trips, so a caller
                           // composites in its own back buffer and
                           // copies OUT to this, never reading it back.
                           //
                           // Mapping it does not make it visible on
                           // every adapter -- see WIN_REQ_FB_PRESENT.
// **17 IS RETIRED, NOT FREE.** It was WIN_REQ_EVENT_PUSH: the compositor
// asking the kernel to put an event on a client's queue, and a client
// asking for a WIN_EV_USER on its own. Both went with the per-process
// queue (stage 8, 2026-09-09): the compositor writes a client's events
// into the client's channel ring itself (base/uwmchan.h), and a worker
// thread wakes its own loop without the kernel (ui/uapp.h's
// uapp_post). Do not reuse the number.
#define WIN_REQ_EVENT_STATS 18 // The compositor's own queue depth. No
                           // inputs; on return:
                           //   a = events pending, b = events dropped,
                           //   c = the registered compositor's pid
                           //
                           // For `gui compositor`, which reports exactly
                           // these. Compositor only: it is the one queue
                           // there is.
// **20 IS RETIRED, NOT FREE.** It was WIN_REQ_MAP_WINDOW: the kernel
// mapping a client's pixels into the compositor at an address it carved
// per (pid, window). The compositor opens the buffer's NAME itself now
// and maps it wherever its own mmap puts it, so there is nothing to ask
// the kernel for -- and no kernel-held mapping to revoke, which is what
// retired the poison page with it. Retired 2026-09-08.
// **27 IS RETIRED, NOT FREE.** It was WIN_REQ_BUFFER: a client telling
// the server it had replaced one of its two buffers' objects at a new
// size, so the server would map the new one. A present carries its own
// geometry now (req_present() in toywm's wm_client.c), so there is no
// second record of a buffer's size to keep in step.
// **26 IS RETIRED, NOT FREE.** It was WIN_REQ_UNMAP_WINDOW, the release
// half of the pair above: the compositor's mapping held the frames of a
// destroyed window alive, so it had to tell the kernel when it was done
// with them. It munmaps its own mapping now, and the shm object's own
// reference count does the rest. Retired 2026-09-08.
// **WIN_REQ_TITLE, _HINTS AND _CURSOR ARE NOT CARRIED BY THE KERNEL.**
// They travel client -> compositor over a channel
// (userland/libs/base/uwmchan.h), keeping their numbers and their meanings --
// the protocol is TWP either way, and which carriage a message takes is
// exactly what this header says is expected to change.
//
// They moved because the kernel was STORING them. A payload does not fit
// in a 24-byte struct win_event, so the kernel kept the title, the hints
// and the cursor shape only to hand them back through
// WIN_REQ_WINDOW_INFO -- state it had no use for, held so that a
// compositor could ask a second time for something a client had already
// said.
// **19 IS RETIRED, NOT FREE.** It was WIN_REQ_WINDOW_INFO: a window's
// title, hints and geometry, read back by a compositor that had been
// told only that something changed. The title and the hints went to the
// channel with their payloads; the geometry was the last thing left, and
// its only caller was asking for a size WIN_EV_CLIENT_CREATED had
// already handed it. Retired 2026-09-08. A number reused here would
// land an old client's request on a different message, which is the
// same reason abi/syscall_abi.h keeps its own holes.
// **23 IS RETIRED, NOT FREE.** It was WIN_REQ_WINDOW_APPID: a window's
// application identity and app id, read back from the kernel by the
// compositor. The app id comes with the create now, and toywm interns the
// identity itself from the owner's spawn path, which only the kernel can
// say (identity_for_pid() in wm_client.c), so no program can name its way
// onto another's windows.
// FULLSCREEN, a window state beside maximized: the content area is the
// whole screen, no chrome, no taskbar, restored by the same request
// with a = 0 (or by the window closing). The compositor decides what
// else follows -- see WIN_REQ_FB_LEASE.
#define WIN_REQ_FULLSCREEN 31 // window = which; a = 1 on, 0 off

// A KMS-style LEASE of the framebuffer grant (docs/design/scanout-design.md):
// the compositor lends its WIN_REQ_FB_MAP scanouts to ONE client, which
// then draws into them at WIN_FB_VADDR and flips with WIN_REQ_FB_PRESENT
// itself -- direct scanout, no copy. a = the client's pid, or 0 to end
// the lease. On success the reply carries the grant's geometry as
// WIN_REQ_FB_MAP does (a, b, c, d = w, h, pitch, bpp; mods = scanout
// count; window = the buffer the LESSEE should draw into first). Ending
// the lease answers `window` = the buffer the COMPOSITOR should draw
// into next, since the lessee's flips moved it -- and LEAVES THE
// EX-LESSEE'S PAGES MAPPED, because it may be mid-frame into them; the
// compositor asks for them to come off with a = that pid, b = 1, once
// the client has presented from its own buffer again (the DOOM crash
// this exists for: a store into a page unmapped 20 ms earlier).
// Compositor only; while a lease stands the compositor's own
// FB_PRESENT is refused. A lessee that dies ends its lease and the
// display is flipped back to the compositor's front buffer.
#define WIN_REQ_FB_LEASE   32

#define WIN_REQ_FB_PRESENT 16 // a, b, c, d: x, y, w, h of the region
                           // just written. Publishes it. On a display
                           // with two scanouts this FLIPS to the buffer
                           // the caller was told to draw into and
                           // returns the NEW back index in `window`;
                           // the caller must then treat that buffer's
                           // contents as two frames old (Wayland's
                           // buffer_age) and repaint the union of the
                           // last two frames' damage into it.
                           //
                           // Required, not advisory, and not something
                           // a client may skip after checking the
                           // driver: a display_driver may declare
                           // DISPLAY_CAP_NEEDS_FLUSH (vmsvga does), and
                           // on one of those the adapter shows NOTHING
                           // until told which region changed. On a
                           // continuously-scanned adapter the kernel's
                           // display_flush() is already a no-op, so one
                           // code path serves both and the flush path
                           // stays exercised rather than becoming
                           // reachable on one driver only.
                           //
                           // A rect rather than the whole screen
                           // because that is what the caller knows and
                           // what the adapter wants; a rect outside the
                           // screen is clamped, and an empty one is a
                           // legal no-op rather than an error.
// --- the cursor a client wants under the pointer -----------------------
//
// The client NAMES a shape, the compositor draws it: Wayland's
// cursor-shape-v1, Win32's SetCursor.
//
// THE RESIZE SHAPES ARE THE FRAME'S *AND* A CLIENT'S. They were the
// frame's alone until a client had a divider of its own to drag
// (ui/uui_splitter.h); the compositor still wins wherever the two
// overlap, because a window edge is geometry it owns.
#define WIN_CURSOR_DEFAULT  0
#define WIN_CURSOR_TEXT     1 // I-beam: an insertion point lives here
#define WIN_CURSOR_WAIT     2 // busy: this window is working, wait for it
#define WIN_CURSOR_RESIZE_H 3 // a divider that moves left/right
#define WIN_CURSOR_RESIZE_V 4 // a divider that moves up/down
#define WIN_CURSOR_HAND     5 // a link: cursor-shape-v1's `pointer`
#define WIN_CURSOR_MOVE     6 // this thing moves where you drag it
#define WIN_CURSOR_NOT_ALLOWED 7 // a drop or action is refused here
#define WIN_CURSOR_CROSSHAIR 8 // a point or region is picked here
#define WIN_CURSOR_GRAB     9 // a drag here pans the view: an open hand
#define WIN_CURSOR_GRABBING 10 // ...and that drag is under way: a closed one
#define WIN_CURSOR_NONE     11 // no pointer: the app draws its own (Paint's brush outline) --
                               // Wayland's set_cursor with no surface
#define WIN_CURSOR_RESIZE_NWSE 12 // a corner dragged along \ (top-left, bottom-right)
#define WIN_CURSOR_RESIZE_NESW 13 // ...and along / (top-right, bottom-left)
#define WIN_CURSOR_COUNT    14

// THE CLIPBOARD IS NOT HERE ANY MORE. It was a buffer in
// kernel/proc/win_server.c reached by SYS_WIN_CLIP, holding untrusted
// user data and a piece of desktop policy in ring 0. It is a named
// shared-memory object owned by /bin/clipboardd now, so it is a
// userland<->userland contract and lives in userland/libs/base/uclip_page.h,
// which records why. Request numbers 26 and 27 are left dead.

#define WIN_REQ_FB_CURSOR  25 // COMPOSITOR ONLY. The hardware cursor
                           // plane (virtio-gpu's cursorq, vmsvga's
                           // FIFO cursor). a: a WIN_FB_CURSOR_* op.
                           // DEFINE: the sprite's pixels are straight
                           // ARGB, b/c = user pointer low/high 32 bits
                           // (the request fields are int32_t and a
                           // ring-3 address is not), d packs the
                           // geometry as (w<<24)|(h<<16)|(hotx<<8)|hoty
                           // -- each fits in 8 bits because the plane
                           // is 64x64. QUERY returns 1 when a plane
                           // exists; HIDE/SHOW flip it, and SHOW also
                           // ARMS the kernel to move the plane from
                           // win_input.c on every pointer event -- the
                           // zero-syscall path that makes motion cost
                           // the compositor nothing at all.
#define WIN_FB_CURSOR_HIDE   0
#define WIN_FB_CURSOR_SHOW   1
#define WIN_FB_CURSOR_DEFINE 2
#define WIN_FB_CURSOR_QUERY  3

// THE CLIENT IS DRAGGING (its toolkit's drag session started, and the
// drag slot holds what). The compositor then offers it to the window
// under the pointer once the pointer leaves this one, and to the
// desktop. a: the item count. DRAG_END says it is over (dropped in its
// own window, or cancelled); a release ends it too.
#define WIN_REQ_DRAG_START 29
#define WIN_REQ_DRAG_END   30
// WHAT A RELEASE HERE WOULD DO, from the window the pointer is over (the
// source included): a: 1 a widget would take the drop, 0 none would;
// b: 1 it would copy, 0 move; `text`: where it would go ("Pictures"),
// empty when the widget names nothing. Sent when it CHANGES, so the
// compositor's drag image can say "Move to Pictures" -- what Wayland's
// wl_data_offer.accept and a Windows drop target's effect tell theirs.
#define WIN_REQ_DRAG_FEEDBACK 50
#define WIN_REQ_CURSOR     24 // `window`: which one; a: a WIN_CURSOR_*.
                           // Honoured only inside that window's content
                           // area, so a client that never resets cannot
                           // strand a shape elsewhere.
                           //
                           // Set per MOTION, not once: a window is not
                           // uniformly one thing. Idempotent, and
                           // uapp_set_cursor() drops the no-op rather
                           // than sending one per mouse move. An unknown
                           // shape is refused, not clamped. a >=
                           // WIN_CURSOR_IMAGE_BASE names one of the
                           // client's own images (below); one it never
                           // defined shows the arrow.

// --- a client's own cursor IMAGE ----------------------------------------
//
// Wayland's wl_pointer.set_cursor, a buffer and a hotspot, plus what
// Windows' AND/XOR cursors have and neither Wayland nor X11 can say: an
// INVERTING pixel, the screen under it turned to its complement. A Win16
// program's crosshair is drawn that way, so it shows on any colour.
//
// The client writes the image into a shm object named
// WIN_CURSOR_NAME_FMT (pid, id), grants it to the compositor and sends
// WIN_REQ_CURSOR_IMAGE, which REPLIES once the compositor has COPIED the
// pixels: the client then unlinks the object. A round trip per
// definition rather than an object per image, because the kernel's shm
// table is shared by everything (kernel/mm/shm.c). Defining an id again
// replaces it; a client's images go when it does.
#define WIN_REQ_CURSOR_IMAGE 46 // a: the id (0 .. WIN_CURSOR_IMAGE_IDS-1).
                           // REPLIES a = 0, or -1: refused (no object, a
                           // bad size, out of memory).
#define WIN_CURSOR_IMAGE_BASE 0x100   // WIN_REQ_CURSOR's a for image 0
#define WIN_CURSOR_IMAGE(id)  (WIN_CURSOR_IMAGE_BASE + (id))
#define WIN_CURSOR_IMAGE_IDS  0x1000
#define WIN_CURSOR_IMAGE_MAX  128     // a side, in pixels: a 32x32 cursor at 4x
#define WIN_CURSOR_NAME_FMT "wcur.%d.%d"  // owner pid, image id

// The object: this header, then w*h straight-alpha ARGB pixels, then
// w*h bytes, nonzero where the pixel INVERTS what is under it (drawn
// after the ARGB, which is transparent there in a Windows cursor).
struct win_cursor_image {
    uint16_t w, h;          // 1 .. WIN_CURSOR_IMAGE_MAX
    uint16_t hot_x, hot_y;  // inside w x h
};
#define WIN_CURSOR_IMAGE_BYTES(w, h) \
    (sizeof(struct win_cursor_image) + (uint64_t)(w) * (uint64_t)(h) * 5)
#define WIN_REQ_ACTIVATE_OWN 40 // `window`: one of the CALLER'S OWN windows.
                           // "I refused the close you just sent this
                           // window -- I am asking something in it --
                           // bring it forward so it is seen." No reply:
                           // ONE-WAY, so a compositor that predates it
                           // (toywm still running while System Update
                           // has replaced libui) drops it as unknown
                           // and nobody waits.
                           //
                           // GRANTED IN ANSWER TO A CLOSE: the window
                           // must have been sent a SINGLE close (the X,
                           // Alt+F4, the window menu, the taskbar -- not
                           // Close all, the Leave page or End Task, which
                           // raise nothing) within the last few seconds,
                           // and once per close. OR WHILE THE CALLER HAS
                           // THE FOCUS: it moves the focus among its own
                           // windows (w16's ShowWindow, SetActiveWindow).
                           // A client in the background cannot raise
                           // itself: its button lights instead.

#define WIN_REQ_TIMER      14 // `window`: which one; a: the repeat
                           // interval in MILLISECONDS, or 0 to cancel.
                           // Delivers WIN_EV_TIMER every `a` ms until
                           // cancelled or the window closes.
                           //
                           // Milliseconds, not ticks, because the tick
                           // rate is the kernel's business and a client
                           // asking to be woken "every 500ms" should
                           // not have to know it is 100Hz today. The
                           // server rounds to whole ticks and to a
                           // minimum of one, so an interval faster than
                           // the timer resolution becomes "every tick"
                           // rather than an error -- the same
                           // clamp-don't-refuse rule the resize path
                           // follows.
                           //
                           // A DEADLINE, not a queue: if the client is
                           // slow the timer does not accumulate a debt
                           // of missed firings, it simply fires again
                           // once the next interval is due. A client
                           // that cannot keep up should not be punished
                           // with a backlog it will never drain -- the
                           // same reasoning as the event queue dropping
                           // the OLDEST rather than the newest.

// 10, 11, 21, 22 -- WIN_REQ_DEBUG_CMD/MORE/TAKE/REPLY, and the whole
// diagnostic channel that rode them, RETIRED 2026-09-09 with
// SYS_WIN_DEBUG. It is the diagnostic REGISTRY now (abi/diag_abi.h), and
// it is not window protocol: the compositor is one provider named `gui`
// among several, and a service with no window answers the same way. The
// numbers are retired rather than reused.

// --- window behaviour hints (WIN_REQ_HINTS's `a`) ---------------------
#define WIN_HINT_RESIZABLE 0x01 // the user may resize this window
// This client draws WRITE-ONLY and may be handed the display's own
// scanouts while fullscreen (WIN_REQ_FB_LEASE below). Those buffers are
// write-combining memory, where a read costs a bus round trip, so a
// widget app that blends must not say this; a game or a video decoder
// that only stores pixels should.
#define WIN_HINT_SCANOUT   0x04 // (0x02 is uapp's SINGLE_INSTANCE, sent as-is)
// This window wants WIN_EV_KEY_PHYS as well as the translated keys. OPT-IN
// because every key would otherwise cost every client a second event it
// never reads.
#define WIN_HINT_PHYS_KEYS 0x08
// The client draws its OWN frame -- xdg-decoration's client-side mode: the
// server draws no title bar, border or rounded corners, the content is the
// whole window, and the client starts moves and resizes itself with
// WIN_REQ_MOVE_START. The taskbar button, focus and Alt+F4 stay the server's;
// Alt+Space is the client's, to open the window menu its own frame draws.
#define WIN_HINT_NO_DECOR  0x10
// A window with nothing to stand beside -- a question asked at boot, before
// anything else is open: placed in the middle of the work area instead
// of the cascade, before its first frame (Mutter's and KWin's placement
// of a parentless dialog).
#define WIN_HINT_CENTRED   0x20
// The window casts NO SHADOW: it stands for a window lying flat on a screen
// the client draws itself -- w16's Windows 3.1 windows and dialogs over its
// main window, which 3.1 drew unshadowed. macOS's NSWindow.hasShadow; Win32
// makes the drop shadow opt-in instead (CS_DROPSHADOW).
#define WIN_HINT_NO_SHADOW 0x40
// A FIXED-SIZE window the person may still put fullscreen from its window
// menu: it draws its own picture into whatever size the screen is (a DOS
// program's). A resizable window is offered fullscreen without it.
#define WIN_HINT_FULLSCREEN 0x80

// `window`: which one; a: 0 to MOVE it, else WIN_EDGE_* bits to RESIZE it
// from those edges -- xdg_toplevel.move/.resize. Honoured only while a
// button is held on that window (a press the client is answering), and
// the server then runs the drag as if its own frame had been pressed.
// a: WIN_KBD_MOVE or WIN_KBD_SIZE instead starts the KEYBOARD move or
// size its window menu's Move and Size start (Alt+F7, Alt+F8: arrows,
// Enter, Esc), for a client whose own control menu offers them; honoured
// for the focused window, no button needed. Wayland has no such request.
#define WIN_REQ_MOVE_START 43
#define WIN_EDGE_LEFT   0x1
#define WIN_EDGE_RIGHT  0x2
#define WIN_EDGE_TOP    0x4
#define WIN_EDGE_BOTTOM 0x8
#define WIN_KBD_MOVE    0x10
#define WIN_KBD_SIZE    0x20

// `window`: one of the caller's toplevels; a: a WIN_STATE_* --
// xdg_toplevel.set_minimized / set_maximized / unset_maximized, for a
// client whose own buttons ask (WIN_HINT_NO_DECOR). A maximize or a
// restore arrives as the usual WIN_EV_RESIZE proposal, its mods saying
// which; a minimize is the server's to undo, from the taskbar. A window
// that is not resizable is never maximized. ABOVE/NOT_ABOVE is Always on
// Top (X11's _NET_WM_STATE_ABOVE, Win32's HWND_TOPMOST), which the user
// can also change from the window menu -- the client is not told. No reply.
#define WIN_REQ_WINDOW_STATE 44
#define WIN_STATE_MINIMIZE  1
#define WIN_STATE_MAXIMIZE  2
#define WIN_STATE_RESTORE   3   // un-maximize
#define WIN_STATE_ABOVE     4
#define WIN_STATE_NOT_ABOVE 5

// `window`: one of the caller's toplevels; a, b: a point in its content.
// The pointer is put there -- Win32's SetCursorPos, for a Win16 program's
// keyboard play -- ONLY while that window has the focus and the point is
// inside it, so a client can move the pointer within itself and nowhere
// else (Wayland gives no warp at all, only a hint while the pointer is
// locked). No reply; the client hears the motion as usual.
#define WIN_REQ_SET_POINTER 45

// A POINTER LOCK: `window`, one of the caller's; a = 1 to lock, 0 to let
// go. Wayland's pointer-constraints lock with relative-pointer beside it
// (zwp_locked_pointer_v1, zwp_relative_pointer_v1), for a game that
// steers by motion rather than by position. WHILE THE WINDOW HAS THE
// FOCUS the pointer stays where it is -- put at the content's centre
// first if it was outside -- and the window hears WIN_EV_MOUSE_REL for
// every movement, never a WIN_EV_MOUSE_MOVE; buttons and the wheel arrive
// as usual. Focus going anywhere else, or one of the compositor's own
// overlays opening (Alt+Tab, Super's Start menu, a flyout, the Leave page),
// SUSPENDS it with the pointer free, and their going resumes it: the lock
// is the window's until it lets go or closes.
// No reply. The client hides its own cursor (WIN_REQ_CURSOR).
#define WIN_REQ_POINTER_LOCK 55
// `window`: the locked window; a, b: relative motion in screen pixels.
#define WIN_EV_MOUSE_REL 51

// --- popup surfaces (WIN_REQ_POPUP) ------------------------------------
//
// A POPUP IS A SECOND SURFACE OF THE SAME CLIENT, anchored to a rect of
// one of its windows and composited above it -- xdg_popup with an
// xdg_positioner, Win32's #32768 menu HWND. It has no chrome, no taskbar
// button and no saved geometry, and the COMPOSITOR places it: the client
// says where the anchor is in its PARENT's content coordinates and which
// side it prefers, and the reply says where the popup landed, in the
// same coordinates. A client never learns its own screen position.
//
// The adjustment is fixed -- flip to the other side when the preferred
// one does not fit, then slide along the other axis, then clamp -- which
// is the vocabulary every menu here already resolved against its own
// window (ui/uui_menubar.c).
//
// THE GRAB IS THE COMPOSITOR'S, AND IT IS OPT-IN. While a client has a
// GRABBING popup up, a press inside one of its popups is delivered
// there; a press inside another of that client's windows is delivered
// normally (the client decides, as GTK does under a Wayland grab); a
// press anywhere else dismisses every popup of that client with
// WIN_EV_POPUP_DONE and is CONSUMED. Motion reaches only that client's
// surfaces meanwhile.
//
// A popup WITHOUT WIN_POPUP_GRAB takes none of that: input routes as if
// it were not there, and only its client dismisses it. That is what a
// TOOLTIP is, and it is why the grab is a flag rather than a property of
// being a popup -- Wayland learned the same thing, where the surface
// comes from `xdg_surface.get_popup` and the grab is a SEPARATE
// `xdg_popup.grab` request a menu makes and a tooltip does not. A
// tooltip that grabbed would steal hover from every other window and
// vanish on the next click.
#define WIN_REQ_POPUP 28 // `window`: the slot the client PROPOSES for the
                          // popup, its buffers already named after it (as
                          // CREATE); a/b: w/h; c: the PARENT slot; `pos`
                          // (base/uwmchan.h): the positioner below. REPLIES
                          // a = the granted slot or -1, b/c = the popup's
                          // x/y relative to the parent's content origin.

struct win_popup_pos {
    int32_t  ax, ay, aw, ah;  // the anchor rect, in the PARENT's content coords
    uint32_t gravity;         // WIN_POPUP_*
    uint32_t flags;           // WIN_POPUP_GRAB | _GLASS | _CONTROL | _NO_DECOR; every other bit must be 0
};
#define WIN_POPUP_BELOW 0 // left edges aligned, below the anchor; flips above
#define WIN_POPUP_RIGHT 1 // top edges aligned, right of the anchor; flips left
#define WIN_POPUP_GRAB  0x01u // this popup takes the pointer (a menu, not a tooltip)
// GLASS: a pixel of this popup with any top-byte bit set (WIN_GLASS_PX)
// is not drawn as itself -- the compositor shows its translucent glass
// there, tinted the pixel's low 24 bits, at the opacity and in the style
// the desktop's transparency settings say. With them off it shows the
// tint, so a client marks its ground without asking whether glass is on.
// KDE's blur protocol and Wayland's background-effect are the shape: the
// client names the region, the compositor owns the effect.
#define WIN_POPUP_GLASS 0x02u
#define WIN_GLASS_PX    0xFF000000u
// A CONTROL'S OWN LIST (a dropdown's), not a menu: the compositor cuts
// its corners at the Controls radius, like the box it drops from, rather
// than at the menus' (ui/utheme.h's desktop.corners groups).
#define WIN_POPUP_CONTROL 0x04u
// THE CLIENT DRAWS ITS WHOLE LOOK, edge and shadow included: the
// compositor cuts no corners and casts no shadow (w16's Windows 3.1
// menus, square and hard-shadowed) -- WIN_HINT_NO_DECOR's popup twin.
#define WIN_POPUP_NO_DECOR 0x08u

// --- dialog windows (WIN_REQ_DIALOG) -----------------------------------
//
// A DIALOG IS A SECOND TOPLEVEL OF THE SAME CLIENT: chrome, a title, a
// close button, dragged and stacked like any other window -- but OWNED
// by one of its client's windows, centred on it, always above it, and
// carrying no taskbar button of its own. Win32's owned dialog (an owner
// HWND, disabled while a modal is up, no taskbar button), xdg_toplevel's
// set_parent plus a portal's modal flag, X11's WM_TRANSIENT_FOR.
//
// **THIS IS NOT A POPUP.** A popup has no chrome, cannot be moved, and
// is dismissed by the first press outside it -- right for a menu, wrong
// for anything a person types into: a filename half entered would
// vanish on a stray click. The two differ in every one of those, which
// is why this is a third surface kind and not a flag on that one.
//
// WITH WIN_DIALOG_MODAL the owner stops taking input: a press on it
// raises and focuses the dialog instead (KDE and Windows both do this),
// and its keys go nowhere. Without it the two windows are peers that
// merely stack together -- a find bar, a palette.
//
// The owner going away takes its dialogs with it. An OWNED dialog never
// owns a dialog: one level, which is all a modal chain can usefully be
// here. An unowned one may (below): it is that client's toplevel in all
// but name.
//
// AN UNOWNED DIALOG (WIN_DIALOG_NO_OWNER) is a client's window before it
// has a toplevel -- a 16-bit program's start-up message box: centred on
// the work area, a taskbar button of its own and never modal, Win32's
// unowned window and an xdg_toplevel with no parent.
#define WIN_REQ_DIALOG 33 // `window`: the slot the client PROPOSES for the
                           // dialog, its buffers already named after it (as
                           // CREATE); a/b: content w/h; `text`: the title;
                           // c: WIN_DIALOG_OWNER | WIN_DIALOG_FLAGS -- the
                           // owner's slot and the WIN_DIALOG_* bits share
                           // one field, since the message has three and the
                           // title takes the fourth.
                           // REPLIES a = the granted slot, or -1.
#define WIN_DIALOG_MODAL 0x01 // the owner takes no input while this is up
#define WIN_DIALOG_SHELL 0x02 // the Start menu's surface (below, the desktop shell): its shell alone
#define WIN_DIALOG_SHELL_CARD 0x04 // the tray cards' surface (below): its shell alone
#define WIN_DIALOG_SHELL_TOAST 0x08 // a pop-up's surface in the corner (below): its shell alone
#define WIN_DIALOG_SHELL_BAR 0x10 // the taskbar's surface (below): its shell alone
#define WIN_DIALOG_SHELL_DESK 0x20 // the desktop's icons (below): its shell alone
#define WIN_DIALOG_NO_OWNER 0xFFFFu // the owner field of an unowned dialog
#define WIN_DIALOG_C(owner, flags) ((int32_t)(((uint32_t)(owner) & 0xFFFFu) | \
                                              ((uint32_t)(flags) << 16)))
#define WIN_DIALOG_OWNER(c) ((uint32_t)(c) & 0xFFFFu)
#define WIN_DIALOG_FLAGS(c) ((uint32_t)(c) >> 16)

// A DIALOG PLACED BY ITS CLIENT, AND KEPT THERE: its content's top-left at
// an offset from its owner's content origin (an unowned one's, from the
// screen's), held as the owner moves -- a wl_subsurface's offset, Mutter's
// attached dialogs. A 16-bit Windows program places its popups in a
// 640x480 "screen" that is its own window here. Dragged by the person, it
// stays attached at the new offset and the client hears WIN_EV_DIALOG_PLACED.
// Not clamped to the screen: it goes where its owner goes.
#define WIN_REQ_DIALOG_PLACE 51 // `window`: the dialog; a, b: the offset
#define WIN_EV_DIALOG_PLACED 48 // `window`: the dialog; a, b: its new offset

// --- capturing the screen (WIN_REQ_SCREENSHOT) -------------------------
//
// THE COMPOSITOR COPIES PIXELS; THE CLIENT ENCODES THEM. A screenshot
// program creates a shared-memory object, grants it to the compositor,
// and asks for a rectangle to be copied into it -- then writes whatever
// file format it likes without the compositor knowing that image formats
// exist. That is wlr-screencopy-v1's shape, and KWin's ScreenShot2 (an
// fd rather than a name, the same idea); the alternative, a path on this
// message, does not fit -- a channel slot is 64 bytes and FS_PATH_MAX is
// 64 on its own.
//
// **THIS IS NOT XGetImage.** Under X11 any client can read the root
// window, which is now regarded as a hole; Wayland forbids it outright
// and routes a capture through the compositor precisely so there is one
// place to put a policy. The policy: a capture is the PERSON'S own
// processes', root's, or the `remoted` account's (a remote desktop
// session); anyone else gets -EPERM. The compositor runs as the person,
// so "the person's" is its own euid.
//
// Two refusals matter and both are silent failures if ignored:
//
//   * **While a fullscreen client holds a scanout lease the compositor
//     draws nothing** (WIN_REQ_FB_LEASE), so its back buffer holds a
//     frame from before the lease. Capturing it would save a stale
//     picture with nothing to say so. -EBUSY.
//   * **The pointer is not in the back buffer** when it rides the
//     hardware cursor plane. WIN_SHOT_POINTER draws it into the COPY,
//     which is why "include the pointer" is a request flag rather than
//     something the client could do afterwards.
#define WIN_REQ_SCREENSHOT 34 // a: WIN_SHOT_* mode. b: flags.
                           // c: the client's buffer capacity IN PIXELS
                           //    -- the compositor refuses rather than
                           //    writing past what the client allocated,
                           //    since it cannot ask an shm object its
                           //    size.
                           // `shot`: the rect, for REGION only.
                           // REPLIES a = 0, or a negative errno; `shot`
                           // = the rect actually captured, in SCREEN
                           // coordinates, which is how a WINDOW capture
                           // reports what it found.

#define WIN_SHOT_SCREEN 0  // the whole screen; the rect is ignored
#define WIN_SHOT_WINDOW 1  // the topmost window that is NOT the caller's
                           // -- deliberately not "the focused window",
                           // because a screenshot tool asking is itself
                           // focused. Chrome included, as Alt+PrtScn and
                           // GNOME's window capture both do.
#define WIN_SHOT_REGION 2  // `shot`, clamped to the screen
#define WIN_SHOT_WINDOW_AT 3 // the window under the POINT in `shot.x`,
                           // `shot.y` -- for a tool that lets you point
                           // at one. Same skip-the-caller rule as
                           // WIN_SHOT_WINDOW, so a picker never offers
                           // its own overlay as the target.

#define WIN_SHOT_POINTER 0x1 // draw the cursor into the copy
#define WIN_SHOT_SHADOW  0x8 // WINDOW and WINDOW_AT: grow the rect by the
                           // window's shadow, when shadows are on -- the
                           // compositor owns how far one reaches

// A CLIENT ASKING THE COMPOSITOR TO STOP EATING GLOBAL SHORTCUTS while
// it has the focus. `window`: which one. `a`: 1 to inhibit, 0 to release.
//
// **TWO CALLERS, BOTH OF WHICH MUST RECEIVE THE KEYS THEMSELVES.** System
// Settings' capture control has to receive Super+E as a keystroke, or
// the compositor launches a file manager with the very combination it
// is recording; and DOOM, while a level is played, needs Alt+Space as
// strafe + use rather than the window menu. Wayland has exactly this and
// calls it `zwp_keyboard_shortcuts_inhibit_v1`; KDE and GNOME both
// implement it for their own shortcut editors and for remote-desktop,
// VM and game windows. Alt+Space and Super are inhibited with the rest.
//
// **IT IS SCOPED TO THE FOCUSED WINDOW AND RELEASED AUTOMATICALLY.** The
// compositor drops it when that window loses the focus or goes away, so
// a client that crashes mid-capture cannot leave the desktop with no
// shortcuts -- which is the failure this would otherwise invite, and the
// reason Wayland ties the inhibitor to a surface rather than to a
// client.
//
// **ALT+F4 IS DELIBERATELY NOT INHIBITED.** It stays the break
// combination, so a window holding the inhibitor can always be closed;
// the cost is that Alt+F4 itself cannot be recorded by capture, which is
// the trade every compositor makes for having an escape hatch at all.
#define WIN_REQ_WARP_POINTER 36 // COMPOSITOR ONLY. a, b: where to put the
                           // pointer, clamped to its bounds. The next
                           // relative report from a device carries on
                           // from there -- X11's XWarpPointer, which is
                           // server-side for the same reason.
                           //
                           // Here rather than in a syscall of its own
                           // because the compositor owns pointer policy
                           // and already speaks this channel; and here
                           // rather than at the compositor's event loop
                           // because an INJECTED position lasts one
                           // iteration (the next pass reads the driver
                           // again), which is right for a click and
                           // useless for a hover that has to survive a
                           // screen capture.
                           //
                           // A device reporting ABSOLUTE positions
                           // overwrites it with its next report.
#define WIN_REQ_INHIBIT_SHORTCUTS 35
#define WIN_REQ_RAW_MOTION 54   // COMPOSITOR ONLY. a: 1 HOLDS the pointer where
                                // it is and sends its relative motion as
                                // WIN_EV_RAW_REL instead; 0 lets it go -- on
                                // while a window's pointer lock is in force
                                // (WIN_REQ_POINTER_LOCK). An absolute device
                                // (a tablet) still moves it.
// --- the client's WIDGET MAP, for testing ----------------------------
//
// **THE COMPOSITOR CANNOT KNOW WHAT IS INSIDE A WINDOW.** A client
// hands over pixels; its buttons and lists are its own business. So
// `gui probe X Y` could name a window, a title bar and a resize edge,
// and then had nothing to say about the control actually under the
// pointer -- which is the thing a GUI test wants.
//
// X11 gets this free because a widget IS a window and XQueryTree walks
// them. Wayland cannot, and neither can this: the answer there is
// AT-SPI, where the CLIENT exports its own tree and something else
// reads it. That is the shape here, minus the bus -- the toolkit
// already has `uui_describe.h`, modelled on QAccessible/AT-SPI, where
// every widget reports its own bounds by name.
//
// RESET, N RECTS, COMMIT -- DOUBLE-BUFFERED, as Wayland's surface state
// is applied at wl_surface.commit: the compositor builds a PENDING map
// and swaps it in whole at the commit, so `gui widgets` never answers
// from a batch half received (it did, and a test read a three-widget
// map as the window's whole). Sent only when the map CHANGES, which is
// a resize or a layout swap -- not per frame. A dropped message (a full
// inbox) costs an out-of-date map until the next change, never a torn
// one; this is debug data, which is why it does not round-trip.
#define WIN_REQ_WIDGET_RESET 37 // `window`: whose PENDING map to start.
                           // a: WIN_WIDGET_BUFFERED -- a COMMIT ends the
                           // batch. 0 is a client older than the commit:
                           // its rects replace the map as they come, torn
                           // reads and all, rather than never showing.
#define WIN_WIDGET_BUFFERED 1
#define WIN_REQ_WIDGET     38 // `window`: whose. a, b: x, y. c: w and h
                           // packed, WIN_WIDGET_WH(). text: the name,
                           // from uui_item.name -- the app's own word
                           // for it, which is what a test already uses.
#define WIN_REQ_WIDGET_COMMIT 56 // `window`: whose. a: how many rects the
                           // batch sent. The pending map replaces the
                           // window's only when it holds exactly that
                           // many -- a batch that lost one is dropped.
// THE LEAVE PAGE'S RESTART, asked by a ROOT program for the person at the
// desktop -- logind's Reboot() going through the session, never past it:
// the compositor runs its own Restart, which asks every app to close (and
// stops if one says no) before init restarts the machine. a:
// WIN_LEAVE_*. ANSWERED: a = 0 begun, -EPERM a sender not root,
// -EINVAL an unknown a, -EBUSY the person already leaving (apps closing).
#define WIN_REQ_LEAVE         57
#define WIN_LEAVE_RESTART     1
// The same, then INITCTL_SOFT_RESTART: everything above the kernel
// restarts (System Update's Restart now, after a library update).
#define WIN_LEAVE_SOFT_RESTART 2
// The same, then only the compositor restarts, in the same session:
// System Update's Restart desktop, after an update replaced it.
#define WIN_LEAVE_DESKTOP     3

// THE TALLEST POPUP THE COMPOSITOR WILL PLACE whole: the work area's
// height, the screen less the taskbar's band and the margin it keeps --
// what a menu taller than that scrolls within (ui/uui_menubar.h).
// ANSWERED: a = that height in pixels; `pos`'s ax, ay, aw, ah = the whole
// rect on the screen. ASKED WITH a = 1, the rect a maximized window fills:
// no margin, and all of the screen under a taskbar that hides itself.
#define WIN_REQ_WORK_AREA     58
#define WIN_WIDGET_WH(w, h) (int32_t)(((w) << 16) | ((h) & 0xffff))
#define WIN_WIDGET_W(c)     (int)(((uint32_t)(c) >> 16) & 0xffff)
#define WIN_WIDGET_H(c)     (int)((uint32_t)(c) & 0xffff)
// A NOTICE ABOUT A FILE THE CLIENT MADE -- the toast in the corner
// GNOME and Windows put up after a screenshot: a thumbnail and Open /
// Copy / Show in folder, which the COMPOSITOR acts on, so the card
// outlives the client that asked for it (a screenshot tool quits at
// once). The path rides `text` in WIN_TITLE_LEN - 1 byte pieces:
// a: piece index | (pieces << 8), b: WIN_NOTICE_*, c: WIN_NOTICE_F_*.
// The card goes up when the last piece arrives, and THE LAST PIECE IS
// ANSWERED (a = 0): a client's ring dies with it, so one that sends and
// exits -- a screenshot tool -- must wait, or the notice is lost.
#define WIN_REQ_NOTICE     39
// A PROGRAM STARTED FOR A SANDBOXED CLIENT -- a desktop portal's shape (Flatpak's
// xdg-desktop-portal): the client may not spawn, the compositor may, and
// starts only what its policy allows. Today two cases: /bin/w16, the
// second Windows program a Win16 one starts (WinExec); and any one program,
// no arguments, for a ROOT client -- System Update reopening an app it
// restarted, as the person at the desktop rather than as root. The argument
// vector in WIN_TITLE_LEN - 1 byte pieces, a = the argument's index
// (< WIN_LAUNCH_ARGS) | WIN_LAUNCH_END for the last message, which is
// ANSWERED: a = the new pid, or a negative errno -- EPERM a program or
// a vector the policy refuses (argv[0] "/bin/w16", argv[1] "--",
// argv[2] an existing regular file), ENOENT no such file. An argument
// past WIN_LAUNCH_ARG_MAX is refused, not cut: a cut path names
// another file.
#define WIN_REQ_LAUNCH        52
// WHERE THE TEXT CARET IS, for what the compositor puts beside it -- the
// emoji picker (Super+period) opens under it. `window`: whose. a, b: the
// caret's rect's top-left, content-relative; c: WIN_WIDGET_WH(w, h), 0 for
// NO caret (focus left the text). Wayland's text-input-v3
// set_cursor_rectangle, sent by uapp when a frame moves the caret drawn by
// a uui_textbox or utext -- never per frame. Not answered; a lost one costs
// a picker placed by the window instead.
#define WIN_REQ_CARET_RECT    53
#define WIN_LAUNCH_END        0xFF
#define WIN_LAUNCH_ARGS       8
#define WIN_LAUNCH_ARG_MAX    512
// A NOTIFICATION -- one API for every program, a window or none
// (ui/unotify.h): freedesktop's Notify(app, replaces_id, icon, summary,
// body, actions, hints), carried as FIELDS in WIN_TITLE_LEN - 1 byte
// pieces, since a message is one 64-byte channel slot.
//   a: WIN_NOTIFY_FIELD_* | (piece << 8)   text: that piece of the field
//   the END field closes it: b = WIN_NOTIFY_URGENCY_* | WIN_NOTIFY_F_*,
//   c = the id it replaces (0: a new one). END IS ANSWERED: a = the id
//   (nonzero), 0 refused -- and a sender that exits at once must wait for
//   it, or its ring dies with the notification half-sent (WIN_REQ_NOTICE's
//   rule). Pieces of one field arrive in order; a field past its bound
//   is cut, never refused.
#define WIN_REQ_NOTIFY        48
#define WIN_NOTIFY_FIELD_APP     1   // a person's name for the sender, "Backup"
#define WIN_NOTIFY_FIELD_ICON    2   // an icon_cache name ("drive")
#define WIN_NOTIFY_FIELD_TITLE   3
#define WIN_NOTIFY_FIELD_BODY    4
#define WIN_NOTIFY_FIELD_ACTION  5   // + n: action n's label, n < WIN_NOTIFY_ACTIONS
#define WIN_NOTIFY_FIELD_END     15
#define WIN_NOTIFY_ACTIONS       3
#define WIN_NOTIFY_APP_MAX       32  // each field's bound, with its NUL
#define WIN_NOTIFY_ICON_MAX      32
#define WIN_NOTIFY_TITLE_MAX     96
#define WIN_NOTIFY_BODY_MAX      256
#define WIN_NOTIFY_ACTION_MAX    24
#define WIN_NOTIFY_URGENCY_LOW      0
#define WIN_NOTIFY_URGENCY_NORMAL   1
#define WIN_NOTIFY_URGENCY_CRITICAL 2   // shown under Do Not Disturb; stays until answered
#define WIN_NOTIFY_URGENCY_MASK     0x3
#define WIN_NOTIFY_F_TRANSIENT      0x10   // never kept in the history
// a: the id. Takes the card down and the history row with it -- the
// sender's own "this no longer applies".
#define WIN_REQ_NOTIFY_CLOSE  49
// TABS IN THE TITLE BAR -- Windows 11 Explorer's, DRAWN BY THE COMPOSITOR,
// which keeps the title bar it owns (moving, the buttons, the menu) as
// KWin's window tabs did. WIN_REQ_TABS: a = how many (0 = none, the
// title again), b = the active one; then one WIN_REQ_TAB each: a =
// index, b = its icon (WIN_TAB_ICON_*) and flags (WIN_TAB_F_*), text = its
// label (a long one in pieces, c: WIN_TEXT_PIECE). Clicks come back as
// WIN_EV_TAB. Tabs past the bar's room scroll to keep the active one in view.
#define WIN_REQ_TABS 41
#define WIN_REQ_TAB  42
#define WIN_TABS_LIMIT 4096   // a larger count is a broken client's: cut to this
#define WIN_TABS_MAX 8        // what the File Manager and the Browser open, each
#define WIN_TAB_ICON_FOLDER  0   // what every tab had before there was a choice
#define WIN_TAB_ICON_PAGE    1   // a web page
#define WIN_TAB_ICON_STOPPED 2   // a page whose process died (the browser's C3)
#define WIN_TAB_ICON_MASK    0xFF
#define WIN_TAB_F_MODIFIED   0x100   // unsaved: a dot where the close box is, until pointed at
#define WIN_NOTICE_SCREENSHOT 1   // "Screenshot saved", the image as its thumbnail
// SOMEBODY WANTS THE SCREEN: a remote desktop session asks the person at
// it (Allow / View only / Deny, "Always allow this address"). One piece,
// `text` = "<a.b.c.d> <PROTOCOL>". Only /bin/remoted may ask -- the
// compositor checks the asker's spawn path -- and the answer goes back
// to the asker as WIN_EV_REMOTE_ANSWER. Denied after WIN_REMOTE_ASK_S.
#define WIN_NOTICE_REMOTE     2
#define WIN_REMOTE_ASK_S      30
// THIS IS A LIVE SESSION, with "Install SaunaOS" -- what Fedora's and
// Ubuntu's live desktops say at login. `text` is unused. Only
// /bin/wm/system/installer may ask (the compositor checks the spawn
// path), and the action opens it.
#define WIN_NOTICE_LIVE       3
#define WIN_NOTICE_F_NO_ALWAYS 0x8 // a remote request with no "Always allow"
                                   // box: the machine asks every time
#define WIN_NOTICE_F_COPIED   0x1 // it is on the clipboard already: say so
#define WIN_NOTICE_F_NO_CARD  0x2 // put up no card (the tool's own choice)
#define WIN_NOTICE_F_FLASH    0x4 // flash the screen white (wm_flash.h)
#define WIN_NOTICE_PIECES_MAX 4   // so a path of up to 124 bytes

// What one window's map may hold. A window with more named widgets than
// this reports the first WIN_WIDGET_MAX; nothing breaks, the tail is
// simply not describable.
#define WIN_WIDGET_MAX 96
#define WIN_SHOT_PROBE   0x4 // ANSWER THE RECT AND COPY NOTHING. What a
                           // picker asks on every pointer move: it needs
                           // to know what it would get in order to draw
                           // an outline around it, and copying a screen
                           // per motion to find out would be absurd. No
                           // buffer is read, so `c` is ignored and a
                           // client that has not allocated one may ask.
#define WIN_SHOT_NO_SELF 0x2 // leave the ASKING client's own windows out.
                           // The compositor renders one frame without
                           // them, captures, and repaints -- so the
                           // window visibly goes away and comes back,
                           // which is what GNOME Screenshot and
                           // Spectacle do and for the same reason: a
                           // screenshot tool must not be in its own
                           // screenshot. A capture that does not ask
                           // gets the screen exactly as it stands.

// SHARING THE SCREEN: WHAT CHANGED, NOT THE WHOLE OF IT. A remote desktop
// server asks with this flag (SCREEN mode) and gets only what the
// compositor REPAINTED since its last such capture -- wlr-screencopy's
// copy_with_damage, XDamage's job for x11vnc. The first one a client
// makes is the whole screen; from then on the compositor keeps that
// client's damage and sends it WIN_EV_CAST when something new is
// repainted, so it waits instead of polling.
//
// **THE BUFFER IS A MIRROR OF THE SCREEN** under this flag -- `screen_w`
// pixels per row, each rect copied where it sits -- not the tight
// rectangle below, so what was copied before stays valid around what is
// copied now. REPLY: `damage` (WIN_DAMAGE_LIST, up to WIN_DAMAGE_MAX
// rects, n = 0 when nothing changed) instead of `shot`. Merged, so a rect
// may cover pixels that did not change: the client still compares.
//
// WIN_SHOT_POINTER asks for the pointer in the copy, and then a pointer
// move IS damage; without it the client is expected to draw the pointer
// itself (WIN_SHOT_CURSOR), and a move changes nothing it was sent.
//
// REQUEST `shot.w`/`shot.h`: the size the client's mirror is laid out
// for. When the screen is not that size any more (a mode change) nothing
// is copied -- a mirror at the wrong stride is garbage -- and the reply is
// WIN_SHOT_RESIZED with the new size in `shot.w`/`shot.h`; the client
// re-makes its buffer and asks again, and gets the whole screen. 0 skips
// the check.
#define WIN_SHOT_DAMAGE  0x10
#define WIN_SHOT_RESIZED 1   // a positive REPLY `a`, not an error
// With DAMAGE, for a client that draws the pointer itself: REPLY `b`/`c`
// is where the pointer's hotspot is (not `shot`, which shares its bytes
// with the reply's `damage`), and the client is
// sent WIN_CAST_POINTER when it moves -- RFB's PointerPos, the viewer
// shown where the machine's own mouse went.
#define WIN_SHOT_POINTER_POS 0x20
// THE SCANOUT, NOT THE BACK BUFFER: copy what the display is scanning
// out -- the buffer last presented -- and render nothing first. An
// ordinary capture renders a frame and copies the back buffer, so a fault
// in what reached the glass (a present that copied too small a damage
// box) is repaired by the very capture meant to show it. Slow (the
// scanouts are write-combining) and for diagnosis; NO_SELF is ignored, and
// a SOFTWARE pointer is in the copy as it was presented, POINTER or not.
#define WIN_SHOT_SCANOUT 0x40
#define WIN_SHOT_CURSOR  4  // a MODE: the pointer's current shape, tightly
                            // packed 0xAARRGGBB, `w` x `h`; REPLY shot.x/y
                            // is its hotspot. RFB's Cursor pseudo-encoding.

// The compositor to a client that has made a DAMAGE capture: something
// it has not been sent changed. a: WIN_CAST_* bits. Sent once per change
// of state -- not again until the client captures -- so a busy screen
// costs one event, not one per frame.
#define WIN_EV_CAST 44
// The person at the screen answered a WIN_NOTICE_REMOTE (or the card ran
// out of time: DENY). a: WIN_REMOTE_*; b: 1 = "always allow this address".
#define WIN_EV_REMOTE_ANSWER 45
#define WIN_REMOTE_DENY  0
#define WIN_REMOTE_VIEW  1
#define WIN_REMOTE_ALLOW 2
#define WIN_CAST_DAMAGE 0x1   // pixels: capture with WIN_SHOT_DAMAGE
#define WIN_CAST_CURSOR 0x2   // the pointer's shape: capture WIN_SHOT_CURSOR
#define WIN_CAST_POINTER 0x4  // where it is (WIN_SHOT_POINTER_POS): capture again
#define WIN_CAST_CLIPBOARD 0x8 // the clipboard changed: WIN_REQ_CLIPBOARD

// A SCREEN SHARER'S CLIPBOARD, through the compositor. A remote desktop
// session runs as `remoted`, and clipboardd serves its own account alone;
// the compositor is the person's process, so it reads and sets the
// person's clipboard on the session's behalf -- Wayland's data-control
// protocol (ext-data-control-v1), granted here by the capture rule above.
// TEXT ONLY, which is all a VNC viewer exchanges.
//
// The text travels in the caller's own object, WIN_CLIP_NAME_FMT, made
// and granted as the capture buffer is -- never the capture buffer,
// which a caster keeps as its mirror of the screen.
//   a: WIN_CLIP_SERIAL / _GET / _SET. b: SET's length in bytes.
//   c: the object's size in bytes.
// REPLIES a = GET's length (0: no text -- files, a picture, nothing),
// 0, or a negative errno: -EPERM for a caller the capture rule refuses,
// -ENOSPC for text longer than the object, -ENOENT with no object.
// b = the clipboard's serial after the call -- after a SET, the caller's
// own copy, which it skips rather than echoes. Any of the three answers
// a WIN_CAST_CLIPBOARD.
#define WIN_REQ_CLIPBOARD     59
#define WIN_CLIP_SERIAL       0
#define WIN_CLIP_GET          1
#define WIN_CLIP_SET          2
#define WIN_CLIP_NAME_FMT "clip.%d"   // the requesting pid

// A WINDOW'S PROGRESS ON ITS TASKBAR BUTTON -- Windows'
// ITaskbarList3::SetProgressState/SetProgressValue, per window as
// there. `window`: which; a: WIN_PROGRESS_*; b: per mille (0..1000,
// ignored for NONE and BUSY). The compositor draws a bar where the
// running pill sits; a grouped button shows its windows' mean and the
// worst state. Gone with the window. Not answered.
#define WIN_REQ_TASKBAR_PROGRESS 60
#define WIN_PROGRESS_NONE     0
#define WIN_PROGRESS_NORMAL   1
#define WIN_PROGRESS_PAUSED   2
#define WIN_PROGRESS_ERROR    3
#define WIN_PROGRESS_BUSY     4   // working, no fraction known: a sweep
// A COUNT ON THE BUTTON -- Unity's LauncherEntry `count`, per window.
// `window`: which; a: the count, 0 for none (9+ is drawn past 9). It
// takes the corner a group's window count uses. Not answered.
#define WIN_REQ_TASKBAR_BADGE    61
// A WINDOW ASKS FOR ATTENTION -- Win32's FlashWindowEx, X11's urgency
// hint, xdg-activation's demands-attention. `window`: which; a: 1 to ask,
// 0 to withdraw. Its taskbar button lights (an owned dialog lights its
// owner's), and an auto-hidden taskbar comes out, until the window gets
// the focus, which ends it; a window that has the focus is not marked.
// The compositor marks a new window itself when it does not let it take
// the focus (focus stealing prevention). Not answered.
#define WIN_REQ_ATTENTION        62

// --- desklets (docs/design/desklets-design.md) --------------------------
//
// A DESKLET IS A WIDGET ON THE DESKTOP -- a clock, a note -- drawn by the
// desklet host, /bin/wm/system/desklets: a toplevel in a layer of its own over
// the desktop's icons and beneath every window, with no frame, shadow,
// taskbar button or Alt+Tab entry, placed by its client (wlr-layer-shell's
// bottom layer; KDE's plasmashell). `window`: one of the caller's
// toplevels; c: WIN_DESKLET_*. Sent before its first frame -- or its button
// flashes on the taskbar -- and again to move it or change c. ONLY THE
// PROCESS THE COMPOSITOR SPAWNED FROM /bin/wm/system/desklets IS GRANTED IT;
// anyone else's is logged and ignored. Not answered.
//
// POSITIONS ARE THE CARD'S, not the window's: the window is bigger, with the
// card's shadow and edit mode's buttons round it. `card` (base/uwmchan.h):
// where the card is in the window; a, b: where the card goes on the screen.
// The card is kept on the screen, and the rest may hang off it (xdg-shell's
// set_window_geometry). A desklet the person DRAGS is moved by the
// compositor (WIN_REQ_MOVE_START, as any window drawing its own frame is),
// which tells its client where the card landed -- WIN_EV_DIALOG_PLACED, a, b
// -- when the drag ends, and at once when the request came too late for one.
//
// A DESKLET'S PIXELS ARE ARGB, straight alpha, 255 opaque: alpha 0 shows
// the scene beneath as it is, anything else is laid over it -- over it
// BLURRED with WIN_DESKLET_BLUR (KDE's blur protocol: the client draws
// the tint, the compositor owns the effect).
#define WIN_REQ_DESKLET 63
#define WIN_DESKLET_BLUR 0x1u
// Take effect with the window's NEXT FRAME (wl_surface.commit): the card has
// moved inside the window, and a place taken before the pixels that match it
// would show the card beside itself for a frame. The client must present one.
#define WIN_DESKLET_WITH_FRAME 0x2u
// Guide lines shown where the card now lines up with another, until it is
// placed without this: for the client's own resize. The compositor shows them
// for the drag it runs unasked.
#define WIN_DESKLET_GUIDES 0x4u
struct win_desklet_card {
    int32_t x, y, w, h;
};
// The compositor to the desklet host, window 0: add a desklet of the type
// whose id hashes to `mods` (FNV-1a, 32 bits: base/udesklet_file.h's
// udesklet_type_hash()), its corner at screen (a, b) -- the desktop's
// Add widget menu, which lists /usr/share/desklets. A hash rather than a
// position in that list, so a list read at two moments cannot pick the
// wrong type.
#define WIN_EV_DESKLET_ADD 54
// EDIT MODE -- KDE Plasma 6's: the desklets move, resize and show their
// strips only while it is on, so nothing on the desktop moves by
// accident. The compositor owns it (the desktop's Edit widgets row, Esc,
// adding a widget); the host is told (window 0, a: 1 on, 0 off) whenever
// it changes and when it starts, and may end it -- its strips' Done --
// with WIN_REQ_DESKLET_EDIT, a: 0 or 1, granted to the host alone.
#define WIN_EV_DESKLET_EDIT 55
#define WIN_REQ_DESKLET_EDIT 64
// THE HOST RUNS ONLY WHILE THERE IS A DESKLET. With none left, and no
// removal's Undo still open, it says so: a: how many WIN_EV_DESKLET_ADDs it
// has handled. The compositor answers with WIN_EV_DESKLET_QUIT, on which it
// exits, ONLY if that is every add it sent -- one that crossed the request
// keeps the host -- and sends no add after it: a later one is the next
// host's.
#define WIN_REQ_DESKLET_IDLE 65
#define WIN_EV_DESKLET_QUIT 56

// --- the desktop shell (docs/design/deskshell-design.md) ------------------
//
// THE START MENU IS A WINDOW OF /bin/wm/system/deskshell, which the
// compositor runs from sign-in (KDE's plasmashell). ONLY THAT PROCESS, as
// the compositor spawned it, is granted these; anyone else's is logged and
// ignored. None is answered.
//
// ITS SURFACE IS AN UNOWNED DIALOG CREATED WITH WIN_DIALOG_SHELL: no frame,
// hidden until an opening, then on top with the pointer and the keys until it
// ends -- a popup with no parent. A flag of the create and not a request after
// it, so that it is at no moment an ordinary window.
//
// The compositor to the shell, window 0: Start is asked for (a: 1) or is over
// (a: 0 -- a press outside, Super, another popup). b: the opening's serial.
// On 1 the shell lays its window out, says READY and presents: THE FRAME
// AFTER READY is the one shown, and nothing is before it. The compositor
// places it; the shell never learns where.
#define WIN_EV_SHELL_START    57
// The shell's half: a: WIN_SHELL_*, b: the serial it answers. One of an
// opening that is already over is ignored.
#define WIN_REQ_SHELL_START   68
#define WIN_SHELL_READY 1   // the next frame is this opening's
#define WIN_SHELL_DONE  2   // close it: a row was run, or Esc
// ITS GROUND, with READY (`ground`, base/uwmchan.h). A pixel of Start marked
// WIN_GLASS_PX is its ground: transparency on, the compositor paints that
// part -- Start's own glass, tinted `tint`, with `band` laid over the rect at
// `alpha` -- and the client's other pixels over it. Off, the mark's own colour.
// With `argb` nothing is marked: the pixels are straight ARGB over that ground,
// so a letter's edge blends with the glass itself and not with its tint.
struct win_shell_ground {
    int32_t  x, y, w, h;      // the band, in the window
    uint32_t tint, band, alpha;
    uint32_t argb;
    uint32_t flush;           // it touches the taskbar: a menu, not a card with a gap
};
// ABOUT AN APP'S ROW (`row`): a: WIN_SHELL_*; b: for TIP, 1 for the app's name
// and 0 for its description. The APP IS A HASH of its AppId (base/uappreg.h's
// gui_app_hash()), so what runs is the compositor's own entry and never a
// command line of the sender's; `row` is the rect in the window.
#define WIN_REQ_SHELL_ROW     69
#define WIN_SHELL_OPEN  1   // run it
#define WIN_SHELL_MENU  2   // its right-click menu, at the pointer
#define WIN_SHELL_TIP   3   // the pointer rests on it: a tooltip, after the delay
#define WIN_SHELL_UNTIP 4   // it does not
struct win_shell_row {
    int32_t  x, y, w, h;
    uint32_t app;
};
// What the footer's buttons ask for. a:
#define WIN_REQ_SHELL_ACT     70
#define WIN_SHELL_LOCK     1
#define WIN_SHELL_EXIT     2   // these three open the Leave page on it
#define WIN_SHELL_RESTART  3
#define WIN_SHELL_SHUTDOWN 4
// System Settings. a: WIN_SHELL_SETTING on the setting or page named, or _FIND
// with that in its find box; `text`, a piece of it, b: 1 on the last.
#define WIN_REQ_SHELL_SETTINGS 71
#define WIN_SHELL_SETTING 1
#define WIN_SHELL_FIND    2
// The compositor to the shell, window 0: what it lists has changed. a:
#define WIN_EV_SHELL_NEWS     58
#define WIN_SHELL_NEWS_APPS 1   // the application entries: read them again
#define WIN_SHELL_NEWS_PIN  2   // `mods`: an app's hash; b: 1 pinned now, 0 not
#define WIN_SHELL_NEWS_OSK  3   // b: the on-screen keyboard is up (1) or not (0)
#define WIN_SHELL_NEWS_NOTIFY 4 // the notification history changed: read it again
#define WIN_SHELL_NEWS_TOASTS 5 // the pop-ups in the corner changed: read them again
                                // (base/unotifyview.h); b: its serial
#define WIN_SHELL_NEWS_WINDOWS 6 // the window list changed, or is new to this shell:
                                 // read it again (base/uwinview.h); b: its serial,
                                 // mods: the object's generation, which names it
#define WIN_SHELL_NEWS_TBPINS 7 // the taskbar's pins changed (ustartstore.h): read them again
#define WIN_SHELL_NEWS_DESK 8   // b: WIN_DESK_*, what the desktop shows moved
#define WIN_SHELL_NEWS_LAUNCHER 9 // `mods`: an app's hash: put a launcher of it on the desktop
// WHAT MOVED, for only the compositor may watch a folder (SYS_FS_WATCH); a new
// shell is told all five. And, in every one, how things stand with the desklets.
#define WIN_DESK_FOLDER  0x01   // the Desktop folder
#define WIN_DESK_BIN     0x02   // the Recycle Bin
#define WIN_DESK_THUMBS  0x04   // the thumbnail cache
#define WIN_DESK_CONF    0x08   // a setting, or a file of them edited by hand
#define WIN_DESK_STATE   0x10   // the two below, which are always as they are now
#define WIN_DESK_EDITING 0x100  // the desklets are in edit mode
#define WIN_DESK_WIDGETS 0x200  // there is a desklet
// The footer's and the cards' other asks, beside WIN_REQ_SHELL_ACT's four:
#define WIN_SHELL_SCREENSHOT 5   // Screenshot
#define WIN_SHELL_OSK        6   // the on-screen keyboard, up or down
#define WIN_SHELL_TASKMGR    7   // Task Manager
#define WIN_SHELL_DISKS      8   // Disks
// ...and WIN_REQ_SHELL_SETTINGS's third: Files on the folder named.
#define WIN_SHELL_FILES   3

// --- the tray's cards (docs/design/deskshell-design.md, stage 3) ---------
//
// QUICK SETTINGS AND THE CARDS OVER THE TRAY are the shell's second surface,
// an unowned dialog created with WIN_DIALOG_SHELL_CARD: hidden until an
// opening, then on top with the pointer and the keys, as Start is. The tray's
// icons stay the compositor's; a click on one opens its card here.
//
// The compositor to the shell, window 0: a: the card to show (WIN_CARD_*), or
// 0 when it is over (a press outside, Esc, a second click, another popup);
// b: the opening's serial; mods: WIN_CARD_F_*. The shell answers with
// WIN_REQ_SHELL_CARD READY and presents, and THE FRAME AFTER READY is shown,
// docked at the tray's end of the strip -- placed again whenever its size
// changes. The shell never learns where, but for its reports:
#define WIN_EV_SHELL_CARD     59
#define WIN_CARD_QUICK      1
#define WIN_CARD_NETWORK    2
#define WIN_CARD_VOLUME     3
#define WIN_CARD_BRIGHTNESS 4
#define WIN_CARD_BATTERY    5
#define WIN_CARD_LAYOUT     6
#define WIN_CARD_REMOTE     7
#define WIN_CARD_DRIVES     8
#define WIN_CARD_CALENDAR   9   // the clock's: the calendar and the notifications
#define WIN_CARD_COUNT      10
#define WIN_CARD_F_ITSELF   0x1   // nobody asked: a stick arrived (it closes itself when left alone)
// a, b: the corner a card is docked at; mods: which way from it a card
// grows (WIN_CARD_GROWS_*; neither is up and to the left, a bottom taskbar's).
// A card w x h is at the corner less w (less h) on a side it does not grow
// to. Sent when it changes; only the shell's reports (`diag`) read it.
#define WIN_EV_SHELL_PLACED   60
#define WIN_CARD_GROWS_RIGHT 0x1   // a taskbar on the left
#define WIN_CARD_GROWS_DOWN  0x2   // a taskbar at the top
// The shell's half: a: WIN_SHELL_READY, WIN_SHELL_DONE or WIN_SHELL_SHOWS
// (Quick Settings turned to one of its pages: the click that closes it is on
// that card's icon too); b: the serial it answers; c: the card it shows now.
#define WIN_REQ_SHELL_CARD    72
#define WIN_SHELL_SHOWS 3
// THE NOTIFICATIONS ARE THE COMPOSITOR'S: it keeps the history and publishes
// it (base/unotifyview.h), and the clock's card asks for each change. a:
// WIN_SHELL_NOTE_*, b: a row's id (OPEN, FORGET) or the switch (DND: 1 on, 0
// off; DND_FOR: 0 an hour, 1 four, 2 until turned off -- and on). Honoured
// only while that card is up. OPEN does what the row is about and ends it.
#define WIN_REQ_SHELL_NOTIFY  73
#define WIN_SHELL_NOTE_OPEN    1
#define WIN_SHELL_NOTE_FORGET  2   // its x: gone, and a client's told CLOSED
#define WIN_SHELL_NOTE_CLEAR   3   // Clear all
#define WIN_SHELL_NOTE_DND     4
#define WIN_SHELL_NOTE_DND_FOR 5
// THE POP-UPS IN THE CORNER are the compositor's too -- which are up, their
// time, what each button does, and the clicks, hit-tested by it -- and the
// shell draws each on a surface of its own: an unowned dialog created with
// WIN_DIALOG_SHELL_TOAST, PASSIVE (no grab, no keys, never focused, input
// routed past it), hidden until it shows a card. Before a frame of one, the
// shell names the card it is (`window`; a: the card's id from the published
// view, 0 to hide it; b, c: its close box as x | y << 16 and w | h << 16,
// w 0 for none; `toast`: its four buttons, w 0 for none -- all in the
// surface). The compositor shows THE FRAME AFTER, stacked in the corner.
#define WIN_REQ_SHELL_TOAST   74
struct win_shell_toast {
    uint16_t r[4][4];   // x, y, w, h of each button
};

// --- a game in its own screen mode ----------------------------------------
//
// A WINDOW NAMES THE MODE ITS PICTURE IS MADE FOR, and the compositor BORROWS
// it while that window is fullscreen and in front -- ChangeDisplaySettings'
// CDS_FULLSCREEN, with the compositor in charge. Every other window stays as
// it is, told nothing, and the desktop's mode is back as soon as another
// window comes forward, the window leaves fullscreen, or it is gone. A mode
// the display does not take leaves the window scaled, as without this.
// window = which; a, b, c = w, h, hz (0: the display's pick), a = 0 for none;
// Only on an analog monitor whose modes can be set, or with
// WIN_SCREEN_MODE_ANY in c on any display.
#define WIN_REQ_SCREEN_MODE   76
#define WIN_SCREEN_MODE_ANY   0x10000

// The compositor's half: a, b, c = the mode to borrow, a = 0 to give the
// desktop's back. The kernel keeps the desktop's mode, so a compositor that
// died with one borrowed finds it back when it claims the role. No
// WIN_EV_SCREEN follows: WIN_REQ_FB_MAP again on every answer. Compositor
// only; -1 when the display refused.
#define WIN_REQ_FB_MODE       77

// --- the taskbar (docs/design/deskshell-design.md, stage 4) --------------
//
// THE WINDOW LIST IS THE COMPOSITOR'S: it keeps the windows and which the
// strip lists, publishes them (base/uwinview.h, WIN_SHELL_NEWS_WINDOWS), and
// does what the shell asks of one. a: WIN_SHELL_WIN_*; b: the window's
// open_seq, which names it -- one gone since is a no-op.
#define WIN_REQ_SHELL_WIN     75
#define WIN_SHELL_WIN_CLICK     1   // a click on its button: in front it minimizes, else it comes forward
#define WIN_SHELL_WIN_ACTIVATE  2   // forward and focused, minimized or not
#define WIN_SHELL_WIN_MINIMIZE  3
#define WIN_SHELL_WIN_CLOSE     4   // asked, as its close box asks
#define WIN_SHELL_WIN_CLOSE_APP 5   // Close all windows of its app
// Where its button is (`rect`, in the strip's band, its corner 0,0): what a
// minimize flies to, and what a drag-and-drop resting there raises. Sent in
// the strip's order whenever the layout moves one. c: WIN_RECT_*; a window
// the set leaves out has none.
#define WIN_SHELL_WIN_RECTS     6
#define WIN_RECT_FIRST  0x1   // the first of a set, which drops the one before
#define WIN_RECT_HIDDEN 0x2   // behind the overflow button: the rect is that button's
#define WIN_RECT_START  0x4   // b 0: the Start button's box, where Start opens from
// THE REST OF THE STRIP'S ASKS (the shell draws the strip, the compositor
// does what its buttons do). Every rect is in the band, as RECTS' are.
// A new window of an app: b its hash (a pin, as Start's OPEN), or with c 1
// window b's app (a middle click, as Shift+click).
#define WIN_SHELL_WIN_LAUNCH    7
// THE ORDER A DRAG MADE, one message a button in the strip's new order, c:
// WIN_ORDER_*. ORDER: b the window a button starts with (its lowest rank);
// PIN_ORDER: b a pin's app hash. The compositor ranks them on LAST.
#define WIN_SHELL_WIN_ORDER     8
#define WIN_SHELL_WIN_PIN_ORDER 9
#define WIN_ORDER_FIRST 0x1
#define WIN_ORDER_LAST  0x2
#define WIN_ORDER_GROUP 0x4   // the button stands for every window of b's app
// A MENU of the compositor's, c: WIN_BAR_MENU_*; b the window, the pin's app
// hash or 0; `rect` the button's, or the pointer (w, h 0) for one opened there.
#define WIN_SHELL_WIN_MENU      10
#define WIN_BAR_MENU_LIST     1   // a group's left click: its windows (Shift: a new one)
#define WIN_BAR_MENU_WINDOW   2   // a window's right click: its jump list
#define WIN_BAR_MENU_GROUP    3   // a group's right click: its app's jump list
#define WIN_BAR_MENU_PIN      4   // a pin's (b its hash) right click
#define WIN_BAR_MENU_OVERFLOW 5   // the windows behind the overflow button (RECTS' HIDDEN)
#define WIN_BAR_MENU_START    6   // the Start button's right click: the tools
#define WIN_BAR_MENU_STRIP    7   // the empty strip's right click: the taskbar's options
// A TOOLTIP after the compositor's delay, over `rect`: c: WIN_BAR_TIP_* | a
// count << 8. TITLE and GROUP are not shown while the peek shows b's windows.
#define WIN_SHELL_WIN_TIP       11
#define WIN_SHELL_WIN_UNTIP     12
#define WIN_BAR_TIP_TITLE    1   // window b's title
#define WIN_BAR_TIP_GROUP    2   // window b's app's name, and the count of its windows
#define WIN_BAR_TIP_PIN      3   // the app of hash b's name
#define WIN_BAR_TIP_OVERFLOW 4   // the count of windows behind the overflow button
// THE PEEK, the thumbnails of a button's windows from `rect`: b the button's
// window (0: none now), c: WIN_PEEK_*. The compositor draws it, after its delay.
#define WIN_SHELL_WIN_PEEK      13
#define WIN_PEEK_GROUP 0x1   // every window of b's app
#define WIN_PEEK_CLOSE 0x2   // shut at once (a press), not after the grace
// A press on the Start button: Start opens, or closes when it is up.
#define WIN_SHELL_WIN_START     14
// THE TRAY (step 5): the shell draws its items, the clock and the show-desktop
// strip from facts it reads itself; what a press on one does is the
// compositor's. A press on an item, b: WIN_TRAY_* -- a card's item opens its
// card, or closes it when that card (or a page it turned to) is the one up;
// the on-screen keyboard's toggles it; the show-desktop strip shows the
// desktop, or puts the windows back.
#define WIN_SHELL_WIN_TRAY      15
// Where each item is (`rect`, in the band, as RECTS' are), sent in the tray's
// order whenever its layout moves one: b: WIN_TRAY_*; c: WIN_RECT_FIRST starts a
// set. An item the set leaves out is not shown; one folded into Quick Settings'
// button has the button's rect. What the compositor anchors to an item -- a
// card, the on-screen keyboard, the layout switcher -- and what it reports.
#define WIN_SHELL_WIN_TRAY_RECTS 16
#define WIN_TRAY_ALL      0    // the tray's whole box, from its start to the strip's end
// 1 .. WIN_CARD_COUNT - 1: the item of that card (WIN_CARD_CALENDAR's is the clock)
#define WIN_TRAY_OSK      10   // the on-screen keyboard's
#define WIN_TRAY_SHOWDESK 11   // the show-desktop strip, as drawn (a press reaches the screen's corner)
#define WIN_TRAY_KEYS     12
// THE DESKTOP'S MENU: a desklet of the type of hash b (base/udesklet_file.h),
// its card's corner at the rect's x, y ON THE SCREEN; and edit mode, b: 1 on, 0
// off. Its applications are LAUNCH's.
#define WIN_SHELL_WIN_WIDGET      17
#define WIN_SHELL_WIN_WIDGET_EDIT 18
struct win_shell_rect {
    int32_t x, y, w, h;
};
// THE STRIP'S SURFACE, an unowned dialog created with WIN_DIALOG_SHELL_BAR at
// the shell's start: the compositor places it on the strip's band and sizes
// nothing -- the shell resizes it to what it is told here -- and paints the
// strip's ground under it. Its pixels are ARGB over that ground,
// alpha 0 the ground's (the shell draws twice, on black and on white,
// ugfx_unmix()). It TAKES THE POINTER, NEVER THE FOCUS: motion, presses, the
// wheel and the leave over it -- the whole band, the tray's end too -- come as
// to any window, but a press raises nothing and the window in front keeps its title
// bar lit (layer-shell's keyboard-interactivity none).
//
// The compositor to the shell, window 0, sent when any of it changes:
// a: the band's size, w | h << 16; b: its top-left on the screen, x | y << 16
// (each an int16_t: a strip slid off its edge lies partly off the screen);
// mods: the edge, WIN_BAR_* and the panel's insets in the band.
#define WIN_EV_SHELL_BAR      61
#define WIN_BAR_EDGE(m)       ((int)((m) & 0x3u))   // 0 bottom, 1 top, 2 left, 3 right
#define WIN_BAR_OUT           0x4u   // the strip is out, not slid away by auto-hide
#define WIN_BAR_DRAWN         0x8u   // the compositor shows this surface: draw it
// The floating panel's inset from the band's left, top, right and bottom edge
// (k 0..3), a gap the shell draws nothing in; 0 when the panel fills it.
#define WIN_BAR_INSET(m, k)   ((int)(((m) >> (4 + 7 * (k))) & 0x7Fu))
#define WIN_BAR_INSETS(l, t, r, b) \
    ((((uint32_t)(l) & 0x7Fu) << 4) | (((uint32_t)(t) & 0x7Fu) << 11) | \
     (((uint32_t)(r) & 0x7Fu) << 18) | (((uint32_t)(b) & 0x7Fu) << 25))
// THE COMPOSITOR'S HALF OF WHAT THE STRIP SHOWS, window 0, sent when any of it
// changes: a: the bar's thickness | the side strip's width << 16 (scaled, a
// drag's while its edge is dragged); b: 0; mods: WIN_STRIP_*. The whole band is
// the shell's, the tray, the clock and the show-desktop strip with it (step 5).
#define WIN_EV_SHELL_STRIP    62
#define WIN_STRIP_FLOAT    0x1   // `desktop.taskbar.float` is on (the band holds its gap)
#define WIN_STRIP_GLASS    0x2   // the ground is glass: letters are drawn over nothing
#define WIN_STRIP_NUMBERS  0x4   // Super is held: Super+1..9's numbers on the buttons
#define WIN_STRIP_OVERFLOW 0x8   // the overflow button's list is up: lit
#define WIN_STRIP_WIDE     0x10  // a side strip wide enough for labelled rows (and the tray's packed rows)
// Super+N, window 0: b, N - 1. The shell does what a click on its Nth button
// does (pins counted).
#define WIN_EV_SHELL_NTH      63
// THE DESKTOP'S ICONS, an unowned dialog created with WIN_DIALOG_SHELL_DESK, as
// big as the work area: its pixels are ARGB, blended over the wallpaper and
// under every window. A frame of another size is not shown. It takes the
// pointer wherever the bare desktop is under it, and a file drag as any window
// does; a press raises nothing. IT HAS THE KEYS WHILE NO WINDOW HAS THE FOCUS,
// said with WIN_EV_FOCUS (layer-shell's on-demand interactivity).
//
// The compositor to the shell, window 0, sent when it changes: a: the work
// area's size, w | h << 16, 0 for no such surface wanted; b: its top-left,
// x | y << 16.
#define WIN_EV_SHELL_DESK     64

// --- the launch token (base/uactivation.h) -------------------------------
//
// xdg-activation-v1 in two messages: a program about to start another and
// EXIT asks for a token, which the one it starts redeems before its first
// window, and so may take the focus.
//
// ACTIVATION_TOKEN REPLIES a = 1 with the token in `text`, or a = 0: the
// asker could not take the focus itself, so it has nothing to hand over.
// ACTIVATION_REDEEM: `text` is the token. Single use, and short-lived; one
// the compositor does not know is ignored. Not answered.
#define WIN_REQ_ACTIVATION_TOKEN  66
#define WIN_REQ_ACTIVATION_REDEEM 67
#define WIN_ACTIVATION_TOKEN_LEN  31   // 120 random bits in hex, and the NUL

// The object the compositor copies INTO: the client creates it, grants
// it (SYS_SHM_GRANT), and fills in the name from its own pid. A format
// rather than a function for the reason WIN_BUF_NAME_FMT gives -- the
// two sides are in different rings with different snprintf()s.
#define WIN_SHOT_NAME_FMT "shot.%d"   // the requesting pid
#define WIN_SHOT_NAME_MAX 32          // and <= SHM_NAME_MAX

// Tightly packed 0xFFRRGGBB, `w` pixels per row, no padding -- exactly
// what `struct uimg` means by an opaque image, so an encode needs no
// conversion pass. The alpha byte is FORCED opaque rather than copied:
// a compositor surface is 0x00RRGGBB (there is no alpha to composite
// against), and passing that through produces an image every alpha-aware
// consumer reads as fully transparent.
struct win_shot {
    int32_t x, y, w, h;
    // REPLY of a WINDOW or WINDOW_AT capture or probe: the window's app
    // id, cut to fit ("notepad") -- what a file name can say about it.
    char app[16];
};

// --- resize is a CONFIGURE/ACK HANDSHAKE ------------------------------
//
// The obvious implementation -- the server resizes the window when the
// user drags, and the client finds out afterwards -- is wrong here, and
// visibly so: the server composites client_w * client_h pixels into
// whatever content rectangle the chrome now describes, so the window
// would grow with the content stuck at the old size in one corner. The
// buffer belongs to the client; only the client can decide when it
// changes.
//
// So, following Wayland's xdg_toplevel configure/ack -- the same
// problem, solved the same way, for the same reason:
//
//   1. The user drags the resize grip. The WM clamps to the client's
//      hinted minimum and sends WIN_EV_RESIZE(w, h) -- a proposal, one
//      in flight at a time, the last one on release.
//   2. The client answers with WIN_REQ_RESIZE. The server rebuilds the
//      BACK buffer at the new size and maps it at the same virtual
//      address, so the client's buffer pointer survives. **The FRONT
//      buffer is left alone**, still holding the last finished frame at
//      the size it was drawn at -- which is what the compositor goes on
//      showing.
//   3. The client redraws at the new size and presents. The server
//      flips, and the present event carries the new front buffer's own
//      dimensions (WIN_PRESENT_SIZE). The WM adopts the geometry THERE,
//      with the pixels in hand.
//   4. If the server refuses (out of contiguous memory, over
//      WIN_CLIENT_MAX_*), the client keeps the size it had and the
//      window does not change. A refusal is a normal outcome, not an
//      error path.
//
// Step 2's asymmetry is the reason a resize here does not flash. The
// obvious implementation rebuilds both buffers and tells the compositor
// at once -- and then the compositor paints a freshly zeroed window for
// the whole round trip, which measured 100-240 ms under TCG and reads
// as the window going black. Keeping the size ON THE BUFFER is
// Wayland's answer to the same problem (a wl_buffer carries its
// dimensions; a surface adopts them at commit); X11's resize-then-
// repaint is the shape that flickers.
//
// A client that ignores WIN_EV_RESIZE simply does not resize, which is
// the same politeness WIN_EV_CLOSE has: see "a client window's close
// button is a handshake, not a seizure" in docs/decisions.md.

// The text one message carries, including the NUL: a window title or a
// tab label that fits, an app id, a piece of anything longer
// (WIN_TEXT_PIECE below). A message is one 64-byte channel slot.
#define WIN_TITLE_LEN 32

// Longest app id, including the NUL. Rides the same `text` field as a
// title (they are never both in flight -- one is CREATE's, the other
// TITLE's), so it is the same size by construction rather than by
// coincidence: a separate, larger constant would silently truncate the
// moment `text` stayed 32 bytes.
//
// An id is an opaque token, not a path or a display name: it names which
// app of the program the window is. The compositor keys on the program's
// spawn PATH plus this id (userland/libs/base/uappreg.h's wm_app_key()), so
// two programs can never collide on an id; the price, a moved binary
// forgetting its remembered size, is docs/decisions.md's.
#define WIN_APP_ID_LEN WIN_TITLE_LEN

// A TITLE OR TAB LABEL LONGER THAN ONE MESSAGE travels in pieces of
// WIN_TITLE_LEN - 1 bytes, as a notice's path does: WIN_REQ_TITLE and
// WIN_REQ_TAB carry c = WIN_TEXT_PIECE(i, n), piece i of n, in order on
// the client's ring, and the compositor shows the text once piece n - 1
// arrives. c == 0 is the whole text in one message -- what a short one
// sends, and what every client before pieces sent.
//
// WIN_TEXT_MAX is the whole text's ceiling, NUL included: a wire bound
// (Wayland's is its 4 KiB message), so a client cannot grow the
// compositor without limit. A client cuts past it between characters
// and logs; the compositor drops a sequence that claims more.
#define WIN_TEXT_MAX          1024
#define WIN_TEXT_PIECE(i, n)  (int32_t)(0x10000 | ((n) << 8) | (i))
#define WIN_TEXT_PIECE_I(c)   ((int)((uint32_t)(c) & 0xff))
#define WIN_TEXT_PIECE_N(c)   ((int)(((uint32_t)(c) >> 8) & 0xff))
#define WIN_TEXT_PIECES_MAX   ((WIN_TEXT_MAX - 1 + WIN_TITLE_LEN - 2) / (WIN_TITLE_LEN - 1))

// Largest client window, in pixels: a CEILING, not the limit a user
// meets. uapp clamps every buffer to the screen it is on (ui/uapp.c's
// clamp_to_screen()), so this only bites when the screen cannot be
// asked. **Keep it equal to DISPLAY_MAX_W/H**
// (kernel/drivers/display/display.c): below it, a bigger screen gains
// pixels no window can use, and a refused resize is SILENT -- the window
// wears full-size chrome around a stale buffer. Statics sized by it
// (doom.c's scratch row) are per-row, so raising it costs kilobytes.
#define WIN_CLIENT_MAX_W 3840
#define WIN_CLIENT_MAX_H 2160

// Same fixed-layout discipline as struct win_event: no pointers, so the
// identical bytes work whether copied by a syscall or read out of a
// shared ring.
struct win_request_msg {
    uint32_t type;   // WIN_REQ_*
    uint32_t window; // in for PRESENT/DESTROY/TITLE, out for CREATE
    int32_t  a, b, c, d;
    // Mirrors struct win_event's own `mods`, and exists for the same
    // reason it does there: WIN_REQ_EVENT_PUSH carries a whole event,
    // and a/b/c/d plus `window` is exactly one field short of one.
    //
    // Four bytes on a 56-byte message. The rule this does not break is
    // the one about the DIAGNOSTIC channel (WIN_DEBUG_CMD_LEN, 128
    // bytes) carrying its own payload struct rather than widening this
    // one -- that would have put a kilobyte-sized copy on the path of
    // every request, and WIN_REQ_PRESENT is the hot path.
    uint32_t mods;
    char     text[WIN_TITLE_LEN]; // WIN_REQ_TITLE and _DRAG_FEEDBACK; NUL-terminated
};

// --- a window's pixels: a NAMED OBJECT, not an address ----------------
//
// A window buffer is a shared-memory object (SYS_SHM_OPEN) the CLIENT
// creates, maps wherever its own mmap put it, and grants to the
// compositor with SYS_SHM_GRANT. Neither side derives an address: the
// client knows where it mapped its own, and the compositor opens the
// name. This is wl_shm_pool -- the buffer is the client's, handed over
// rather than reached into.
//
// **THE NAME IDENTIFIES THE SLOT; THE GENERATION IDENTIFIES THE
// MEMORY.** A resize unlinks the object and creates a new one under the
// same name, so the name is stable for the life of the window while the
// object behind it is not -- see WIN_EV_CLIENT_PRESENT. The name is
// guessable and that is harmless: an object belongs to its creator
// (abi/syscall_abi.h's SHM_PUBLIC), so nothing but a grant gets in.
//
// A FORMAT rather than a function because the two sides that build it
// are in different rings with different snprintf()s, and because the
// kernel builds it at all any more.
#define WIN_BUF_NAME_FMT "win.%d.%d.%d"  // owner pid, window id, buffer
#define WIN_BUF_NAME_MAX 32              // and <= SHM_NAME_MAX

// The addresses these buffers used to live at are GONE: WIN_CLIENT_BASE
// with its 64 MiB per-window stride, WIN_BUFFER_HALF's second-buffer
// offset, and WIN_COMPOSITOR_BASE's 16 GiB carve-out of one slot per
// (pid, window). A client mmaps its own pixels and a compositor mmaps
// what it was granted, so a fixed address would only be something for
// the two to disagree about.

// A PRESENT EVENT'S `mods`: the front buffer's own size, width in the
// high half and height in the low one. Both are bounded by
// WIN_CLIENT_MAX_W/H, so 16 bits each is room to spare --
// and packing beats widening struct win_event, which is on the path of
// every event the system delivers.
#define WIN_PRESENT_SIZE(w, h) ((((uint32_t)(w) & 0xFFFFu) << 16) | \
                                 ((uint32_t)(h) & 0xFFFFu))
#define WIN_PRESENT_W(m)       ((int)(((uint32_t)(m) >> 16) & 0xFFFFu))
#define WIN_PRESENT_H(m)       ((int)((uint32_t)(m) & 0xFFFFu))
// A client holds as many surfaces as it opens -- a toplevel plus its
// dialogs and popups: the compositor grows its list on demand, and uapp's
// own table grows too (ui/uapp_internal.h, UAPP_SLOTS_FIXED).

// A PRESENT EVENT'S `b`: which buffer is now the front one, and that
// buffer's GENERATION -- the number that goes up each time the client
// replaces the object behind the name. One field because struct
// win_event has no spare one; the index is two bits.
//
// THREE BUFFERS PER SURFACE, a mailbox: one the compositor shows, one it
// may not have released yet (WIN_EV_BUF_RELEASE), one to draw into -- so
// a client never has to wait for the compositor to draw a frame.
#define WIN_CLIENT_BUFS 3
#define WIN_PRESENT_B(buf, gen) ((int32_t)(((uint32_t)(gen) << 2) \
                                            | ((uint32_t)(buf) & 3u)))
#define WIN_PRESENT_BUF(b)      ((int)((uint32_t)(b) & 3u))
#define WIN_PRESENT_GEN(b)      ((uint32_t)(b) >> 2)

// A PRESENT'S DAMAGE: where the new frame differs from the one it
// replaces, in surface pixels -- wl_surface.damage_buffer. Rides the
// present's `text` field (base/uwmchan.h), so it costs the hot path no
// bytes. WITHOUT WIN_DAMAGE_LIST in `flags` the whole surface is damaged,
// which is what every client that zeroes its message -- so every client
// written before this -- already says. With it, `n` rects (0: nothing
// changed) and nothing outside them may differ: the compositor repaints
// only those, and keeps its last composite everywhere else.
#define WIN_DAMAGE_MAX  3
#define WIN_DAMAGE_LIST 0x1u
struct win_damage {
    uint16_t flags;   // WIN_DAMAGE_LIST, or 0 for the whole surface
    uint16_t n;       // <= WIN_DAMAGE_MAX
    struct { uint16_t x, y, w, h; } r[WIN_DAMAGE_MAX];
};


// Where WIN_REQ_FONT maps the shared glyph data. A literal since the
// window region it used to be derived from went away; it stays where it
// was so a client built against either side of that change maps the
// font at the same address.
#define WIN_FONT_VADDR 0x8090000000ULL

// The weights a client may ask for, and the stride between their
// mappings. Both are mapped AT ONCE and stay mapped -- that is what
// distinguishes a weight from a size here: the machine is only ever at
// one size, and a widget picks a weight per run of text.
#define WIN_FONT_REGULAR 0
#define WIN_FONT_BOLD    1
#define WIN_FONT_WEIGHTS 2

// 4 MiB per weight, which is font_face.c's whole atlas cache budget --
// so no single atlas can overrun its slot. Costs nothing but address
// space: nothing is mapped until a client asks.
#define WIN_FONT_STRIDE  0x0000400000ULL

static inline uint64_t win_font_vaddr(int weight) {
    return WIN_FONT_VADDR + (uint64_t)weight * WIN_FONT_STRIDE;
}

// Where the kern matrix starts within a font mapping, given the
// advance-table offset WIN_REQ_FONT reported in `mods` and the glyph
// count it reported in `c`. 0 when the mapping has no advance table,
// which means it has no kern table either (the baked font).
//
// Written once, here, because the alternative is the same `mods + c`
// appearing in gfx code, in the toolkit, and in every test -- and a
// layout change would then have to find all of them.
static inline uint64_t win_font_kern_offset(uint32_t adv_off, int count) {
    return adv_off ? adv_off + (uint64_t)count : 0;
}

// The kern matrix is count x count SIGNED BYTES indexed
// [left * count + right] by glyph SLOT -- the same slot index the
// glyph and advance tables use, not a glyph id (a client has no cmap).
static inline int win_font_kern(const signed char *kern, int count,
                                 int left_slot, int right_slot) {
    if (!kern || left_slot < 0 || right_slot < 0
        || left_slot >= count || right_slot >= count) return 0;
    return kern[left_slot * count + right_slot];
}

// --- the compositor's framebuffer grant -------------------------------
//
// Where WIN_REQ_FB_MAP maps the real linear framebuffer. Above the
// compositor region (64 x WIN_CLIENT_MAX slots, 16 GiB) so the three
// mapped regions -- own buffers, other windows, the screen itself --
// cannot collide. A 4K screen is 31.6 MiB here, which is why the gap
// above this address matters as much as the one below it.
//
// A FIXED address rather than one the kernel returns, for the reason
// the derived addresses above give: an address that varies per boot is
// one nothing can assert about, and a test then cannot tell a wrong
// mapping from a moved one. There is exactly one registered compositor,
// so unlike a window buffer this needs no per-process derivation --
// hence a plain constant rather than a function.
//
// Stated here rather than in kernel/uaddr.h (which holds the rest of
// the ring-3 address map) because a CLIENT needs this number and
// uaddr.h is kernel-internal -- the same reason WIN_FONT_VADDR lives
// here. uaddr.h carries a pointer to it.
#define WIN_FB_VADDR 0x8500000000ULL
// Scanout i of the grant is at WIN_FB_VADDR + i * this. 64 MiB holds a
// 4K buffer (31.6 MiB) with room.
#define WIN_FB_BUFFER_STRIDE 0x4000000ULL

// Glyph layout in that mapping, so a client can index it without being
// told anything beyond the metrics WIN_REQ_FONT returns: glyphs are
// stored back to back, each `h` rows of `w` bytes, row-major, one byte
// of coverage per pixel (0 = background, 255 = fully ink). Glyph 0 is
// ASCII 32 (space); slots 0-94 are ASCII 32-126 and 95-190 are Latin-1
// 0xA0-0xFF. **INDEX THROUGH api/font_ttf.h's font_ttf_slot()**, never
// `c - WIN_FONT_FIRST_CHAR`: that is right only below 0x7F.
#define WIN_FONT_FIRST_CHAR 32

static inline uint64_t win_glyph_offset(uint32_t index, int w, int h) {
    return (uint64_t)index * (uint64_t)w * (uint64_t)h;
}

// The compositor's kernel event queue -- its depth, and what it sheds --
// is kernel-internal: WIN_EVENT_QUEUE_MAX in kernel/win_input.h.

#endif
