// w16.c -- run a 16-bit Windows program (docs/design/w16-design.md). Its parts
// live in userland/utils/w16/; this is main() and the MAIN thread's half of a
// running program: the toywm window -- undecorated, because frame16.c
// draws the Windows 3.1 frame -- and input turned into Win16 messages.
// The program itself runs on the task thread (task16.c).
//
// THE FILE IS HOSTILE INPUT, and so is the code in it: the process gives
// up everything it will not need before it reads a byte, and refuses to
// run if it cannot.
#include <errno.h>
#include <sys/stat.h>
#include <time.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/wait.h>
#include "font_shm.h"
#include "keyboard.h"
#include "input_keys.h"   // INPUT_KEY_LEFTALT: Alt by itself
#include "win_proto.h"
#include "base/uargs.h"
#include "base/umd.h"
#include "base/uwinsetup.h"   // --install
#include "base/uclip_page.h"   // CLIP_SHM_NAME: the clipboard an EDIT copies to
#include "base/udrive.h"   // a disc image mounted as a drive
#include "base/uiso.h"
#include "base/ufatimg.h"
#include "rt/sys.h"
#include "query_abi.h"
#include "sound_abi.h"   // SND_SERVER_NAME, SND_CLIENT_PREFIX: the daemon w16 may reach
#include "media/uimg.h"
#include "ui/uapp.h"
#include "ui/ucrt.h"
#include "ui/ugfx.h"
#include "ui/uui_anim.h"
#include "utils/w16/w16_internal.h"
#include "utils/w16/mz.h"
#include "utils/w16/dos16.h"   // dos16_parse_speed(): --cycles
#include "utils/w16/pic16.h"
#include "common/w16prefs.h"
#include "base/ufile.h"
#include "base/udirs.h"

extern char **environ;

#define W16_FILE_MAX (16u << 20)   // NE files are at most a few MiB

static int g_info, g_check, g_fonts, g_sounds, g_prompt;
static char g_tail[127];                 // the program's command line: DOS's 126 characters
static const char *g_trace_path;
static const char *g_why;                // --why CALL
static const char *g_install;            // --install DISKS
static int g_dry_run, g_replace_ini, g_groups, g_no_jit;
static const char *g_jit_threshold, *g_stats_path, *g_cycles, *g_exit_after;
const char *g_w16_dos_keys;
uint64_t g_w16_dos_exit_ms;
uint8_t g_w16_dos_speed;
uint32_t g_w16_dos_cycles;
static char g_exe[W16_PATH_MAX];         // the program, as an absolute path: its settings' key

static const struct uargs_opt OPTS[] = {
    { "info", 'i', NULL, "print the program's segments and the functions it imports", &g_info, NULL, 0 },
    { "prompt", 0, NULL, "open a DOS prompt in the folder FILE names (drive C: without one), in a window "
      "that closes at EXIT", &g_prompt, NULL, 0 },
    { "check", 'c', NULL, "list what the program imports, which of it w16 has, its kind, and the icon; "
      "several FILEs, each answer after a `checked STATUS LENGTH FILE` line", &g_check, NULL, 0 },
    { "fonts", 'f', NULL, "list Windows 3.11's own fonts found on drive C:, with a sample of each face",
      &g_fonts, NULL, 0 },
    { "sounds", 's', NULL, "list each sound event, the file it plays and whether drive C: has it",
      &g_sounds, NULL, 0 },
    { "trace", 't', "FILE", "log every Windows call the program makes to FILE (Wine's +relay)",
      NULL, &g_trace_path, 0 },
    { "why", 'w', "CALL", "say what CALL (USER.121) does and how w16 answers it, from the calls page",
      NULL, &g_why, 0 },
    { "skip-missing", 0, NULL, "answer a call w16 lacks with 0 and run on, naming it on stderr and in the "
      "last-run record -- the program may get further, or go wrong where nothing says why (the `missing` "
      "setting chooses it for good)", &g_w16_skip_missing, NULL, 0 },
    { "install", 0, "DISKS", "install Windows 3.x onto drive C: from its disks: a folder of their files, "
      "a folder per disk, or the floppy images", NULL, &g_install, 0 },
    { "dry-run", 'n', NULL, "with --install, say what would go where and change nothing", &g_dry_run, NULL, 0 },
    { "replace-ini", 0, NULL, "with --install, make WIN.INI, SYSTEM.INI and CONTROL.INI afresh even "
      "where drive C: has them", &g_replace_ini, NULL, 0 },
    { "groups", 'g', NULL, "make Program Manager a group for each of Retro Launcher's folders, on drive C: "
      "(RL1.GRP...), and take away those of folders no longer in the list", &g_groups, NULL, 0 },
    { "no-jit", 0, NULL, "run a program's protected-mode code in the interpreter only, as the `jit` setting "
      "off does: for a program the translator breaks, and to tell whether it is the translator", &g_no_jit, NULL, 0 },
    { "jit-threshold", 0, "N", "translate a block of protected-mode code after N arrivals at it (default 50)",
      NULL, &g_jit_threshold, 0 },
    { "cycles", 0, "N", "a DOS program's speed, over its `dos_speed` setting: `auto` runs real mode at 3000 "
      "instructions an emulated millisecond, 26800 once the program is seen to be 32-bit code, and a "
      "protected-mode (DPMI) program as fast as the machine goes, "
      "`max` runs everything that fast, a count from 100 to 2000000 runs everything at that", NULL, &g_cycles, 0 },
    { "trace-words", 0, "OFFS", "with --trace, log these words of the program's data segment beside each "
      "message it dispatches: hex offsets, comma-separated (a0c,21e) -- a program's own state, for "
      "following its logic", NULL, &g_w16_trace_words, 0 },
    { "stats", 0, "FILE", "write where the program's time goes to FILE every few seconds and at its end: "
      "its own code against each module's calls, MIPS, and what the JIT did", NULL, &g_stats_path, 0 },
    { "keys", 0, "SCRIPT", "type SCRIPT into a DOS program as it runs, from its 100th emulated ms: a key "
      "each 30 ms, \\e Esc and \\r Enter, {wN} N ms of nothing, {until X,Y=RRGGBB} until the picture's "
      "pixel is that colour -- for driving a program from afar (`remote.py launch`); @FILE reads it from FILE",
      NULL, &g_w16_dos_keys, 0 },
    { "exit-after", 0, "SECONDS", "close a DOS program's window after SECONDS of its emulated time, as "
      "Close would: a timed run whose --stats are its last", NULL, &g_exit_after, 0 },
    { 0 },
};

static const struct uargs_prog PROG = {
    .name = "w16",
    .usage = "FILE [ARGUMENT...]\n--prompt [FOLDER]\n--info FILE\n--check FILE...\n--fonts\n--sounds\n--why CALL\n"
             "--install DISKS [--dry-run] [--replace-ini]\n--groups",
    .summary = "Run a 16-bit Windows (Windows 3.x) program or a DOS program in a window, or with --info\n"
               "list what an NE executable holds and the Windows functions it imports.\n"
               "Only a few functions are implemented so far: a program that calls one\n"
               "that is not ends, naming it.",
    .opts = OPTS,
    .first_operand_ends_options = 1,               // `w16 QUAKE.EXE -nocdaudio`: the program's own
    .notes = "Exit status: the program's own, 1 the file was refused, 2 a usage error.\n"
             "A program that faults, or calls a function w16 does not have, ends w16\n"
             "with SIGABRT and a crash report that names why.",
};

static uint8_t *slurp(const char *path, uint32_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t *buf = NULL;
    size_t cap = 0, n = 0;
    for (;;) {
        if (n == cap) {
            if (cap >= W16_FILE_MAX) { free(buf); fclose(f); *size = UINT32_MAX; return NULL; }
            cap = cap ? cap * 2 : 64 * 1024;
            uint8_t *nb = realloc(buf, cap);
            if (!nb) { free(buf); fclose(f); return NULL; }
            buf = nb;
        }
        size_t got = fread(buf + n, 1, cap - n, f);
        if (got == 0) break;
        n += got;
    }
    fclose(f);
    *size = (uint32_t)n;
    return buf;
}

// --- the main thread's half -------------------------------------------------

static int g_pressed;                    // HIT_MIN/HIT_MAX while held, else 0
static uint64_t g_sysmenu_tick;          // the last press on the control-menu box
static uint64_t g_caption_tick;          // the last press on the caption, for its double click
static struct w16_menu g_menu;           // the control menu
// ...a CHILD's, when g_menu_child names it (an MDI document's): its choices go to that window, and a
// second press on its box (g_child_box, window pixels at 1x) within the double-click time closes it.
static uint16_t g_menu_child;
static int g_child_box[4];
static struct w16_msgbox g_box;          // the Application Error box, once the program stopped
static int g_faulted;
static unsigned g_buttons;               // the mouse buttons down, as the program last heard

// The client-area mouse message for a button: down or up.
static uint16_t button_msg(unsigned bit, int down) {
    if (bit == 1) return down ? WM_LBUTTONDOWN : WM_LBUTTONUP;
    return down ? WM_RBUTTONDOWN : WM_RBUTTONUP;
}

// MK_* for wParam: the buttons down now, and Shift and Ctrl.
static uint16_t mk_flags(unsigned buttons) {
    unsigned b = WIN_MOUSE_BUTTONS(buttons), m = WIN_MOUSE_MODS(buttons);
    return (uint16_t)((b & 1 ? MK_LBUTTON : 0) | (b & 2 ? MK_RBUTTON : 0) |
                      (m & KEY_MOD_SHIFT ? 0x0004 : 0) | (m & KEY_MOD_CTRL ? 0x0008 : 0));
}

// The program hears the mouse in its client area -- or anywhere, while it
// holds the capture (SetCapture), as Minesweeper's press on a square does.
static int mouse_is_programs(enum w16_hit hit) {
    return hit == HIT_CLIENT || g_w16.capture;
}

// A press, a release or a move at window point (x, y), for the window
// of the program's under it (or holding the capture).
static int client_mouse(uint16_t msg, uint16_t wp, int x, int y) {
    int cx, cy, cw, ch;
    w16_client_rect(&g_w16.win, &cx, &cy, &cw, &ch);
    return w16_route_mouse(&g_w16, &g_w16.win, msg, wp, x - cx, y - cy);
}

static void syscommand(unsigned sc) {
    w16_post_msg(&g_w16, g_w16.win.hwnd, WM_SYSCOMMAND, (uint16_t)sc, 0);
}

// --- the screen effect (ui/ucrt.h) over the client area ----------------------------
//
// fx16.c's, over the client's screen rect only, a scanline per 3.1 row. g_fx's rect is where it last
// ran, in window pixels: the pointer is mapped through the curve there.
static struct w16_fx g_fx;

// The control menu's Screen effect items: ids past a 16-bit WM_SYSCOMMAND's,
// so no program's own item can be one, and never sent to the program.
#define FX_ID 0x10000u                   // + 0 Off, + 1 + i ucrt_presets[i], + FX_CUSTOM
#define FX_CUSTOM W16_FX_CUSTOM          // its own look, on: shown only when it has one

static void draw_effect(struct ugfx_surface *s, int cx, int cy, int cw, int ch) {
    int x = w16_up(cx), y = w16_up(cy), w = w16_up(cx + cw) - x, h = w16_up(cy + ch) - y;
    w16_fx_draw(&g_fx, s, x, y, w, h, ch, g_w16_prefs.effect, &g_w16_prefs.crt);
}

// Where a window point the program asked for (SetCursorPos) shows on the
// curved glass, so the pointer lands on what it drew there.
static void warp_to_glass(int *x, int *y) { w16_fx_to_glass(&g_fx, x, y); }

// A window point as the program drew it: on the curved glass, the point
// that was drawn where it shows (the bezel, the nearest point on the glass).
static void unwarp(int *x, int *y) {
    // A menu or the error box is flat, over the glass: its points are its own.
    if (w16_menu_open_p(&g_menu) || w16_bar_open_in(g_w16.win.hwnd) || g_faulted) return;
    w16_fx_from_glass(&g_fx, x, y);
}

// FULLSCREEN: a main window with no caption that covers the program's 640 x 480 screen -- a game's, a
// setup's backdrop -- fills SaunaOS's, as it filled 3.1's: its picture scaled by the largest quarter
// step that fits (the 4:3 kept: 2.25x on a 1080-line panel), centred on black. THE PROGRAM'S SCALE
// BECOMES THAT FIT while no dialog has a window of its own, so the dialogs it opens over the picture
// are drawn and placed at the picture's scale (Sierra's Setup); it is put back on leaving. With a
// dialog already open only this window's picture and pointer go through g_full_q.
static int g_full, g_full_q = 4, g_full_ox, g_full_oy, g_prog_q;

void w16_full_origin(int *ox, int *oy) {
    *ox = g_full ? g_full_ox : 0;
    *oy = g_full ? g_full_oy : 0;
}

static int covers_screen(void) {   // under the w16 lock
    const struct w16_wnd *win = &g_w16.win;
    return !(win->style & WS_CAPTION) && win->w >= W16_SCREEN_W && win->h >= W16_SCREEN_H && !g_w16_desktop_frame;
}

// The fit for a screen of sw x sh, and where the window's picture sits on it.
static void full_fit(int sw, int sh) {
    int q = sw * 4 / W16_SCREEN_W < sh * 4 / W16_SCREEN_H ? sw * 4 / W16_SCREEN_W : sh * 4 / W16_SCREEN_H;
    g_full_q = q < 1 ? 1 : q;
    g_full_ox = (sw - (g_w16.win.w * g_full_q + 2) / 4) / 2;
    g_full_oy = (sh - (g_w16.win.h * g_full_q + 2) / 4) / 2;
}

// Into or out of fullscreen as the window now does or does not cover the screen.
static void update_full(struct uapp *a) {
    pthread_mutex_lock(&g_w16.lock);
    int want = covers_screen(), ww = w16_up(g_w16.win.w), wh = w16_up(g_w16.win.h);
    int fits_vga = g_w16.win.w == W16_SCREEN_W && g_w16.win.h == W16_SCREEN_H;
    pthread_mutex_unlock(&g_w16.lock);
    // The 640 x 480 it was written for, as the screen's own mode where that is wanted (Options > Display);
    // a larger one has the desktop's.
    int own = want && g_w16_prefs.own_mode != W16_OWNMODE_NEVER && fits_vga;
    if (own) uapp_set_screen_mode(a, W16_SCREEN_W, W16_SCREEN_H, 60, g_w16_prefs.own_mode == W16_OWNMODE_ALWAYS);
    else uapp_set_screen_mode(a, 0, 0, 0, 0);
    if (want == g_full) return;
    g_full = want;
    if (want) g_prog_q = g_w16_q;
    else if (g_prog_q) g_w16_q = g_prog_q;
    if (!want) ww = w16_up(g_w16.win.w), wh = w16_up(g_w16.win.h);
    uapp_set_fullscreen(a, want);
    if (!want) uapp_resize(a, ww, wh);
    uapp_redraw(a);
}

