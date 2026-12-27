// The `gui` commands that DRIVE the desktop: open, spawn, close and kill
// what runs, and inject the pointer, keys and wheel. See wm_debug.c for
// the layout.
#include "wm_debug_internal.h"
#include "base/uappreg.h"
#include "wm_priv.h"
#include "crash_notice.h"   // gui toast

// ---------------------------------------------------------------------
// Driving
// ---------------------------------------------------------------------

static void cmd_open(struct dbg_out *o, const char *name) {
    for (int i = 0; i < gui_app_registry_count; i++) {
        if (k_strcmp(gui_app_registry[i].name, name) == 0) {
            open_app(&gui_app_registry[i]);
            dbg_out_printf(o, "gui: opened \"%s\"\r\n", name);
            return;
        }
    }
    dbg_out_printf(o, "gui: no app named \"%s\". Known apps:\r\n", name);
    for (int i = 0; i < gui_app_registry_count; i++) {
        dbg_out_printf(o, "  %s\r\n", gui_app_registry[i].name);
    }
}

// `gui prompt [allow|deny|ask]`: privd's questions answered unseen, or
// shown (wm_priv.h). Prints the policy, whether privd has us as its
// agent, and how many questions came.
int wm_debug_unprivileged;
int wm_debug_foreign;

static void cmd_prompt(struct dbg_out *o, const char *arg) {
    if (arg && wm_debug_unprivileged) {   // it would answer privd for the person
        dbg_out_write(o, "prompt: only the console or root may change it\r\n");
        return;
    }
    if (arg && k_strcmp(arg, "allow") == 0) wm_priv_set_policy(WM_PRIV_ALLOW);
    else if (arg && k_strcmp(arg, "deny") == 0) wm_priv_set_policy(WM_PRIV_DENY);
    else if (arg && k_strcmp(arg, "ask") == 0) wm_priv_set_policy(WM_PRIV_ASK);
    else if (arg) { dbg_out_write(o, "prompt: allow, deny or ask\r\n"); return; }
    int pol = wm_priv_policy();
    dbg_out_printf(o, "prompt: %s, agent %s, %u questions\r\n",
                   pol == WM_PRIV_ALLOW ? "allow" : pol == WM_PRIV_DENY ? "deny" : "ask",
                   wm_priv_registered() ? "registered" : "not registered", wm_priv_questions());
}

// Spawn a ring-3 binary directly, with no Terminal in the loop.
//
// `gui open` can only launch what is in the app registry, so every test
// that wanted a ring-3 client had to open a Terminal and type at it --
// which drags the Terminal's own allowlist, its pending-process slot and
// its shell into a test that is about something else entirely. It also
// makes a client that never exits untestable: the Terminal that spawned
// it cannot then be closed.
//
// Tracked for reaping exactly as a Start-menu launch is, so this does
// not quietly reintroduce the leak wm_track_launched() exists to fix.
static void cmd_spawn(struct dbg_out *o, const char *path, const char *args) {
    int pid = sys_spawn(path, args, -1);
    if (pid > 0) {
        wm_track_launched(pid);
        dbg_out_printf(o, "gui: spawned \"%s\" as pid %d\r\n", path, pid);
    } else {
        dbg_out_printf(o, "gui: spawn of \"%s\" FAILED (no slot, or no such binary)\r\n", path);
    }
}

// The other half of `gui spawn`. There was no way for a test to end a
// process it had started: the only killers were Task Manager's button
// and the force-quit dialog, which drag an app and a modal into a test
// about neither. M41's R7 needs a compositor killed OUTRIGHT -- the
// least graceful of the three teardown paths, and the one a crashing WM
// actually takes.
//
// scheduler_kill() is the same call SYS_KILL makes, so this exercises
// the real path rather than a test-only shortcut.
static void cmd_kill(struct dbg_out *o, int pid) {
    if (pid <= 0) {
        dbg_out_write(o, "usage: gui kill PID\r\n");
        return;
    }
    // The console's word reaches an elevated window too; a ring-3 sender's
    // does not (DIAG_F_UNPRIVILEGED).
    if ((wm_debug_unprivileged ? sys_kill(pid, SIGKILL) : wm_priv_kill(pid, SIGKILL)) == 0) {
        dbg_out_printf(o, "gui: killed pid %d\r\n", pid);
    } else {
        dbg_out_printf(o, "gui: no such process %d\r\n", pid);
    }
}

