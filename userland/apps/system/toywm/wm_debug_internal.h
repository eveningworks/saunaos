#ifndef WM_DEBUG_INTERNAL_H
#define WM_DEBUG_INTERNAL_H

// What the wm_debug*.c files share, and nothing else in toywm includes:
// wm_debug.h stays the face the rest of the compositor sees. wm_debug.c's
// top comment says which file holds what.
#include "wm_internal.h"
#include "wm_debug.h"
#include "kapi.h"
#include "rt/sys.h"
#include <stdint.h>

// --- argument parsing (wm_debug.c) -----------------------------------
char *next_tok(char **p);
int parse_int(const char *s, int *out);
int take_json_flag(char *rest);
int wants_json(char *rest);

// --- the reply's helpers (wm_debug_out.c) ----------------------------
void dbg_out_jstr(struct dbg_out *o, const char *s);
void col_str(struct dbg_out *o, const char *s, int width);
void col_int(struct dbg_out *o, int v, int width);

// --- the injected-input queues (wm_debug_queue.c) --------------------

// Deep enough for the longest sequence any single command enqueues -- a
// drag is move, press, N interpolated held moves, release. Overflow
// drops the tail and says so rather than wrapping silently, because a
// half-delivered drag looks like a WM bug rather than a full queue.
#define INJECT_MAX 64

int inject_push(int x, int y, uint8_t buttons);
int inject_room(int events);   // the queue takes that many more
int wm_debug_injected_at(int *x, int *y);   // the last injected event's place, once: 1 when there is a new one
int key_push(int code, uint8_t mods, int down);
int cmd_wheel_push(int delta);
int cmd_drag_paced(int x0, int y0, int x1, int y1, int steps, int hz);
// `gui key`'s word and modifiers, which `gui input`'s key steps share
// (wm_debug_drive.c).
int key_parse(const char *s, char *rest, int *out_code, uint8_t *out_mods, int *out_down);

// --- the commands, for wm_debug.c's table ----------------------------
//
// A REPORT takes `--json` anywhere on its line and nothing else; the
// table hands it wants_json(). A RUN handler parses its own arguments
// from `p`, the rest of the line -- and wants_json() consumes what it
// scans, so it takes its positional arguments BEFORE asking for the flag.
// Every handler answers 1: the command was recognised.

// wm_debug_windows.c
void cmd_windows(struct dbg_out *o, int json);
void cmd_state(struct dbg_out *o, int json);
int run_widgets(struct dbg_out *o, char *p);
int run_probe(struct dbg_out *o, char *p);
int run_sync(struct dbg_out *o, char *p);

// wm_debug_drive.c
int run_apps(struct dbg_out *o, char *p);
int run_open(struct dbg_out *o, char *p);
int run_spawn(struct dbg_out *o, char *p);
int run_close(struct dbg_out *o, char *p);
int run_endtask(struct dbg_out *o, char *p);
int run_kill(struct dbg_out *o, char *p);
int run_resize(struct dbg_out *o, char *p);
int run_move(struct dbg_out *o, char *p);
int run_warp(struct dbg_out *o, char *p);
int run_hold(struct dbg_out *o, char *p);
int run_toast(struct dbg_out *o, char *p);
void cmd_hold(int on);
int run_click(struct dbg_out *o, char *p);
int run_rclick(struct dbg_out *o, char *p);
int run_drag(struct dbg_out *o, char *p);
int run_key(struct dbg_out *o, char *p);
int run_wheel(struct dbg_out *o, char *p);
int run_prompt(struct dbg_out *o, char *p);

// wm_debug_queue.c
int run_input(struct dbg_out *o, char *p);

// wm_debug_desktop.c
void cmd_menu(struct dbg_out *o, int json);
void cmd_ctxmenu(struct dbg_out *o, int json);
void cmd_dialog(struct dbg_out *o, int json);
void cmd_tooltip(struct dbg_out *o, int json);
void cmd_peek(struct dbg_out *o, int json);
void cmd_switcher(struct dbg_out *o, int json);
void cmd_dnd(struct dbg_out *o, int json);
void cmd_snaplayout(struct dbg_out *o, int json);
void cmd_notify(struct dbg_out *o, int json);
void cmd_quick(struct dbg_out *o, int json);
void cmd_taskbar(struct dbg_out *o, int json);
void cmd_icons(struct dbg_out *o, int json);
int run_pins(struct dbg_out *o, char *p);
int run_leave(struct dbg_out *o, char *p);
int run_login(struct dbg_out *o, char *p);
int run_osk(struct dbg_out *o, char *p);

// wm_debug_tray.c
void cmd_calendar(struct dbg_out *o, int json);
void cmd_volume(struct dbg_out *o, int json);
void cmd_brightness(struct dbg_out *o, int json);
void cmd_network(struct dbg_out *o, int json);
void cmd_layout(struct dbg_out *o, int json);
void cmd_battery(struct dbg_out *o, int json);
void cmd_thermal(struct dbg_out *o, int json);
void cmd_remote(struct dbg_out *o, int json);
void cmd_drives(struct dbg_out *o, int json);

// wm_debug_compositor.c
void cmd_fb(struct dbg_out *o, int json);
int run_compositor(struct dbg_out *o, char *p);
int run_latency(struct dbg_out *o, char *p);
int run_frames(struct dbg_out *o, char *p);
int run_pacing(struct dbg_out *o, char *p);
int run_present(struct dbg_out *o, char *p);
int run_simd(struct dbg_out *o, char *p);
int run_damage(struct dbg_out *o, char *p);
int run_watchdog(struct dbg_out *o, char *p);
int run_frameio(struct dbg_out *o, char *p);
int run_idle(struct dbg_out *o, char *p);
int run_background(struct dbg_out *o, char *p);
int run_desklets(struct dbg_out *o, char *p);
int run_shell(struct dbg_out *o, char *p);
// windows[] index <-> the number `gui windows` gives that window.
int wm_debug_nth(int i);
int wm_debug_from_nth(int n);
int run_pingtimeout(struct dbg_out *o, char *p);
int run_pinginterval(struct dbg_out *o, char *p);
int run_evline(struct dbg_out *o, char *p);

// wm_debug_watch.c
int run_watch(struct dbg_out *o, char *p);

#endif
