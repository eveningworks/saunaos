// See wm_debug.h for what this is for and why it lives here.
//
// Split by concern, toywm's own shape, the shared declarations in
// wm_debug_internal.h. This file tokenises a command line and runs it
// from DEBUG_CMDS, the one table that is also `gui help` -- one list,
// because a dispatch chain and a separate help text drift apart.
// wm_debug_out.c is the reply sink; wm_debug_queue.c the injected input
// the frame loop drains, `gui input`'s timed sequence with it;
// wm_debug_drive.c the commands that drive the desktop; and the reports
// are wm_debug_windows.c (windows, controls, `state`), wm_debug_desktop.c
// (the desktop's menus and overlays), wm_debug_tray.c (the tray's
// flyouts) and wm_debug_compositor.c (the compositor and its test
// levers). `gui wait` is wm_debug_wait.c.
#include "wm_debug_internal.h"
#include "emoji_picker.h"   // emoji_picker_report() -- `gui emoji`

// ---------------------------------------------------------------------
// Argument parsing
// ---------------------------------------------------------------------

// Pulls the next whitespace-separated token off `*p`, NUL-terminating
// it in place and advancing `*p` past it. Returns NULL at end of line.
char *next_tok(char **p) {
    char *s = *p;
    while (k_isblank(*s)) s++;
    if (!*s) { *p = s; return 0; }
    char *start = s;
    while (*s && *s != ' ' && *s != '\t') s++;
    if (*s) { *s = '\0'; s++; }
    *p = s;
    return start;
}

// A signed integer argument. Rejects rather than guesses, matching
// kernel/lib's parser convention (see CLAUDE.md) -- a bad coordinate
// silently becoming 0 would put a click in the top-left corner and look
// like a hit-testing bug.
// Decimal, optionally signed -- or hex with an explicit "0x"/"0X"
// prefix.
//
// The hex half is not decoration: cmd_key() (wm_debug_drive.c) has always documented
// `gui key 0x1b` as the way to send an unprintable key, and every KEY_*
// code in api/keyboard.h is written in hex, but k_parse_u32() takes
// plain decimal only ("no prefix", per its own contract) -- so every
// such command was answered with "bad or dropped key" while the help
// text advertised it. Found by a test that typed the arrow-key codes
// exactly as this file's own comment said to.
int parse_int(const char *s, int *out) {
    if (!s || !*s) return 0;
    int sign = 1;
    if (*s == '-') { sign = -1; s++; if (!*s) return 0; }

    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        uint64_t hv = 0;
        if (!k_parse_hex(s, &hv)) return 0;
        *out = sign * (int)hv;
        return 1;
    }

    uint32_t v = 0;
    if (!k_parse_u32(s, &v)) return 0;
    *out = sign * (int)v;
    return 1;
}

// `--json` may appear anywhere in the remaining arguments.
// FOR A COMMAND WHOSE ARGUMENT IS THE REST OF THE LINE. wants_json()
// below cannot serve one: it walks the tail with next_tok(), which
// NUL-TERMINATES IN PLACE, so the caller's pointer is left aiming at
// "--json" and that becomes the argument. (`gui compositor` dodges it by
// saving and restoring the cursor; a rest-of-line argument cannot,
// because the damage is to the buffer, not the cursor.)
//
// Removes the flag from `rest` wherever it appears, closes the gap, and
// trims what is left, so what remains is the argument and nothing else.
int take_json_flag(char *rest) {
    static const char FLAG[] = "--json";
    int found = 0;
    for (char *q = rest; *q; q++) {
        int i = 0;
        while (FLAG[i] && q[i] == FLAG[i]) i++;
        if (FLAG[i] || (q[i] != '\0' && q[i] != ' ')) continue;
        char *dst = q, *src = q + i;
        while (*src == ' ') src++;
        while ((*dst++ = *src++)) { }
        found = 1;
        q--;   // re-examine this position: the tail moved into it
    }
    int n = 0;
    while (rest[n]) n++;
    while (n > 0 && rest[n - 1] == ' ') rest[--n] = '\0';
    return found;
}

int wants_json(char *rest) {
    char *p = rest, *t;
    while ((t = next_tok(&p)) != 0) {
        if (k_strcmp(t, "--json") == 0) return 1;
    }
    return 0;
}