// Window pixels to the program's 1x.
static void to_w16(int *x, int *y) {
    if (g_full) {
        *x = w16_point_down(*x - g_full_ox, g_full_q);
        *y = w16_point_down(*y - g_full_oy, g_full_q);
        return;
    }
    unwarp(x, y);
    *x = w16_down(*x);
    *y = w16_down(*y);
}

// The program's 1x to window pixels: to_w16() backwards, the fullscreen picture's fit and place too.
static void from_w16(int *x, int *y) {
    if (g_full) {
        *x = g_full_ox + w16_point_up(*x, g_full_q);
        *y = g_full_oy + w16_point_up(*y, g_full_q);
        return;
    }
    *x = w16_point_up(*x, g_w16_q);
    *y = w16_point_up(*y, g_w16_q);
    warp_to_glass(x, y);
}

// The control menu: 3.1's, then the program's own items, then the effect's.
static void build_control_menu(void) {
    g_menu_child = 0;
    w16_sysmenu_build(&g_menu, &g_w16);
    if (g_w16_desktop_frame) return;
    w16_menu_add(&g_menu, "", "", 0, 0);
    struct w16_menu *fx = w16_menu_add_sub(&g_menu, "Scr&een effect", 0);
    if (!fx) return;
    int on = g_w16_prefs.effect && ucrt_look_on(&g_w16_prefs.crt), p = ucrt_preset_of(&g_w16_prefs.crt);
    w16_menu_add(fx, "&Off", "", FX_ID, on ? 0 : W16_MF_CHECKED);
    // ucrt_presets' names with a letter each, none Off's.
    static const char *const names[] = { "&Subtle", "So&ft CRT", "&Classic CRT", "C&urved" };
    _Static_assert(sizeof names / sizeof names[0] == UCRT_PRESET_COUNT, "a menu name per ucrt preset");
    for (int i = 0; i < UCRT_PRESET_COUNT; i++)
        w16_menu_add(fx, names[i], "", FX_ID + 1 + (unsigned)i, on && p == i ? W16_MF_CHECKED : 0);
    // A look of its own (Retro Launcher's Customise) stays reachable after Off.
    if (p < 0 && ucrt_look_on(&g_w16_prefs.crt))
        w16_menu_add(fx, "Cus&tom", "", FX_ID + FX_CUSTOM, on ? W16_MF_CHECKED : 0);
}

void w16_effect_choose(unsigned k, int keep) {
    g_w16_prefs.effect = k > 0;
    if (k > 0 && k <= UCRT_PRESET_COUNT) g_w16_prefs.crt = ucrt_presets[k - 1];
    if (!keep) return;
    // The sandbox keeps this process from writing its settings: hlpbroker
    // saves them, for this program only.
    char line[32];
    int n = snprintf(line, sizeof line, "EFFECT\t%s\n", k == FX_CUSTOM ? "custom" : ucrt_effect_word((int)k));
    if (g_w16_help_fd < 0 || write(g_w16_help_fd, line, (size_t)n) < 0)
        fprintf(stderr, "w16: could not save the screen effect\n");
}

int w16_keep_setting(const char *key, const char *word) {
    char line[64];
    int n = snprintf(line, sizeof line, "SET\t%s\t%s\n", key, word);
    if (n >= (int)sizeof line || g_w16_help_fd < 0 || write(g_w16_help_fd, line, (size_t)n) != n) {
        fprintf(stderr, "w16: could not keep %s for the next start\n", key);
        return -1;
    }
    return 0;
}

int w16_keep_default(const char *key, const char *word) {
    char line[64];
    int n = snprintf(line, sizeof line, "DEFAULT\t%s\t%s\n", key, word);
    if (n >= (int)sizeof line || g_w16_help_fd < 0 || write(g_w16_help_fd, line, (size_t)n) != n) {
        fprintf(stderr, "w16: could not keep %s for every program\n", key);
        return -1;
    }
    return 0;
}

// Off (0), preset k - 1, or FX_CUSTOM (its own look, on), now and from now
// on: the program's own setting.
static void set_effect(struct uapp *a, unsigned k) {
    w16_effect_choose(k, 1);
    uapp_redraw(a);
}

// A control-menu choice: the effect's, or a WM_SYSCOMMAND for the program.
static void control_chosen(struct uapp *a, unsigned id) {
    if (g_menu_child) w16_post_msg(&g_w16, g_menu_child, WM_SYSCOMMAND, (uint16_t)id, 0);
    else if (id >= FX_ID && id <= FX_ID + FX_CUSTOM) set_effect(a, id - FX_ID);
    else syscommand(id);
}

static int bar_open(void);
static void bar_request(struct uapp *a, int pos, int by_key);

// A captioned child's control menu, opened at its box (or over its icon), in the main window: a
// maximized child's box is the bar's first title, opened as one.
static void child_menu(struct uapp *a, uint16_t hwnd, int by_key) {
    if (w16_menu_open_p(&g_menu) || bar_open()) return;
    pthread_mutex_lock(&g_w16.lock);
    struct w16_wnd *x = w16_wnd_get(&g_w16, hwnd);
    int ok = x && x->kind == W16_K_CHILD && w16_wnd_top(&g_w16, x) == &g_w16.win && (x->style & WS_SYSMENU);
    int maxed = ok && x->maximized, box[4] = { 0 };
    if (ok && !maxed) {
        int ox, oy, l, t, r, b, cx, cy, cw, ch;
        w16_wnd_origin(&g_w16, x, &ox, &oy);
        w16_wnd_insets(x, &l, &t, &r, &b);
        w16_client_rect(&g_w16.win, &cx, &cy, &cw, &ch);
        int f = x->iconic ? 0 : w16_border_of(x->style);
        box[0] = cx + ox - l + f;
        box[1] = cy + oy - t + f;
        box[2] = x->iconic ? x->w : W16_MBMP_W - 1;
        box[3] = x->iconic ? x->h : W16_CAPTION - 1;
        w16_child_sysmenu_build(&g_menu, x);
    }
    pthread_mutex_unlock(&g_w16.lock);
    if (maxed) { bar_request(a, 0, by_key); return; }
    if (!ok) return;
    g_menu_child = hwnd;
    memcpy(g_child_box, box, sizeof box);
    g_sysmenu_tick = sys_ticks();
    w16_menu_open(&g_menu, box[0], box[1], box[2], box[3], by_key);
    uapp_redraw(a);
}

// --- the menu bar: barmode16.c's, in this window -------------------------------------

static int bar_open(void) { return w16_bar_open_in(g_w16.win.hwnd); }
static struct w16_menu *bar_menu(void) { return w16_bar_menu(g_w16.win.hwnd); }

static void bar_request(struct uapp *a, int pos, int by_key) {
    (void)a;
    w16_menu_close(&g_menu);
    w16_bar_request(&g_w16, g_w16.win.hwnd, pos, by_key);
}

static void bar_close(struct uapp *a) {
    (void)a;
    w16_bar_forget(&g_w16, g_w16.win.hwnd);
}

// The bar title under window point x, y, or -1.
static int bar_title(int x, int y) {
    int bx, by, bw, bh;
    pthread_mutex_lock(&g_w16.lock);
    w16_frame_menubar(&g_w16.win, &bx, &by, &bw, &bh);
    int t = bh ? w16_menubar_title_at(&g_w16.win, x - bx, y - by, 0, 0, 0) : -1;
    pthread_mutex_unlock(&g_w16.lock);
    return t;
}

static void bar_choose(struct uapp *a, unsigned id) {
    (void)a;
    w16_bar_choose(&g_w16, id);
}

static int maximized(void) {
    pthread_mutex_lock(&g_w16.lock);
    int m = g_w16.win.maximized;
    pthread_mutex_unlock(&g_w16.lock);
    return m;
}

// What happened the last time the program ran, for the launcher: "<seconds since 1970> ended" or
// "... stopped <the fault's headline>", then the call it lacked, each call answered 0 and the trace
// written (w16prefs.h) -- or a DOS run's `exit` and `used` lines, `more`.
void w16_record_last(const char *what, const char *missing, const char *more) {
    char path[W16_PROG_PATH];
    w16_prog_last(g_exe, path, sizeof path);
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%ld %s\n", (long)time(0), what);
    if (missing && missing[0]) fprintf(f, W16_LAST_MISSING "%s\n", missing);
    if (more) fputs(more, f);
    w16_zeroed_write(f);
    if (g_w16_trace && g_trace_path && g_trace_path[0] == '/') fprintf(f, W16_LAST_TRACE "%s\n", g_trace_path);
    fclose(f);
}

int w16_picture_there(int which) {
    char path[W16_PROG_PATH];
    w16_prog_picture(g_exe, which, path, sizeof path);
    return path[0] && access(path, R_OK) == 0;
}

int w16_picture_save(int which, const struct pic16_shot *s) {
    char path[W16_PROG_PATH], part[W16_PROG_PATH + 8];
    w16_prog_picture(g_exe, which, path, sizeof path);
    if (!path[0]) return -1;
    // Renamed over: the launcher never reads half of one.
    snprintf(part, sizeof part, "%s.part", path);
    size_t n = (size_t)s->w * (size_t)s->h;
    struct uimg im = { .w = s->w, .h = s->h, .px = malloc(sizeof *im.px * n) };
    if (!im.px) return -1;
    for (size_t i = 0; i < n; i++) im.px[i] = s->px[i] | 0xFF000000u;
    int bad = uimg_save(part, &im, "qoi") < 0 || rename(part, path) < 0;
    uimg_free(&im);
    if (!bad) return 0;
    fprintf(stderr, "w16: cannot keep the picture %s: %s\n", path, uimg_last_error());
    unlink(part);
    return -1;
}

void w16_picture_end(const struct pic16 *p) {
    int title;
    const struct pic16_shot *s = pic16_pick(p, &title);
    if (!s) return;
    int ok = w16_picture_save(title ? W16_PIC_TITLE : W16_PIC_SCENE, s) == 0;
    fprintf(stderr, "w16: %s: its picture is %s, %dx%d\n", g_exe, title ? "a title screen" : "a scene", s->w, s->h);
    if (!ok || !title) return;
    char path[W16_PROG_PATH];                    // nothing shows a scene once there is a title
    w16_prog_picture(g_exe, W16_PIC_SCENE, path, sizeof path);
    if (path[0]) unlink(path);
}

void w16_record_modes3d(struct dos16 *d) {
    char path[W16_PROG_PATH];
    w16_prog_modes3d(g_exe, path, sizeof path);
    if (path[0]) voodoo16_report_missed(d, g_exe, path);
}

static void picture_end(void);
static void record_fault(void) {
    picture_end();
    char head[160], missing[sizeof g_w16.missing];
    size_t n = strcspn(g_w16_fault, "\n");
    snprintf(head, sizeof head, "stopped %.*s", (int)(n < 150 ? n : 150), g_w16_fault);
    // The call it lacked, "USER.7 (ExitWindows)" in the task's words, as "USER.7 ExitWindows".
    int k = 0;
    for (const char *c = g_w16.missing; *c && k < (int)sizeof missing - 1; c++)
        if (*c != '(' && *c != ')') missing[k++] = *c;
    missing[k] = 0;
    w16_record_last(head, missing, 0);
}

// The program stopped and its box is answered (or could not be shown):
// end with its message as the crash report's headline.
static void end_faulted(void) {
    w16_msgbox_close(&g_box);
    record_fault();
    abort();
}

static void do_syscmd(struct uapp *a, int sc) {
    switch (sc) {
    case SC_MINIMIZE: uapp_minimize(a); break;
    case SC_MAXIMIZE: uapp_set_maximized(a, 1); break;
    case SC_RESTORE:  uapp_set_maximized(a, 0); break;
    case SC_KEYMENU:
        if (!w16_menu_open_p(&g_menu) && (g_w16.win.style & WS_SYSMENU)) {
            int x, y, w, h;
            w16_frame_sysbox(&g_w16.win, &x, &y, &w, &h);
            build_control_menu();
            w16_menu_open(&g_menu, x, y, w, h, 1);
        }
        break;
    default: break;
    }
}

static void on_open(struct uapp *a) {
    pthread_mutex_lock(&g_w16.lock);
    int pending = g_w16.pending_syscmd, above = g_w16.pending_above;
    g_w16.pending_syscmd = g_w16.pending_above = 0;
    // The title as it is NOW: a program that retitled its window before
    // this one was up (Notepad's "Notepad - FILE.TXT") posted to no one.
    char *title = g_w16.win.text ? strdup(g_w16.win.text) : 0;
    // ...and the size: Calculator shrinks its scientific dialog to the
    // standard one before showing it, and that W16_POST_SIZE was dropped too.
    int ww = w16_up(g_w16.win.w), wh = w16_up(g_w16.win.h);
    pthread_mutex_unlock(&g_w16.lock);
    if (title) uapp_set_title(a, title);
    free(title);
    if (ww != uapp_width(a) || wh != uapp_height(a)) uapp_resize(a, ww, wh);
    if (pending) do_syscmd(a, pending);   // ShowWindow(SW_MAXIMIZE) before the window was up
    update_full(a);                       // a game's window, the screen's size from the start
    if (above) uapp_set_above(a, above - 1);   // Clock's saved Always on Top, set at start
}

// The window at 1x: the frame, then the client's pixels. At 2x it is
// composed into `g_virt` first and every pixel doubled onto the surface.
static uint32_t *g_virt;
static int g_virt_w, g_virt_h;