static void cmd_close(struct dbg_out *o, int index) {
    index = wm_debug_from_nth(index);   // as `gui windows` numbers them
    if (index < 0 || index >= window_count) {
        dbg_out_printf(o, "gui: no window %d (see `gui windows`)\r\n", index);
        return;
    }
    dbg_out_printf(o, "gui: closing window %d \"%s\"\r\n", index, windows[index]->title);
    // wm_request_close(), NOT close_window() -- the same path the X
    // button, the context menu and Alt+F4 take. This was the FOURTH
    // close in the WM and the one that still seized a window instead of
    // asking for it: close_window() drops a client's window without
    // telling the client, so the process carries on running with no
    // window, holding a slot out of MAX_PROCS (64) until reboot. Opening
    // four apps from a test then stopped the desktop launching anything
    // at all, which reads as a spawn bug rather than as a close bug.
    //
    // See wm_request_close()'s own comment: repeating the client check
    // is exactly how the context menu drifted, and this is the same
    // mistake in the debug console.
    wm_request_close(index);
}

// A bare cursor MOVE, no buttons. Exists because hover was otherwise
// untestable: `gui click` moves the cursor too, but it also presses and
// releases, so by the time a test can screenshot the result the click has
// already been acted on -- and docs/gui-guidelines.md requires hover
// states to be verified by pixel value, which needs the cursor parked
// somewhere with nothing held.
static int cmd_move(int x, int y) {
    return inject_push(x, y, 0);
}

// WARP THE REAL POINTER, which `gui move` cannot do: an injected
// position overrides the driver for the ONE wm_run() iteration that
// consumes it, and the next pass reads the driver again and snaps back.
// Right for a click, useless for a hover that has to survive a capture.
// The kernel moves it (WIN_REQ_WARP_POINTER), so the next relative
// report from the touchpad carries on from the new place -- and the
// compositor learns about it through the ordinary raw-mouse event, with
// no second copy of the pointer's position to keep true.
//
// A warp to where the pointer ALREADY IS moves nothing, and hover follows
// movement: a menu opened under a parked pointer would never light the row
// the warp named. So a warp counts as one move wherever it lands.
static int g_warped;
int wm_debug_take_warped(void) {
    int w = g_warped;
    g_warped = 0;
    return w;
}

static int cmd_warp(int *x, int *y) {
    struct win_request_msg q;
    k_memset(&q, 0, sizeof q);
    q.type = WIN_REQ_WARP_POINTER;
    q.a = *x;
    q.b = *y;
    if (sys_win_request(&q) != 0) return 0;
    *x = q.a;   // clamped, and read back from the driver
    *y = q.b;
    g_warped = 1;
    return 1;
}

// A click is four queued events, not one: move, press, a held tick, and
// release. Each is consumed on its own wm_run() iteration, which is
// what makes press and release land on different frames -- a control
// that arms on press and commits on release (every control in this GUI,
// see docs/gui-guidelines.md) needs exactly that to behave normally.
//
// ANY BUTTON, BY MASK -- the two named wrappers below are what most
// callers want, and the thumb buttons (WIN_MOUSE_BTN_SIDE/EXTRA) have
// no wrapper because a test asks for them by number. Same
// press/press/release shape either way, so the WM sees a real edge in
// both directions.
static int cmd_button_click(int x, int y, unsigned mask) {
    return inject_room(4) && inject_push(x, y, 0) &&
           inject_push(x, y, (uint8_t)mask) &&
           inject_push(x, y, (uint8_t)mask) &&
           inject_push(x, y, 0);
}

// The RIGHT button, which opens a context menu. Bit 0x2, matching
// wm.c's own right_edge_down test -- the same press/press/release shape
// cmd_click() uses for the left one, so the WM sees a real edge.
//
// Added because no test could open a context menu at all, which is how
// its Close row went on tearing ring-3 windows down without their
// handshake while the X button beside it asked politely.
static int cmd_rclick(int x, int y) {
    return cmd_button_click(x, y, 2);
}