// ---------------------------------------------------------------------
// The command table
// ---------------------------------------------------------------------

// One row per subcommand, and the rows WITHOUT a name are `gui help`'s
// headings. A command fills `report` or `run`, never both -- see
// wm_debug_internal.h for which, and the order its arguments are taken in.
struct dbg_cmd {
    const char *name;
    const char *args;   // the synopsis after the name, "" for none
    const char *help;   // a '\n' starts a continuation line
    void (*report)(struct dbg_out *o, int json);
    int (*run)(struct dbg_out *o, char *p);
};

#define GROUP(h)             { 0, "", h, 0, 0 }
#define REPORT(n, a, h, fn)  { n, a, h, fn, 0 }
#define RUN(n, a, h, fn)     { n, a, h, 0, fn }

static int run_help(struct dbg_out *o, char *p);

static int run_wait(struct dbg_out *o, char *p) {
    wm_debug_wait_cmd(o, p);
    return 1;
}

static int run_waited(struct dbg_out *o, char *p) {
    wm_debug_waited_cmd(o, p);
    return 1;
}

static const struct dbg_cmd DEBUG_CMDS[] = {
    RUN("help", "", "this list", run_help),

    GROUP("Windows and controls:"),
    REPORT("windows", "[--json]", "open windows: rects, content rects, z-order, focus", cmd_windows),
    RUN("widgets", "[title] [--json]", "the client's named controls, content-relative", run_widgets),
    RUN("probe", "X Y [--json]", "what is at this point, and what would take the click", run_probe),
    REPORT("state", "[--json]", "overlays, cursor, armed state, damage rect", cmd_state),
    RUN("apps", "", "the gui_app registry", run_apps),

    GROUP("Waiting for the desktop:"),
    RUN("sync", "[TITLE]", "ask the clients the input went to, and TITLE's, to answer once it is\n"
                           "handled and presented; `state`'s sync.done says when", run_sync),
    RUN("wait", "window|gone|widget|settings ...", "a condition, answered as a ticket", run_wait),
    RUN("waited", "TICKET", "pending, done, timeout or exited, and its ms", run_waited),

    GROUP("Driving:"),
    RUN("open", "<AppName>", "open a window directly (no menu clicking)", run_open),
    RUN("spawn", "PATH [ARGS]", "run a ring-3 binary directly -- no Terminal needed", run_spawn),
    RUN("close", "<index>", "close window <index> from `gui windows`", run_close),
    RUN("endtask", "PID", "End Task: ask PID's windows to close, quietly", run_endtask),
    RUN("kill", "PID", "kill PID outright (SIGKILL), no close asked", run_kill),
    RUN("resize", "W H", "ask the focused window's client for that content size", run_resize),
    RUN("move", "X Y", "move the cursor, nothing held (for hover)", run_move),
    RUN("warp", "X Y", "PARK the real pointer there (a hover that survives)", run_warp),
    RUN("hold", "1|0", "the left button down where the real pointer is, until 0", run_hold),
    RUN("toast", "TITLE", "a pop-up in the corner, not kept: what `gui watch` times from", run_toast),
    RUN("click", "X Y [BUTTON]", "synthetic press+release at a point\n"
                                 "BUTTON 1-5; 4 and 5 are the thumb buttons", run_click),
    RUN("rclick", "X Y", "right-click, which is what opens a context menu", run_rclick),
    RUN("drag", "X1 Y1 X2 Y2 [N [HZ]]", "synthetic press, N interpolated moves, release\n"
                                        "with HZ, the moves paced at HZ a second, as a mouse reports them",
        run_drag),
    RUN("key", "<c|0xNN> [up] [mods]", "synthetic key press/release", run_key),
    RUN("wheel", "<n>", "synthetic wheel notches (+up / -down)", run_wheel),
    RUN("input", "STEP; STEP...", "key|keyup|tap C [mods], wait MS, move X Y, press|release [B],\n"
                                  "click X Y [B], wheel N -- timed by the WM; a ticket", run_input),
    RUN("prompt", "[allow|deny|ask]", "privd's questions answered unseen, or shown; the policy now",
        run_prompt),

    GROUP("The desktop's menus and overlays:"),
    REPORT("menu", "", "where to ask for the Start menu's rows", cmd_menu),
    REPORT("ctxmenu", "[--json]", "the open right-click menu's rows, same shape as `menu`", cmd_ctxmenu),
    REPORT("dialog", "[--json]", "the open confirm dialog's message and button centres", cmd_dialog),
    REPORT("tooltip", "[--json]", "what the hover tooltip says, and where", cmd_tooltip),
    REPORT("taskbar", "[--json]", "start button + per-window button rects", cmd_taskbar),
    RUN("pins", "set [app-id...]", "make the taskbar's pins exactly these, in order", run_pins),
    REPORT("peek", "[--json]", "the taskbar's window preview: card, thumbnails, highlight", cmd_peek),
    REPORT("switcher", "[--json]", "Alt+Tab and Snap Assist: the pick, the card, each window's cell",
           cmd_switcher),
    REPORT("snaplayout", "[--json]", "Snap layouts: the card, the lit zone, each zone's rect",
           cmd_snaplayout),
    REPORT("dnd", "[--json]", "the held drag's image: count, icon, chip and its box", cmd_dnd),
    REPORT("notify", "[--json]", "notifications: history, unread, do not disturb, the clock card's column",
           cmd_notify),
    REPORT("quick", "[--json]", "Quick Settings: the card or its page, tiles, sliders, Back", cmd_quick),
    RUN("leave", "[--json]", "the Leave page: phase, focus, controls, the apps it closes\n"
                             "show restart|shutdown|exit|signout: open it, that one focused\n"
                             "dry on|off: its final action only logged", run_leave),
    RUN("login", "", "the login or lock screen, as JSON: mode, account, message, controls", run_login),
    RUN("osk", "[key CAP] [--json]", "the on-screen keyboard: panel, tray item, armed modifiers\n"
                                     "key CAP: that keycap's box", run_osk),
    REPORT("emoji", "[--json]", "the emoji picker: the panel, its parts, what is focused",
           emoji_picker_report),
    REPORT("icons", "[--json]", "how many app icons are decoded and cached", cmd_icons),

    GROUP("The tray:"),
    REPORT("calendar", "[--json]", "the clock's calendar popup: panel, grid, today", cmd_calendar),
    REPORT("volume", "[--json]", "the tray volume flyout: level, slider, devices", cmd_volume),
    REPORT("brightness", "[--json]", "the tray brightness flyout: level, slider, availability",
           cmd_brightness),
    REPORT("network", "[--json]", "the tray's network item: state, address, panel rect", cmd_network),
    REPORT("layout", "[--json]", "the keyboard-layout item: the list, the active one, the switcher",
           cmd_layout),
    REPORT("battery", "[--json]", "the tray's battery item, its card, and the lid", cmd_battery),
    REPORT("thermal", "[--json]", "the hot notices: the zone nearest its critical trip", cmd_thermal),
    REPORT("remote", "[--json]", "the tray's remote-activity item: sessions and what they did",
           cmd_remote),
    REPORT("drives", "[--json]", "the tray's USB drives item: each volume, its buttons", cmd_drives),

    GROUP("The compositor:"),
    RUN("compositor", "[reset] [--json]", "the registered compositor pid, its queue depth\n"
                                          "and how much input it has dropped; reset: the frame stats",
        run_compositor),
    REPORT("fb", "[--json]", "the framebuffer grant: scanouts, back index, flips", cmd_fb),
    RUN("latency", "[reset] [--json]", "frame work, wake overshoot and ping, as distributions",
        run_latency),
    RUN("frames", "[reset]", "who asked for each full-screen frame", run_frames),
    RUN("pacing", "[on|vblank|refresh|off]", "frame pacing, and how many passes waited for a refresh",
        run_pacing),
    RUN("present", "[full|hold on|off]", "the buffer-age bypass and the held present, and the buffers",
        run_present),
    RUN("simd", "[off|sse2|auto]", "which pixel loops this compositor runs", run_simd),
    RUN("damage", "[verify on|off]", "the damage rect; verify renders every frame\n"
                                     "twice and reports pixels the damage rect missed\n"
                                     "verify skew <ms>: the check's render that much later, 0..100\n"
                                     "shrink [N]: window damage shrunk for N frames (a positive control)",
        run_damage),
    RUN("watchdog", "[<ms>|off]", "slow-frame threshold, and how often it fired", run_watchdog),
    RUN("frameio", "[trace on|off]", "what the WM's thread read (fs_calls: every filesystem call)\n"
                                     "trace: log each phase's calls", run_frameio),
    RUN("idle", "[start|stop|screenoff]", "the idle clock, the screensaver and the screen, as JSON",
        run_idle),
    RUN("background", "", "the background client (a live wallpaper), as one JSON line", run_background),
    RUN("shell", "[open|close|desk on|off]", "the desktop shell and its Start menu, as one JSON line\n"
                                             "desk on|off: the desktop's icons drawn by the shell (a TEST lever)", run_shell),
    RUN("desklets", "", "the desklet host and each desklet, as one JSON line", run_desklets),
    RUN("watch", "X Y W H | ID | off ID|all", "a rect of the composed frame, recorded at each change:\n"
                                              "X Y W H arms one; ID: its frames and changes, as JSON", run_watch),

    GROUP("Test levers:"),
    RUN("pingtimeout", "[<ticks>]", "not-responding timeout (a TEST lever)", run_pingtimeout),
    RUN("pinginterval", "[<ticks>]", "how often every client is asked (a TEST lever)", run_pinginterval),
    RUN("evline", "[<events>]", "input a slow client's backlog may hold (a TEST lever)", run_evline),
};