// The main window at 1x into `out`: its frame, its menu bar, its client area. Under the w16 lock.
static void paint_window(struct ugfx_surface *out, struct w16_wnd *win) {
    // Lit by its WM_NCACTIVATE (DefWindowProc's), inside the program's SetFocus or on toywm's focus,
    // as the popups' captions are.
    w16_frame_draw(out, win, win->active, w16_menu_open_p(&g_menu) && !g_menu_child ? HIT_SYSMENU : g_pressed);
    int bx, by, bw, bh;
    w16_frame_menubar(win, &bx, &by, &bw, &bh);
    if (bh) w16_menubar_draw(out, &g_w16.win, bx, by, bw, w16_bar_lit(g_w16.win.hwnd));
    int cx, cy, cw, ch;
    w16_client_rect(win, &cx, &cy, &cw, &ch);
    // The last COMPLETE frame (w16_shown), never the buffer the program may
    // be halfway through painting; while a resize waits for its repaint,
    // what the old frame does not cover is the class background.
    int sw, sh;
    const uint32_t *px = w16_shown(win, &sw, &sh);
    if (px && win->fb) {
        int bw2 = sw < win->fbw ? sw : win->fbw, bh2 = sh < win->fbh ? sh : win->fbh;
        if (bw2 < win->fbw || bh2 < win->fbh) {
            int k = win->cls;
            uint32_t bg = k >= 0 && k < g_w16.ncls ? w16_brush_color(g_w16.cls[k].background) : 0xFFFFFF;
            ugfx_fill_rect(out, cx, cy, win->fbw, win->fbh, bg);
        }
        ugfx_blit(out, cx, cy, bw2, bh2, px, sw);
        w16_caret_draw(&g_w16, out, win, cx, cy);
    }
}

// ITS PICTURE FOR RETRO LAUNCHER: the window as it last looked, taken at most every PIC_TICKS of on_tick's 50 ms
// and only when it was drawn since -- not at the end, when the program may have destroyed or blanked it.
#define PIC_TICKS 40
static struct pic16_shot g_pic;
static int g_pic_drawn, g_pic_wait;
static void picture_take(void) {
    struct w16_wnd *win = &g_w16.win;
    if (!g_pic_drawn || g_faulted) return;
    g_pic_drawn = 0;
    pthread_mutex_lock(&g_w16.lock);
    int w = win->w, h = win->h;
    uint32_t *px = w > 0 && h > 0 ? calloc((size_t)w * (size_t)h, sizeof *px) : 0;
    if (px) {
        struct ugfx_surface vs = ugfx_surface_for_pixels(px, w, h);
        paint_window(&vs, win);
    }
    pthread_mutex_unlock(&g_w16.lock);
    static uint32_t t[PIC16_TW * PIC16_TH];
    unsigned lit = 0;
    if (px) {
        pic16_shrink(px, w, h, PIC16_TW, PIC16_TH, t);
        pic16_score(t, &lit);
    }
    if (lit > 20) pic16_keep(&g_pic, px, w, h);  // an all-black window is no picture
    free(px);
}
static void picture_tick(void) {
    if (g_pic_wait > 0) { g_pic_wait--; return; }
    if (!g_pic_drawn) return;
    picture_take();
    g_pic_wait = PIC_TICKS;
}
static void picture_end(void) {
    if (g_pic.px) w16_picture_save(W16_PIC_SCENE, &g_pic);
    free(g_pic.px);
    memset(&g_pic, 0, sizeof g_pic);
}

static void on_draw(struct uapp *a, struct uapp_draw *d) {
    struct ugfx_surface *s = uapp_surface(d);
    struct w16_wnd *win = &g_w16.win;
    g_pic_drawn = 1;
    pthread_mutex_lock(&g_w16.lock);
    struct ugfx_surface vs, *out = s;
    if (g_w16_q != 4 || g_full) {
        if (g_virt_w != win->w || g_virt_h != win->h) {
            free(g_virt);
            g_virt = calloc((size_t)win->w * win->h + 1, 4);
            g_virt_w = g_virt ? win->w : 0;
            g_virt_h = g_virt ? win->h : 0;
        }
        if (g_virt) { vs = ugfx_surface_for_pixels(g_virt, win->w, win->h); out = &vs; }
    }
    paint_window(out, win);
    static struct w16_scaler sc;
    if (g_full && out != s) {
        full_fit(s->w, s->h);
        ugfx_fill_rect(s, 0, 0, s->w, s->h, 0);      // black round the picture
        w16_scaler_show_q(&sc, s, g_full_ox, g_full_oy, g_virt, win->w, win->h, g_full_q);
    } else if (out != s) {
        w16_scaler_show(&sc, s, 0, 0, g_virt, win->w, win->h);
    }
    int cx, cy, cw, ch;
    w16_client_rect(win, &cx, &cy, &cw, &ch);
    pthread_mutex_unlock(&g_w16.lock);
    if (!g_full) draw_effect(s, cx, cy, cw, ch);
    w16_menu_draw(&g_menu);
    if (bar_menu()) w16_menu_draw(bar_menu());
    w16_msgbox_draw(&g_box);
}

static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    to_w16(&x, &y);
    if (g_faulted) {                     // modal: only the box's button
        w16_msgbox_press(&g_box, x, y);
        uapp_redraw(a);
        return;
    }
    w16_bar_unlight(&g_w16, 0);         // a press leaves menu-bar mode, in any window
    unsigned edges;
    enum w16_hit hit = w16_frame_hit(&g_w16.win, x, y, &edges);
    uint64_t now = sys_ticks();
    if (bar_open()) {
        // Another title switches to it, the open one closes it, and any
        // other press is the popup's -- outside it, a close.
        int t = hit == HIT_MENU ? bar_title(x, y) : -1;
        if (t >= 0 && t != w16_bar_pos(g_w16.win.hwnd)) bar_request(a, t, 0);
        else if (t >= 0) bar_close(a);
        else if (!bar_menu() || !w16_menu_press(bar_menu(), x, y)) bar_close(a);
        uapp_redraw(a);
        return;
    }
    if (hit == HIT_MENU && (buttons & 1)) {
        int t = bar_title(x, y);
        if (t >= 0) bar_request(a, t, 0);
        return;
    }
    if (w16_menu_open_p(&g_menu)) {
        // A press in the menu is the menu's; anywhere else closes it and
        // is spent doing so -- except a second press on the box, which
        // is 3.1's double click to close.
        int on_box = g_menu_child ? x >= g_child_box[0] && y >= g_child_box[1] && x < g_child_box[0] + g_child_box[2] &&
                                    y < g_child_box[1] + g_child_box[3]
                                  : hit == HIT_SYSMENU;
        if (!w16_menu_press(&g_menu, x, y) && on_box && now - g_sysmenu_tick <= w16_dclick_ticks()) {
            if (g_menu_child) {
                w16_menu_close(&g_menu);
                w16_post_msg(&g_w16, g_menu_child, WM_SYSCOMMAND, SC_CLOSE, 0);
            } else {
                syscommand(SC_CLOSE);
            }
            g_sysmenu_tick = 0;
        }
        uapp_redraw(a);
        return;
    }
    if (mouse_is_programs(hit)) {
        buttons = w16_mouse_swap(buttons);
        unsigned now_down = WIN_MOUSE_BUTTONS(buttons) & 3, went = now_down & ~g_buttons;
        g_buttons = now_down;
        for (unsigned bit = 1; bit <= 2; bit <<= 1)
            if (went & bit) client_mouse(button_msg(bit, 1), mk_flags(buttons), x, y);
        return;
    }
    if (!(buttons & 1)) return;
    int max = maximized();
    switch (hit) {
    case HIT_CAPTION:
        // A double click maximizes or restores, as on 3.1; a maximized
        // window does not move.
        if (now - g_caption_tick <= w16_dclick_ticks() && (g_w16.win.style & WS_MAXIMIZEBOX)) {
            syscommand(max ? SC_RESTORE : SC_MAXIMIZE);
            g_caption_tick = 0;
            break;
        }
        g_caption_tick = now;
        if (!max) uapp_move_start(a, 0);
        break;
    case HIT_EDGE: if (!max) uapp_move_start(a, edges); break;
    case HIT_MIN: case HIT_MAX:
        g_pressed = hit;
        uapp_redraw(a);
        break;
    case HIT_SYSMENU: {
        int bx, by, bw, bh;
        w16_frame_sysbox(&g_w16.win, &bx, &by, &bw, &bh);
        build_control_menu();
        w16_menu_open(&g_menu, bx, by, bw, bh, 0);
        g_sysmenu_tick = now;
        uapp_redraw(a);
        break;
    }
    default: break;
    }
}

static void on_release(struct uapp *a, int x, int y, unsigned buttons) {
    to_w16(&x, &y);
    if (g_faulted) {
        if (w16_msgbox_release(&g_box, x, y)) end_faulted();
        uapp_redraw(a);
        return;
    }
    if (bar_menu()) {
        unsigned id = w16_menu_release(bar_menu(), x, y);
        if (id && id < W16_MENU_RIGHT) bar_choose(a, id);
        uapp_redraw(a);
        return;
    }
    if (w16_menu_open_p(&g_menu)) {
        unsigned id = w16_menu_release(&g_menu, x, y);
        if (id && id != (unsigned)-1) control_chosen(a, id);
        uapp_redraw(a);
        return;
    }
    unsigned edges;
    enum w16_hit hit = w16_frame_hit(&g_w16.win, x, y, &edges);
    if (g_pressed) {                     // a caption button acts on release, on itself
        if ((int)hit == g_pressed)
            syscommand(hit == HIT_MIN ? SC_MINIMIZE : maximized() ? SC_RESTORE : SC_MAXIMIZE);
        g_pressed = 0;
        uapp_redraw(a);
        return;
    }
    buttons = w16_mouse_swap(buttons);
    unsigned now_down = WIN_MOUSE_BUTTONS(buttons) & 3, went = g_buttons & ~now_down;
    g_buttons = now_down;
    if (mouse_is_programs(hit))
        for (unsigned bit = 1; bit <= 2; bit <<= 1)
            if (went & bit) client_mouse(button_msg(bit, 0), mk_flags(buttons), x, y);
}

// A program's own cursor reaches toywm the first time it is shown, and again
// once its bits or the scale they are drawn at change: g_cursor_at[i] is the
// (generation, scale) toywm holds image i at.
static struct { uint32_t gen; int q; } *g_cursor_at;
static int g_ncursor_at;

static void show_cursor(struct uapp *a, int shape) {
    if (shape >= WIN_CURSOR_IMAGE_BASE) {
        int i = shape - WIN_CURSOR_IMAGE_BASE;
        if (i >= g_ncursor_at) {
            void *q = realloc(g_cursor_at, sizeof *g_cursor_at * (size_t)(i + 1));
            if (!q) return;
            g_cursor_at = q;
            for (int k = g_ncursor_at; k <= i; k++) g_cursor_at[k].gen = 0, g_cursor_at[k].q = 0;
            g_ncursor_at = i + 1;
        }
        static uint32_t argb[W16_CURSOR_IMG_MAX * W16_CURSOR_IMG_MAX];
        static uint8_t inv[W16_CURSOR_IMG_MAX * W16_CURSOR_IMG_MAX];
        int w, h, hx, hy;
        uint32_t gen;
        if (w16_cursor_image(i, g_w16_q, 4, argb, inv, &w, &h, &hx, &hy, &gen) < 0) shape = WIN_CURSOR_DEFAULT;
        else if (g_cursor_at[i].gen != gen || g_cursor_at[i].q != g_w16_q) {
            if (uapp_cursor_image(a, i, w, h, hx, hy, argb, inv) < 0) shape = WIN_CURSOR_DEFAULT;
            else g_cursor_at[i].gen = gen, g_cursor_at[i].q = g_w16_q;
        }
    }
    uapp_set_cursor(a, shape);
}

static int edge_cursor(unsigned edges) {
    int h = edges & (WIN_EDGE_LEFT | WIN_EDGE_RIGHT), v = edges & (WIN_EDGE_TOP | WIN_EDGE_BOTTOM);
    if (h && v)                          // top-left and bottom-right drag along \, the others /
        return !(edges & WIN_EDGE_LEFT) == !(edges & WIN_EDGE_TOP) ? WIN_CURSOR_RESIZE_NWSE : WIN_CURSOR_RESIZE_NESW;
    return h ? WIN_CURSOR_RESIZE_H : v ? WIN_CURSOR_RESIZE_V : WIN_CURSOR_DEFAULT;
}

static void on_motion(struct uapp *a, int x, int y, unsigned buttons) {
    to_w16(&x, &y);
    if (g_faulted) return;
    if (bar_open()) {
        unsigned edges;
        int t = w16_frame_hit(&g_w16.win, x, y, &edges) == HIT_MENU ? bar_title(x, y) : -1;
        if (t >= 0 && t != w16_bar_pos(g_w16.win.hwnd)) { bar_request(a, t, 0); return; }
        if (bar_menu() && w16_menu_motion(bar_menu(), x, y)) uapp_redraw(a);
        return;
    }
    if (w16_menu_open_p(&g_menu)) {
        if (w16_menu_motion(&g_menu, x, y)) uapp_redraw(a);
        return;
    }
    // The pointer takes the shape of the window under it: an edit's I-beam,
    // or over the 3.1 frame's border -- which toywm cannot see -- the
    // resize arrow for the way that edge or corner drags. Under a capture
    // it keeps the shape it had when the capture began.
    unsigned edges;
    int shape = WIN_CURSOR_DEFAULT;
    enum w16_hit hit = w16_frame_hit(&g_w16.win, x, y, &edges);
    if (mouse_is_programs(hit)) shape = client_mouse(WM_MOUSEMOVE, mk_flags(w16_mouse_swap(buttons)), x, y);
    else if (hit == HIT_EDGE && !maximized()) shape = edge_cursor(edges);
    if (shape >= 0) show_cursor(a, shape);
}

// The caret's blink: its window drawn again when it turns on or off.
static void caret_tick(struct uapp *a) {
    static int was = -1;
    pthread_mutex_lock(&g_w16.lock);
    struct w16_wnd *x = g_w16.caret.hwnd ? w16_wnd_get(&g_w16, g_w16.caret.hwnd) : 0, *top = x ? w16_wnd_top(&g_w16, x) : 0;
    int ph = top ? w16_caret_phase(&g_w16, top) : -1;
    uint16_t dlg = top && top != &g_w16.win ? top->hwnd : 0;
    pthread_mutex_unlock(&g_w16.lock);
    if (ph == was) return;
    was = ph;
    if (dlg) w16_dlgwin_redraw(&g_w16, dlg);
    else uapp_redraw(a);
}

static void handle_key(struct uapp *a, int key, unsigned mods);

// A held key's repeats on Windows' timing (input16.c), to the window it was pressed in.
static void key_repeat(struct uapp *a) {
    int key;
    unsigned mods;
    uint16_t dlg;
    for (int n = w16_key_due(&key, &mods, &dlg); n > 0; n--) {
        if (!dlg) { handle_key(a, key, mods); continue; }
        pthread_mutex_lock(&g_w16.lock);
        struct w16_wnd *d = w16_wnd_get(&g_w16, dlg);
        pthread_mutex_unlock(&g_w16.lock);
        if (d && !(w16_bar_has(dlg) && w16_bar_key(&g_w16, key))) w16_route_key(&g_w16, d, key, mods, 0);
    }
}