// Interpolated so the WM sees real intermediate positions: a drag that
// jumped straight to its destination would never exercise the
// per-tick "is the cursor still over the armed control" tracking, which
// is most of what a drag test is for.
//
// **MORE STEPS IS FINER MOTION, NOT A LONGER DRAG.** One queued position
// is consumed per wm_run() iteration and the loop iterates as fast as it
// can while input is pending, so 48 steps take about as long as 8. What
// they buy is intermediate positions a hit region cannot be stepped
// over -- see docs/roadmap/roadmap-details.md's "Finer `gui drag`
// interpolation".
#define DRAG_STEPS 8
#define DRAG_STEPS_MAX (INJECT_MAX - 4)  // room for the press and release
static int cmd_drag(int x0, int y0, int x1, int y1, int steps) {
    if (steps < 1) steps = DRAG_STEPS;
    if (steps > DRAG_STEPS_MAX) steps = DRAG_STEPS_MAX;
    if (!inject_room(steps + 3)) return 0;
    inject_push(x0, y0, 0);
    inject_push(x0, y0, 1);
    for (int i = 1; i <= steps; i++) {
        int x = x0 + (x1 - x0) * i / steps;
        int y = y0 + (y1 - y0) * i / steps;
        inject_push(x, y, 1);
    }
    return inject_push(x1, y1, 0);
}

// `gui key <c> [up] [shift|ctrl|alt|altgr|super]...`
//
// The modifier words set the KEY_MOD_* bits the WM delivers alongside
// the key -- they do NOT re-encode it. So `gui key 0x09 shift` is
// Shift-Tab (key 0x09, KEY_MOD_SHIFT), which is the only way to express
// it: Tab has no shifted character, so shift alone changes nothing about
// the key itself. For Ctrl-A, send the control code (`gui key 0x01`)
// rather than `gui key a ctrl` -- that is what a real keyboard produces,
// and what every consumer matches on (see keyboard.h). Ctrl+H, I, J and M
// ARE the letter (`gui key h ctrl`); `gui key 0x08 ctrl` is Ctrl+Backspace.
int key_parse(const char *s, char *rest, int *out_code, uint8_t *out_mods, int *out_down) {
    if (!s || !*s) return 0;
    int code;
    // A bare character, or "0x1b"-style for anything unprintable.
    if (s[1] == '\0') code = (unsigned char)s[0];
    else if (!parse_int(s, &code)) return 0;

    uint8_t mods = 0;
    int down = 1;
    for (char *p = rest, *t; (t = next_tok(&p)) != 0; ) {
        if (k_strcmp(t, "up") == 0) down = 0;
        else if (k_strcmp(t, "shift") == 0) mods |= KEY_MOD_SHIFT;
        else if (k_strcmp(t, "ctrl") == 0) mods |= KEY_MOD_CTRL;
        else if (k_strcmp(t, "alt") == 0) mods |= KEY_MOD_ALT;
        else if (k_strcmp(t, "altgr") == 0) mods |= KEY_MOD_ALTGR;
        else if (k_strcmp(t, "super") == 0 || k_strcmp(t, "win") == 0)
            mods |= KEY_MOD_SUPER;
        else return 0; // an unrecognised word is a typo, not a modifier
    }
    // AS A KEYBOARD SENDS IT: a control code only Ctrl makes (Ctrl+S is
    // 0x13) arrives with Ctrl held, which an accel= matches exactly
    // (api/keycombo.h). Backspace, Tab, Enter and Esc are keys of their own.
    if (code >= 0x01 && code <= 0x1A && code != 0x08 && code != 0x09 && code != 0x0A && code != 0x0D)
        mods |= KEY_MOD_CTRL;
    *out_code = code;
    *out_mods = mods;
    *out_down = down;
    return 1;
}

static int cmd_wheel(const char *s) {
    int delta;
    return parse_int(s, &delta) && delta != 0 && cmd_wheel_push(delta);
}

// --- the commands' argument parsing, from the table (wm_debug.c) ---

// `gui resize <w> <h>` -- the FOCUSED window's CONTENT size, in
// pixels. The one way a test can resize a window: the grip needs a
// real pointer tracked across frames, which injected input cannot
// be (see wm_resize_client).
int run_resize(struct dbg_out *o, char *p) {
    int w, h;
    if (!parse_int(next_tok(&p), &w) || !parse_int(next_tok(&p), &h) ||
        w < 1 || h < 1) {
        dbg_out_write(o, "usage: gui resize W H\r\n");
        return 1;
    }
    int idx = wm_focus_index();   // the focused TOPLEVEL, never a popup
    if (idx < 0) { dbg_out_write(o, "gui: no window\r\n"); return 1; }
    wm_resize_client(idx, w, h);
    dbg_out_printf(o, "gui: asked \"%s\" for %dx%d\r\n",
                   windows[idx]->title, w, h);
    return 1;
}