#define DEBUG_CMD_COUNT ((int)(sizeof DEBUG_CMDS / sizeof DEBUG_CMDS[0]))
#define HELP_COL 24   // where the help text starts, past the synopsis

static void usage(struct dbg_out *o) {
    dbg_out_write(o, "gui subcommands (all of these work while the desktop is up):\r\n");
    for (int i = 0; i < DEBUG_CMD_COUNT; i++) {
        const struct dbg_cmd *c = &DEBUG_CMDS[i];
        if (!c->name) { dbg_out_printf(o, "%s\r\n", c->help); continue; }
        int n = 2 + (int)k_strlen(c->name);
        dbg_out_printf(o, "  %s", c->name);
        if (c->args[0]) {
            dbg_out_printf(o, " %s", c->args);
            n += 1 + (int)k_strlen(c->args);
        }
        if (n >= HELP_COL) dbg_out_write(o, "  ");   // a long synopsis: two spaces, unaligned
        else do dbg_out_write(o, " "); while (++n < HELP_COL);
        for (const char *h = c->help; *h;) {
            char chunk[64];   // a line of any length, written a piece at a time
            int k = 0;
            while (*h && *h != '\n' && k < (int)sizeof chunk - 1) chunk[k++] = *h++;
            chunk[k] = '\0';
            dbg_out_write(o, chunk);
            if (*h && *h != '\n') continue;
            dbg_out_write(o, "\r\n");
            if (!*h) break;
            h++;
            col_str(o, "", HELP_COL);
        }
    }
    dbg_out_write(o, "Injected input enters at the WM loop, below the PS/2 driver -- it tests\r\n");
    dbg_out_write(o, "WM/app logic, not the mouse driver. It is also asynchronous: the events\r\n");
    dbg_out_write(o, "drain one per frame, so allow ~100ms before reading the result back.\r\n");
}

static int run_help(struct dbg_out *o, char *p) {
    (void)p;
    usage(o);
    return 1;
}

int wm_debug_dispatch_out(char *line, struct dbg_out *o) {
    char *p = line;
    char *sub = next_tok(&p);
    if (!sub) { usage(o); return 1; }

    for (int i = 0; i < DEBUG_CMD_COUNT; i++) {
        const struct dbg_cmd *c = &DEBUG_CMDS[i];
        if (!c->name || k_strcmp(c->name, sub) != 0) continue;
        if (c->report) { c->report(o, wants_json(p)); return 1; }
        if (wm_debug_foreign && c->run != run_help) {   // wm_debug.h
            dbg_out_printf(o, "gui: %s acts on this desktop -- only root or its own account may ask\r\n",
                           c->name);
            return 1;
        }
        return c->run(o, p);
    }
    return 0;
}