// The program's thread is running (on_start(), or once its missing DLL was supplied).
static int g_task_started;

static int on_tick(struct uapp *a) {
    if (!g_task_started) return 0;       // still asking for a DLL: nothing is loaded to tick
    key_repeat(a);
    w16_timers_fire(&g_w16);
    w16_sound_tick();
    w16_wave_tick(&g_w16);
    w16_mci_tick(&g_w16);
    caret_tick(a);
    picture_tick();
    return 0;
}

// A key not for the frame or the menus goes to the program's window with
// the focus (input16.c).
static void handle_key(struct uapp *a, int key, unsigned mods) {
    if (g_faulted) {
        if (w16_msgbox_key(&g_box, key)) end_faulted();
        return;
    }
    if (w16_bar_has(g_w16.win.hwnd) && w16_bar_key(&g_w16, key)) return;   // its bar's popup or menu-bar mode
    if (w16_menu_open_p(&g_menu)) {
        unsigned id = w16_menu_key(&g_menu, key);
        if (id && id < W16_MENU_RIGHT) control_chosen(a, id);
        uapp_redraw(a);
        return;
    }
    // Alt+Space, Alt and a title's letter, Alt+- and F10 are the PROGRAM'S first: WM_SYSKEYDOWN and
    // WM_SYSCHAR, which DefWindowProc turns into SC_KEYMENU (user16.c) and the menus open from there.
    w16_route_key(&g_w16, &g_w16.win, key, mods, 0);
}

static void on_key(struct uapp *a, int key, unsigned mods) {
    if (w16_key_press(key, mods, 0)) handle_key(a, key, mods);
}

static void on_wheel(struct uapp *a, int notches) {
    (void)a;
    if (!g_faulted && !w16_menu_open_p(&g_menu) && !bar_open()) w16_route_wheel(&g_w16, &g_w16.win, notches);
}

static void on_phys_key(struct uapp *a, int code, int down, unsigned mods) {
    (void)a; (void)mods;
    w16_key_phys(code, down);
    if (code == INPUT_KEY_LEFTALT && !g_faulted && !w16_menu_open_p(&g_menu)) w16_route_alt(&g_w16, &g_w16.win, down);
}

static void on_key_up(struct uapp *a, int key, unsigned mods) {
    (void)a; (void)mods;
    if (g_faulted || w16_menu_open_p(&g_menu) || w16_bar_has(g_w16.win.hwnd)) return;
    w16_route_key(&g_w16, &g_w16.win, key, mods, 1);
}

static void on_focus(struct uapp *a, int focused) {
    if (!focused) w16_bar_unlight(&g_w16, g_w16.win.hwnd);
    if (!focused) w16_key_release_all();         // its releases go to the window that has it now
    // WM_ACTIVATE, whose DefWindowProc gives the window -- or the program,
    // a child of it -- the keyboard focus.
    w16_post_msg(&g_w16, g_w16.win.hwnd, W16_WM_ACTIVATE, (uint16_t)(focused != 0), 0);
    uapp_redraw(a);                      // the caption's colour follows focus
}

static void on_resize(struct uapp *a, int w, int h) {
    struct w16_wnd *win = &g_w16.win;
    if (g_full) {                        // the screen's size: the window keeps its own, drawn fitted
        pthread_mutex_lock(&g_w16.lock);
        full_fit(w, h);
        if (!w16_dlgwin_any_open(&g_w16)) g_w16_q = g_full_q;   // the dialogs to come at the picture's scale
        pthread_mutex_unlock(&g_w16.lock);
        uapp_redraw(a);
        return;
    }
    w = w16_down(w);
    h = w16_down(h);
    pthread_mutex_lock(&g_w16.lock);
    win->w = w;
    win->h = h;
    win->maximized = uapp_maximized(a);
    int max = win->maximized;
    int fitted = w16_top_fit(win) > 0, cw = win->cw, ch = win->ch;
    pthread_mutex_unlock(&g_w16.lock);
    if (fitted) {
        w16_invalidate(&g_w16, win, 1);
        w16_post_msg(&g_w16, win->hwnd, WM_SIZE, max ? SIZE_MAXIMIZED : SIZE_RESTORED,
                     (uint32_t)ch << 16 | (uint16_t)cw);
    }
    w16_menu_close(&g_menu);
    bar_close(a);
    uapp_redraw(a);
}

static int on_close(struct uapp *a) {
    (void)a;
    if (g_faulted) end_faulted();        // closing the stopped program's window is its Close
    picture_take();                      // as it looks now, before it is asked to go
    syscommand(SC_CLOSE);                // Alt+F4 or the taskbar: Windows' SC_CLOSE, then WM_CLOSE
    return 0;                            // the program decides, and ends itself
}

static struct uapp_desc g_desc;         // run()'s; open_top() fills in the main window

// A DLL it cannot start without (w16_missing_dll()), asked for before the program is loaded:
// the module, the DLL importing it ("" the program), and the image run() was given.
static char g_need[16], g_need_by[16];
static int g_quit_said;                   // the reason w16 is ending was already given: run() adds none
static const uint8_t *g_img;
static uint32_t g_img_size;
static struct ne_module g_pre;            // its header, read for the question

static void start_task(struct uapp *a);

// The program into memory, and its name for the Volume panel's row: the program's own short name
// ("Hearts"), not w16. -1 when it cannot be loaded (w16_load() said why).
static int load_program(void) {
    struct w16 *w = &g_w16;
    if (w16_load(w, g_img, g_img_size, w->path, g_tail) < 0) return -1;
    char about[128];
    if (ne_description(&w->ne, about, sizeof about) < 0 || !about[0]) snprintf(about, sizeof about, "%s", w->ne.name);
    char *short_name = w16_short_title(about);
    if (short_name) { w16_sound_set_name(short_name); free(short_name); }
    return 0;
}

// Which DLL it still cannot start without: 1 with g_need set. A file supplied may import another.
static int find_need(void) {
    g_need[0] = 0;
    return ne_parse(g_img, g_img_size, &g_pre) == 0 && !(g_pre.flags & 0x8000) &&
           w16_missing_dll(&g_w16, &g_pre, g_need, sizeof g_need, g_need_by, sizeof g_need_by);
}

// The "needs a file" dialog's end: Cancel ends w16 as a missing DLL always did; a file put in place
// asks again, as the next DLL may be missing too -- then the program is loaded and started.
static void need_done(struct uapp *a, int supplied) {
    if (!supplied) {
        fprintf(stderr, "w16: %s: needs %s.DLL, which is not there\n", g_w16.path, g_need);
        g_quit_said = 1;
        uapp_quit(a, 1);
        return;
    }
    if (find_need()) {
        w16_needdll_open(a, &g_pre, g_need, g_need_by, need_done);
        return;
    }
    if (load_program() < 0) { g_quit_said = 1; uapp_quit(a, 1); return; }   // w16_load() said why
    start_task(a);
}

// The loop is up with no window yet, and the PROGRAM STARTS NOW -- or once a DLL it lacked is in
// place: a post made before g_w16.app was set went to no one, and a quick program's main window,
// made before the loop, never opened.
static void on_start(struct uapp *a) {
    pthread_mutex_lock(&g_w16.lock);
    g_w16.app = a;
    pthread_mutex_unlock(&g_w16.lock);
    if (g_need[0]) w16_needdll_open(a, &g_pre, g_need, g_need_by, need_done);
    else start_task(a);
}

// A test's sync waits for the PROGRAM, not only this loop's frame: caught
// up (waiting for a message) with nothing queued for it.
static int program_idle(void *arg) {
    struct w16 *w = (struct w16 *)arg;
    pthread_mutex_lock(&w->lock);
    int idle = w->waiting && w->qhead == w->qtail && !w16_wnd_next_paint(w);   // a paint owed is a message
    pthread_mutex_unlock(&w->lock);
    return idle;
}

static void start_task(struct uapp *a) {
    static pthread_t task;
    uapp_set_idle_check(a, program_idle, &g_w16);
    if (pthread_create(&task, NULL, w16_task_main, &g_w16) != 0) {
        fprintf(stderr, "w16: cannot start the program's thread\n");
        uapp_quit(a, 1);
        return;
    }
    g_task_started = 1;
}

// The program made its main window: the toplevel, as it is now -- its title, its size scaled, a
// thick frame resizable -- under the program's own identity.
static void open_top(struct uapp *a) {
    // EACH PROGRAM ITS OWN IDENTITY: toywm remembers a window's size and
    // groups the taskbar by app_id, and one shared "w16" gave every
    // program the last one's size. A scaled window is another identity:
    // the size remembered at 1x would undo scale=2.
    static char appid[40], *title;
    if (g_w16_q != 4) snprintf(appid, sizeof appid, "w16-%s-%gx", g_w16.ne.name, g_w16_q / 4.0);
    else snprintf(appid, sizeof appid, "w16-%s", g_w16.ne.name);
    for (char *p = appid; *p; p++)
        *p = *p >= 'A' && *p <= 'Z' ? (char)(*p + 32) : (*p == ' ' || *p == '/') ? '-' : *p;
    // A COPY, taken under the lock: the program runs on, and a SetWindowText
    // frees win.text -- the pointer itself once named whatever reused it.
    pthread_mutex_lock(&g_w16.lock);
    free(title);
    title = strdup(g_w16.win.text ? g_w16.win.text : "");
    g_desc.flags = UAPP_NO_TOPLEVEL | (g_w16_desktop_frame ? 0 : UAPP_NO_DECOR) |
                   (g_w16.win.style & WS_THICKFRAME ? UAPP_RESIZABLE : 0);
    g_desc.w = w16_up(g_w16.win.w);      // sized in REAL pixels: the window's 1x size times the scale
    g_desc.h = w16_up(g_w16.win.h);
    pthread_mutex_unlock(&g_w16.lock);
    g_desc.title = title ? title : "";
    g_desc.app_id = appid;
    uapp_open_toplevel(a);
}

static int on_user(struct uapp *a, int code, int arg) {
    if (code == W16_POST_TOP_OPEN) { open_top(a); return 1; }
    // BEFORE THE MAIN WINDOW only the dialogs, a title, a repaint and the end are for now; a
    // window command is kept for on_open, and a fault has no window to show its box in.
    int now = code == W16_POST_DONE || code == W16_POST_PAINT || code == W16_POST_TITLE ||
              (code >= W16_POST_DLG_OPEN && code <= W16_POST_DLG_PAINT) || code == W16_POST_DLG_SIZE ||
              code == W16_POST_DLG_HIDE || code == W16_POST_LAUNCH;
    if (!uapp_has_toplevel(a) && !now) {
        pthread_mutex_lock(&g_w16.lock);
        if (code == W16_POST_SYSCMD) g_w16.pending_syscmd = arg;
        if (code == W16_POST_ABOVE) g_w16.pending_above = arg + 1;
        pthread_mutex_unlock(&g_w16.lock);
        if (code == W16_POST_FAULT) end_faulted();
        if (code == W16_POST_KEYMENU) w16_bar_heard(&g_w16);   // no bar to light yet, but the ask is heard
        if (code == W16_POST_POINTER) {          // no window to warp in: the move is dropped, and the next posts again
            int x, y;
            w16_pointer_take(&g_w16, &x, &y);
        }
        return 0;
    }
    // dispatch-ok: one case per W16_POST_* the task sends (w16_internal.h), each a few lines of main-thread work.
    switch (code) {
    case W16_POST_DONE:
        // RECORDED WHILE THE WINDOW STILL EXISTS: the launcher re-reads
        // this when its own window gets focus back, which is the moment
        // this one goes -- written after, it would read the run before.
        picture_end();
        w16_record_last("ended", 0, 0);
        uapp_quit(a, g_w16.exit_code);
        return 0;
    case W16_POST_SYSCMD:
        do_syscmd(a, arg);
        return 1;
    case W16_POST_SIZE: {                // MoveWindow: the surface follows the window
        pthread_mutex_lock(&g_w16.lock);
        int ww = g_w16.win.w, wh = g_w16.win.h;
        pthread_mutex_unlock(&g_w16.lock);
        if (!g_full) uapp_resize(a, w16_up(ww), w16_up(wh));
        update_full(a);
        return 1;
    }
    case W16_POST_MENU_SHOW: {                  // arg: the bar's window << 16 | the title
        uint16_t h = (uint16_t)((uint32_t)arg >> 16);
        int pos = (int16_t)(arg & 0xFFFF);
        w16_bar_show(&g_w16, h, pos);
        return 1;
    }
    case W16_POST_KEYMENU: {                    // arg: the window << 16 | W16_KEYMENU_* or a title
        uint16_t h = (uint16_t)((uint32_t)arg >> 16);
        int what = arg & 0xFF;
        w16_bar_heard(&g_w16);
        if (what == W16_KEYMENU_BOX && h == g_w16.win.hwnd) do_syscmd(a, SC_KEYMENU);
        else if (what == W16_KEYMENU_BOX) w16_dlgwin_keymenu(&g_w16, h);
        else w16_bar_keymenu(&g_w16, h, what == W16_KEYMENU_BAR ? -1 : what);
        return 1;
    }
    case W16_POST_KEY: w16_played_key(&g_w16, arg); return 1;
    case W16_POST_CURSOR: show_cursor(a, arg); return 0;
    case W16_POST_LAUNCH: {             // WinExec: the compositor starts the second w16 (shell16.c)
        char exe[512], args[256];
        unsigned gen = w16_launch_take(exe, sizeof exe, args, sizeof args);
        if (!gen) return 0;
        char *argv[] = { (char *)"/bin/w16", (char *)"--", exe, args[0] ? args : 0, 0 };
        w16_launch_done(gen, uapp_launch(a, argv));
        return 0;
    }
    case W16_POST_CHILD_MENU: child_menu(a, (uint16_t)arg, 1); return 1;
    case W16_POST_CHILD_BOX:  child_menu(a, (uint16_t)arg, 0); return 1;
    case W16_POST_MOVE: {               // a press the program called its caption: the compositor drags
        unsigned kbd = (unsigned)arg & (WIN_KBD_MOVE | WIN_KBD_SIZE);
        uint16_t h = (uint16_t)((uint32_t)arg >> 16);
        if (!h || h == g_w16.win.hwnd) {
            if (!maximized()) uapp_move_start(a, kbd);
        } else {
            w16_dlgwin_move(&g_w16, h, kbd);   // a dialog's or a popup's: its control menu, or its caption held
        }
        return 0;
    }
    case W16_POST_ABOVE: uapp_set_above(a, arg); return 0;
    case W16_POST_POINTER:              // w16's screen is the window: its 1x point, scaled
    {
        int x, y;
        if (!w16_pointer_take(&g_w16, &x, &y)) return 0;
        from_w16(&x, &y);
        uapp_set_pointer(a, x, y);
        return 0;
    }
    case W16_POST_ACTIVATE: {
        // The program activated one of its top-level windows (ShowWindow, SetActiveWindow): toywm
        // grants it only while the program has the focus, so it never takes the focus from another.
        pthread_mutex_lock(&g_w16.lock);
        struct w16_wnd *x = w16_wnd_get(&g_w16, (uint16_t)arg);
        struct uapp_window *u = x && x != &g_w16.win ? x->uwin : 0;
        int main_win = x == &g_w16.win;
        pthread_mutex_unlock(&g_w16.lock);
        if (main_win) uapp_activate(a);
        else if (u) uapp_window_activate(u);
        return 0;
    }
    case W16_POST_TITLE: {
        // A top-level window's new title: the taskbar's and toywm's too.
        pthread_mutex_lock(&g_w16.lock);
        struct w16_wnd *x = w16_wnd_get(&g_w16, (uint16_t)arg);
        char *t = x && x->text ? strdup(x->text) : 0;
        struct uapp_window *u = x ? x->uwin : 0;
        int main_win = x == &g_w16.win;
        pthread_mutex_unlock(&g_w16.lock);
        if (t && main_win) uapp_set_title(a, t);
        else if (t && u) uapp_window_set_title(u, t);
        free(t);
        if (u) uapp_window_redraw(u);
        return 1;
    }
    case W16_POST_DLG_OPEN:  w16_dlgwin_open(&g_w16, a, (uint16_t)arg); return 1;
    case W16_POST_DLG_CLOSE: w16_dlgwin_close(&g_w16, (uint16_t)arg); return 1;
    case W16_POST_DLG_HIDE:  w16_dlgwin_hide(&g_w16, (uint16_t)arg); return 1;
    case W16_POST_DLG_SIZE:  w16_dlgwin_resize(&g_w16, (uint16_t)arg); return 1;
    case W16_POST_DLG_PAINT: w16_dlgwin_redraw(&g_w16, (uint16_t)arg); return 0;
    case W16_POST_FAULT:
        w16_menu_close(&g_menu);
        g_pressed = 0;
        g_faulted = 1;
        if (g_w16_prefs.on_fault == W16_FAULT_REPORT) end_faulted();   // the report alone
        strlcpy(g_box.caption, "Application Error", sizeof g_box.caption);
        strlcpy(g_box.text, g_w16_fault_box, sizeof g_box.text);
        g_box.on_dismiss = end_faulted;
        w16_msgbox_open(&g_box, g_w16.win.w, g_w16.win.h);
        if (!g_box.popup) end_faulted();   // no box to show (minimized, no room): end now
        return 1;
    default:
        w16_dlgwin_redraw_all(&g_w16);   // W16_POST_PAINT: copy the new pixels
        return 1;
    }
}