int run_apps(struct dbg_out *o, char *p) {
    (void)p;
    for (int i = 0; i < gui_app_registry_count; i++) {
        dbg_out_write(o, "  ");
        col_str(o, gui_app_registry[i].name, 16);
        // `show_in` is what makes "loaded" and "visible here" two
        // separate observations. Without it a test cannot tell an
        // entry FILTERED off a surface from one that never loaded,
        // and an assertion that cannot tell those apart passes just
        // as happily against a broken parser as against a working
        // filter.
        unsigned s = gui_app_registry[i].show_in;
        dbg_out_printf(o, "show_in=%s%s\r\n",
                     (s & GUI_SHOW_DESKTOP) ? "desktop" : "",
                     (s & GUI_SHOW_STARTMENU) ? "+startmenu" : "");
    }
    return 1;
}

int run_open(struct dbg_out *o, char *p) {
    char *name = next_tok(&p);
    if (!name) { dbg_out_write(o, "usage: gui open <AppName>  (see `gui apps`)\r\n"); return 1; }
    // Re-join a two-word name ("Task Manager", "Control Panel") --
    // next_tok() split it, and quoting over a serial line is worse
    // than just gluing the remainder back on.
    if (*p) {
        char *end = name + k_strlen(name);
        *end = ' ';
    }
    cmd_open(o, name);
    return 1;
}

int run_close(struct dbg_out *o, char *p) {
    int idx;
    if (!parse_int(next_tok(&p), &idx)) {
        dbg_out_write(o, "usage: gui close <index>  (see `gui windows`)\r\n");
        return 1;
    }
    cmd_close(o, idx);
    return 1;
}

int run_spawn(struct dbg_out *o, char *p) {
    char *path = next_tok(&p);
    if (!path) { dbg_out_write(o, "usage: gui spawn /path/to/binary [args]\r\n"); return 1; }
    // Everything after the path is the argument string, passed
    // through verbatim (scheduler_spawn splits it the same way the
    // shell's `run` does). Needed because a test's binary can take
    // one -- spin_test's round count is the reason this exists, and
    // without it that test had to go through a Terminal to say it.
    while (k_isblank(*p)) p++;
    cmd_spawn(o, path, *p ? p : 0);
    return 1;
}

int run_endtask(struct dbg_out *o, char *p) {
    // Task Manager's End Task (WIN_REQ_CLOSE_PID), without driving
    // Task Manager: the same wm_end_task(), so a test sees its rules.
    int pid;
    if (!parse_int(next_tok(&p), &pid) || pid <= 0) {
        dbg_out_write(o, "usage: gui endtask PID\r\n");
        return 1;
    }
    dbg_out_printf(o, "gui: end task pid %d: asked %d window(s)\r\n", pid, wm_end_task(pid));
    return 1;
}

int run_kill(struct dbg_out *o, char *p) {
    int pid;
    if (!parse_int(next_tok(&p), &pid)) {
        dbg_out_write(o, "usage: gui kill PID\r\n");
        return 1;
    }
    cmd_kill(o, pid);
    return 1;
}

int run_prompt(struct dbg_out *o, char *p) {
    cmd_prompt(o, next_tok(&p));
    return 1;
}

int run_move(struct dbg_out *o, char *p) {
    char *xs = next_tok(&p), *ys = next_tok(&p);
    int x, y;
    if (!xs || !ys || !parse_int(xs, &x) || !parse_int(ys, &y)) {
        dbg_out_write(o, "usage: gui move X Y\r\n");
        return 1;
    }
    dbg_out_printf(o, cmd_move(x, y) ? "gui: queued move to (%d,%d)\r\n"
                                : "gui: move queue full\r\n", x, y);
    return 1;
}

int run_warp(struct dbg_out *o, char *p) {
    char *xs = next_tok(&p), *ys = next_tok(&p);
    int x, y;
    if (!xs || !ys || !parse_int(xs, &x) || !parse_int(ys, &y)) {
        dbg_out_write(o, "usage: gui warp X Y\r\n");
        return 1;
    }
    // The POSITION IT REACHED, from the driver rather than echoed
    // back: it clamps to the pointer's bounds, so a caller aiming
    // off screen needs the answer, not its own question.
    if (!cmd_warp(&x, &y)) {
        dbg_out_write(o, "gui: warp refused\r\n");
        return 1;
    }
    dbg_out_printf(o, "gui: pointer at (%d,%d)\r\n", x, y);
    return 1;
}