// The scale the settings ask for: Auto is 2x on a screen 1600 pixels wide
// or more, where a 3.1 program's 640x480 world is otherwise a postage stamp.
// In quarters: the step asked for, or Auto's (w16prefs.h).
static int pick_scale(void) {
    if (g_w16_prefs.scale > W16_SCALE_AUTO && g_w16_prefs.scale < W16_SCALE_COUNT)
        return w16_prefs_scale_q[g_w16_prefs.scale];
    return w16_prefs_auto_q();
}

// A DOS run: the window at the program's scale, and its speed the `dos_speed` setting's unless --cycles
// said (the card, memory and EMS are dosapp16.c's to take from the settings). `prog` is the program's
// own file -- QBASIC.EXE for a .BAS, the document `g_exe` then names.
static int run_dos(const char *prog, const uint8_t *img, uint32_t size, int kind) {
    g_w16_q = pick_scale();
    g_w16_method = g_w16_prefs.method;
    if (!g_cycles) w16_dos_speed_from(g_w16_prefs.dos_speed);
    w16_dos_start(g_exe);
    return w16_dos_run(g_exe, prog, img, size, g_tail, kind);
}

static int ends_bat(const char *path) {
    size_t n = strlen(path);
    return n > 4 && !strcasecmp(path + n - 4, ".bat");
}

static int ends_bas(const char *path) {
    size_t n = strlen(path);
    return n > 4 && !strcasecmp(path + n - 4, ".bas");
}

// A .BAS file is run by QBasic (dos-design.md's launcher, D2): QBASIC.EXE looked for, names without
// case, in the file's own folder, then drive C:'s DOS, QBASIC and root folders -- MS-DOS 6's own
// place first. Found: 0 and its path in g_qbasic; else -1. Read before the sandbox closes.
static char g_qbasic[W16_PATH_MAX * 2];

static int in_folder(const char *dir, const char *want, char *out, size_t cap) {
    DIR *d = opendir(dir);
    if (!d) return -1;
    int found = -1;
    for (struct dirent *e; (e = readdir(d)) != 0;)
        if (!strcasecmp(e->d_name, want)) {
            found = (size_t)snprintf(out, cap, "%s%s%s", dir, !strcmp(dir, "/") ? "" : "/", e->d_name) < cap ? 0 : -1;
            break;
        }
    closedir(d);
    return found;
}

static int find_qbasic(const char *bas) {
    char dir[W16_PATH_MAX * 2];
    snprintf(dir, sizeof dir, "%s", bas);
    char *sl = strrchr(dir, '/');
    if (sl) *(sl == dir ? sl + 1 : sl) = 0;
    else snprintf(dir, sizeof dir, ".");
    if (in_folder(dir, "QBASIC.EXE", g_qbasic, sizeof g_qbasic) == 0) return 0;
    static const char *const sub[] = { "DOS", "QBASIC", "" };
    for (unsigned k = 0; k < 3; k++) {
        char sd[W16_PATH_MAX * 2];
        if (sub[k][0] ? in_folder(g_w16_prefs.drive_c, sub[k], sd, sizeof sd) < 0
                      : (size_t)snprintf(sd, sizeof sd, "%s", g_w16_prefs.drive_c) >= sizeof sd)
            continue;
        if (in_folder(sd, "QBASIC.EXE", g_qbasic, sizeof g_qbasic) == 0) return 0;
    }
    g_qbasic[0] = 0;
    return -1;
}

// `--check`'s `extender` line: the DOS extender a protected-mode program carries, found by the
// strings its stub leaves in the first 64 KiB -- DOS/32A and PMODE/W before DOS/4GW, since a program
// re-bound to either still says DOS/4G in its own messages. NULL for none.
static const char *dos_extender(const uint8_t *img, uint32_t size) {
    static const struct { const char *mark, *name; } ext[] = {
        { "DOS/32A", "DOS/32A" }, { "PMODE/W", "PMODE/W" }, { "DOS/4G", "DOS/4GW" },
        { "go32", "DJGPP" }, { "CWSDPMI", "DJGPP" },
    };
    uint32_t n = size < 0x10000 ? size : 0x10000;
    for (unsigned k = 0; k < sizeof ext / sizeof ext[0]; k++) {
        size_t m = strlen(ext[k].mark);
        for (uint32_t i = 0; i + m <= n; i++)
            if (!memcmp(img + i, ext[k].mark, m)) return ext[k].name;
    }
    return 0;
}

static int run(const char *path, const uint8_t *img, uint32_t size) {
    struct w16 *w = &g_w16;
    g_w16_q = pick_scale();
    g_w16_method = g_w16_prefs.method;
    g_w16_fonts = g_w16_prefs.fonts;
    g_w16_desktop_frame = g_w16_prefs.frame == W16_FRAME_DESKTOP;
    w16_dos_start(g_exe);
    w->path = path;
    g_img = img;
    g_img_size = size;
    // A DLL it imports that is nowhere is ASKED FOR, in a window of w16's own, before anything is
    // loaded (on_start()); else the program loads now, and a load that fails ends w16 here.
    if (!find_need() && load_program() < 0) return 1;
    ugfx_font_init();
    // THE LOOP STARTS FIRST, the program in on_start(), before it has a window: a start-up
    // message box ("free memory", "no CD") comes before the main window,
    // and opens unowned (UAPP_NO_TOPLEVEL). W16_POST_TOP_OPEN opens the
    // toplevel when the program makes its main window (open_top()).
    g_desc = (struct uapp_desc){
        .flags = UAPP_NO_TOPLEVEL | UAPP_EVERY_RELEASE | UAPP_OPAQUE,   // its own chord model (on_release)
        .min_w = w16_up(120),
        .min_h = w16_up(2 * W16_FRAME + W16_CAPTION + 1),
        .on_start = on_start,
        .on_open = on_open,
        .on_draw = on_draw,
        .on_press = on_press,
        .on_release = on_release,
        .on_motion = on_motion,
        .on_key = on_key,
        .on_key_up = on_key_up,
        .on_phys_key = on_phys_key,
        .on_wheel = on_wheel,
        .on_focus = on_focus,
        .on_resize = on_resize,
        .on_close = on_close,
        .on_user = on_user,
        .on_tick = on_tick,
        .tick_ms = 50,                   // timers: 3.1's ran at 55 ms
    };
    int r = uapp_run(&g_desc);
    if (r && !g_task_started && !g_quit_said) {
        if (g_need[0]) fprintf(stderr, "w16: %s: needs %s.DLL, which is not there\n", path, g_need);
        else fprintf(stderr, "w16: no window server to show %s in\n", path);
    }
    return r ? r : w->exit_code;
}

// `--check FILE...`: each file checked by a child of its own, forked from this process -- one w16 started
// for a whole list instead of one a file, which is nearly all a check's cost -- each child still sandboxed to its one program's folder as `--check FILE` is. The parent reads no
// program: it prints `checked STATUS LENGTH FILE`, then the child's LENGTH bytes. A child's STATUS is its
// exit code, -1 when it was killed. Returns, in a child, the index of its file; in the parent, -1 at the end.
static int check_many(int n, char **files) {
    for (int i = 0; i < n; i++) {
        int fds[2];
        fflush(stdout);
        if (pipe(fds) < 0) {                     // every FILE gets its line, a failed one too
            fprintf(stderr, "w16: %s: no pipe for its check\n", files[i]);
            printf("checked -1 0 %s\n", files[i]);
            continue;
        }
        pid_t pid = fork();
        if (pid == 0) {
            close(fds[0]);
            dup2(fds[1], 1);
            close(fds[1]);
            return i;
        }
        close(fds[1]);
        if (pid < 0) fprintf(stderr, "w16: %s: cannot start its check: %s\n", files[i], strerror(errno));
        static char buf[4096];                   // the parent's alone, and off main()'s frame
        char *out = 0;
        size_t len = 0, cap = 0;
        int lost = 0;
        for (ssize_t got; (got = read(fds[0], buf, sizeof buf)) > 0;) {   // all of it, or the child waits
            if (!lost && len + (size_t)got > cap) {
                char *g = realloc(out, cap = (len + (size_t)got) * 2);
                if (!g) lost = 1;
                else out = g;
            }
            if (!lost) memcpy(out + len, buf, (size_t)got), len += (size_t)got;
        }
        close(fds[0]);
        int st = 0;
        int status = pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        if (lost) status = -1, len = 0;           // no memory for its answer: as if it failed
        printf("checked %d %zu %s\n", status, len, files[i]);
        fwrite(out, 1, len, stdout);
        free(out);
    }
    fflush(stdout);
    return -1;
}

// `--check`: what the launcher shows of a program, as lines -- its module
// and description, how many of the Windows functions it imports w16 has
// and which it lacks, and its icon as rows of AARRGGBB.
static int cmp_u32(const void *a, const void *b) {
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

// A program's own DLL for `--check`: MODULE.DLL found without case and parsed -- beside the program,
// then in drive C:'s WINDOWS\SYSTEM and WINDOWS, the loader's order (module16.c's find_dll()) -- so the
// calls a program makes into it are counted as present when the DLL exports them (WinTune's
// GSWDLL.DLL). 0 when there is none or it is not an NE module.
struct own_dll { uint8_t *img; struct ne_module m; };

static char g_check_sys[512], g_check_win[512];   // drive C:'s two, resolved before the sandbox; "" none

// The first MODULE.DLL in the loader's folders that is an NE library -- one that is not is passed
// over, as module16.c's find_dll() passes it, so a good copy in C:\WINDOWS\SYSTEM wins over a broken
// file beside the program. 0 when there is none.
static struct own_dll *own_dll_load(const char *dir, const char *mod) {
    char want[24], found[W16_PATH_MAX * 4];
    snprintf(want, sizeof want, "%s.DLL", mod);
    const char *dirs[] = { dir, g_check_sys, g_check_win };
    for (unsigned k = 0; k < 3; k++) {
        DIR *d = dirs[k][0] ? opendir(dirs[k]) : 0;
        if (!d) continue;
        found[0] = 0;
        for (struct dirent *e; (e = readdir(d)) != 0;)
            if (!strcasecmp(e->d_name, want)) {
                snprintf(found, sizeof found, "%s%s%s", dirs[k], !strcmp(dirs[k], "/") ? "" : "/", e->d_name);
                break;
            }
        closedir(d);
        if (!found[0]) continue;
        struct own_dll *o = calloc(1, sizeof *o);
        uint32_t size = 0;
        if (o && (o->img = slurp(found, &size)) && ne_parse(o->img, size, &o->m) == 0 && (o->m.flags & 0x8000))
            return o;
        if (o) free(o->img);
        free(o);
    }
    return 0;
}

// "needs VBRUN300.DLL Visual Basic 3.0 runtime": each DLL the program -- or one of its own DLLs, at
// any depth -- imports that w16 does not answer and that is in none of the folders the loader looks
// in, or is there but no library w16 can load. It cannot start without one (w16 then asks for the
// file, needdll16.c, and what is supplied replaces a bad one).
static void print_needs(const struct ne_module *pm, const char *dir) {
    char (*names)[16] = 0;
    int n = 0, cap = 0;
    const struct ne_module *from = pm;
    struct own_dll *o = 0;
    for (int i = -1; i < n; i++) {
        if (i >= 0) {
            o = own_dll_load(dir, names[i]);
            if (!o || !(o->m.flags & 0x8000)) {
                printf("needs %s.DLL %s\n", names[i], w16_dll_what(names[i], 0));
                if (o) { free(o->img); free(o); o = 0; }
                continue;
            }
            from = &o->m;
        }
        for (unsigned k = 1; from && k <= from->nmod; k++) {
            char mod[16];
            if (ne_module_name(from, k, mod, sizeof mod) < 0 || !mod[0] || w16_is_builtin(mod)) continue;
            int seen = 0;
            for (int j = 0; j < n && !seen; j++) seen = !strcasecmp(names[j], mod);
            if (seen) continue;
            if (n == cap) {
                char (*g)[16] = realloc(names, sizeof *names * (size_t)(cap = cap ? cap * 2 : 8));
                if (!g) break;
                names = g;
            }
            snprintf(names[n++], sizeof names[0], "%s", mod);
        }
        if (o) { free(o->img); free(o); o = 0; }
    }
    free(names);
}

// Whether import module `mod` (index i of `dlls`) exports `ord`, as one of the program's own DLLs.
static int own_has(struct own_dll *const *dlls, unsigned i, unsigned ord) {
    uint16_t seg, off;
    return dlls[i] && ne_entry(&dlls[i]->m, ord, &seg, &off) == 0;
}

// `--check`'s icon lines: a module's own icon, a row of hex pixels each.
static void print_icon(const struct ne_module *m) {
    static uint32_t px[32 * 32];
    int iw, ih;
    if (w16_icon(m, px, &iw, &ih) != 0) return;
    printf("icon %d %d\n", iw, ih);
    for (int y = 0; y < ih; y++) {
        for (int x = 0; x < iw; x++) printf("%08x", px[y * iw + x]);
        printf("\n");
    }
}

// The NE file `name` in `dir` (found without case) parsed into *m, its bytes in *img (the caller
// frees them): 0, or -1.
static int ne_in(const char *dir, const char *name, struct ne_module *m, uint8_t **img, size_t *n) {
    char path[W16_PATH_MAX * 2];
    *img = 0;
    if (in_folder(dir, name, path, sizeof path) < 0 || ufile_slurp(path, 0, img, n) != UFILE_OK) return -1;
    if (ne_parse(*img, (uint32_t)*n, m) == 0) return 0;
    free(*img);
    *img = 0;
    return -1;
}

// WINDOWS' OWN WIN.COM (w16_is_windows_com()): a `description` line naming it from its files --
// "for Workgroups" when WFWSYS.CFG is beside it, the version USER.EXE's VERSIONINFO gives -- and
// Program Manager's icon, so the launcher lists it as Windows rather than as WIN.COM.
static void check_windows(const char *path) {
    char dir[W16_PATH_MAX], sys[W16_PATH_MAX * 2], ver[16] = "";
    snprintf(dir, sizeof dir, "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl) *(sl == dir ? sl + 1 : sl) = 0;
    static struct ne_module m;
    uint8_t *img;
    size_t n;
    uint32_t ms;
    if (in_folder(dir, "SYSTEM", sys, sizeof sys) == 0 && ne_in(sys, "USER.EXE", &m, &img, &n) == 0) {
        if (w16_ne_product_version(img, (uint32_t)n, &ms) == 0) {
            unsigned lo = ms & 0xFFFF;
            snprintf(ver, sizeof ver, " %u.%u", ms >> 16, lo % 10 ? lo : lo / 10);   // 3.11, 3.1, 3.0
        }
        free(img);
    }
    printf("description Windows%s%s\n", w16_dir_has(dir, "WFWSYS.CFG") ? " for Workgroups" : "", ver);
    if (ne_in(dir, "PROGMAN.EXE", &m, &img, &n) == 0) {
        print_icon(&m);
        free(img);
    }
}

static int check(const uint8_t *img, uint32_t size, const char *path) {
    // A DOS program or batch file runs here too, in a DOS window, and imports nothing to count:
    // a `dos` line saying which is all there is (the launcher runs it straight away).
    // One DOS cannot load (a damaged header) is foreign, as before, so the launcher's card says so.
    if (ends_bas(path)) {                            // QBasic's: what runs it is the thing it needs
        printf("dos a QBasic program\n");
        if (!g_qbasic[0]) printf("needs QBASIC.EXE MS-DOS QBasic, from MS-DOS 5 or 6\n");
        return 0;
    }
    if (ends_bat(path) || mz_is_dos(img, size, path)) {
        struct mz_image mz;
        int e = ends_bat(path) ? 0 : mz_open(img, size, &mz);
        if (e < 0) {
            printf("foreign a DOS program w16 cannot load\nerror %s\n", mz_strerror(e));
            return 1;
        }
        char parent[W16_PATH_MAX];
        const char *abs = g_exe[0] ? g_exe : path;     // a relative WIN.COM's folder is still Windows'
        int windows = !ends_bat(path) && w16_is_windows_com(abs, parent, sizeof parent);
        printf("dos %s\n", ends_bat(path) ? "a DOS batch file" : windows ? "Windows itself, in a DOS window" : "a DOS program");
        const char *x = ends_bat(path) ? 0 : dos_extender(img, size);
        if (x) printf("extender %s\n", x);
        if (windows) check_windows(abs);
        return 0;
    }
    static struct ne_module m;
    int err = ne_parse(img, size, &m);
    if (err < 0) {
        const char *what = ne_what(img, size);
        if (what) printf("foreign %s\n", what);      // the run card's "cannot run here"
        printf("error %s\n", ne_strerror(err));
        return 1;
    }
    char desc[256], mods[NE_MAX_MODULES][16];
    printf("module %s\n", m.name);
    if (ne_description(&m, desc, sizeof desc) == 0 && desc[0]) printf("description %s\n", desc);
    if (ne_version_string(&m, "CompanyName", desc, sizeof desc) == 0 && desc[0]) printf("company %s\n", desc);
    for (unsigned i = 1; i <= m.nmod; i++)
        if (ne_module_name(&m, i, mods[i - 1], sizeof mods[0]) < 0) snprintf(mods[i - 1], sizeof mods[0], "?");
    static struct own_dll *dlls[NE_MAX_MODULES];
    char dir[W16_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0; else snprintf(dir, sizeof dir, ".");
    for (unsigned i = 0; i < m.nmod; i++)
        dlls[i] = w16_is_builtin(mods[i]) ? 0 : own_dll_load(slash == dir ? "/" : dir, mods[i]);
    // Each import once: module << 16 | ordinal, collected then sorted.
    uint32_t *seen = 0;
    unsigned nseen = 0, cap = 0, has = 0, by_name = 0;
    // Imports by name that w16 cannot number -- a DLL that is not there or lacks the name, a name its tables lack -- as
    // "MODULE name", each once: they count as imports and w16 has none, so they are LISTED, or the
    // launcher says one call is missing and the calls window finds none.
    char **named = 0;
    unsigned nnamed = 0, ncap = 0;
    for (unsigned s = 1; s <= m.nseg; s++)
        for (unsigned i = 0; i < m.seg[s - 1].nrelocs; i++) {
            struct ne_reloc r;
            if (ne_reloc_at(&m, s, i, &r) < 0) continue;
            unsigned ord = r.b;
            if ((r.flags & 3) == NE_REL_IMPORT_NAME) {
                // By name, as the loader takes it: a Windows module's names
                // are known, and so are those the program's own DLL exports,
                // so it is listed under its ordinal like the rest.
                char fn[64];
                int named_ok = r.a >= 1 && r.a <= m.nmod && ne_imported_name(&m, r.b, fn, sizeof fn) == 0;
                ord = !named_ok ? 0
                    : w16_is_builtin(mods[r.a - 1]) ? w16_builtin_ordinal(mods[r.a - 1], fn)
                    : dlls[r.a - 1] ? ne_export_find(&dlls[r.a - 1]->m, fn) : 0;
                if (!ord) {
                    char nm[64], key[96];
                    snprintf(key, sizeof key, "%s %s", r.a >= 1 && r.a <= m.nmod ? mods[r.a - 1] : "?",
                             ne_imported_name(&m, r.b, nm, sizeof nm) == 0 ? nm : "?");
                    if (nnamed == ncap) {
                        char **g = realloc(named, sizeof *named * (ncap = ncap ? ncap * 2 : 16));
                        if (!g) { printf("error out of memory\n"); return 1; }
                        named = g;
                    }
                    if (!(named[nnamed] = strdup(key))) { printf("error out of memory\n"); return 1; }
                    nnamed++;
                    continue;
                }
            } else if ((r.flags & 3) != NE_REL_IMPORT_ORD) continue;
            if (r.a < 1 || r.a > m.nmod) continue;
            if (nseen == cap) {
                uint32_t *g = realloc(seen, sizeof *seen * (cap = cap ? cap * 2 : 256));
                if (!g) { printf("error out of memory\n"); return 1; }
                seen = g;
            }
            seen[nseen++] = (uint32_t)r.a << 16 | ord;
        }
    qsort(named, nnamed, sizeof *named, cmp_str);
    for (unsigned k = 0; k < nnamed; k++) {
        if (by_name && !strcmp(named[by_name - 1], named[k])) free(named[k]);
        else named[by_name++] = named[k];
    }
    qsort(seen, nseen, sizeof *seen, cmp_u32);
    unsigned u = 0;
    for (unsigned k = 0; k < nseen; k++)
        if (!u || seen[u - 1] != seen[k]) seen[u++] = seen[k];
    nseen = u;
    unsigned partly = 0;
    for (unsigned k = 0; k < nseen; k++) {
        const char *mod = mods[(seen[k] >> 16) - 1];
        has += w16_has(mod, seen[k] & 0xFFFF) || own_has(dlls, (seen[k] >> 16) - 1, seen[k] & 0xFFFF);
        partly += w16_partly(mod, seen[k] & 0xFFFF) != 0;
    }
    // `has` counts the stand-ins too: `partly` is how many of it are one.
    printf("imports %u\nhas %u\npartly %u\n", nseen + by_name, has, partly);
    print_needs(&m, slash == dir ? "/" : dir);
    // "call missing USER.1 MessageBox Dialogs": whether w16 has it (has,
    // partly, missing), the import, its name ("?" unknown) and its kind,
    // which may hold spaces -- then, for a stand-in, a tab and what it does.
    for (unsigned k = 0; k < nseen; k++) {
        const char *mod = mods[(seen[k] >> 16) - 1];
        unsigned ord = seen[k] & 0xFFFF;
        const struct w16_name *n = w16_name_lookup(mod, ord);
        const char *note = w16_partly(mod, ord);
        unsigned mi = (seen[k] >> 16) - 1;
        char own[64];
        int is_own = own_has(dlls, mi, ord);     // the program's DLL's own name for it, when it has one
        if (is_own && ne_export_name(&dlls[mi]->m, ord, own, sizeof own) < 0) snprintf(own, sizeof own, "?");
        printf("call %s %s.%u %s %s%s%s\n", note ? "partly" : w16_has(mod, ord) || is_own ? "has" : "missing", mod, ord,
               is_own ? own : n ? n->name : "?", w16_kind_names[n ? n->kind : w16_kind_other], note ? "\t" : "",
               note ? note : "");
    }
    free(seen);
    for (unsigned i = 0; i < m.nmod; i++)
        if (dlls[i]) { free(dlls[i]->img); free(dlls[i]); dlls[i] = 0; }
    for (unsigned k = 0; k < by_name; k++) {
        char *sp = strchr(named[k], ' ');
        *sp = 0;
        printf("call missing %s.0 %s %s\n", named[k], sp + 1, w16_kind_names[w16_kind_other]);
        free(named[k]);
    }
    free(named);
    print_icon(&m);
    return 0;
}

static void mkdirs(const char *path) {
    char p[W16_PATH_MAX];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; (s = strchr(s, '/')); s++) { *s = 0; mkdir(p, 0755); *s = '/'; }
    mkdir(p, 0755);
}

// `--sounds`: a line per event drive C:'s WIN.INI lists, else Windows
// 3.11's own seven -- its WIN.INI name, what 3.1 called it, the file
// [sounds] names, the file that plays, found/missing/none, and SaunaOS's
// own sound for it. Resolved as `sounds=win311` whatever the setting
// says, so the launcher's Options can show each choice before OK.
static void sounds_list(void) {
    static const struct { const char *alias, *name; } STD[] = {
        { "SystemDefault", "Default Beep" }, { "SystemAsterisk", "Asterisk" },
        { "SystemHand", "Critical Stop" }, { "SystemExclamation", "Exclamation" },
        { "SystemQuestion", "Question" }, { "SystemStart", "Windows Start" }, { "SystemExit", "Windows Exit" },
    };
    static const char *const STATUS[] = { "found", "missing", "none", "off" };
    g_w16_prefs.sounds = W16_SOUNDS_WIN311;
    static char names[4096], ini[160], host[600], saunaos[600];   // one-shot: off the stack
    size_t n = w16_ini_names("WIN.INI", "sounds", names, sizeof names);
    const char *list[64];
    int k = 0;
    for (const char *p = names; n && *p && k < 64; p += strlen(p) + 1) list[k++] = p;
    if (!k)
        for (unsigned i = 0; i < sizeof STD / sizeof STD[0]; i++) list[k++] = STD[i].alias;
    for (int i = 0; i < k; i++) {
        int st = w16_sound_resolve(list[i], ini, sizeof ini, host, sizeof host);
        g_w16_prefs.sounds = W16_SOUNDS_SAUNAOS;
        w16_sound_resolve(list[i], saunaos, sizeof saunaos, saunaos, sizeof saunaos);
        g_w16_prefs.sounds = W16_SOUNDS_WIN311;
        const char *name = list[i], *comma = strchr(ini, ',');
        for (unsigned j = 0; j < sizeof STD / sizeof STD[0]; j++)
            if (!strcasecmp(STD[j].alias, list[i])) name = STD[j].name;
        char desc[96];
        snprintf(desc, sizeof desc, "%s", comma ? comma + 1 : name);
        char *d = desc;
        while (*d == ' ') d++;
        if (comma) *(char *)comma = 0;
        printf("sound\t%s\t%s\t%s\t%s\t%s\t%s\n", list[i], d, ini, host, STATUS[st], saunaos);
    }
}

// `--why CALL`: what CALL is (w16_call_doc()) -- what it does, how w16
// answers it, and for a stand-in why only partly, or for a missing call
// why it is not there -- rendered for a terminal as `doc` renders a page.
static int why(const char *call) {
    if (unveil(W16_CALLS_DOC, "r") != 0 || unveil(W16_MISSING_DOC, "r") != 0 || unveil(NULL, NULL) != 0 ||
        pledge("stdio rpath", NULL) != 0) {
        fprintf(stderr, "w16: cannot sandbox myself, so I will not read the calls pages\n");
        return 1;
    }
    char module[16] = "";
    const char *dot = strchr(call, '.');
    if (!dot || dot == call || (size_t)(dot - call) >= sizeof module || !dot[1]) {
        fprintf(stderr, "w16: name a call as MODULE.ORDINAL, as `w16 --check FILE` lists them (USER.161)\n");
        return 1;
    }
    snprintf(module, sizeof module, "%.*s", (int)(dot - call), call);
    const struct w16_name *nm = w16_name_lookup(module, (unsigned)strtoul(dot + 1, 0, 10));
    int n = 0, from = 0;
    char *doc = w16_call_doc(call, nm ? nm->name : 0, nm ? w16_kind_names[nm->kind] : 0, &n, &from);
    if (!doc) return 1;
    struct umd_opts mo = { .cols = 80, .color = isatty(1), .indent = 3 };
    int cap = n * 4 + 8192;                      // indent and colour codes on every line
    struct umd_out o = { malloc((size_t)cap), cap, 0, 0 };
    if (o.buf) {
        umd_render(doc, n, &mo, &o);
        fwrite(o.buf, 1, (size_t)o.len, stdout);
    }
    free(o.buf);
    free(doc);
    return o.buf ? 0 : 1;
}

// The write end of the pipe to hlpbroker, -1 when it could not be started: WinHelp() says so then.
int g_w16_help_fd = -1;
int g_w16_help_back = -1;

// DISC IMAGES BECOME THE FOLDERS THEY ARE MOUNTED AT, before the sandbox
// closes (automountd mounts them, over its channel). The program's own CD
// first, over the drive every program has at its letter; a drive that is
// an image is a CD-ROM to MSCDEX, labelled from the disc. An image that
// will not mount leaves no drive, and says why.
static char g_start_image[W16_PATH_MAX];
struct w16_disc_start g_w16_disc_start = { 0, g_start_image };

static void mount_discs(void) {
    struct w16_prefs *p = &g_w16_prefs;
    int cd_i = (p->cd_letter[0] & ~0x20) - 'D';
    if (cd_i < 0 || cd_i >= W16_DRIVES) cd_i = 0;
    g_w16_disc_start.index = cd_i;
    if (p->cd[0]) {
        int i = cd_i;
        snprintf(p->drive[i], sizeof p->drive[i], "%s", p->cd);
        p->label[i][0] = 0;
        if (!w16_prefs_is_cd(p, (char)('D' + i))) {
            size_t n = strlen(p->cd_drives);
            if (n < W16_DRIVES) { p->cd_drives[n] = (char)('D' + i); p->cd_drives[n + 1] = 0; }
        }
    }
    for (int i = 0; i < W16_DRIVES; i++) {
        struct stat st;
        if (!p->drive[i][0] || stat(p->drive[i], &st) != 0 || S_ISDIR(st.st_mode)) continue;
        if (uiso_is_image(p->drive[i]) != 1) continue;
        char point[64], label[64];
        if (i == cd_i) snprintf(g_start_image, sizeof g_start_image, "%s", p->drive[i]);
        if (udrive_mount_image_wait(p->drive[i], point, sizeof point, 20000) < 0) {
            fprintf(stderr, "w16: drive %c: -- the disc image %s did not mount: %s\n",
                    'D' + i, p->drive[i], strerror(errno));
            p->drive[i][0] = 0;
            if (i == cd_i) g_start_image[0] = 0;
            continue;
        }
        if (!p->label[i][0] && uiso_label(p->drive[i], label, sizeof label) == 0) {
            int k = 0;
            for (const char *c = label; *c && k < W16_LABEL_MAX - 1; c++)
                if (w16_label_char(*c)) p->label[i][k++] = (char)w16_label_char(*c);
            p->label[i][k] = 0;
        }
        snprintf(p->drive[i], sizeof p->drive[i], "%s", point);
        if (!w16_prefs_is_cd(p, (char)('D' + i))) {
            size_t n = strlen(p->cd_drives);
            if (n < W16_DRIVES) { p->cd_drives[n] = (char)('D' + i); p->cd_drives[n + 1] = 0; }
        }
    }
}

// A DISC CHANGED FROM INSIDE THE SANDBOX (the DOS window's Drives menu) IS ASKED OF HLPBROKER: automountd
// mounts an image for an unsandboxed asker only -- with this process's reach it could read a file it
// cannot see -- and this process cannot reach the channel's beacon by then either. The broker, started
// before the sandbox closed, asks for it; where the image went is read here from the mount table.
#define DISC_WAIT_MS 20000

// hlpbroker's refusal of the DISC line just sent, if it has come: its errno, else 0. Only a DOS window
// asks for discs, and nothing else of a DOS run reads the broker's answers.
static int disc_refusal(void) {
    static char buf[64];
    static size_t n;
    char c;
    while (g_w16_help_back >= 0 && read(g_w16_help_back, &c, 1) == 1) {
        if (c != '\n') {
            if (n + 1 < sizeof buf) buf[n++] = c;
            continue;
        }
        buf[n] = 0;
        n = 0;
        if (!strncmp(buf, "DISC\t", 5)) return atoi(buf + 5);
    }
    return 0;
}

// hlpbroker asked for an image's mount (`verb`, DISC or FLOPPY), and waited for: 0 with its point.
// ONE AT A TIME: a refusal on the pipe names no image, and the CD's and the floppy's workers may ask
// together -- each must read its own answer, and disc_refusal()'s line buffer is unshared.
static pthread_mutex_t g_broker_ask = PTHREAD_MUTEX_INITIALIZER;
static int broker_mount_locked(const char *verb, const char *image, char *point, size_t cap);

static int broker_mount(const char *verb, const char *image, char *point, size_t cap) {
    pthread_mutex_lock(&g_broker_ask);
    int rc = broker_mount_locked(verb, image, point, cap);
    int e = errno;
    pthread_mutex_unlock(&g_broker_ask);
    errno = e;
    return rc;
}

static int broker_mount_locked(const char *verb, const char *image, char *point, size_t cap) {
    char line[W16_PATH_MAX + 16];
    int n = snprintf(line, sizeof line, "%s\t%s\n", verb, image);
    if (n >= (int)sizeof line || g_w16_help_fd < 0 || write(g_w16_help_fd, line, (size_t)n) != n) {
        errno = ENOSYS;
        return -1;
    }
    for (int waited = 0; waited < DISC_WAIT_MS; waited += 100) {
        if (udrive_image_point(image, point, cap)) return 0;
        int err = disc_refusal();
        if (err) {
            errno = err;
            return -1;
        }
        sys_sleep_ms(100);
    }
    errno = ETIMEDOUT;
    return -1;
}

int w16_disc_mount(const char *image, char *point, size_t cap) {
    if (udrive_image_point(image, point, cap)) return 0;
    if (uiso_is_image(image) != 1) {
        errno = ENODEV;
        return -1;
    }
    return broker_mount("DISC", image, point, cap);
}

char g_w16_floppy_dir[32];
const char *g_w16_floppy_start = "";

int w16_floppy_mount(const char *image, char *point, size_t cap) {
    if (udrive_image_point(image, point, cap)) return 0;
    if (ufatimg_is_image(image) != 1) {
        errno = ENODEV;
        return -1;
    }
    return broker_mount("FLOPPY", image, point, cap);
}

// The `floppy` setting's image into A:, through hlpbroker as the Drives menu's are -- so it is mounted in
// this window's folder, and unmounted with it. One that will not mount leaves A: empty, and says why.
static char g_floppy_image[W16_PATH_MAX];

static void mount_floppy(void) {
    const char *img = g_w16_prefs.floppy;
    if (!img[0]) return;
    char point[64];
    if (w16_floppy_mount(img, point, sizeof point) < 0) {
        fprintf(stderr, "w16: drive A: -- the floppy image %s did not mount: %s\n", img, strerror(errno));
        snprintf(g_w16_floppy, sizeof g_w16_floppy, "%s", W16_NO_DISC);
        return;
    }
    snprintf(g_floppy_image, sizeof g_floppy_image, "%s", img);
    g_w16_floppy_start = g_floppy_image;
    snprintf(g_w16_floppy, sizeof g_w16_floppy, "%s", point);
    snprintf(g_w16_floppy_image, sizeof g_w16_floppy_image, "%s", img);
    char raw[16];
    int k = 0;
    if (ufatimg_label(img, raw, sizeof raw) == 0)   // as DOS holds a label: FAT's characters
        for (const char *c = raw; *c && k < W16_LABEL_MAX - 1; c++)
            if (w16_label_char(*c)) g_w16_floppy_label[k++] = (char)w16_label_char(*c);
    g_w16_floppy_label[k] = 0;
}

static void start_help_broker(void) {
    int fds[2], back[2];
    if (sys_pipe(fds) != 0) return;
    if (sys_pipe(back) != 0) { close(fds[0]); close(fds[1]); return; }
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.env = environ;   // NULL is an EMPTY environment: no XDG folders, no person's settings
    char *argv[] = { (char *)"/bin/hlpbroker", NULL };
    o.argv = argv;
    o.stdin_fd = fds[0];
    o.stdout_fd = back[1];                       // CLOSED lines: FindWindow's view of the Help window
    int pid = sys_spawn_opts("/bin/hlpbroker", &o);
    close(fds[0]);
    close(back[1]);
    if (pid <= 0) { close(fds[1]); close(back[0]); return; }
    g_w16_help_fd = fds[1];
    if (fcntl(back[0], F_SETFL, O_NONBLOCK) == 0) g_w16_help_back = back[0];
    else close(back[0]);
    // Whose settings it may change: told now, while this process is still trusted.
    char line[W16_PATH_MAX + 16];
    int n = snprintf(line, sizeof line, "PROGRAM\t%s\n", g_exe);
    if (n >= (int)sizeof line || write(g_w16_help_fd, line, (size_t)n) < 0) {
        close(g_w16_help_fd);
        g_w16_help_fd = -1;
    }
}

// The C:\ path a person reads: C:\WINDOWS\SYSTEM\MAIN.CPL.
static void install_path(const struct uwinsetup *s, const struct uws_item *it, char *out, size_t cap) {
    snprintf(out, cap, "C:\\%s\\%s%s", uwinsetup_windir(s), it->dest == UWS_SYSTEM ? "SYSTEM\\" : "", it->name);
}

// One line a file, flushed: Retro Launcher's install dialog reads them as they come.
static int install_progress(void *ctx, int i, int n, const struct uws_item *it, const char *what) {
    char path[64];
    install_path(ctx, it, path, sizeof path);
    printf("%s %d/%d %s %s %d\n", what, i + 1, n, path, it->disk_name[0] ? it->disk_name : "-", it->disk);
    fflush(stdout);
    return 0;
}

// --install DISKS: the disks are read, never changed; only drive C: is written.
static int install(const char *src) {
    w16_prefs_load(&g_w16_prefs, 0);
    snprintf(g_w16_drive_c, sizeof g_w16_drive_c, "%s", g_w16_prefs.drive_c);
    mkdirs(g_w16_drive_c);
    if (unveil("/", "r") != 0 || unveil(g_w16_drive_c, "rwc") != 0 || unveil(NULL, NULL) != 0 ||
        pledge(g_dry_run ? "stdio rpath" : "stdio rpath wpath cpath", NULL) != 0) {
        fprintf(stderr, "w16: cannot sandbox myself, so I will not read the disks\n");
        return 1;
    }
    char err[256], path[64];
    struct uwinsetup *s = uwinsetup_open(src, err, sizeof err);
    if (!s) {
        fprintf(stderr, "w16: %s\n", err);
        return 1;
    }
    int n = uwinsetup_count(s), missing = uwinsetup_missing(s), files = 0;
    for (int i = 0; i < n; i++) {
        const struct uws_item *it = uwinsetup_item(s, i);
        files += it->disk_name[0] || it->kind != UWS_OPTIONAL;   // Setup's own, when these disks lack it, is no file
    }
    printf("setup %s\nlanguage %s\ndisks %d\nfiles %d\nbytes %llu\nmissing %d\ntarget C:\\%s %s/%s\n",
           uwinsetup_title(s), uwinsetup_lang(s), uwinsetup_containers(s), files,
           (unsigned long long)uwinsetup_bytes(s), missing, uwinsetup_windir(s), g_w16_drive_c, uwinsetup_windir(s));
    for (int i = 0; i < n && (g_dry_run || missing); i++) {
        const struct uws_item *it = uwinsetup_item(s, i);
        install_path(s, it, path, sizeof path);
        if (it->disk_name[0] && g_dry_run)
            printf("file %s %s disk %d\n", path, it->disk_name, it->disk);
        else if (!it->disk_name[0] && it->kind != UWS_OPTIONAL)
            printf("missing %s disk %d\n", path, it->disk);
    }
    int rc = 0;
    if (missing && !g_dry_run) {
        fprintf(stderr, "w16: %d file%s SETUP.INF names %s on none of these disks\n", missing,
                missing == 1 ? "" : "s", missing == 1 ? "is" : "are");
        rc = 1;
    } else if (!g_dry_run) {
        int r = uwinsetup_run(s, g_w16_drive_c, g_replace_ini ? 0 : UWS_KEEP_INI, install_progress, s,
                              err, sizeof err);
        if (r) {
            fprintf(stderr, "w16: %s\n", err);
            rc = 1;
        } else {
            // Program Manager's groups, as Setup made them through its DDE, then the launcher's folders'.
            w16_grp_setup(s, stdout);
            w16_grp_folders(stdout);
            printf("done %d files\n", files);
        }
    }
    fflush(stdout);
    uwinsetup_close(s);
    return rc;
}

// A command-line word that names a SaunaOS path: one that exists, or one below the root whose
// folder exists (a file to be made). "/RUN" names neither -- the root has no such file -- and stays
// a switch.
static int is_host_path(const char *arg) {
    if (arg[0] != '/') return 0;
    if (access(arg, F_OK) == 0) return 1;
    const char *slash = strrchr(arg, '/');
    if (slash == arg) return 0;
    char *dir = strndup(arg, (size_t)(slash - arg));
    struct stat st;
    int yes = dir && stat(dir, &st) == 0 && S_ISDIR(st.st_mode);
    free(dir);
    return yes;
}

int main(int argc, char **argv) {
    struct uargs a;
    if (uargs_parse(&a, &PROG, argc, argv)) return a.status;
    if (g_jit_threshold) {
        char *end;
        unsigned long v = strtoul(g_jit_threshold, &end, 10);
        if (!g_jit_threshold[0] || *end || !v || v > 1000000)
            return uargs_error(&PROG, "--jit-threshold takes a count from 1 to 1000000");
        g_w16_jit_threshold = (unsigned)v;
    }
    if (g_w16_dos_keys && g_w16_dos_keys[0] == '@') {  // the script in a file: a desktop launch's line is short
        uint32_t n;
        uint8_t *text = slurp(g_w16_dos_keys + 1, &n);
        char *script = text ? realloc(text, (size_t)n + 1) : 0;
        if (!script) {
            free(text);
            fprintf(stderr, "w16: --keys: cannot read %s\n", g_w16_dos_keys + 1);
            return 2;
        }
        while (n && (script[n - 1] == '\n' || script[n - 1] == '\r')) n--;
        script[n] = 0;
        g_w16_dos_keys = script;
    }
    if (g_exit_after) {
        char *end;
        unsigned long s = strtoul(g_exit_after, &end, 10);
        if (!*g_exit_after || *end || !s || s > 86400) return uargs_error(&PROG, "--exit-after takes seconds, 1 to 86400");
        g_w16_dos_exit_ms = (uint64_t)s * 1000;
    }
    if (g_cycles && dos16_parse_speed(g_cycles, &g_w16_dos_speed, &g_w16_dos_cycles) < 0)
        return uargs_error(&PROG, "--cycles takes auto, max or a count from 100 to 2000000");
    if (g_fonts) {                               // drive C:'s WINDOWS\SYSTEM, read in the sandbox
        if (a.argc) return uargs_error(&PROG, "--fonts takes no FILE");
        w16_prefs_load(&g_w16_prefs, 0);
        snprintf(g_w16_drive_c, sizeof g_w16_drive_c, "%s", g_w16_prefs.drive_c);
        if (unveil(g_w16_drive_c, "r") != 0 || unveil(NULL, NULL) != 0 || pledge("stdio rpath", NULL) != 0) {
            fprintf(stderr, "w16: cannot sandbox myself, so I will not read the fonts\n");
            return 1;
        }
        w16_fonts_list(stdout);
        return 0;
    }
    if (g_why) {
        if (a.argc) return uargs_error(&PROG, "--why takes no FILE");
        return why(g_why);
    }
    if (g_install) {
        if (a.argc) return uargs_error(&PROG, "--install takes its DISKS and no FILE");
        return install(g_install);
    }
    if (g_groups) {                              // drive C:'s Program Manager groups, written in the sandbox
        if (a.argc) return uargs_error(&PROG, "--groups takes no FILE");
        w16_prefs_load(&g_w16_prefs, 0);
        snprintf(g_w16_drive_c, sizeof g_w16_drive_c, "%s", g_w16_prefs.drive_c);
        if (unveil("/", "r") != 0 || unveil(g_w16_drive_c, "rwc") != 0 || unveil(NULL, NULL) != 0 ||
            pledge("stdio rpath wpath cpath", NULL) != 0) {
            fprintf(stderr, "w16: cannot sandbox myself, so I will not write the groups\n");
            return 1;
        }
        return w16_grp_folders(stdout) ? 1 : 0;
    }
    if (g_dry_run || g_replace_ini) return uargs_error(&PROG, "--dry-run and --replace-ini go with --install");
    if (g_sounds) {                              // WIN.INI's [sounds] on drive C:, read in the sandbox
        if (a.argc) return uargs_error(&PROG, "--sounds takes no FILE");
        w16_prefs_load(&g_w16_prefs, 0);
        snprintf(g_w16_drive_c, sizeof g_w16_drive_c, "%s", g_w16_prefs.drive_c);
        if (unveil(g_w16_drive_c, "r") != 0 || unveil("/usr/share/sounds", "r") != 0 || unveil(NULL, NULL) != 0 ||
            pledge("stdio rpath", NULL) != 0) {
            fprintf(stderr, "w16: cannot sandbox myself, so I will not read WIN.INI\n");
            return 1;
        }
        sounds_list();
        return 0;
    }
    if (g_prompt && (g_info || g_check || a.argc > 1)) return uargs_error(&PROG, "--prompt takes one FOLDER at most");
    if (!g_prompt && (a.argc < 1 || (g_info && a.argc != 1))) return uargs_error(&PROG, "expected one FILE");
    if (g_check && a.argc > 1) {                 // the parent answers here; a child checks its one file below
        int i = check_many(a.argc, a.argv);
        if (i < 0) return 0;
        a.argv += i;
        a.argc = 1;
    }
    // A prompt's "program" is a COMMAND.COM in its folder: what its settings are kept by, and where it starts.
    const char *path = a.argc ? a.argv[0] : "";
    if (g_prompt) {
        if (!path[0]) {                          // drive C:, made if it is not there yet
            w16_prefs_load(&g_w16_prefs, 0);
            mkdirs(g_w16_prefs.drive_c);
            path = g_w16_prefs.drive_c;
        }
        struct stat st;
        char *real = realpath(path, 0);
        if (!real || stat(real, &st) != 0 || !S_ISDIR(st.st_mode)) {
            fprintf(stderr, "w16: %s: no such folder\n", path);
            free(real);
            return 1;
        }
        int n = snprintf(g_exe, sizeof g_exe, "%s/COMMAND.COM", strcmp(real, "/") ? real : "");
        free(real);
        if (n < 0 || (size_t)n >= sizeof g_exe) {      // its settings' key, like a program's path
            fprintf(stderr, "w16: %s: a folder's path holds at most %d characters\n", path, W16_PATH_MAX - 13);
            return 1;
        }
        path = g_exe;
    } else if (path[0] == '/') snprintf(g_exe, sizeof g_exe, "%s", path);
    else {
        char cwd[W16_PATH_MAX];
        snprintf(g_exe, sizeof g_exe, "%s/%s", getcwd(cwd, sizeof cwd) ? cwd : "", path);
    }

    // --info and --check read one file. A run also needs the window, its
    // fonts, the settings a window draws with, and the program's own:
    // its settings (read before the sandbox closes), drive C: for its INI
    // files, and the state directory its last run is recorded in.
    int ok;
    if (g_info || g_check) {
        // --check reads the program's folder too: its own DLLs (MODULE.DLL), part of the same program.
        char dir[W16_PATH_MAX];
        snprintf(dir, sizeof dir, "%s", path);
        char *sl = strrchr(dir, '/');
        if (sl) *sl = 0;
        // ...and drive C:'s WINDOWS\SYSTEM and WINDOWS, where the loader looks for a DLL next: which
        // the program's settings name, so they are read now, before the sandbox closes.
        if (g_check) {
            w16_prefs_load(&g_w16_prefs, g_exe);
            if (ends_bas(path)) find_qbasic(g_exe);
            if (w16_windows_dir(g_w16_prefs.drive_c, 1, 0, g_check_sys, sizeof g_check_sys) < 0) g_check_sys[0] = 0;
            if (w16_windows_dir(g_w16_prefs.drive_c, 0, 0, g_check_win, sizeof g_check_win) < 0) g_check_win[0] = 0;
        }
        ok = unveil(path, "r") == 0 && (!g_check || unveil(sl ? (sl == dir ? "/" : dir) : ".", "r") == 0)
             && (!g_check_sys[0] || unveil(g_check_sys, "r") == 0)
             && (!g_check_win[0] || unveil(g_check_win, "r") == 0)
             && unveil(NULL, NULL) == 0 && pledge("stdio rpath", NULL) == 0;
    } else {
        w16_prefs_load(&g_w16_prefs, g_exe);
        if (ends_bas(path) && find_qbasic(g_exe) < 0) {
            fprintf(stderr, "w16: %s: needs QBASIC.EXE, in its folder or drive C:'s DOS, QBASIC or root folder\n", path);
            return 1;
        }
        if (g_w16_prefs.missing == W16_MISSING_ZERO) g_w16_skip_missing = 1;
        g_w16_jit = g_w16_prefs.jit && !g_no_jit;
        snprintf(g_w16_drive_c, sizeof g_w16_drive_c, "%s", g_w16_prefs.drive_c);
        mkdirs(g_w16_drive_c);
        mkdirs(W16_STATE_DIR);
        mount_discs();
        static char trace[W16_PROG_PATH];
        if (!g_trace_path && g_w16_prefs.trace) {
            w16_trace_path(g_exe, trace, sizeof trace);
            g_trace_path = trace;
        }
        // Help Viewer's opener, started BEFORE the sandbox closes: this process may not spawn,
        // and a program's F1 has to open a window (userland/utils/hlpbroker.c).
        start_help_broker();
        snprintf(g_w16_floppy_dir, sizeof g_w16_floppy_dir, "/media/w16-%d", (int)getpid());
        mount_floppy();
        // The sound daemon's beacon, and this process's own ring to it
        // (media/usnd_sink_daemon.c names it by pid) -- never the device.
        char snd_ring[48];
        snprintf(snd_ring, sizeof snd_ring, "shm:" SND_CLIENT_PREFIX "%d", (int)getpid());
        // Drive Z: is the whole tree to read, and the person's home to
        // write as well (file16.c) -- what a program can reach of SaunaOS's
        // files, Wine's shape with the system's own folders kept read-only.
        // No person's home (root, no desktop account) is "/": not writable.
        g_w16_jit_exec = g_w16_jit;                // the pledge below keeps prot_exec for this alone
        ok = unveil("/", "r") == 0 && (!strcmp(udir_home(), "/") || unveil(udir_home(), "rwc") == 0)
             && unveil(g_w16_drive_c, "rwc") == 0 && unveil(W16_STATE_DIR, "rwc") == 0
             // Drive A:'s floppies, which hlpbroker mounts here (w16_floppy_mount()); nothing yet.
             && unveil(g_w16_floppy_dir, "rwc") == 0
             && unveil("shm:" CLIP_SHM_NAME, "rw") == 0
             && unveil("shm:toywm", "r") == 0 && unveil("shm:" FONT_BEACON_NAME, "r") == 0
             && unveil("shm:font.0", "r") == 0 && unveil("shm:font.1", "r") == 0
             && unveil("shm:font.2", "r") == 0 && unveil("shm:font.3", "r") == 0
             && (!g_trace_path || unveil(g_trace_path, "rwc") == 0)
             && (!g_stats_path || unveil(g_stats_path, "rwc") == 0)
             && unveil("shm:" SND_SERVER_NAME, "r") == 0 && unveil(snd_ring, "rwc") == 0
             && unveil(NULL, NULL) == 0
             // prot_exec only for the JIT's code, which it writes and then makes executable.
             && pledge(g_w16_jit ? "stdio rpath wpath cpath shm window settings query prot_exec"
                                 : "stdio rpath wpath cpath shm window settings query", NULL) == 0;
    }
    if (!ok) {
        fprintf(stderr, "w16: cannot sandbox myself, so I will not read %s\n", path);
        return 1;
    }
    if (g_trace_path && !(g_w16_trace = fopen(g_trace_path, "w"))) {
        fprintf(stderr, "w16: %s: %s\n", g_trace_path, strerror(errno));
        return 1;
    }
    if (g_stats_path && w16_stats_open(g_stats_path) < 0) {
        fprintf(stderr, "w16: %s: %s\n", g_stats_path, strerror(errno));
        return 1;
    }
    if (g_w16_trace) {                           // the drives first: a "no such drive" is then readable
        for (char d = 'C'; d <= 'Y'; d++) {
            char label[W16_LABEL_MAX];
            if (!w16_drive_root(d)) continue;
            if (!w16_drive_label(&g_w16_prefs, d, w16_drive_root(d), label)) label[0] = 0;
            fprintf(g_w16_trace, "drive %c: %s%s, labelled %s\n", d, w16_drive_root(d),
                    w16_drive_is_cd(d) ? " (CD-ROM)" : "", label[0] ? label : "nothing");
        }
    }
    if (g_prompt) return run_dos(g_exe, 0, 0, W16_DOS_PROMPT);
    // A .BAS file: QBasic runs it, `QBASIC /RUN NAME.BAS` from its folder, the window and its settings
    // and last run the .BAS's.
    if (g_qbasic[0] && !g_check && !g_info) {
        const char *base = strrchr(path, '/');
        if (strchr(base ? base + 1 : path, ' ')) {      // QBasic's /RUN takes one word
            fprintf(stderr, "w16: %s: QBasic cannot open a file whose name has a space\n", path);
            return 1;
        }
        if ((size_t)snprintf(g_tail, sizeof g_tail, "/RUN %s", base ? base + 1 : path) >= sizeof g_tail)
            return uargs_error(&PROG, "the command line is longer than DOS's 126 characters");
    }
    const char *prog = g_qbasic[0] && !g_check && !g_info ? g_qbasic : path;
    uint32_t size = 0;
    uint8_t *img = g_check && ends_bas(path) ? 0 : slurp(prog, &size);
    if (g_check && ends_bas(path)) return check(0, 0, path);
    if (!img) {
        fprintf(stderr, "w16: %s: %s\n", path,
                size == UINT32_MAX ? "larger than any NE program" : strerror(errno));
        return 1;
    }
    // What follows the program is its command line -- a document to open,
    // most often -- and a SaunaOS path in it becomes the DOS one the
    // program can open (Z:\tests\sample.txt). A switch looks the same
    // (QBasic's /RUN, COMMAND's /C) and must reach the program as typed, so
    // only a path that exists, or a file to make in a folder that does.
    for (int i = 1; i < a.argc; i++) {
        char dos[W16_PATH_MAX * 2];
        const char *arg = is_host_path(a.argv[i]) && w16_host_to_dos(a.argv[i], dos, sizeof dos) == 0 ? dos : a.argv[i];
        size_t len = strlen(g_tail);
        if ((size_t)snprintf(g_tail + len, sizeof g_tail - len, "%s%s", len ? " " : "", arg) >= sizeof g_tail - len)
            return uargs_error(&PROG, "the command line is longer than DOS's 126 characters");
    }
    // A DOS program is w16's too (docs/design/dos-design.md): NTVDM's one VDM, not a second binary.
    int dos = prog != path || mz_is_dos(img, size, path);
    if (g_check) return check(img, size, path);
    // The program's own path absolute (g_exe), or its DOS name is relative to no drive.
    if (!g_info && ends_bat(path)) return run_dos(g_exe, img, size, W16_DOS_BATCH);
    if (!g_info) return dos ? run_dos(prog == path ? g_exe : prog, img, size, W16_DOS_PROGRAM) : run(path, img, size);
    if (dos) {
        struct mz_image mz;
        int e = mz_open(img, size, &mz);
        if (e < 0) {
            fprintf(stderr, "w16: %s: %s\n", path, mz_strerror(e));
            return 1;
        }
        mz_print_info(&mz, img);
        return 0;
    }
    if (ends_bas(path)) {
        fprintf(stderr, "w16: %s: a QBasic program, text with no header to show\n", path);
        free(img);
        return 1;
    }
    static struct ne_module m;
    int err = ne_parse(img, size, &m);
    if (err < 0) {
        fprintf(stderr, "w16: %s: %s\n", path, ne_strerror(err));
        free(img);
        return 1;
    }
    ne_print_info(&m);
    free(img);
    return 0;
}