int run_hold(struct dbg_out *o, char *p) {
    int on;
    if (!parse_int(next_tok(&p), &on)) {
        dbg_out_write(o, "usage: gui hold 1|0\r\n");
        return 1;
    }
    cmd_hold(on);
    dbg_out_write(o, on ? "gui: left button held\r\n" : "gui: left button let go\r\n");
    return 1;
}

int run_toast(struct dbg_out *o, char *p) {
    while (*p == ' ') p++;
    if (!*p) {
        dbg_out_write(o, "usage: gui toast TITLE\r\n");
        return 1;
    }
    wm_debug_mark_input();
    crash_notice_test(p);
    dbg_out_write(o, "gui: toast posted\r\n");
    return 1;
}

int run_rclick(struct dbg_out *o, char *p) {
    int x, y;
    if (!parse_int(next_tok(&p), &x) || !parse_int(next_tok(&p), &y)) {
        dbg_out_write(o, "usage: gui rclick X Y\r\n");
        return 1;
    }
    dbg_out_write(o, cmd_rclick(x, y) ? "gui: queued rclick\r\n" : "gui: input queue full\r\n");
    return 1;
}

int run_click(struct dbg_out *o, char *p) {
    int x, y;
    if (!parse_int(next_tok(&p), &x) || !parse_int(next_tok(&p), &y)) {
        dbg_out_write(o, "usage: gui click X Y [BUTTON]\r\n");
        return 1;
    }
    // AN OPTIONAL BUTTON NUMBER, 1-5, not a mask -- a test says
    // "button 4", and the bit is this end's business. 4 and 5 are
    // the thumb buttons; the wheel is `gui wheel` and was never a
    // button here, which is why they are 4 and 5 rather than X11's
    // 8 and 9.
    int btn = 1;
    if (parse_int(next_tok(&p), &btn)) {
        if (btn < 1 || btn > 5) {
            dbg_out_write(o, "gui: button must be 1-5 "
                             "(4 and 5 are the thumb buttons)\r\n");
            return 1;
        }
    }
    dbg_out_printf(o, cmd_button_click(x, y, 1u << (btn - 1))
                 ? "gui: queued button-%d click at (%d,%d)\r\n"
                 : "gui: input queue full, button-%d click at (%d,%d) DROPPED\r\n",
                 btn, x, y);
    return 1;
}

int run_drag(struct dbg_out *o, char *p) {
    int x0, y0, x1, y1, steps = 0, hz = 0;
    if (!parse_int(next_tok(&p), &x0) || !parse_int(next_tok(&p), &y0) ||
        !parse_int(next_tok(&p), &x1) || !parse_int(next_tok(&p), &y1)) {
        dbg_out_write(o, "usage: gui drag X1 Y1 X2 Y2 [STEPS [HZ]]\r\n");
        return 1;
    }
    parse_int(next_tok(&p), &steps);   // optional; 0 keeps the default
    if (parse_int(next_tok(&p), &hz)) {
        dbg_out_printf(o, cmd_drag_paced(x0, y0, x1, y1, steps, hz)
                     ? "gui: drag (%d,%d) -> (%d,%d), %d steps at %d Hz\r\n"
                     : "gui: drag (%d,%d) -> (%d,%d) refused (one paced drag at a time, "
                       "1-1000 Hz)\r\n", x0, y0, x1, y1, steps, hz);
        return 1;
    }
    dbg_out_printf(o, cmd_drag(x0, y0, x1, y1, steps)
                 ? "gui: queued drag (%d,%d) -> (%d,%d)\r\n"
                 : "gui: input queue full, drag (%d,%d) -> (%d,%d) DROPPED\r\n",
                 x0, y0, x1, y1);
    return 1;
}

int run_key(struct dbg_out *o, char *p) {
    int code, down;
    uint8_t mods;
    char *k = next_tok(&p);
    dbg_out_write(o, !key_parse(k, p, &code, &mods, &down) ? "gui: bad key\r\n"
                     : key_push(code, mods, down)          ? "gui: queued key\r\n"
                                                           : "gui: input queue full, key DROPPED\r\n");
    return 1;
}

int run_wheel(struct dbg_out *o, char *p) {
    dbg_out_write(o, cmd_wheel(next_tok(&p)) ? "gui: queued wheel\r\n"
                                        : "gui: bad or dropped wheel delta\r\n");
    return 1;
}
