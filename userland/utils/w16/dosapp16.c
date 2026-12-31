// dosapp16.c -- a DOS program's window (docs/design/dos-design.md): the
// screen at w16's scale over a status bar saying whether the program runs
// and how it ended, with Run again and Close once it has -- a program that
// prints and exits at once stays readable (Windows 3.1's PIF "Close window
// on exit" unticked). The program runs under our COMMAND.COM, as /C would
// run it (command16.c). A DOS prompt's window instead closes at EXIT, and
// its title names the program running at the prompt.
//
// The CPU runs on a thread of its own, an emulated millisecond at a time,
// paced to the wall clock (pc16.c's d->cycles instructions to the
// millisecond); every few it copies the screen out under the lock, and the
// window draws only those copies (uapp_post()'s rule: a worker never
// touches the window). Keys by position and the mouse go the other way,
// through a queue the thread drains between milliseconds. A machine that is
// halted -- a program waiting for a key -- sleeps until its next timer tick
// or input.
//
// THE SOUND IS RENDERED BY EMULATED TIME (audio16.c): each millisecond the
// thread runs gives 48 frames, pushed to the sound daemon 10 ms at a time --
// at the wall clock's pace, since the milliseconds are, so nothing pads it.
// A slow host's late millisecond is a gap, as a late producer is anywhere in
// usnd. NEVER TOP THE QUEUE UP WITH SILENCE when it looks empty: usnd's mixer
// moves a pushed source on into soundd's client ring as it arrives, so an
// empty queue here is the normal state, and padding it only built latency.
// A chunk is dropped when the queue holds more than SND_HIGH: soundd stalled,
// or the thread catching up. A program that never touches a sound device
// opens no stream.
//
// THE PROGRAM'S SETTINGS MAKE THE MACHINE: its sound card, extended memory, EMS and processor (dos16_set_machine()),
// its speed (w16.c's run_dos()), its scale and how a fractional one is drawn (w16_scaler, g_w16_q and
// g_w16_method), and its screen effect over the picture (fx16.c, as a Windows program's client area
// has it). Each end of a program's run is its last-run record, with what it used (dos16_last_lines()).
//
// THE MENU BAR (DOSBox-X's shape, the maintainer's M1): Program, View, Drives, Machine, Snapshots, Help,
// changing the running machine where it can -- the size, the screen effect, the speed, full screen, the
// disc in the CD drive -- and keeping the sound card, memory and memory manager for its next run. While a program runs THE BAR IS THE MOUSE'S
// ONLY: Alt and F10 are the game's, as every key is; once it has ended F10 opens the bar too. Hidden in
// full screen. Every change is the program's own setting, kept through hlpbroker (w16_keep_setting()).
//
// THE WINDOW SIZES FREELY (R1): the picture fitted at its shape -- 4:3 for a VGA mode, an SVGA mode's own
// -- on black, as full screen fits it, dos_fit's whole steps honoured. Until the person sizes it the
// window follows each mode's box at the program's scale; once they have, a mode change keeps their size,
// and a View > Size choice gives the window back to the scale.
//
// THE MOUSE IS SEAMLESS (the maintainer's pick): over the picture the
// desktop's pointer is the DOS mouse, hidden once a program uses it so only
// the DOS cursor shows -- except for a program driving the PS/2 mouse
// itself (Windows' MOUSE.DRV), locked as Locked locks: it accelerates. Ctrl+F10 locks the pointer for a game that steers by
// motion, and again lets go; so do losing the focus and the program's end.
// Ctrl+F10's last word is the program's Mouse setting (dos_lock), as Alt+Enter's
// is its Opens: Locked locks as the program takes the mouse up, and a click on
// the picture locks it again after a focus loss -- that click is not the
// program's (DOSBox Staging's mouse_capture=onclick).
//
// THE CD DRIVE'S DISC CHANGES LIVE (Drives, VirtualBox's Devices > Optical Drives): a disc image mounted
// by a worker (w16_disc_mount(), from inside the sandbox), then handed to the CPU thread, which swaps the
// drive's folder between two milliseconds as it serves a snapshot. For THIS RUN only: the program's cd=
// stays its start disc (hlpbroker keeps no drive or path). Ctrl+F4 is the next image in the disc's
// folder; Eject leaves the letter a CD-ROM drive with no disc (dosfs16.h's W16_NO_DISC).
#include "w16_internal.h"
#include "dos16.h"
#include "jit16.h"                // jit16_free(): Machine > Translate code (JIT) off
#include "dossnap16.h"
#include "dossnapui16.h"
#include "pic16.h"
#include "mz.h"
#include "base/ucue.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "input_keys.h"   // INPUT_KEY_F10: Ctrl+F10, the lock
#include "ui/uapp.h"
#include "ui/ugfx.h"
#include "ui/utheme.h"
#include "ui/uui_toast.h"
#include "ui/uui_button.h"
#include "ui/uui_caret.h"     // the desktop's caret blink setting: off, the cursor is solid
#include "ui/uui_infobar.h"
#include "ui/uui_filedialog.h"
#include "ui/uui_menubar.h"
#include "ui/uui_msgbox.h"
#include "ui/uui_shortcuts.h"
#include "ui/uui_fpsmeter.h"
#include "ui/uui_route.h"   // UUI_REASON_PRESS: the bar took a press
#include "ui/uui_statusbar.h"
#include "ui/uui_widget.h"
#include "common/w16prefs.h"   // W16_PATH_MAX
#include "base/udatadir.h"     // the snapshots' folder
#include "base/uiso.h"         // a disc image, by its contents
#include "base/ufatimg.h"      // a floppy image, the same way
#include "base/ulistdir.h"
#include "base/udate.h"
#include "base/unum.h"         // the colour count grouped as the locale groups it
#include "media/usnd.h"

#define SHOT_MS 10               // emulated milliseconds between screen copies
#define TICK_MS 16               // the window looks for a new copy, and the blink's phase, this often
#define BEHIND_MS 100            // further behind (or ahead of) the wall clock than this, it starts again from now
// THE MACHINE RUNS THIS FAR AHEAD OF THE WALL CLOCK, so its sound is queued that far ahead of the card: a
// millisecond that stalls (a program polling DOS, a picture taken) is absorbed instead of heard as a gap
// -- soundd plays silence for a client that is late. DOSBox's mixer prebuffer; the picture shows the
// machine this much before its sound plays.
#define LEAD_MS 40
#define INQ 64

enum { POST_ENDED = 1, POST_SNAP, POST_SNAP_DONE, POST_EXIT, POST_STEADY };
enum { IN_KEY, IN_AT, IN_MOVE, IN_BTN, IN_WHEEL, IN_SPEED, IN_JIT, IN_STEADY };
enum { ID_AGAIN = 1, ID_CLOSE = 2, ID_OFFER = 3, ID_MENU = 4, ID_SNAPS, ID_SNAP_RESTORE, ID_SNAP_DELETE,
       ID_SNAP_BACK };
#define NITEMS 8
#define IT_SNAPS 4                // g.items' index of the strip; its three buttons follow

// The menu bar's commands; a list's items are its first code plus the setting's value.
enum {
    CMD_AGAIN = 100, CMD_LOCK, CMD_CLOSE, CMD_FULL, CMD_NEXT, CMD_RERUN, CMD_KEYS, CMD_PICTURE, CMD_SNAP_TAKE, CMD_SNAP_SHOW,
    CMD_DISC_NEXT, CMD_FPS, CMD_JIT,
    // A drive's rows: CMD_DRIVE + DRV_* * CMD_DRIVE_STEP + one of these, or DRIVE_PICK + a Recent row.
    CMD_DRIVE = 160,
    CMD_SIZE = 200, CMD_FX = 220, CMD_FIT = 240, CMD_STEADY = 250, CMD_SPEED = 260, CMD_SOUND = 280, CMD_MEM = 300, CMD_MGR = 320,
    CMD_3D = 340, CMD_VIDEO = 350, CMD_SOUND2 = 355, CMD_END = 360,
    CMD_MOUNT = 370,
    // A folder drive's rows (fold_*): CMD_FOLD + its letter - 'C' * CMD_DRIVE_STEP + a DRIVE_* (EJECT: Remove).
    CMD_FOLD = 400,
};
#define CMD_DRIVE_STEP 10
#define FOLD_N ('Y' - 'C' + 1)    // the letters a folder drive may have: C: to Y: (MOUNT's)
enum { FOLD_CHANGE = 1, FOLD_REMOVE, FOLD_MOUNT };
enum { DRIVE_ROW, DRIVE_CHANGE, DRIVE_EJECT, DRIVE_RECENT, DRIVE_PICK };   // DRIVE_PICK + RECENT <= CMD_DRIVE_STEP
#define CMD_OF(drv, op) (CMD_DRIVE + (drv) * CMD_DRIVE_STEP + (op))
static struct {
    // Set before the thread starts, then read-only while it runs.
    struct dos16 d;
    const uint8_t *img;
    const char *path;             // what was opened: its folder is the current one at each start
    const char *prog;             // the program run: `path`, or QBasic for a .BAS file
    uint32_t size;
    struct mz_image m;
    char dos_path[W16_PATH_MAX * 2];
    const char *tail;
    int kind;                     // W16_DOS_PROGRAM, _BATCH or _PROMPT
    struct uapp *a;
    pthread_t cpu;
    int cpu_on;
    unsigned runs;                // how many times it has started: Run again counts
    int quit;                     // set (atomically) to stop the thread between slices: the window is closing
    struct timespec t0;

    // The CPU thread's copies, and the input for it, under `lock`; `wake` is signalled with input.
    pthread_mutex_t lock;
    pthread_cond_t wake;
    struct in_ev { int kind, a, b, c, d; } in[INQ];   // IN_*: a key (code, down), the mouse
    unsigned nin;
    char layout[32];              // the session's keyboard layout, and whether the thread is yet to take it
    int relayout;
    struct dos16_screen shot;
    unsigned gen;
    uint64_t card_gen;            // the 3D card's picture generation the last shot took, and whether one did
    int card_shot;
    struct dos16_keys *keys;      // --keys' script, the CPU thread's; and whether --exit-after has been posted
    int exit_posted;
    enum dos16_state state;
    char stop[160];
    int exit_code;
    double secs;
    // SNAPSHOTS (dossnap16.h): the overlay pauses the thread; a take is asked of it, which saves the
    // machine between milliseconds and hands the bytes over as `job`, compressed and written by a worker.
    int paused;
    int snap_req;
    struct pic16 pic;             // the CPU thread's while it runs: Retro Launcher's picture (pic16.h)
    struct snap_job *job;
    // A DISC CHANGE for the thread to make between milliseconds (disc_deliver()): a bit a drive (DRV_*),
    // and each one's new folder -- a mount point, or W16_NO_DISC -- and its label.
    int disc_req;
    char disc_root[2][W16_PATH_MAX];
    char disc_label[2][W16_LABEL_MAX];
    char disc_image[2][W16_PATH_MAX];   // the image file, "" for none: the floppy's, for INT 13h
    // THE FOLDER DRIVES (fold_publish()): what C:-Y: are, as the thread last saw them, and a change asked
    // of it (fold_ask()) -- FOLD_* in `fold_req`, the letter (0: the next free one) and the folder -- with
    // what came of it in `fold_said`, for the main thread to say.
    unsigned fold_gen;
    char fold_root[FOLD_N][W16_PATH_MAX];   // "" for a letter that is no folder drive
    char fold_cur;                // the current drive
    int fold_req;
    char fold_letter;
    char fold_path[W16_PATH_MAX];
    char fold_said[W16_PATH_MAX + 48];

    // The main thread's.
    unsigned shown_gen, shown_phase;
    uint32_t px[DOS16_GFX_MAX];   // text's 720x400, or a graphics mode's pic_w x pic_h
    int shown_gfx, pic_w, pic_h;  // what px holds
    int box_w, box_h;             // the picture's size in the window (pic_box()); 0 before the first
    char mode_desc[48];           // the status bar's "VGA 320x200, 256 colours"
    int speed;                    // the status bar's "386SX speed, 99%": the last second's emulated time against
                                  // the wall clock's, -1 before a second has passed or while none ran
    const char *speed_like;       // ...and the machine whose speed it runs at (speed_like())
    uint64_t speed_ms, speed_wall;
    int bar_fps;                  // ...and its "27 fps" in a graphics mode: the pictures that changed in it
    uint64_t bar_pictures;
    struct w16_scaler sc;
    struct w16_fx fx;             // the screen effect over the picture, and where it last ran
    struct uui_statusbar sb;
    char pane_state[200], pane_info[sizeof "Pentium speed, 100% \xC2\xB7 1000 fps \xC2\xB7 " + 48];   // + mode_desc
    struct uui_button again, close;
    // THE OFFER (Windows' Program Compatibility Assistant, as an info bar): a program that wants HIMEM
    // only (dos16_refused_emm()) ends with a strip over the last screen's bottom rows offering to run it
    // so. Over the picture, so the window keeps its size; x hides it. Nothing changes without the click.
    struct uui_infobar offer;
    int refused;                  // the thread's word at the end: dos16_refused_emm()'s why
    int offer_shut;               // x: hidden until the next end
    int himem_note;               // this run was started by the offer: 1 HIMEM only is kept, 2 for this window
    // AT A DOS PROMPT the machine runs on after a refusal, so the thread hands over each new one as it
    // comes (`refusals` counts them): its why, the line typed that ran it -- what the offer types again
    // on a prompt started afresh under HIMEM, its MOUNTs and folder kept -- and the count of lines typed
    // then: the strip shows until the next line is typed.
    uint32_t refusals, refusals_seen, typed, typed_at;
    char rerun[128];
    int offer_was;                // the strip shown at the prompt, when on_tick last looked
    int keep_drives;              // the next start keeps MOUNT's drives and the current folders
    char first_line[128];         // ...and its prompt's first line, shown as typed
    struct uui_item items[NITEMS];
    struct uui_menubar menu;
    int menu_took;                // the bar took this press (it opened or shut a menu): not the program's
    // THE WINDOW'S SIZE: ask_w x ask_h is what it last asked for itself; any other proposal is the
    // person's (a drag, maximize, a size the desktop remembered), and from then a mode keeps it.
    int ask_w, ask_h, user_sized;
    int ticked;                   // on_tick has run: a proposal before it is the desktop's memory (on_resize)
    int size_pending;             // a Size chosen while maximized: the restore's proposal is answered with it
    // Where the picture is in the window: the box's shape fitted to the room below the bar (fit_view()).
    int view_x, view_y, view_w, view_h;
    char title[48];
    char shown_prog[9];           // the prompt's title names this program
    int held[16], nheld;          // the main thread's: keys down, released when the focus goes
    int ate[8], nate;             // keys an open menu took the press of: their releases are not the program's
    int focused;                  // only the focused window's cursor blinks
    int mouse_used;               // the shown snapshot's: a program uses the mouse, the pointer hidden
    int mouse_rel;                // ...and drives the PS/2 mouse itself: the pointer locked
    unsigned shown_warps;         // the program's 04h moves the pointer has followed
    uint16_t mouse_at[2], mouse_span[2];   // where the DOS mouse is in its ranges, x and y
    int inside;                   // the desktop's pointer is over the picture
    int locked;                   // Ctrl+F10's pointer lock
    int f10_eaten;                // Ctrl+F10 went down: its F10's release is not the program's either
    int lock_pending;             // Locked: lock once the pointer is over the picture (no click needed)
    // FULLSCREEN (Alt+Enter, the window menu, View): the picture fitted to the screen, on black, no
    // bars. Kept per program; a fullscreen left because the program ended is not the person's word.
    int own_w, own_h;             // the screen mode asked for fullscreen's picture, 0 for none (own_mode_tick())
    int due_w, due_h;             // the one the program's mode wants now, and since when
    uint64_t due_ns;
    int full;
    int mode_gfx, mode_w, mode_h; // the shown mode, which the fit is for
    int full_ended;               // leaving because the program ended
    int full_locked;              // the pointer lock fullscreen took for a mouse program, given back on leaving
    int enter_eaten;              // Alt+Enter went down: its Enter's release is not the program's either
    struct uui_toast hint;        // "Alt+Enter leaves full screen", from hint_ns for HINT_NS
    uint64_t hint_ns;
    unsigned btns;                // the buttons the machine was told are held
    // THE SNAPSHOTS OVERLAY (the maintainer's C): over the picture, the program paused while it is up.
    struct dos_snapui snap;
    char snap_dir[600];           // this program's folder of them; "" when it has none
    char snap_rel[W16_PATH_MAX + 32];   // ...as udatadir names it: win16/snapshots/<the program's key>
    char named[W16_PATH_MAX];     // what was opened, as the title names it ("DOOM.EXE")
    int taking;                   // a take asked and not yet written: another waits for it
    int snap_eaten[2];            // Ctrl+F5, Ctrl+F6 went down: their releases are not the program's
    int f4_eaten;                 // Ctrl+F4 (the next disc) went down: its F4's release is not the program's
    int f11_eaten;                // ...and Ctrl+F11 (the frame rate)
    // THE FRAME-RATE READOUT (View > Frame rate, Ctrl+F11; every program's setting, g_w16_prefs.dos_fps). The
    // CPU thread counts a picture changed into it as --stats does, under `lock`, as the main thread ticks it.
    int fps_on;
    struct uui_fpsmeter fps;
    uint64_t fps_ms, fps_wall;    // the emulated ms and the wall clock at the last half second: the speed line
    // REDUCE FLICKER (View; dos16_steady()), the CPU thread's: the setting it was told, and its pictures.
    int steady_mode;
    struct dos16_steady steady;
} g = { .lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER };

static void pointer_shape(struct uapp *a);
static void pointer_to_mouse(struct uapp *a);
// The snapshots (below): the keys, the menu and the posts reach them before they are defined.
static void snap_show(struct uapp *a, int on);
static void snap_take_ask(struct uapp *a);
static void snap_act(struct uapp *a, int what);
static void snap_posted(struct uapp *a, int code);
static void picture_look(void);
static void disc_apply(void);
static void fold_apply(void);
static void fold_publish(void);
static int fold_take(char *said, size_t cap);
static int running_now(void);
static void menu_values(void);
static void say(struct uapp *a, const char *text);
static void disc_next(struct uapp *a);
static int disc_swaps(void);
static void disc_open(struct uapp *a);

// --- the sound: the machine's frames to the sound daemon (the CPU thread's) ----------------------

#define SND_CHUNK (DOS16_AUDIO_MS_FRAMES * 10)   // pushed this many frames at a time
#define SND_HIGH  (DOS16_AUDIO_MS_FRAMES * 120)  // the queue past this: a chunk is dropped
_Static_assert(SND_HIGH + SND_CHUNK < USND_PUSH_FRAMES, "the push queue holds the high mark and a chunk");

static struct {
    int state;                    // 0 not yet asked, 1 the stream open, -1 no sound daemon (or sound off)
    unsigned n;
    int16_t buf[SND_CHUNK * 2];
} g_snd;

static void snd_feed(const int16_t *frames) {
    if (g_snd.state < 0) return;
    if (!g_snd.state) {
        if (!w16_sound_ready(NULL) || usnd_push_open() != 0) {
            g_snd.state = -1;
            return;
        }
        g_snd.state = 1;
    }
    memcpy(g_snd.buf + 2 * g_snd.n, frames, DOS16_AUDIO_MS_FRAMES * 2 * sizeof *frames);
    g_snd.n += DOS16_AUDIO_MS_FRAMES;
    if (g_snd.n < SND_CHUNK) return;
    if (USND_PUSH_FRAMES - usnd_push_space() <= SND_HIGH) usnd_push(g_snd.buf, g_snd.n);
    g_snd.n = 0;
}

// The program ended: what is left of the last chunk goes too, or its sound's last milliseconds are lost.
static void snd_flush(void) {
    if (g_snd.state > 0 && g_snd.n) usnd_push(g_snd.buf, g_snd.n);
    g_snd.n = 0;
}

// The thread is gone: the stream closed with it.
static void snd_close(void) {
    if (g_snd.state > 0) usnd_push_close();
    g_snd.state = 0;
    g_snd.n = 0;
}

static double since(const struct timespec *t0) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)(t.tv_sec - t0->tv_sec) + (t.tv_nsec - t0->tv_nsec) / 1e9;
}

static uint64_t mono_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

// Sleep until `until_ns` (CLOCK_MONOTONIC) or a key comes, whichever is first. Called with the lock.
static void doze(uint64_t until_ns) {
    struct timespec real;
    clock_gettime(CLOCK_REALTIME, &real);
    uint64_t now = mono_ns();
    if (until_ns <= now) return;
    uint64_t at = (uint64_t)real.tv_sec * 1000000000ull + (uint64_t)real.tv_nsec + (until_ns - now);
    struct timespec ts = { (time_t)(at / 1000000000ull), (long)(at % 1000000000ull) };
    pthread_cond_timedwait(&g.wake, &g.lock, &ts);
}

// As fast as the host goes (DOSBox's cycles=max): an emulated millisecond's instruction count set so
// the machine's milliseconds -- running, the picture, the sound -- take MAX_BUSY_NS of a real one ON
// AVERAGE OVER PACE_MS OF THEM, never each one's own (docs/decisions/gui-w16.md, "A DOS program at
// full speed is paced on a window"). Slow up, quick down: a window that ended late and further behind
// than it began, held a millisecond whose RUN stalled (PACE_STALL_NS) or let time go is cut by a
// quarter at least, and none raises the count by more than an eighth. One spent mostly halted was
// waiting, not slow. A RAISE IS SCALED BY THE SHARE NOT SPENT ON THE BUS (dos16's bus_steps, DOSBox's
// CPU_IODelayRemoved): a port access is a microsecond whatever the count, so in a loop polling one more
// instructions add no work and cost no time, and the count ran up to millions while the PIT was polled,
// for the work after it to run late until the count came down again. A WAIT FOR THE 3D CARD
// (pc16_stall()) passed its own emulated time, counted halted: it is out of the busy time and the
// stall test, and the target is the share of the window the CPU ran -- a card-bound game keeps its
// count rather than being cut for waiting.
#define MAX_BUSY_NS 900000ull
#define PACE_MS 32
#define PACE_LATE_NS 20000000ull     // behind the wall clock by this much at a window's end: late
#define PACE_STALL_NS 4000000ull     // a millisecond that took this long to run stalled the window
static struct { uint64_t busy_ns, cycles, idle, bus, card, lag0_ns; unsigned ms; int stalled; } g_pace;
static void max_pace(uint64_t busy_ns, uint64_t run_ns, uint32_t idle, uint64_t bus, uint64_t card_steps, uint64_t card_ns,
                     uint64_t lag_ns) {
    if (!g_pace.ms) g_pace.lag0_ns = lag_ns;
    busy_ns = busy_ns > card_ns ? busy_ns - card_ns : 0;
    run_ns = run_ns > card_ns ? run_ns - card_ns : 0;
    g_pace.card += card_steps;
    g_pace.stalled |= run_ns > PACE_STALL_NS;      // the program's own time: not a picture taken or a lock
    g_pace.busy_ns += busy_ns;
    g_pace.cycles += g.d.cycles;
    g_pace.idle += idle;
    g_pace.bus += bus;
    if (++g_pace.ms < PACE_MS) return;
    uint64_t cyc = g.d.cycles, busy = g_pace.busy_ns < 10000 ? 10000 : g_pace.busy_ns;
    int waiting = g_pace.idle * 2 > g_pace.cycles;
    uint64_t steps = g_pace.cycles > g_pace.idle ? g_pace.cycles - g_pace.idle : 0, on_bus = g_pace.bus;   // run, not halted
    // Late only if it lost ground: a window already catching up from an earlier one is not cut again.
    int late = (lag_ns > PACE_LATE_NS && lag_ns > g_pace.lag0_ns) || g_pace.stalled;
    uint64_t target = PACE_MS * MAX_BUSY_NS;
    if (g_pace.card && g_pace.cycles) target -= target * (g_pace.card < g_pace.cycles ? g_pace.card : g_pace.cycles) / g_pace.cycles;
    memset(&g_pace, 0, sizeof g_pace);
    g_w16_stats_pace_late += late;
    if (waiting && !late) {
        g_w16_stats_pace_kept++;
        return;
    }
    uint64_t want = dos16_pace_count((uint32_t)cyc, busy, target, steps, on_bus, late);
    g_w16_stats_pace_down += want < cyc;
    g_w16_stats_pace_up += want > cyc;
    g_w16_stats_pace_kept += want == cyc;
    g.d.cycles = (uint32_t)want;
}

// --- snapshots: taken on the CPU thread, written by a worker -----------------------------------

// A snapshot on its way to its file: the machine's state and its screen, taken between milliseconds;
// the worker's answer comes back in it.
struct snap_job {
    struct snap16_w w;
    struct dos16_screen *screen;
    int64_t when_ms;              // the wall clock's, for the file's name and time
    char dir[600];
    int failed;
    char why[200];
};

// The keys the machine was told are down: the CPU thread's own, kept as it hands them over.
static struct { int key[sizeof g.held / sizeof g.held[0]], n; } g_told;

static void told_key(int code, int down) {
    int i = 0;
    while (i < g_told.n && g_told.key[i] != code) i++;
    if (down && i == g_told.n && g_told.n < (int)(sizeof g_told.key / sizeof g_told.key[0]))
        g_told.key[g_told.n++] = code;
    if (!down && i < g_told.n) g_told.key[i] = g_told.key[--g_told.n];
}

// The machine as saved holds no key or button down, its releases queued in it: Ctrl+F5's Ctrl reaches the
// program before the F5 says whose it is, and a restored DOOM fired until Ctrl went down again. The live
// machine has them pressed again at once, its key repeat as it was.
static void snap_let_go(int down) {
    static unsigned btns;
    struct dos16 *d = &g.d;
    if (!down) btns = d->mouse.held;
    uint8_t rep[3], rep_len = d->rep_len;
    uint64_t rep_next = d->rep_next_ms;
    memcpy(rep, d->rep_code, sizeof rep);
    for (int i = 0; i < g_told.n; i++) dos16_key(d, g_told.key[i], down);
    mouse16_buttons(d, down ? btns : 0);
    if (down) {
        memcpy(d->rep_code, rep, sizeof rep);
        d->rep_len = rep_len;
        d->rep_next_ms = rep_next;
    }
}

// The machine saved as it is now (the CPU thread's, between milliseconds), handed to the window.
static void snap_take(void) {
    struct snap_job *j = calloc(1, sizeof *j);
    if (j && !(j->screen = malloc(sizeof *j->screen))) {
        free(j);
        j = 0;
    }
    if (j) {
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        j->when_ms = (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
        dos16_snapshot(&g.d, j->screen);
        snap_let_go(0);
        if (dos16_save(&g.d, &j->w) < 0) {
            j->failed = 1;
            snprintf(j->why, sizeof j->why, "%s", j->w.why);
        }
        snap_let_go(1);
    }
    pthread_mutex_lock(&g.lock);
    g.job = j;                                         // NULL: no memory, which the window says
    pthread_mutex_unlock(&g.lock);
    uapp_post(g.a, POST_SNAP, 0);
}

static void *cpu_main(void *arg) {
    (void)arg;
    static struct dos16_screen s;                     // the CPU thread's alone
    // The wall clock at emulated millisecond 0, which for a restored machine lies its snapshot's age back
    // (mono_ns() alone, the thread sleeps that long).
    uint64_t base = mono_ns() - (g.d.ms + LEAD_MS) * 1000000ull;
    g_told.n = 0;                                      // a fresh or restored machine: told nothing yet
    for (;;) {
        if (__atomic_load_n(&g.quit, __ATOMIC_ACQUIRE)) {           // never posts to a window going away
            w16_stats_close(&g.d.cpu);
            return 0;
        }
        pthread_mutex_lock(&g.lock);
        // Paused (the snapshots overlay up): no millisecond runs, but a take asked meanwhile is served.
        // The wall clock moves on meanwhile; the pacing below lets that time go (BEHIND_MS).
        while (g.paused && !g.snap_req && !g.disc_req && !g.fold_req && !__atomic_load_n(&g.quit, __ATOMIC_ACQUIRE))
            pthread_cond_wait(&g.wake, &g.lock);
        if (g.disc_req) disc_apply();                  // between milliseconds, as a take is
        if (g.fold_req) fold_apply();
        fold_publish();
        int take = g.snap_req, paused = g.paused;
        g.snap_req = 0;
        if (g.relayout && !g.d.keyb.chosen) keyb16_load(&g.d, g.layout);   // KEYB's choice outranks it
        g.relayout = 0;
        for (unsigned i = 0; i < g.nin; i++) {
            const struct in_ev *e = &g.in[i];
            if (e->kind == IN_KEY) dos16_key(&g.d, e->a, e->b), told_key(e->a, e->b);
            else if (e->kind == IN_AT) mouse16_at(&g.d, e->a, e->b, e->c, e->d);
            else if (e->kind == IN_MOVE) mouse16_move(&g.d, e->a, e->b);
            else if (e->kind == IN_WHEEL) mouse16_wheel(&g.d, e->a);
            else if (e->kind == IN_SPEED) g.d.speed = (uint8_t)e->a, g.d.speed_cycles = (uint32_t)e->b;
            else if (e->kind == IN_STEADY) {
                g.steady_mode = e->a;
                if (e->a == W16_STEADY_AUTO) dos16_steady_free(&g.steady);   // looked for afresh
            }
            else if (e->kind == IN_JIT) {              // off: the translated code goes now; on: the next ms makes it
                g.d.no_jit = !e->a;
                if (!e->a) jit16_free(&g.d.cpu);
                fprintf(stderr, "w16: %s: the JIT %s\n", g.dos_path,
                        e->a ? "on from the next millisecond" : g.d.cpu.jit ? "off, its code still there" : "off, its code dropped");
            }
            else mouse16_buttons(&g.d, (unsigned)e->a);
        }
        g.nin = 0;
        pthread_mutex_unlock(&g.lock);
        if (take) snap_take();
        if (paused) continue;
        if (g.keys) dos16_keys_ms(g.keys, &g.d, (unsigned)g.d.ms);
        uint32_t idle;
        uint64_t t_run = mono_ns(), bus0 = g.d.bus_steps, card0 = g.d.stall_steps, card_ns0 = g.d.stall_ns;
        uint16_t at_cs = g.d.cpu.sreg[S_CS];
        uint32_t at_ip = g.d.cpu.ip;
        // The picture at each retrace, as a monitor shows it (dos16_want_picture()); the 3D card's has
        // its own swap and is taken between milliseconds, below.
        if (!voodoo16_showing(&g.d)) dos16_want_picture(&g.d, &s);
        enum dos16_state st = dos16_run_ms(&g.d, &idle);
        int at_retrace = dos16_picture_taken(&g.d);
        uint64_t spent = mono_ns() - t_run;
        g_w16_stats_ms_hist[spent <= 1000000 ? 0 : spent <= 5000000 ? 1 : spent <= 20000000 ? 2 : spent <= 100000000 ? 3 : 4]++;
        if (spent > g_w16_stats_ms_max_ns) {
            g_w16_stats_ms_max_ns = spent;
            g_w16_stats_ms_max_cs = at_cs;
            g_w16_stats_ms_max_ip = at_ip;
        }
        g_w16_stats_run_ns += spent;
        g_w16_stats_slow_ms += spent > 1000000;
        g_w16_stats_cycles += g.d.cycles;
        g_w16_stats_idle += idle;
        w16_stats_tick(&g.d.cpu);
        if (g_w16_dos_exit_ms && g.d.ms >= g_w16_dos_exit_ms && !g.exit_posted) {   // --exit-after: Close
            g.exit_posted = 1;
            uapp_post(g.a, POST_EXIT, 0);
        }
        if (st == DOS16_RUNNING && g.d.audio.used) {
            w16_stats_enter(W16_STATS_SOUND);
            snd_feed(g.d.audio.frame);
            w16_stats_leave();
        }
        if (st != DOS16_RUNNING) vga16_settle(&g.d), voodoo16_settle(&g.d);   // its last picture: no retrace comes after
        int card = voodoo16_showing(&g.d);
        int shot = st != DOS16_RUNNING || (card ? g.d.ms % SHOT_MS == 0 : at_retrace);
        if (shot && card) {   // the 3D card's picture: taken only when it may have changed
            struct voodoo16_counts vc;
            voodoo16_counts(&g.d, &vc);
            if (g.card_shot && vc.picture_gen == g.card_gen && st == DOS16_RUNNING) shot = 0;
            g.card_gen = vc.picture_gen;
            g.card_shot = 1;
            g_w16_stats_3d_swaps = vc.swaps, g_w16_stats_3d_triangles = vc.triangles;
            g_w16_stats_3d_pixels = vc.pixels, g_w16_stats_3d_draw_tsc = vc.draw_tsc;
            g_w16_stats_3d_table_pixels = vc.table_pixels, g_w16_stats_3d_generic_pixels = vc.generic_pixels;
            g_w16_stats_3d_wait_ns = vc.cpu_wait_ns, g_w16_stats_3d_waits = vc.cpu_waits;
            g_w16_stats_3d_park_ns = vc.park_ns, g_w16_stats_3d_idle_ns = vc.idle_ns;
            _Static_assert(sizeof g_w16_stats_3d_frames == sizeof vc.frame_hist &&
                           sizeof g_w16_stats_3d_busy == sizeof vc.busy_hist, "--stats' 3d buckets are dos16.h's");
            memcpy(g_w16_stats_3d_frames, vc.frame_hist, sizeof g_w16_stats_3d_frames);
            memcpy(g_w16_stats_3d_busy, vc.busy_hist, sizeof g_w16_stats_3d_busy);
        } else if (shot) {
            g.card_shot = 0;
        }
        // g.shot is written by this thread alone, so it is compared without the lock: up to 5 MB a
        // shot in a 32-bit SVGA mode the window thread need not wait behind.
        w16_stats_enter(W16_STATS_SCREEN);
        if (shot && (card || st != DOS16_RUNNING)) dos16_snapshot(&g.d, &s);   // else the retrace's, in `s` already
        // Reduce flicker, on the retraces' pictures: not the 3D card's, nor the program's last.
        if (at_retrace && shot && !card && st == DOS16_RUNNING &&
            dos16_steady(&g.steady, &g.d, &s, (enum dos16_steady_mode)g.steady_mode))
            uapp_post(g.a, POST_STEADY, (int)g.runs);
        int changed = shot && !dos16_screen_same(&s, &g.shot);
        w16_stats_leave();
        if (g.d.ms % PIC16_LOOK_MS == 0) picture_look();
        pthread_mutex_lock(&g.lock);
        g_w16_stats_emulated_ms = g.d.ms;
        if (g.d.refusals != g.refusals) {             // a refusal while the machine runs on: a prompt's offer
            g.refusals = g.d.refusals;
            g.refused = dos16_refused_emm(&g.d);
            snprintf(g.rerun, sizeof g.rerun, "%s", g.d.refused_line);
            g.typed_at = g.d.typed;
        }
        g.typed = g.d.typed;
        if (changed) {
            dos16_screen_copy(&g.shot, &s);
            g.gen++;
            g_w16_stats_pictures++;
            if (g.fps_on) uui_fpsmeter_frame(&g.fps, mono_ns());
        }
        if (st != DOS16_RUNNING) {
            g.state = st;
            g.exit_code = g.d.exit_code;
            g.refused = dos16_refused_emm(&g.d);
            snprintf(g.stop, sizeof g.stop, "%s", g.d.stop);
            g.secs = since(&g.t0);
        }
        if (st != DOS16_RUNNING) {
            pthread_mutex_unlock(&g.lock);
            int title;
            if (!pic16_pick(&g.pic, &title)) picture_look();   // over before a look saw anything: its last screen
            w16_stats_close(&g.d.cpu);
            snd_flush();
            uapp_post(g.a, POST_ENDED, (int)g.runs);   // the run's own: a restart's old thread is not the new one's
            return 0;
        }
        // Keep to the wall clock: a millisecond ahead waits for it, and a machine idle for the whole
        // millisecond (waiting for a key) sleeps on to its next timer tick, or until a key comes.
        uint64_t now = mono_ns(), due = base + g.d.ms * 1000000ull;
        if (dos16_max_speed(&g.d))
            max_pace(now - t_run, spent, idle, g.d.bus_steps - bus0, g.d.stall_steps - card0, g.d.stall_ns - card_ns0,
                     now > due ? now - due : 0);
        else memset(&g_pace, 0, sizeof g_pace);   // a window starts afresh when full speed does
        // Too slow, the lost time is let go. Ahead -- a wrong clock, or milliseconds run early for queued
        // input, which skips the doze -- the lead is forgiven: waiting it out would freeze the program.
        if (now > due + BEHIND_MS * 1000000ull || due > now + BEHIND_MS * 1000000ull) {
            if (now > due) {
                g_w16_stats_let_go++;
                g_w16_stats_let_go_ns += now - due;
                if (dos16_max_speed(&g.d)) g_pace.stalled = 1;   // time let go: this window is cut too
            }
            base = now - (g.d.ms + LEAD_MS) * 1000000ull;   // the lead built again
        }
        else if (!g.nin && !__atomic_load_n(&g.quit, __ATOMIC_ACQUIRE)) {
            // Halted all of it, not polling the card: on to the next event, at most BEHIND_MS / 2 (or waking
            // would count as falling behind).
            if (idle == g.d.cycles && g.d.stall_steps == card0) {
                uint64_t next = dos16_next_event_ms(&g.d), cap = g.d.ms + BEHIND_MS / 2;
                if (next > cap) next = cap;
                if (next > g.d.ms) due = base + next * 1000000ull;
            }
            if (due > now) {
                w16_stats_enter(W16_STATS_IDLE);
                doze(due);
                w16_stats_leave();
            }
        }
        pthread_mutex_unlock(&g.lock);
    }
}

// The window's own settings over the machine's, a fresh one or a restored one: the JIT, the speed.
static void own_settings(void) {
    g.d.no_jit = !g_w16_jit;                          // a DPMI program's protected-mode code, translated
    g.d.jit_threshold = g_w16_jit_threshold;
    g.d.speed = g_w16_dos_speed;
    g.d.speed_cycles = g_w16_dos_cycles;
    _Static_assert((int)W16_STEADY_AUTO == (int)DOS16_STEADY_AUTO && (int)W16_STEADY_ON == (int)DOS16_STEADY_ON &&
                   (int)W16_STEADY_OFF == (int)DOS16_STEADY_OFF, "the setting's words are the filter's modes");
    g.steady_mode = g_w16_prefs.dos_steady;
    dos16_steady_free(&g.steady);                     // the thread is not running
}

static int launch(void);
static const char *cd_letters(void);
static void choose_steady(int k);

// A fresh machine with the program loaded, and its thread started. 0, or -1 with g.stop saying why.
static int start(void) {
    if (g.keep_drives) w16_dos_restart();             // the prompt's offer: its drives and folders as they are
    else w16_dos_start(g.path);                       // a run that changed folder leaves none behind
    g.keep_drives = 0;
    char first[sizeof g.first_line];                  // the offer's line, this start's alone
    snprintf(first, sizeof first, "%s", g.first_line);
    g.first_line[0] = 0;
    g.card_shot = 0;                                  // a new card's generations start again
    pic16_init(&g.pic, g.kind != W16_DOS_PROMPT && !w16_picture_there(W16_PIC_TITLE));
    dos16_keys_free(g.keys);                          // --keys from the top each run
    g.keys = g_w16_dos_keys ? dos16_keys_new(g_w16_dos_keys, 100) : 0;
    if (g_w16_dos_keys && !g.keys) fprintf(stderr, "w16: --keys: cannot type %s\n", g_w16_dos_keys);
    g.exit_posted = 0;
    g.speed = -1;                                     // the bar's speed: none until a second of this run
    g.speed_wall = g.speed_ms = 0;
    if (dos16_init(&g.d) < 0) {
        snprintf(g.stop, sizeof g.stop, "no memory for the DOS machine");
        return -1;
    }
    own_settings();
    _Static_assert((int)W16_SB16 == (int)DOS16_CARD_SB16 && (int)W16_SBPRO2 == (int)DOS16_CARD_SBPRO2 &&
                   (int)W16_SB2 == (int)DOS16_CARD_SB2 &&
                   (int)W16_ADLIB == (int)DOS16_CARD_ADLIB && (int)W16_SPEAKER == (int)DOS16_CARD_SPEAKER,
                   "the settings' cards are the machine's");
    int mem = g_w16_prefs.dos_memory >= 0 && g_w16_prefs.dos_memory < W16_DOS_MEM_COUNT ? g_w16_prefs.dos_memory : W16_MEM_16;
    _Static_assert((int)W16_MGR_EMM386 == (int)DOS16_EMM386 && (int)W16_MGR_NOEMS == (int)DOS16_NOEMS &&
                   (int)W16_MGR_HIMEM == (int)DOS16_HIMEM && (int)W16_MGR_NODPMI == (int)DOS16_NODPMI,
                   "the settings' managers are the machine's");
    voodoo16_threads = 1;                                   // the 3D card draws beside the CPU, not on it
    dos16_set_machine(&g.d, &(struct dos16_machine){ (uint8_t)g_w16_prefs.dos_sound, (uint8_t)g_w16_prefs.dos_manager,
                                                     w16_dos_mem_mb[mem],
                                                     g_w16_prefs.dos_cpu == W16_CPU_386 ? DOS16_CPU_386 : DOS16_CPU_486,
                                                     g_w16_prefs.dos_3d == W16_3D_VOODOO ? DOS16_3D_VOODOO
                                                                                         : DOS16_3D_NONE,
                                                     g_w16_prefs.dos_video == W16_VIDEO_ET4000 ? DOS16_VIDEO_ET4000
                                                                                               : DOS16_VIDEO_VGA,
                                                     g_w16_prefs.dos_sound2 == W16_SOUND2_GUS ? DOS16_SOUND2_GUS
                                                                                              : DOS16_SOUND2_NONE });
    if (g.d.has_gus) {                                // its instrument files made the first time, then found there
        char files[1024];
        snprintf(files, sizeof files, "%s/ultrasound", W16_STATE_DIR);
        gus16_drive(files, 0, cd_letters());
    }
    keyb16_session(g.layout, sizeof g.layout);        // the thread is not running: the layout is ours to load
    keyb16_load(&g.d, g.layout);
    g.relayout = 0;
    if (dos16_boot_shell(&g.d, g.kind == W16_DOS_PROMPT ? 0 : g.dos_path, g.kind == W16_DOS_PROMPT ? first : g.tail) < 0) {
        snprintf(g.stop, sizeof g.stop, "%s", g.d.stop);
        return -1;
    }
    return launch();
}

// THE PROGRAM'S PICTURE: a look a second at the screen shown, on the CPU thread, which alone writes g.shot. None
// for a prompt, nor once a title screen is kept from an earlier run -- then a run costs nothing.
static uint32_t *screen_pixels(const struct dos16_screen *s, int *w, int *h) {
    *w = s->gfx ? s->w : DOS16_PIX_W;
    *h = s->gfx ? s->h : DOS16_PIX_H;
    uint32_t *px = *w > 0 && *h > 0 ? malloc(sizeof *px * (size_t)*w * (size_t)*h) : 0;
    if (px && s->gfx) vga16_render_gfx(s, px);
    else if (px) vga16_render_text(s, 0, 0, px);
    return px;
}
static void picture_look(void) {
    int w, h;
    if (!g.pic.want_title) return;
    uint32_t *px = screen_pixels(&g.shot, &w, &h);
    unsigned had = g.pic.title.score;
    if (px) pic16_look(&g.pic, px, w, h, !g.shot.gfx);
    free(px);
    if (g.pic.title.score != had) fprintf(stderr, "w16: %s: a title screen seen\n", g.dos_path);   // a test waits on it
}

// The thread started on the machine as it is: loaded, or restored from a snapshot.
static int launch(void) {
    memset(&g_pace, 0, sizeof g_pace);                 // a window is this run's own
    __atomic_store_n(&g.quit, 0, __ATOMIC_RELEASE);   // a restart's: stop_cpu() set it for the run before
    pthread_mutex_lock(&g.lock);
    g.state = DOS16_RUNNING;
    g.stop[0] = 0;
    g.nin = 0;
    g.paused = g.snap.open;                           // the overlay keeps it paused
    g.snap_req = 0;
    g.shown_warps = 0;
    g.btns = 0;
    dos16_snapshot(&g.d, &g.shot);
    g.gen++;
    pthread_mutex_unlock(&g.lock);
    clock_gettime(CLOCK_MONOTONIC, &g.t0);
    g.runs++;                                         // before the thread, which tags its end with it
    if (pthread_create(&g.cpu, 0, cpu_main, 0) != 0) {
        snprintf(g.stop, sizeof g.stop, "cannot start the program's thread");
        return -1;
    }
    g.cpu_on = 1;
    return 0;
}

void w16_dos_speed_from(int s) {
    g_w16_dos_speed = s == W16_DOS_MAX ? DOS16_SPEED_MAX : s > W16_DOS_AUTO && s < W16_DOS_MAX ? DOS16_SPEED_FIXED
                                                                                            : DOS16_SPEED_AUTO;
    g_w16_dos_cycles = s > W16_DOS_AUTO && s < W16_DOS_MAX ? w16_dos_speed_cycles[s] : 0;
}

// The thread stopped and joined: before the window closes, so it never runs on, or posts, past the app.
static void stop_cpu(void) {
    __atomic_store_n(&g.quit, 1, __ATOMIC_RELEASE);
    pthread_mutex_lock(&g.lock);
    pthread_cond_signal(&g.wake);
    pthread_mutex_unlock(&g.lock);
    if (g.cpu_on) {
        pthread_join(g.cpu, 0);
        g.cpu_on = 0;
    }
    // A take the thread never served: nothing will be posted for it, so another may be asked. (One it
    // did serve is posted, and snap_posted() ends it.)
    if (g.snap_req) g.snap_req = g.taking = 0;
    if (g.disc_req) disc_apply();                      // a change the thread never made: no thread to race now
    if (g.fold_req) fold_apply();
    snd_close();
}

// A setting changed: a new keyboard layout (Super+Space, Settings) for the thread to take.
static void on_setting(struct uapp *a) {
    (void)a;
    char name[sizeof g.layout];
    keyb16_session(name, sizeof name);
    pthread_mutex_lock(&g.lock);
    if (strcmp(name, g.layout)) {
        snprintf(g.layout, sizeof g.layout, "%s", name);
        g.relayout = 1;
        pthread_cond_signal(&g.wake);
    }
    pthread_mutex_unlock(&g.lock);
}

// The run's record for the launcher, written while the window is still there (w16.c's W16_POST_DONE
// says why): how it ended, its exit code, what it used. A DOS prompt's own runs keep none.
static void record_why(const char *running_why) {
    if (g.kind == W16_DOS_PROMPT) return;
    char what[200], lines[1024];
    pthread_mutex_lock(&g.lock);
    if (g.state == DOS16_STOPPED) snprintf(what, sizeof what, "stopped %s", g.stop);
    else if (g.state == DOS16_RUNNING) snprintf(what, sizeof what, "stopped %s", running_why);
    else snprintf(what, sizeof what, "ended");
    pthread_mutex_unlock(&g.lock);
    dos16_last_lines(&g.d, lines, sizeof lines);       // the thread has stopped: the machine is ours to read
    w16_picture_end(&g.pic);
    pic16_free(&g.pic);
    w16_record_last(what, 0, lines);
    w16_record_modes3d(&g.d);
}
static void record(void) { record_why("by closing its window"); }

static int on_close(struct uapp *a) {
    (void)a;
    int running = g.cpu_on;
    stop_cpu();
    if (running) record();                             // closed while it ran: what it used so far
    return 1;
}

// The machine the program runs as fast as now, in the Speed menu's short words: Auto's is what it chose,
// "Full" as fast as the host goes, "" a --cycles count no machine has. Under g.lock.
static const char *speed_like(void) {
    if (dos16_max_speed(&g.d)) return "Full";
    uint32_t n = g.d.speed == DOS16_SPEED_FIXED ? g.d.speed_cycles
               : g.d.auto_386 ? DOS16_CYCLES_386CODE : DOS16_CYCLES_DEFAULT;
    for (int i = W16_DOS_AUTO + 1; i < W16_DOS_MAX; i++)
        if (w16_dos_speed_cycles[i] == n) return w16_dos_speed_short[i];
    return "";
}

// A running program's right pane: its speed, once a second has been measured, then its mode. The machine is
// NAMED: 100% says the clock is kept, not that the machine is fast enough for the program.
static void running_info(void) {
    const char *mode = g.mode_desc[0] ? g.mode_desc : "Text 80\xC3\x97" "25";
    char speed[32];
    if (g.speed_like && g.speed_like[0]) snprintf(speed, sizeof speed, "%s speed, %d%%", g.speed_like, g.speed);
    else snprintf(speed, sizeof speed, "Speed %d%%", g.speed);
    if (g.speed >= 0 && g.mode_gfx)
        snprintf(g.pane_info, sizeof g.pane_info, "%s \xC2\xB7 %d fps \xC2\xB7 %s", speed, g.bar_fps, mode);
    else if (g.speed >= 0) snprintf(g.pane_info, sizeof g.pane_info, "%s \xC2\xB7 %s", speed, mode);
    else snprintf(g.pane_info, sizeof g.pane_info, "%s", mode);
}

static int lock_wanted(void);

// The status bar's words and the buttons, from the state the thread left.
static void status(void) {
    pthread_mutex_lock(&g.lock);
    enum dos16_state st = g.state;
    if (st == DOS16_RUNNING && g.locked) {
        snprintf(g.pane_state, sizeof g.pane_state, "Mouse locked \xC2\xB7 Ctrl+F10 releases it");
        running_info();
    } else if (st == DOS16_RUNNING) {
        snprintf(g.pane_state, sizeof g.pane_state, "%s",
                 g.himem_note == 1 ? "Running \xC2\xB7 HIMEM only from now on"
                 : g.himem_note == 2 ? "Running \xC2\xB7 HIMEM only in this window"
                 : lock_wanted() ? "Click the picture to lock the mouse" : "Running");
        running_info();
    } else if (st == DOS16_ENDED) {
        snprintf(g.pane_state, sizeof g.pane_state, "Ended, exit code %d", g.exit_code);
        snprintf(g.pane_info, sizeof g.pane_info, "%.2f s", g.secs);
    } else {
        snprintf(g.pane_state, sizeof g.pane_state, "Stopped: %s", g.stop);
        g.pane_info[0] = 0;
    }
    int offer = g.refused && !g.offer_shut &&                // a program's after its end, a prompt's until a line is typed
                (g.kind == W16_DOS_PROMPT ? st == DOS16_RUNNING && g.typed == g.typed_at : st != DOS16_RUNNING);
    pthread_mutex_unlock(&g.lock);
    g.sb.panes[0] = (struct uui_status_pane){ g.pane_state, 0 };
    g.sb.panes[1] = (struct uui_status_pane){ g.pane_info, g.pane_info[0] ? 12 : 1 };
    g.sb.count = 2;
    g.items[0].hidden = g.items[1].hidden = st == DOS16_RUNNING;
    g.items[2].hidden = !offer;
    g.offer.text = g.refused == DOS16_REFUSED_PE ? "It switches the processor itself and needs HIMEM only."
                 : g.refused == DOS16_REFUSED_WIN ? "Windows' standard mode needs HIMEM only."
                 : "It looked for EMM386 and quit. It may need HIMEM only.";
}

// Run again and Close are compact -- the text's height and a little -- so the bar is the status
// bar's own height, or barely more, whether they show or not: a full-height button would make the
// bar thick through the whole run for two buttons that only appear at its end.
static int button_h(void) { return ugfx_char_h() + ugfx_px(4); }

// The hairline, then the focus ring's 2 px (drawn outside the face, uui_button.c) above and below.
#define RING_PX 2
static int bar_height(void) {
    int h = uui_statusbar_height(&g.sb), need = 1 + RING_PX + button_h() + RING_PX;
    return h > need ? h : need;
}

static int menu_h(void) { return g.full ? 0 : uui_menubar_height(&g.menu); }

// The box's shape -- text's 720x400, VGA's 4:3 as 640x480, an SVGA mode's own -- and its lines.
static void box_shape(int *bw, int *bh, int *lines) {
    *bw = DOS16_PIX_W, *bh = DOS16_PIX_H, *lines = DOS16_PIX_H;
    if (g.mode_gfx && g.mode_w > 0 && g.mode_h > 0) {
        int big = g.mode_w > DOS16_GFX_W || g.mode_h > DOS16_GFX_H;
        *bw = big ? g.mode_w : DOS16_GFX_W;
        *bh = big ? g.mode_h : DOS16_GFX_H;
        *lines = g.mode_h;
    }
}

// The screen mode a VGA card would send for the program's mode, by its lines: 200 are sent twice, text is
// 720x400, all at 70 Hz; 240 and 480 lines are 60 Hz; an SVGA mode is itself, at the display's own pick.
static void own_screen(int *w, int *h, int *hz) {
    int gh = g.mode_h;
    *w = 640, *h = 480, *hz = 60;
    if (!g.mode_gfx) *w = 720, *h = 400, *hz = 70;
    else if (gh > 480) *w = g.mode_w, *h = gh, *hz = 0;
    else if (gh == 200 || gh == 400) *h = 400, *hz = 70;
    else if (gh == 350) *h = 350, *hz = 70;
    else if (gh == 300) *w = 800, *h = 600, *hz = 0;
}

// The screen is in the mode asked for and the program still in the one it was asked for: the picture is
// the whole of it, whatever the pixels' shape -- the monitor's glass makes it 4:3, as it made VGA's.
static int own_mode_on(int aw, int ah) {
    int w, h, hz;
    own_screen(&w, &h, &hz);
    return g.full && g.own_w && w == g.own_w && h == g.own_h && aw == w && ah == h;
}

// The picture in the aw x ah room at (ax, ay): the box as large as fits, or -- W16_FIT_WHOLE -- its
// lines a whole number of the screen's each, the width at the box's shape; centred on black. A room
// too small for one of each line fits instead. A window at its own size shows the box as its scale
// asks, whole or not: the person chose that size by choosing the scale.
static void fit_view(int ax, int ay, int aw, int ah) {
    int bw, bh, lines;
    box_shape(&bw, &bh, &lines);
    int w = aw, h = ah;
    if (own_mode_on(aw, ah)) {
        // filled, below
    } else if (g.full || g.user_sized || aw != g.box_w || ah != g.box_h) {
        h = (int)((int64_t)bh * aw / bw);
        if (h > ah) {
            h = ah;
            w = (int)((int64_t)bw * ah / bh);
        }
        if (g_w16_prefs.dos_fit == W16_FIT_WHOLE && h >= lines) {
            h = h / lines * lines;
            w = (int)((int64_t)bw * h / bh);
        }
    }
    g.view_w = w > 0 ? w : 1;
    g.view_h = h > 0 ? h : 1;
    g.view_x = ax + (aw - g.view_w) / 2;
    g.view_y = ay + (ah - g.view_h) / 2;
}

static void place(int w, int h) {
    int bar = bar_height(), y = h - bar, bh = button_h(), mb = menu_h();
    uui_menubar_set_geometry(&g.menu, 0, 0, w, mb);
    uui_menubar_set_bounds(&g.menu, 0, 0, w, h);
    if (g.full) fit_view(0, 0, w, h);
    else fit_view(0, mb, w, y - mb);
    int aw, cw;
    uui_button_natural_size(&g.again, &aw, 0);
    uui_button_natural_size(&g.close, &cw, 0);
    int gap = ugfx_px(6), right = w - ugfx_px(6), by = y + (bar - bh + 1) / 2;   // centred below the hairline
    uui_button_set_geometry(&g.close, right - cw, by, cw, bh);
    uui_button_set_geometry(&g.again, right - cw - gap - aw, by, aw, bh);
    // The panes stop short of the buttons, so a long "Stopped: ..." never runs under them.
    uui_statusbar_set_geometry(&g.sb, 0, y, g.items[0].hidden ? w : right - cw - gap - aw - gap, bar);
    int ow, oh;                                        // the offer: over the picture's bottom, the bar untouched
    uui_infobar_ops.natural_size(&g.offer, &ow, &oh);
    uui_infobar_ops.set_geometry(&g.offer, 0, y - oh, w, oh);
    if (g.full) dos_snapui_place(&g.snap, 0, 0, w, h);   // the snapshots: over the room the picture has
    else dos_snapui_place(&g.snap, 0, mb, w, y - mb);
}

// The picture's box at w16's scale: text's 720x400; a VGA mode at 4:3 in one 640x480 box, as a VGA
// monitor showed 320x200 and 640x350 alike (G3); and -- the maintainer's pick, V1 -- a mode larger than
// that box, an SVGA one, at its own size, its pixels square, shrunk to fit the screen.
static void pic_box(int gfx, int w, int h, int *bw, int *bh) {
    if (!gfx) w = DOS16_PIX_W, h = DOS16_PIX_H;
    else if (w <= DOS16_GFX_W && h <= DOS16_GFX_H) w = DOS16_GFX_W, h = DOS16_GFX_H;
    *bw = w16_up(w);
    *bh = w16_up(h);
    if (!gfx) return;
    int ax, ay, room_w, room_h;                         // clear of the taskbar, less the window round the picture
    uapp_work_area(0, &ax, &ay, &room_w, &room_h);
    room_w -= ugfx_px(16);
    room_h -= utheme_titlebar_h() + 2 * utheme_frame_w(0) + uui_menubar_height(&g.menu) + bar_height();
    if (room_w <= 0 || room_h <= 0 || (*bw <= room_w && *bh <= room_h)) return;
    if ((int64_t)*bw * room_h > (int64_t)*bh * room_w) {
        *bh = (int)((int64_t)*bh * room_w / *bw);
        *bw = room_w;
    } else {
        *bw = (int)((int64_t)*bw * room_h / *bh);
        *bh = room_h;
    }
}

// The current mode's box, into g.box_w x g.box_h.
static void mode_box(void) { pic_box(g.mode_gfx, g.mode_w, g.mode_h, &g.box_w, &g.box_h); }

// The window's own size: the menu bar, the box, the status bar.
static void own_size(int *w, int *h) {
    if (!g.box_w) mode_box();
    *w = g.box_w;
    *h = uui_menubar_height(&g.menu) + g.box_h + bar_height();
}

// Where the picture is in the window.
static int pic_x(void) { return g.view_x; }
static int pic_y(void) { return g.view_y; }
static int pic_w(void) { return g.view_w; }
static int pic_h(void) { return g.view_h; }

// The size it opens at, and what it asks for itself.
static void on_size(int *w, int *h) {
    own_size(w, h);
    g.ask_w = *w;
    g.ask_h = *h;
}

// Back to its own size: a mode's new box, a Size chosen.
static void to_own_size(struct uapp *a) {
    own_size(&g.ask_w, &g.ask_h);
    uapp_resize(a, g.ask_w, g.ask_h);
    g.ask_w = uapp_width(a);                           // what the screen allowed: a later proposal of it is ours
    g.ask_h = uapp_height(a);
    place(uapp_width(a), uapp_height(a));
    uapp_redraw(a);
}

#define HINT_NS 3000000000ull
static void set_locked(struct uapp *a, int on);
static int running_now(void);

// The lock is due once a program whose Mouse setting is Locked takes the mouse up -- and for any program
// driving the PS/2 mouse itself (Windows 3.1's MOUSE.DRV), whose own acceleration takes its arrow away
// from a seamless pointer, as VirtualBox and QEMU capture a guest's PS/2 mouse.
static int lock_wanted(void) { return (g_w16_prefs.dos_lock && g.mouse_used) || g.mouse_rel; }
static int lock_due(void) { return lock_wanted() && !g.locked && running_now(); }

// The lock its start (or a closed snapshot overlay) owes it, taken only with the focus and the pointer
// over the picture -- never on the frame, the title bar or another window, where a locked pointer would
// freeze. A focus loss drops it: then a click on the picture locks (on_press).
static void lock_if_pending(struct uapp *a) {
    if (!g.lock_pending || !g.focused || !g.inside || g.full) return;
    g.lock_pending = 0;
    if (lock_due()) set_locked(a, 1);
}

// A setting the window changed, kept for the program's next start -- a DOS prompt's are its run's alone.
static void keep(int k, int value) {
    if (g.kind != W16_DOS_PROMPT) w16_keep_setting(w16_prefs_keys[k].key, w16_prefs_word(k, value));
}

// Into or out of fullscreen, however it came (Alt+Enter, the window menu, View): the hint, a mouse
// program's pointer lock, the menu bar, and -- unless the program's end did it -- the choice kept for
// its next start.
static void full_changed(struct uapp *a, int on) {
    g.full = on;
    uui_menubar_close(&g.menu);
    g.items[3].hidden = on;
    if (on) {
        if (g.mouse_used && g.focused && !g.locked) set_locked(a, 1);
        g.full_locked = g.locked;
        g.hint_ns = mono_ns();
        uui_toast_show(&g.hint, g.locked ? "Alt+Enter leaves full screen \xC2\xB7 Ctrl+F10 frees the mouse"
                                         : "Alt+Enter leaves full screen", 0, 0);
    } else {
        uui_toast_hide(&g.hint);
        if (g.full_locked && g.locked && !g_w16_prefs.dos_lock) set_locked(a, 0);
        g.full_locked = 0;
    }
    pthread_mutex_lock(&g.lock);
    int running = g.cpu_on && g.state == DOS16_RUNNING;
    pthread_mutex_unlock(&g.lock);
    // Kept only for a running program: an ended one's window put fullscreen says nothing of its next start.
    if (running && !g.full_ended && on != g_w16_prefs.dos_fullscreen) {
        g_w16_prefs.dos_fullscreen = on;
        keep(W16K_DOS_FULLSCREEN, on);
    }
    g.full_ended = 0;
    uapp_redraw(a);
}

// Alt+Enter, View > Full screen. The compositor's proposal that answers carries the screen's size,
// or -- leaving -- the window's size from before (on_resize).
static void toggle_full(struct uapp *a) { uapp_set_fullscreen(a, !uapp_fullscreen(a)); }

static void on_open(struct uapp *a) {
    g.a = a;
    g.focused = 1;
    if (start() < 0) {
        pthread_mutex_lock(&g.lock);
        g.state = DOS16_STOPPED;
        pthread_mutex_unlock(&g.lock);
    }
    status();
    place(uapp_width(a), uapp_height(a));
    disc_open(a);
    // Asked before the first frame, which then waits for the screen's size: it opens fullscreen.
    if (g_w16_prefs.dos_fullscreen && g.kind != W16_DOS_PROMPT) uapp_set_fullscreen(a, 1);
}

// A proposal: fullscreen's, the way back from it, a maximize, a restore, the person's drag.
static void on_resize(struct uapp *a, int w, int h) {
    int full = uapp_fullscreen(a), left = !full && g.full;
    if (full != g.full) full_changed(a, full);
    if (!full) {
        if (uapp_maximized(a)) {
            g.user_sized = 1;
        } else if (g.size_pending || (left && !g.user_sized)) {
            g.size_pending = 0;                        // a Size chosen, or a mode set while fullscreen
            to_own_size(a);
            return;
        } else if (!g.ticked) {
            // THE DESKTOP'S MEMORY, NOT THE PERSON: the WM proposes a remembered size at create, so before
            // the first timer tick, which it sends after -- and that size may be the last run's mode box.
            // The scale is what is kept; a smaller proposal is the work area's fit, taken as it is.
            int ow, oh;
            own_size(&ow, &oh);
            if (w > ow || h > oh || (w == ow && h == oh)) {
                to_own_size(a);
                return;
            }
        } else {
            g.user_sized = w != g.ask_w || h != g.ask_h;   // a drag, or a Restore back to its own size
        }
    }
    place(w, h);
}

// Blinking text's phase as the VGA has it at 70 frames a second: what vga16_render_text() reads of it.
static unsigned frame_now(void) { return (unsigned)(since(&g.t0) * 70.0); }

// The cursor lit: the VGA's own blink, 8 frames on and 8 off at 70 Hz (about 114 ms a phase), as MS-DOS
// on a real VGA and DOSBox show it -- the maintainer's pick over the desktop caret's calmer pace.
// Solid while another window has the focus, so a background prompt sits still, and with the
// desktop's caret blink off (an accessibility setting).
static int cursor_lit(void) { return !g.focused || !uui_caret_blink_on() || !(frame_now() & 8); }

// The readout's half second gone by: its speed line from the emulated time against the wall clock's.
static void fps_tick(struct uapp *a) {
    uint64_t now = mono_ns();
    pthread_mutex_lock(&g.lock);
    int moved = uui_fpsmeter_tick(&g.fps, now);
    if (moved) {
        uint64_t ms = g_w16_stats_emulated_ms, wall = now - g.fps_wall;
        char line[24];
        if (ms < g.fps_ms) g.fps_wall = 0;             // a snapshot restored, a restart: the clock went back
        if (g.fps_wall && wall) snprintf(line, sizeof line, "speed %u%%", (unsigned)((ms - g.fps_ms) * 100000000ull / wall));
        else line[0] = 0;
        uui_fpsmeter_set_caption(&g.fps, line);
        g.fps_ms = ms;
        g.fps_wall = now;
    }
    pthread_mutex_unlock(&g.lock);
    if (moved) uapp_redraw(a);
}

static void fps_toggle(struct uapp *a) {
    pthread_mutex_lock(&g.lock);
    g.fps_on = !g.fps_on;
    uui_fpsmeter_init(&g.fps);                        // a fresh count: what was before it is not this one's
    g.fps_wall = 0;
    pthread_mutex_unlock(&g.lock);
    g_w16_prefs.dos_fps = g.fps_on;
    w16_keep_default("dos_fps", g.fps_on ? "on" : "off");
    uapp_redraw(a);
}

// Each second: the speed the status bar shows, emulated time against the wall clock's, at most 100%
// (a lead over the wall clock is waited out), and the pictures that changed in it -- the frame rate as
// shown, one a retrace at most (dos16_want_picture()). A second in which nothing ran or the clock
// jumped -- a pause, a snapshot restored, a restart -- shows neither.
static void speed_tick(struct uapp *a) {
    uint64_t now = mono_ns();
    if (g.speed_wall && now - g.speed_wall < 1000000000ull) return;
    pthread_mutex_lock(&g.lock);
    uint64_t ms = g_w16_stats_emulated_ms, pictures = g_w16_stats_pictures;
    const char *like = speed_like(), *like_was = g.speed_like;
    pthread_mutex_unlock(&g.lock);
    g.speed_like = like;
    int was = g.speed, fps_was = g.bar_fps;
    if (!g.speed_wall || ms <= g.speed_ms) g.speed = -1;
    else {
        uint64_t pct = (ms - g.speed_ms) * 100000000ull / (now - g.speed_wall);
        g.speed = pct > 150 ? -1 : pct > 100 ? 100 : (int)pct;   // past 150%: a snapshot restored ahead
        g.bar_fps = (int)(((pictures - g.bar_pictures) * 1000000000ull + (now - g.speed_wall) / 2) / (now - g.speed_wall));
    }
    g.speed_ms = ms;
    g.speed_wall = now;
    g.bar_pictures = pictures;
    if (g.speed != was || like != like_was || (g.mode_gfx && g.bar_fps != fps_was)) {
        status();
        uapp_redraw(a);
    }
}

// Fullscreen in the program's own screen mode, asked for once its mode has STAYED: a monitor goes dark at
// each change, and a game goes from text through a logo to its title in a second or two. The compositor
// gives the mode only while this window is fullscreen and in front.
#define OWN_MODE_NS 700000000ull
static void own_mode_tick(struct uapp *a) {
    if (g_w16_prefs.own_mode == W16_OWNMODE_NEVER || !g.full) {
        g.due_w = 0;
        return;
    }
    int w, h, hz;
    own_screen(&w, &h, &hz);
    if (w != g.due_w || h != g.due_h) {
        g.due_w = w;
        g.due_h = h;
        g.due_ns = mono_ns();
    }
    if ((g.own_w == w && g.own_h == h) || mono_ns() - g.due_ns < OWN_MODE_NS) return;
    g.own_w = w;
    g.own_h = h;
    uapp_set_screen_mode(a, w, h, hz, g_w16_prefs.own_mode == W16_OWNMODE_ALWAYS);
    place(uapp_width(a), uapp_height(a));
    uapp_redraw(a);
}

static int on_tick(struct uapp *a) {
    g.ticked = 1;
    own_mode_tick(a);
    if (g.fps_on) fps_tick(a);
    speed_tick(a);
    unsigned frame = frame_now();
    int lit = cursor_lit();
    unsigned phase = (frame & 16) | (unsigned)lit;
    pthread_mutex_lock(&g.lock);
    int ended = g.state != DOS16_RUNNING, fresh = g.gen != g.shown_gen;
    int refusal = g.refusals != g.refusals_seen;       // a prompt's: its strip shown, until a line is typed
    int offer = g.kind == W16_DOS_PROMPT && g.refused && g.typed == g.typed_at;
    g.refusals_seen = g.refusals;
    char said[sizeof g.fold_said];
    int folds = fold_take(said, sizeof said);
    static struct dos16_screen s;                     // the main thread's alone: the last shot taken
    if (fresh) dos16_screen_copy(&s, &g.shot);
    g.shown_gen = g.gen;
    pthread_mutex_unlock(&g.lock);
    if (folds) menu_values();
    if (said[0]) say(a, said);
    if (s.mouse_used != g.mouse_used || s.mouse_rel != g.mouse_rel) {   // took the mouse up, or ended
        g.mouse_used = s.mouse_used;
        g.mouse_rel = s.mouse_rel;
        if (g.full && g.mouse_used && g.focused && !g.locked && !ended) {   // fullscreen's lock, as on entering
            set_locked(a, 1);
            g.full_locked = g.locked;
        } else if (!ended && lock_due()) {            // its Mouse setting's, at its start
            g.lock_pending = 1;
            lock_if_pending(a);
        }
        status();
        pointer_shape(a);
    }
    if (g.hint.shown && mono_ns() - g.hint_ns > HINT_NS) {
        uui_toast_hide(&g.hint);
        uapp_redraw(a);
    }
    memcpy(g.mouse_at, s.mouse_at, sizeof g.mouse_at);
    memcpy(g.mouse_span, s.mouse_span, sizeof g.mouse_span);
    if (s.mouse_warps != g.shown_warps) {             // 04h: the pointer follows, if it is over the picture
        g.shown_warps = s.mouse_warps;
        if (g.inside && g.focused && !g.locked && !ended) pointer_to_mouse(a);
    }
    if (refusal || offer != g.offer_was) {
        if (refusal) g.offer_shut = 0;
        g.offer_was = offer;
        status();
        place(uapp_width(a), uapp_height(a));
        uapp_redraw(a);
    }
    if (g.kind == W16_DOS_PROMPT && strcmp(s.prog, g.shown_prog)) {   // "HELLO - DOS Prompt" while it runs
        snprintf(g.shown_prog, sizeof g.shown_prog, "%s", s.prog);
        if (s.prog[0]) snprintf(g.title, sizeof g.title, "%s - DOS Prompt", s.prog);
        else snprintf(g.title, sizeof g.title, "DOS Prompt");
        uapp_set_title(a, g.title);
    }
    if (!fresh && (phase == g.shown_phase || ended || s.gfx)) return 0;
    g.shown_phase = phase;
    char desc[sizeof g.mode_desc];
    if (s.gfx) {
        char n[24];
        if (s.colours >= 1u << 24) snprintf(n, sizeof n, "16.7 million");
        else {
            snprintf(n, sizeof n, "%u", s.colours);
            unum_localize(n, sizeof n, UNUM_GROUP);   // "65,536"; the locale's separator
        }
        snprintf(desc, sizeof desc, "%s %u\xC3\x97%u, %s colours", s.card, s.w, s.h, n);
    } else {
        snprintf(desc, sizeof desc, "Text %u\xC3\x97" "25", s.cols);
    }
    if (strcmp(desc, g.mode_desc)) {                 // a mode set: the bar says so, and the picture's shape changes
        snprintf(g.mode_desc, sizeof g.mode_desc, "%s", desc);
        g.shown_gfx = s.gfx != 0;
        g.mode_gfx = g.shown_gfx;
        g.mode_w = (int)s.w;
        g.mode_h = (int)s.h;
        int bw = g.box_w, bh = g.box_h;
        mode_box();
        // The window follows the box until the person sizes it; fullscreen's comes back at the new one.
        if ((bw != g.box_w || bh != g.box_h) && !g.full && !g.user_sized) to_own_size(a);
        status();
        place(uapp_width(a), uapp_height(a));
    }
    if (s.gfx) {
        vga16_render_gfx(&s, g.px);
        g.pic_w = s.w;
        g.pic_h = s.h;
    } else {
        vga16_render_text(&s, ended ? 0 : frame, ended || lit, g.px);   // an ended program's screen holds still
    }
    return 1;
}

// Input for the program, queued for the CPU thread, which wakes for it. Room is kept for a release
// (a key's up, a button state): a lost one is held for ever. Motion merges into motion before it.
static void to_machine(int kind, int a, int b, int c, int d) {
    pthread_mutex_lock(&g.lock);
    struct in_ev *last = g.nin ? &g.in[g.nin - 1] : 0;
    if (last && last->kind == kind && kind == IN_AT) *last = (struct in_ev){ kind, a, b, c, d };
    else if (last && last->kind == kind && (kind == IN_MOVE || kind == IN_WHEEL)) last->a += a, last->b += b;
    else if (g.nin < (kind == IN_BTN || (kind == IN_KEY && !b) ? INQ : INQ - 16))
        g.in[g.nin++] = (struct in_ev){ kind, a, b, c, d };
    pthread_cond_signal(&g.wake);
    pthread_mutex_unlock(&g.lock);
}

// A key by position. The keys held are remembered, so losing the focus can let them go -- the next
// window hears their releases.
static void key_to_machine(int code, int down) { to_machine(IN_KEY, code, down, 0, 0); }

// --- the mouse ---------------------------------------------------------------------

// The pointer's shape: none over the picture while a running program uses the mouse (it shows its
// own cursor, or none) or while it is locked.
static void pointer_shape(struct uapp *a) {
    pthread_mutex_lock(&g.lock);
    int running = g.cpu_on && g.state == DOS16_RUNNING;
    pthread_mutex_unlock(&g.lock);
    int menu = uui_menubar_is_open(&g.menu) || g.snap.open;
    uapp_set_cursor(a, running && (g.locked || (g.inside && g.mouse_used && !menu)) ? WIN_CURSOR_NONE : WIN_CURSOR_DEFAULT);
}

// The desktop's pointer put where the DOS mouse is: when the lock lets go, and when the program
// moved the mouse (04h) -- a game recentring it each frame reads motion from there. The first pixel
// mouse16_at() maps back to the same position (rounded up), so the warp's own motion moves nothing.
static int to_pixel(unsigned at, unsigned span, int size) {
    return span ? (int)(((uint64_t)at * (unsigned)size + span - 1) / span) : 0;
}
static void pointer_to_mouse(struct uapp *a) {
    int x = pic_x() + to_pixel(g.mouse_at[0], g.mouse_span[0], pic_w());
    int y = pic_y() + to_pixel(g.mouse_at[1], g.mouse_span[1], pic_h());
    w16_fx_to_glass(&g.fx, &x, &y);                    // where that point shows on a curved screen
    uapp_set_pointer(a, x, y);
}

static void set_locked(struct uapp *a, int on) {
    pthread_mutex_lock(&g.lock);
    int running = g.cpu_on && g.state == DOS16_RUNNING;
    pthread_mutex_unlock(&g.lock);
    if (on && !running) return;
    if (on == g.locked) return;
    g.locked = on;
    uapp_lock_pointer(a, on);
    if (!on && g.focused) pointer_to_mouse(a);
    pointer_shape(a);
    status();
    place(uapp_width(a), uapp_height(a));
    uapp_redraw(a);
}

// Ctrl+F10 or Program > Lock mouse: the person's word, kept as the program's Mouse setting for its next
// start (as Alt+Enter keeps Opens) -- unless the program has ended, when there is nothing to lock, or it
// is fullscreen, whose own lock for a mouse program Ctrl+F10 undoes and redoes there.
static void person_lock(struct uapp *a, int on) {
    set_locked(a, on);
    if (g.full) {                                     // fullscreen locks a mouse program itself: not kept
        g.full_locked = g.locked;
        return;
    }
    if (on == g.locked && running_now() && on != g_w16_prefs.dos_lock) {
        g_w16_prefs.dos_lock = on;
        keep(W16K_DOS_LOCK, on);
    }
}

static void buttons_to_machine(unsigned held) {
    held &= 7;
    if (held == g.btns) return;
    g.btns = held;
    if (g.cpu_on) to_machine(IN_BTN, (int)held, 0, 0, 0);
}

static void on_motion(struct uapp *a, int x, int y, unsigned buttons) {
    unsigned held = WIN_MOUSE_BUTTONS(buttons) & 7;
    w16_fx_from_glass(&g.fx, &x, &y);                  // a curved screen: the point drawn where it shows
    x -= pic_x();
    y -= pic_y();
    g.inside = x >= 0 && y >= 0 && x < pic_w() && y < pic_h();
    if (uui_menubar_is_open(&g.menu) || g.snap.open) {   // the menu's or the overlay's: none of it the program's
        pointer_shape(a);
        return;
    }
    if (!g.locked && g.cpu_on && (g.inside || (held && g.btns)))   // a drag out of the picture keeps going
        to_machine(IN_AT, x, y, pic_w(), pic_h());
    lock_if_pending(a);
    pointer_shape(a);
}

static void on_rel_motion(struct uapp *a, int dx, int dy) {
    (void)a;
    if (g.locked && g.cpu_on) to_machine(IN_MOVE, dx, dy, 0, 0);
}

// The wheel over the picture, or anywhere while locked; the WheelAPI counts toward the user up.
static void on_wheel(struct uapp *a, int notches) {
    (void)a;
    if (g.cpu_on && (g.locked || g.inside) && !uui_menubar_is_open(&g.menu) && !g.snap.open)
        to_machine(IN_WHEEL, -notches, 0, 0, 0);
}

static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    (void)a;
    if (g.menu_took || uui_menubar_is_open(&g.menu)) {   // opened or shut a menu: none of it the program's
        g.menu_took = 0;
        return;
    }
    if (g.snap.open) return;                          // the overlay's
    if (!g.locked && !g.items[2].hidden && x >= g.offer.x && y >= g.offer.y && x < g.offer.x + g.offer.w &&
        y < g.offer.y + g.offer.h)
        return;                                       // the offer's strip over a running prompt's picture
    x -= pic_x();
    y -= pic_y();
    if (!g.locked && (x < 0 || y < 0 || x >= pic_w() || y >= pic_h())) return;   // the status bar's, or the margin's
    if (lock_due()) {                                 // Locked, freed by a focus loss: this click locks again
        set_locked(a, 1);
        return;
    }
    buttons_to_machine(g.btns | (buttons & 7));
}

static void on_release(struct uapp *a, int x, int y, unsigned buttons) {
    (void)a; (void)x; (void)y;
    buttons_to_machine(WIN_MOUSE_BUTTONS(buttons));
}

static void on_phys_key(struct uapp *a, int code, int down, unsigned mods) {
    int i = 0;
    while (i < g.nheld && g.held[i] != code) i++;
    // Alt+Enter: fullscreen, as Windows' DOS box and DOSBox take it; the program hears neither Enter, and
    // an open menu shuts rather than taking the Enter as its own. An Enter already held is the program's,
    // its repeats and release too, Alt or not.
    if ((code == INPUT_KEY_ENTER || code == INPUT_KEY_KPENTER)
        && (down ? (mods & KEY_MOD_ALT) && i == g.nheld : g.enter_eaten)) {
        if (down && !g.enter_eaten) {
            uui_menubar_close(&g.menu);
            toggle_full(a);
        }
        g.enter_eaten = down;
        return;
    }
    // An open menu's keys are on_key's: their presses never reach the program, nor their releases.
    if (down && uui_menubar_is_open(&g.menu)) {
        if (g.nate < (int)(sizeof g.ate / sizeof g.ate[0])) g.ate[g.nate++] = code;
        return;
    }
    if (!down) {
        int k = 0;
        while (k < g.nate && g.ate[k] != code) k++;
        if (k < g.nate) {
            g.ate[k] = g.ate[--g.nate];
            return;
        }
    }
    // The snapshots' keys, Ctrl+F5 and Ctrl+F6: the window's, never the program's, as Ctrl+F10 is.
    for (int k = 0; k < 2; k++) {
        int key = k ? INPUT_KEY_F6 : INPUT_KEY_F5;
        if (code != key || !(down ? (mods & KEY_MOD_CTRL) != 0 : g.snap_eaten[k])) continue;
        if (down && g.snap_eaten[k]) return;           // the key repeating: one press, one action
        if (down && !g.snap.open) {
            if (k) snap_show(a, 1);
            else snap_take_ask(a);
        } else if (down) snap_act(a, dos_snapui_key(&g.snap, code, mods));
        g.snap_eaten[k] = down;
        return;
    }
    // Ctrl+F4, the next disc: the window's, as Ctrl+F5 is, its release too -- but only while there is a disc
    // to swap to: with none it is the program's (Turbo Pascal's Evaluate).
    if (code == INPUT_KEY_F4 && (down ? (mods & KEY_MOD_CTRL) && (disc_swaps() || g.f4_eaten) : g.f4_eaten)) {
        if (down && !g.f4_eaten && !g.snap.open) disc_next(a);   // a repeat swaps nothing more
        g.f4_eaten = down;
        return;
    }
    if (g.snap.open) {                                 // the overlay's keys; none of them the program's,
        if (down) {                                    // nor their releases after it has gone (Enter, Esc)
            if (g.nate < (int)(sizeof g.ate / sizeof g.ate[0])) g.ate[g.nate++] = code;
            snap_act(a, dos_snapui_key(&g.snap, code, mods));
        }
        return;
    }
    if (code == INPUT_KEY_F11 && (down ? (mods & KEY_MOD_CTRL) != 0 : g.f11_eaten)) {   // the frame rate's
        if (down && !g.f11_eaten) fps_toggle(a);
        g.f11_eaten = down;
        return;
    }
    if (code == INPUT_KEY_F10 && (down ? (mods & KEY_MOD_CTRL) != 0 : g.f10_eaten)) {   // the lock's key
        if (down && !g.f10_eaten) person_lock(a, !g.locked);   // not again as the key repeats
        g.f10_eaten = down;
        return;
    }
    if (down && i == g.nheld && g.nheld < (int)(sizeof g.held / sizeof g.held[0])) g.held[g.nheld++] = code;
    if (!down && i < g.nheld) g.held[i] = g.held[--g.nheld];
    if (g.cpu_on) key_to_machine(code, down);
}

static void on_focus(struct uapp *a, int focused) {
    g.focused = focused;
    // A release of one of the window's keys may go to the window that took the focus: none is waited for.
    if (!focused) g.f4_eaten = g.f10_eaten = g.f11_eaten = g.snap_eaten[0] = g.snap_eaten[1] = g.lock_pending = 0;
    uapp_redraw(a);                                    // the cursor solid, or blinking again
    if (focused) {
        if (g.full && g.full_locked && !g.locked) set_locked(a, 1);   // fullscreen's lock, back with the focus
        return;
    }
    int keep = g.full_locked;
    set_locked(a, 0);
    g.full_locked = keep;
    buttons_to_machine(0);
    while (g.nheld) {
        int code = g.held[--g.nheld];
        if (g.cpu_on) key_to_machine(code, 0);
    }
}

static void close_window(struct uapp *a);

static int on_user(struct uapp *a, int code, int arg) {
    if (code == POST_SNAP || code == POST_SNAP_DONE) {
        snap_posted(a, code);
        return 1;
    }
    if (code == POST_EXIT) {                           // --exit-after's time: as Close
        close_window(a);
        return 1;
    }
    if (code == POST_STEADY) {                         // Auto found it blinking what it draws
        if (arg == (int)g.runs && g_w16_prefs.dos_steady == W16_STEADY_AUTO) choose_steady(W16_STEADY_ON);
        return 0;
    }
    if (code != POST_ENDED || arg != (int)g.runs) return 0;   // an earlier run's end, posted before a restart
    set_locked(a, 0);
    if (g.cpu_on) {
        pthread_join(g.cpu, 0);
        g.cpu_on = 0;
    }
    pointer_shape(a);                                  // the desktop's pointer back over the last screen
    // Each end in the log, so dmesg says what a program did when the window is gone.
    pthread_mutex_lock(&g.lock);
    enum dos16_state st = g.state;
    if (st == DOS16_ENDED) fprintf(stderr, "w16: %s ended, exit code %d (run %u)\n", g.dos_path, g.exit_code, g.runs);
    else fprintf(stderr, "w16: %s stopped: %s (run %u)\n", g.dos_path, g.stop, g.runs);
    pthread_mutex_unlock(&g.lock);
    record();
    if (g.kind == W16_DOS_PROMPT && st == DOS16_ENDED) {   // EXIT at the prompt closes it
        uapp_quit(a, 0);
        return 0;
    }
    if (g.full) {                                      // the bar's Run again and Close, in the window
        g.full_ended = 1;
        toggle_full(a);
    }
    status();
    place(uapp_width(a), uapp_height(a));
    g.shown_gen--;                                     // draw the last screen whatever the phase
    on_tick(a);
    return 1;
}

// Run again, or the offer's run: a fresh machine, the offer gone until the next end.
static void run_again(struct uapp *a, int himem) {
    if (g.cpu_on) return;
    g.refused = g.offer_shut = g.offer_was = 0;
    g.refusals = g.refusals_seen = g.typed = g.typed_at = 0;
    g.himem_note = himem;
    if (start() < 0) {
        pthread_mutex_lock(&g.lock);
        g.state = DOS16_STOPPED;
        pthread_mutex_unlock(&g.lock);
    }
    status();
    place(uapp_width(a), uapp_height(a));
    uapp_redraw(a);
}

static void close_window(struct uapp *a) {
    int running = g.cpu_on;
    stop_cpu();
    if (running) record();                             // closed while it ran: what it used so far
    uapp_quit(a, 0);
}

static void on_action(struct uapp *a, int code) {
    if (code == ID_CLOSE) close_window(a);
    else if (code == ID_AGAIN) run_again(a, 0);
    else if (code == ID_SNAP_RESTORE) snap_act(a, SNAPUI_RESTORE);
    else if (code == ID_SNAP_DELETE) snap_act(a, SNAPUI_DELETE);
    else if (code == ID_SNAP_BACK) snap_act(a, SNAPUI_CLOSE);
}

// The offer taken: HIMEM only for this program from now on -- kept by hlpbroker, since the sandbox keeps
// this process from its settings -- and the program run again under it.
// At a DOS prompt, which is still running: a new prompt under HIMEM for this window, its MOUNTs and
// folders kept, the line that refused typed again -- a reboot after CONFIG.SYS's edit, done for you.
static void run_himem(struct uapp *a) {
    int prompt = g.kind == W16_DOS_PROMPT;
    if (g.cpu_on && !prompt) return;
    g_w16_prefs.dos_manager = W16_MGR_HIMEM;
    int kept = !prompt && w16_keep_setting("dos_manager", w16_prefs_word(W16K_DOS_MANAGER, W16_MGR_HIMEM)) == 0;
    fprintf(stderr, "w16: %s: memory manager HIMEM only%s%s\n", g.dos_path, prompt ? ", typing again: " : "",
            prompt ? g.rerun : "");
    if (prompt) {
        set_locked(a, 0);
        stop_cpu();
        g.keep_drives = 1;
        snprintf(g.first_line, sizeof g.first_line, "%s", g.rerun);
    }
    run_again(a, prompt ? 2 : kept);                   // the bar says "from now on" only when it is
}

static void help_answered(void *ctx, int code) {
    if (code == 1) run_himem(ctx);
}

// --- snapshots ---------------------------------------------------------------------------------

// The toast near the top of the picture, a few seconds: a take's word, a restore's.
static void say(struct uapp *a, const char *text) {
    g.hint_ns = mono_ns();
    uui_toast_show(&g.hint, text, 0, 0);
    uapp_redraw(a);
}

// Program > Use this picture: the screen as it is shown, the program's in Retro Launcher until another is chosen.
static void picture_use(struct uapp *a) {
    struct pic16_shot s = { 0 };
    int w, h;
    pthread_mutex_lock(&g.lock);
    uint32_t *px = screen_pixels(&g.shot, &w, &h);
    pthread_mutex_unlock(&g.lock);
    int ok = px && pic16_keep(&s, px, w, h) == 0 && w16_picture_save(W16_PIC_OWN, &s) == 0;
    free(px);
    free(s.px);
    say(a, ok ? "Retro Launcher shows this picture from now on" : "The picture could not be kept");
}

// The program's snapshots folder made, win16/snapshots/<key> under the data folder: those three
// levels only, as they are all that is usually missing -- udatadir_prepare() walks from the root, and
// the sandbox logs each folder above the home it refuses -- the whole path only when the data folder
// itself is missing.
static void snap_folder(const char *rel) {
    char path[sizeof g.snap_dir];
    snprintf(path, sizeof path, "%s", g.snap_dir);
    char *cut[2] = { strrchr(path, '/'), 0 };
    if (cut[0]) *cut[0] = 0, cut[1] = strrchr(path, '/');
    if (cut[1]) *cut[1] = 0;
    int ok = mkdir(path, 0755) == 0 || errno == EEXIST;   // .../win16
    for (int i = 1; i >= 0 && ok; i--) {
        if (cut[i]) *cut[i] = '/';                     // .../win16/snapshots, then the program's own
        ok = mkdir(path, 0755) == 0 || errno == EEXIST;
    }
    if (ok) return;
    char rel_x[W16_PATH_MAX + 64];
    snprintf(rel_x, sizeof rel_x, "%s/x", rel);
    free(udatadir_prepare(rel_x));                    // the folders above "x"
}

// The snapshot's file written: rendered, shrunk, deflated, the oldest past DOS16_SNAP_KEEP deleted. A
// worker's, so the program does not wait for it; the job goes back to the window, its answer in it.
static void *snap_write(void *arg) {
    struct snap_job *j = arg;
    static uint32_t px[DOS16_GFX_MAX > DOS16_PIX_W * DOS16_PIX_H ? DOS16_GFX_MAX : DOS16_PIX_W * DOS16_PIX_H];
    if (!j->failed) {
        const struct dos16_screen *sc = j->screen;
        int w = sc->gfx ? sc->w : DOS16_PIX_W, h = sc->gfx ? sc->h : DOS16_PIX_H;
        if (sc->gfx) vga16_render_gfx(sc, px);
        else vga16_render_text(sc, 0, 1, px);
        // The picture's shape as the window shows it: 4:3 for text and the VGA's modes, an SVGA mode's own.
        int tw = 320, th = 240;
        if (sc->gfx && (w > DOS16_GFX_W || h > DOS16_GFX_H)) th = 320 * h / w;
        char file[700];
        snap_folder(j->dir);
        dos16_snap_name(g.snap_dir, j->when_ms, file, sizeof file);
        if (dos16_snap_write(file, j->w.p, j->w.n, px, w, h, tw, th, sc->prog, j->when_ms / 1000, j->why,
                             sizeof j->why) < 0)
            j->failed = 1;
        else dos16_snap_prune(g.snap_dir, DOS16_SNAP_KEEP);
    }
    pthread_mutex_lock(&g.lock);
    g.job = j;
    pthread_mutex_unlock(&g.lock);
    uapp_post(g.a, POST_SNAP_DONE, 0);
    return 0;
}

static void snap_job_free(struct snap_job *j) {
    if (!j) return;
    free(j->w.p);
    free(j->screen);
    free(j);
}

// Ctrl+F5, Snapshots > Take snapshot: asked of the CPU thread, which serves it between milliseconds --
// paused or not.
static void snap_take_ask(struct uapp *a) {
    if (!running_now() || g.taking) return;
    if (!g.snap_dir[0]) {
        say(a, "This program has no folder for snapshots");
        return;
    }
    g.taking = 1;
    pthread_mutex_lock(&g.lock);
    g.snap_req = 1;
    pthread_cond_signal(&g.wake);
    pthread_mutex_unlock(&g.lock);
}

// The thread's job (POST_SNAP), to the worker; the worker's answer (POST_SNAP_DONE), to the person.
static void snap_posted(struct uapp *a, int code) {
    pthread_mutex_lock(&g.lock);
    struct snap_job *j = g.job;
    g.job = 0;
    pthread_mutex_unlock(&g.lock);
    if (code == POST_SNAP && j && !j->failed) {
        snprintf(j->dir, sizeof j->dir, "%s", g.snap_rel);
        if (uapp_thread_start(a, 0, snap_write, j) == 0) return;
        j->failed = 1;
        snprintf(j->why, sizeof j->why, "no thread to write it");
    }
    g.taking = 0;
    if (!j) say(a, "No memory for a snapshot");
    else if (j->failed) {
        char m[240];
        snprintf(m, sizeof m, "No snapshot: %s", j->why);
        fprintf(stderr, "w16: %s: no snapshot: %s\n", g.dos_path, j->why);
        say(a, m);
    } else {
        char t[32], m[64];
        time_t when = (time_t)(j->when_ms / 1000);
        struct tm tm;
        localtime_r(&when, &tm);
        udate_format_tm(t, sizeof t, &tm, UDATE_TIME);
        snprintf(m, sizeof m, "Snapshot taken \xC2\xB7 %s", t);
        say(a, m);
        if (g.snap.open) dos_snapui_reload(&g.snap, g.snap_dir);
    }
    snap_job_free(j);
}

static void snap_items(void) {
    for (int i = 0; i < 4; i++) g.items[IT_SNAPS + i].hidden = !g.snap.open;
}

// The keys the program holds let go, as losing the focus does: the overlay takes the keyboard.
static void release_keys(void) {
    buttons_to_machine(0);
    while (g.nheld) {
        int code = g.held[--g.nheld];
        if (g.cpu_on) key_to_machine(code, 0);
    }
}

// The overlay up (the program paused) or down (it runs on).
static void snap_show(struct uapp *a, int on) {
    if (on == g.snap.open) return;
    if (on) {
        uui_menubar_close(&g.menu);
        set_locked(a, 0);
        release_keys();
        dos_snapui_reload(&g.snap, g.snap_dir);
    }
    g.snap.open = on;
    if (!on) g.lock_pending = lock_due();            // the overlay let a Locked program's lock go
    pthread_mutex_lock(&g.lock);
    g.paused = on;
    pthread_cond_signal(&g.wake);
    pthread_mutex_unlock(&g.lock);
    if (!on) dos_snapui_free(&g.snap);
    snap_items();
    place(uapp_width(a), uapp_height(a));
    pointer_shape(a);
    uapp_redraw(a);
}

// The chosen snapshot's machine in place of the running one: the thread stopped, the machine made
// again from the file, the window's own settings put back over it, the thread started. One that will
// not load leaves the machine stopped, its bar saying why.
static void snap_restore(struct uapp *a) {
    const struct dos16_snap_info *c = dos_snapui_current(&g.snap);
    if (!c || c->stale) return;
    char why[200], when[48];
    size_t n = 0;
    uint8_t *state = dos16_snap_state(c->file, &n, why, sizeof why);
    if (!state) {
        static const struct uui_msgbox_button b[] = { { "Close", 0, UUI_MSGBOX_RETURN | UUI_MSGBOX_ESCAPE } };
        static char msg[300];
        snprintf(msg, sizeof msg, "This snapshot cannot be restored: %s.", why);
        uui_msgbox_open(a, &(struct uui_msgbox){ "Snapshots", msg, UUI_MSGBOX_WARNING, b, 1, 0 }, 0, 0);
        return;
    }
    udate_when(when, sizeof when, (time_t)c->when, time(0));
    snap_show(a, 0);
    stop_cpu();
    if (dos16_restore(&g.d, state, n, why, sizeof why) < 0)   // a stopped machine, its bar saying why
        fprintf(stderr, "w16: %s: a snapshot would not restore: %s\n", g.dos_path, why);
    else fprintf(stderr, "w16: %s: restored the snapshot of %s\n", g.dos_path, when);
    free(state);
    g.card_shot = 0;                                  // a restored card's generations start again
    int ok = g.d.state == DOS16_RUNNING;
    own_settings();
    if (!g.d.keyb.chosen) keyb16_load(&g.d, g.layout);   // the session's layout, unless KEYB chose one
    g.refused = g.offer_shut = g.offer_was = 0;
    g.refusals = g.refusals_seen = g.d.refusals;      // the snapshot's past refusals offer nothing
    g.typed = g.typed_at = g.d.typed;
    if (launch() < 0) {
        pthread_mutex_lock(&g.lock);
        g.state = DOS16_STOPPED;
        pthread_mutex_unlock(&g.lock);
    }
    if (ok) {
        char m[80];
        snprintf(m, sizeof m, "Back to %s", when);
        say(a, m);
    }
    status();
    place(uapp_width(a), uapp_height(a));
}

static void snap_delete_answered(void *ctx, int code) {
    struct uapp *a = ctx;
    const struct dos16_snap_info *c = dos_snapui_current(&g.snap);
    if (code != 1 || !c || !g.snap.open) return;
    if (unlink(c->file) != 0) fprintf(stderr, "w16: %s: %s\n", c->file, strerror(errno));
    dos_snapui_reload(&g.snap, g.snap_dir);
    uapp_redraw(a);
}

static void snap_delete(struct uapp *a) {
    const struct dos16_snap_info *c = dos_snapui_current(&g.snap);
    if (!c) return;
    static const struct uui_msgbox_button b[] = { { "Delete", 1, UUI_MSGBOX_RETURN },
                                                  { "Cancel", 0, UUI_MSGBOX_ESCAPE } };
    static char msg[160];
    char when[48];
    udate_when(when, sizeof when, (time_t)c->when, time(0));
    snprintf(msg, sizeof msg, "Delete the snapshot from %s? It cannot be brought back.", when);
    uui_msgbox_open(a, &(struct uui_msgbox){ "Delete snapshot", msg, UUI_MSGBOX_WARNING, b, 2, 0 },
                    snap_delete_answered, a);
}

static void snap_act(struct uapp *a, int what) {
    if (what == SNAPUI_RESTORE) snap_restore(a);
    else if (what == SNAPUI_DELETE) snap_delete(a);
    else if (what == SNAPUI_CLOSE) snap_show(a, 0);
    else if (what == SNAPUI_TAKE) snap_take_ask(a);
    else if (what == SNAPUI_MOVED) uapp_redraw(a);
}

// --- the drives a disc goes in: the Drives menu --------------------------------------------------
//
// TWO DRIVES, ONE CODE: the CD drive (D: + index, an ISO 9660 image) and the floppy drive A: (a FAT12/16
// image, writable). Each is a `struct drv`; what differs by kind -- how an image is told, mounted and
// labelled, and where it lands in the machine -- is in the few functions that switch on `kind`.

#define RECENT 5                  // the Recent rows the menu shows: the menu's room, not a limit on discs
#define DISC_MIN_BYTES (17 * 2048) // smaller holds no volume descriptor: not opened to ask
#define FLOPPY_MIN_BYTES 4096      // smaller holds no FAT volume

enum { DRV_CD, DRV_FLOPPY, DRV_N, DRV_FOLDERS = DRV_N };   // DRV_FOLDERS: the folder drives' Recent list

// The main thread's picture of a drive. The machine's own is the CPU thread's to change while it runs
// (disc_apply()): g_w16_prefs.drive[] and .label[] for the CD, g_w16_floppy and its label for A:.
struct drv {
    int kind;                     // DRV_*
    int index;                    // the CD is D: + index; the floppy, A:
    char image[W16_PATH_MAX];     // the image in it; "" none -- empty, or `folder`
    int folder;                   // the program's cd= is a folder, not an image
    char label[W16_LABEL_MAX];    // as DOS reads it
    char point[64];               // where `image` is mounted (and stays: w16_disc_mount())
    int taken;                    // the letter is a folder the settings name, not a CD: no disc goes in
    char next[W16_PATH_MAX];      // Ctrl+F4's: the next image in its folder, "" for none
    int busy;                     // a mount on its way: the drive's rows greyed
    char row[64];                 // "D:  DISC_ONE"
    char recent[RECENT][W16_PATH_MAX];   // newest first, in w16's state folder (recent_path())
    int nrecent;
    char recent_name[RECENT][64];
    struct uui_filedialog fd;
};
static struct drv g_drv[DRV_N] = { { .kind = DRV_CD }, { .kind = DRV_FLOPPY } };
static struct drv g_fold_drv = { .kind = DRV_FOLDERS };   // the folder drives': its Recent list and chooser only

static void menu_values(void);

static char drv_letter(const struct drv *d) { return d->kind == DRV_FLOPPY ? 'A' : (char)('D' + d->index); }
static const char *drv_noun(const struct drv *d) { return d->kind == DRV_FLOPPY ? "floppy" : "disc"; }

static int drv_is_image(const struct drv *d, const char *path) {
    return (d->kind == DRV_FLOPPY ? ufatimg_is_image(path) : uiso_is_image(path)) == 1;
}

static uint64_t drv_min_bytes(const struct drv *d) { return d->kind == DRV_FLOPPY ? FLOPPY_MIN_BYTES : DISC_MIN_BYTES; }

// A file the drive's lists offer: big enough to be an image, or a CD's sheet (a few hundred bytes). A
// sheet's own data file -- WC2TOD.img beside WC2TOD.cue -- is the sheet's, so only the sheet is listed.
static int drv_listed(const struct drv *d, const char *dir, const struct ulist_entry *e) {
    if (d->kind == DRV_CD && ucue_is_cue(e->name)) return 1;
    if (e->size < drv_min_bytes(d)) return 0;
    if (d->kind != DRV_CD) return 1;
    const char *dot = strrchr(e->name, '.');
    size_t stem = dot ? (size_t)(dot - e->name) : strlen(e->name);
    DIR *dp = opendir(dir);                            // a sheet of the same name, in any case
    struct dirent *f;
    int shadowed = 0;
    while (dp && !shadowed && (f = readdir(dp)))
        shadowed = strlen(f->d_name) == stem + 4 && !strncasecmp(f->d_name, e->name, stem) && ucue_is_cue(f->d_name);
    if (dp) closedir(dp);
    return !shadowed;
}

static void recent_path(const struct drv *d, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s", W16_STATE_DIR, d->kind == DRV_FLOPPY ? "recent-floppies"
                                               : d->kind == DRV_FOLDERS ? "recent-folders" : "recent-discs");
}

// The Recent list, a path a line; a line longer than a path the menu keeps is skipped whole.
static void recent_load(struct drv *d) {
    char path[W16_PATH_MAX + 64], line[W16_PATH_MAX + 2];
    recent_path(d, path, sizeof path);
    d->nrecent = 0;
    FILE *f = fopen(path, "r");
    if (!f) return;
    int whole = 1;
    while (d->nrecent < RECENT && fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        int ends = n && line[n - 1] == '\n';
        int take = whole && ends && line[0] == '/' && n - 1 < W16_PATH_MAX;
        whole = ends;
        if (!take) continue;
        line[n - 1] = 0;
        snprintf(d->recent[d->nrecent++], W16_PATH_MAX, "%s", line);
    }
    fclose(f);
}

// `image` first, any older line of it dropped, the list cut at RECENT, and written back.
static void recent_add(struct drv *d, const char *image) {
    char keep[RECENT][W16_PATH_MAX];
    int n = 0;
    snprintf(keep[n++], W16_PATH_MAX, "%s", image);
    for (int i = 0; i < d->nrecent && n < RECENT; i++)
        if (strcmp(d->recent[i], image)) snprintf(keep[n++], W16_PATH_MAX, "%s", d->recent[i]);
    memcpy(d->recent, keep, sizeof keep);
    d->nrecent = n;
    char path[W16_PATH_MAX + 64];
    recent_path(d, path, sizeof path);
    FILE *f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "w16: %s: %s\n", path, strerror(errno));
        return;
    }
    for (int i = 0; i < n; i++) fprintf(f, "%s\n", d->recent[i]);
    fclose(f);
}

static int disc_in(const struct drv *d) { return d->image[0] || d->folder; }

// The drive's rows: its label, Recent's names (as many rows as there are discs, none with none).
static void disc_rows(struct drv *d) {
    char letter = drv_letter(d);
    if (d->taken) snprintf(d->row, sizeof d->row, "%c:  Folder", letter);
    else if (d->busy) snprintf(d->row, sizeof d->row, "%c:  Changing the %s...", letter, drv_noun(d));
    else snprintf(d->row, sizeof d->row, "%c:  %s", letter, !disc_in(d) ? "Empty" : d->label[0] ? d->label : "No label");
    for (int i = 0; i < d->nrecent; i++) {
        const char *b = strrchr(d->recent[i], '/');
        snprintf(d->recent_name[i], sizeof d->recent_name[i], "%s", b ? b + 1 : d->recent[i]);
    }
}

// The label as DOS holds one: what a FAT label may hold, 11 characters at most.
static void dos_label(const char *raw, char *out) {
    int k = 0;
    for (const char *c = raw; *c && k < W16_LABEL_MAX - 1; c++)
        if (w16_label_char(*c)) out[k++] = (char)w16_label_char(*c);
    out[k] = 0;
}

// The image after `image` in its folder, by name and wrapping -- WAR2_1.ISO, WAR2_2.ISO; DISK1.IMG,
// DISK2.IMG; WC2BTDP.cue, WC2TOD.cue -- each file told by its contents. "" when it is the only one.
static void find_next(const struct drv *d, const char *image, char *out, size_t cap) {
    out[0] = 0;
    char dir[W16_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", image);
    char *sl = strrchr(dir, '/');
    if (!sl) return;
    const char *mine = image + (sl - dir) + 1;
    if (sl == dir) sl[1] = 0;
    else *sl = 0;
    struct ulist_entry *e = 0;
    int n = ulistdir(dir, &e);
    const char *first = 0, *after = 0;
    for (int i = 0; i < n; i++) {
        if (e[i].is_dir || !drv_listed(d, dir, &e[i]) || !strcmp(e[i].name, mine)) continue;
        char path[W16_PATH_MAX + 260];
        snprintf(path, sizeof path, "%s/%s", strcmp(dir, "/") ? dir : "", e[i].name);
        if (!drv_is_image(d, path)) continue;
        if (!first || strcasecmp(e[i].name, first) < 0) first = e[i].name;
        if (strcasecmp(e[i].name, mine) > 0 && (!after || strcasecmp(e[i].name, after) < 0)) after = e[i].name;
    }
    const char *pick = after ? after : first;
    if (pick && (size_t)snprintf(out, cap, "%s/%s", strcmp(dir, "/") ? dir : "", pick) >= cap) out[0] = 0;
    free(e);
}

// A worker's job: a disc mounted (or, `mount` 0, only the next one looked for).
struct disc_job {
    struct drv *d;
    int mount;
    char image[W16_PATH_MAX];
    char point[64];
    char label[W16_LABEL_MAX];
    char next[W16_PATH_MAX];
};

static int disc_work(void *arg) {
    struct disc_job *j = arg;
    if (j->mount) {
        int floppy = j->d->kind == DRV_FLOPPY;
        if ((floppy ? w16_floppy_mount : w16_disc_mount)(j->image, j->point, sizeof j->point) < 0) return -1;
        char raw[64];
        if ((floppy ? ufatimg_label : uiso_label)(j->image, raw, sizeof raw) == 0) dos_label(raw, j->label);
        const char *b = strrchr(j->point, '/');
        if (!floppy && !j->label[0] && b) dos_label(b + 1, j->label);   // as DOS will read it: the folder's name
    }
    find_next(j->d, j->image, j->next, sizeof j->next);
    return 0;
}

// Each drive whose change is asked (g.disc_req's bits) becomes its `root` -- a mount point, or
// W16_NO_DISC -- with its `label`: the CPU thread's, between milliseconds, while it runs; else the main
// thread's now.
static void disc_apply(void) {
    struct w16_prefs *p = &g_w16_prefs;
    for (int k = 0; k < DRV_N; k++) {
        if (!(g.disc_req & (1 << k))) continue;
        if (k == DRV_FLOPPY) {
            snprintf(g_w16_floppy, sizeof g_w16_floppy, "%s", g.disc_root[k]);
            snprintf(g_w16_floppy_label, sizeof g_w16_floppy_label, "%s", g.disc_label[k]);
            snprintf(g_w16_floppy_image, sizeof g_w16_floppy_image, "%s", g.disc_image[k]);
            g_w16_floppy_changed = 1;                  // INT 13h 16h's change line
            g.d.mem[DOS16_BDA_SEG * 16u + 0x10] |= 1;   // the BIOS's equipment word: a floppy drive
            w16_dos_disc_changed('A');
            continue;
        }
        int i = g_drv[DRV_CD].index;
        char letter = (char)('D' + i);
        snprintf(p->drive[i], sizeof p->drive[i], "%s", g.disc_root[k]);
        snprintf(p->label[i], sizeof p->label[i], "%s", g.disc_label[k]);
        size_t n = strlen(p->cd_drives);
        if (!w16_prefs_is_cd(p, letter) && n < W16_DRIVES) {   // MSCDEX's drive from now on, as cd= makes one
            p->cd_drives[n] = letter;
            p->cd_drives[n + 1] = 0;
        }
        w16_dos_disc_changed(letter);                          // its folder: the new disc's root
        cdrom16_insert(&g.d, letter, g.disc_image[k][0] ? g.disc_image[k]
                                     : strcmp(g.disc_root[k], W16_NO_DISC) ? g.disc_root[k] : "");
    }
    g.disc_req = 0;
}

static void disc_deliver(const struct drv *d, const char *root, const char *label, const char *image) {
    pthread_mutex_lock(&g.lock);
    snprintf(g.disc_image[d->kind], sizeof g.disc_image[d->kind], "%s", image);
    snprintf(g.disc_root[d->kind], sizeof g.disc_root[d->kind], "%s", root);
    snprintf(g.disc_label[d->kind], sizeof g.disc_label[d->kind], "%s", label);
    g.disc_req |= 1 << d->kind;
    // A thread that has ended touches the machine no more: the change is made here.
    int now = !g.cpu_on || g.state != DOS16_RUNNING;
    if (now) disc_apply();
    else pthread_cond_signal(&g.wake);
    pthread_mutex_unlock(&g.lock);
}

// The disc leaving the drive. Its image stays mounted (w16_disc_mount()).
static void disc_leaves(struct drv *d) {
    d->image[0] = d->point[0] = d->label[0] = d->next[0] = 0;
    d->folder = 0;
}

static void disc_said(struct uapp *a, const struct drv *d) {
    char m[64];
    snprintf(m, sizeof m, "%c: %s", drv_letter(d), !disc_in(d) ? "empty" : d->label[0] ? d->label : "no label");
    say(a, m);
}

static void disc_done(struct uapp *a, int rc, int err, void *arg) {
    struct disc_job *j = arg;
    struct drv *d = j->d;
    if (!j->mount) {                                   // the start disc's next one
        if (!strcmp(j->image, d->image)) snprintf(d->next, sizeof d->next, "%s", j->next);
        free(j);
        return;
    }
    d->busy = 0;
    if (rc < 0) {
        fprintf(stderr, "w16: drive %c: the %s image %s did not mount: %s\n", drv_letter(d), drv_noun(d), j->image,
                strerror(err));
        char m[96];
        snprintf(m, sizeof m, err == ENODEV ? "That file is not a %s image"
                              : err == EPERM ? "That %s image changed after the program started: run it again to use it"
                                             : "The %s image did not mount", drv_noun(d));
        say(a, m);
    } else {
        disc_deliver(d, j->point, j->label, j->image);
        snprintf(d->image, sizeof d->image, "%s", j->image);
        snprintf(d->point, sizeof d->point, "%s", j->point);
        snprintf(d->label, sizeof d->label, "%s", j->label);
        snprintf(d->next, sizeof d->next, "%s", j->next);
        d->folder = 0;
        recent_add(d, j->image);
        fprintf(stderr, "w16: %s: drive %c: %s, mounted at %s\n", g.dos_path, drv_letter(d), j->image, j->point);
        disc_said(a, d);
    }
    free(j);
    menu_values();
    uapp_redraw(a);
}

// An image into the drive: mounted by a worker -- it can take seconds -- then handed to the machine.
static void disc_insert(struct uapp *a, struct drv *d, const char *image) {
    if (d->busy || d->taken) return;
    if (strlen(image) >= sizeof d->image) {
        char m[64];
        snprintf(m, sizeof m, "That %s image's path is too long for a drive", drv_noun(d));
        say(a, m);
        return;
    }
    if (!strcmp(image, d->image)) {
        disc_said(a, d);
        return;
    }
    struct disc_job *j = calloc(1, sizeof *j);
    if (!j) return;
    j->d = d;
    j->mount = 1;
    snprintf(j->image, sizeof j->image, "%s", image);
    d->busy = 1;
    if (uapp_run_then(a, disc_work, j, disc_done) != 0) {
        d->busy = 0;
        free(j);
    }
    menu_values();
    uapp_redraw(a);
}

// Drives > Eject: the letter stays, a drive with no disc in it.
static void disc_eject(struct uapp *a, struct drv *d) {
    if (d->busy || d->taken || !disc_in(d)) return;
    disc_deliver(d, W16_NO_DISC, "", "");
    fprintf(stderr, "w16: %s: drive %c: ejected\n", g.dos_path, drv_letter(d));
    disc_leaves(d);
    disc_said(a, d);
    menu_values();
}

// Whether a drive has a disc to swap to, or one on its way.
static int drv_swaps(const struct drv *d) { return !d->taken && (d->next[0] || d->busy); }

// Whether Ctrl+F4 is the window's now: either drive can swap.
static int disc_swaps(void) { return drv_swaps(&g_drv[DRV_FLOPPY]) || drv_swaps(&g_drv[DRV_CD]); }

// Drives > Swap to the next disc: the drive's own next image.
static void drv_next(struct uapp *a, struct drv *d) {
    if (!d->busy && d->next[0]) disc_insert(a, d, d->next);
}

// Ctrl+F4: THE FLOPPY FIRST, when it has a next disk -- a multi-disk install is the common swap -- else
// the CD.
static void disc_next(struct uapp *a) {
    drv_next(a, drv_swaps(&g_drv[DRV_FLOPPY]) ? &g_drv[DRV_FLOPPY] : &g_drv[DRV_CD]);
}

// The chooser's "Disc images" or "Floppy images": a file is one by its contents, whatever its name.
static int disc_filter(void *ctx, const char *dir, const struct ulist_entry *e) {
    const struct drv *d = ctx;
    if (e->is_dir) return 1;
    if (!drv_listed(d, dir, e)) return 0;
    char path[W16_PATH_MAX + 260];
    snprintf(path, sizeof path, "%s/%s", strcmp(dir, "/") ? dir : "", e->name);
    return drv_is_image(d, path);
}

static struct uapp *g_disc_app;   // the window, for a chooser's answer

static void disc_chosen(void *ctx, const char *path) {
    if (path) disc_insert(g_disc_app, ctx, path);
}

// Drives > X: > Change ... image...: the shared chooser, in the disc's own folder (or the last one's).
static void disc_choose(struct uapp *a, struct drv *d) {
    if (d->busy || uui_filedialog_is_open(&d->fd)) return;
    g_disc_app = a;
    int fl = d->kind == DRV_FLOPPY;
    static struct uui_filedialog_filter filters[DRV_N][2];
    filters[d->kind][0] = (struct uui_filedialog_filter){ fl ? "Floppy images" : "Disc images", disc_filter, d, 0 };
    filters[d->kind][1] = (struct uui_filedialog_filter)UUI_FILEDIALOG_ALL_FILES;
    static char dir[W16_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", d->image[0] ? d->image : d->nrecent ? d->recent[0] : "");
    char *sl = strrchr(dir, '/');
    if (sl) sl[sl == dir] = 0;
    struct uui_filedialog_opts o = { .mode = UUI_FILEDIALOG_OPEN, .title = fl ? "Change floppy image" : "Change disc image",
                                     .start_dir = dir, .filters = filters[d->kind], .filter_count = 2, .no_mount = 1 };
    uui_filedialog_open(a, &d->fd, &o, disc_chosen, d);
}

// The drives as the run started (w16.c's mount_discs() and mount_floppy()), and the Recent lists: before
// the window opens.
static void disc_init(void) {
    const struct w16_prefs *p = &g_w16_prefs;
    struct drv *d = &g_drv[DRV_CD];
    int i = g_w16_disc_start.index;
    d->index = i;
    snprintf(d->image, sizeof d->image, "%s", g_w16_disc_start.image);
    d->folder = !d->image[0] && p->cd[0] && p->drive[i][0];
    // A folder the settings put at the CD's letter, with no cd=: the program's drive, never replaced.
    d->taken = !p->cd[0] && p->drive[i][0] && !w16_prefs_is_cd(p, (char)('D' + i));
    if (d->image[0]) snprintf(d->point, sizeof d->point, "%s", p->drive[i]);
    if (disc_in(d) && !w16_drive_label(p, (char)('D' + i), p->drive[i], d->label)) d->label[0] = 0;
    struct drv *f = &g_drv[DRV_FLOPPY];
    snprintf(f->image, sizeof f->image, "%s", g_w16_floppy_start);
    if (f->image[0]) {
        snprintf(f->point, sizeof f->point, "%s", g_w16_floppy);
        snprintf(f->label, sizeof f->label, "%s", g_w16_floppy_label);
    }
    // MSCDEX's drives: the CD's disc as the image it is (its music too), another CD letter's folder.
    for (const char *l = p->cd_drives; *l; l++) {
        int k = (*l & ~0x20) - 'D';
        if (k < 0 || k >= W16_DRIVES) continue;
        const char *root = strcmp(p->drive[k], W16_NO_DISC) ? p->drive[k] : "";
        cdrom16_insert(&g.d, *l, k == i && d->image[0] ? d->image : root);
    }
    for (int k = 0; k < DRV_N; k++) {
        recent_load(&g_drv[k]);
        if (g_drv[k].image[0]) recent_add(&g_drv[k], g_drv[k].image);   // the start disc is the newest too
    }
    recent_load(&g_fold_drv);
}

// The start discs' next ones, looked for by a worker as the window opens.
static void disc_open(struct uapp *a) {
    for (int k = 0; k < DRV_N; k++) {
        struct drv *d = &g_drv[k];
        if (!d->image[0]) continue;
        struct disc_job *j = calloc(1, sizeof *j);
        if (!j) return;
        j->d = d;
        snprintf(j->image, sizeof j->image, "%s", d->image);
        if (uapp_run_then(a, disc_work, j, disc_done) != 0) free(j);
    }
}

// --- the folder drives: C: and each MOUNTed one, in the Drives menu --------------------------------
//
// DOSBox-X's Drive menu for the drives that are folders: a row a letter -- C: and every other folder the
// settings or MOUNT made a drive, never the CD's letter -- each with Change folder..., Remove and the
// Recent folders, then Mount a folder... at the next free letter. MOUNT's job without typing, so MOUNT's
// rules: AT A DOS PROMPT BETWEEN PROGRAMS ONLY (a running program -- Windows above all -- keeps the drives
// it started with), for this window's machine only (Retro Launcher's Drive C is what is kept), the
// current drive never removed. A changed drive's folder is its root, as MOUNT leaves it. The drives
// are the CPU thread's (dosfs16.c): it publishes them when they change and makes a change between
// milliseconds; the main thread reads only what was published.

static char g_fold_seen_root[FOLD_N][W16_PATH_MAX];       // the main thread's copy of g.fold_root
static char g_fold_seen_cur;
static unsigned g_fold_seen_gen;
static char g_fold_row[FOLD_N][W16_LABEL_MAX + 8];         // "C:  WFW311"
static char g_fold_choosing;                               // the letter the chooser is for; 0 Mount a folder...

// Is `l` a CD-ROM drive's letter -- the CD row's, or one `cd_drives` names -- empty or not? Never a folder's.
static int fold_cd_letter(char l) { return l == 'D' + g_drv[DRV_CD].index || w16_prefs_is_cd(&g_w16_prefs, l); }

// Every letter fold_cd_letter() says yes to.
static const char *cd_letters(void) {
    static char l[W16_DRIVES + 1];
    int n = 0;
    for (char k = 'D'; k <= 'Y'; k++) if (fold_cd_letter(k)) l[n++] = k;
    l[n] = 0;
    return l;
}

// The thread's: C:-Y: into g.fold_root when the drives changed since it last looked. Under g.lock.
static void fold_publish(void) {
    unsigned gen = w16_dos_folders_gen();
    if (gen == g.fold_gen) return;
    g.fold_gen = gen;
    for (int k = 0; k < FOLD_N; k++) {
        char l = (char)('C' + k);
        const char *r = w16_dos_root(l);
        int folder = r && r[0] && strcmp(r, W16_NO_DISC) && !fold_cd_letter(l);
        snprintf(g.fold_root[k], sizeof g.fold_root[k], "%s", folder ? r : "");
    }
    g.fold_cur = w16_dos_cwd()[0];
}

// The thread's (or, with none running, the main thread's): the change fold_ask() asked. Under g.lock.
static void fold_apply(void) {
    char l = g.fold_letter;
    for (char k = 'D'; !l && k <= 'Y'; k++)            // Mount a folder...: the first letter that is no drive
        if (!w16_dos_root(k) && !fold_cd_letter(k)) l = k;   // an empty CD drive's is still the CD's
    int e = !l ? -1 : w16_dos_mount(l, g.fold_req == FOLD_REMOVE ? 0 : g.fold_path);
    if (!l) snprintf(g.fold_said, sizeof g.fold_said, "Every drive letter is in use");
    else if (e) snprintf(g.fold_said, sizeof g.fold_said, "%c: could not be %s", l, g.fold_req == FOLD_REMOVE ? "removed" : "changed");
    else if (g.fold_req == FOLD_REMOVE) snprintf(g.fold_said, sizeof g.fold_said, "%c: removed", l);
    else snprintf(g.fold_said, sizeof g.fold_said, "%c: is %s", l, g.fold_path);
    fprintf(stderr, "w16: %s: %s\n", g.dos_path, g.fold_said);
    g.fold_req = 0;
}

static void fold_ask(int req, char letter, const char *path) {
    pthread_mutex_lock(&g.lock);
    g.fold_req = req;
    g.fold_letter = letter;
    snprintf(g.fold_path, sizeof g.fold_path, "%s", path ? path : "");
    if (!g.cpu_on || g.state != DOS16_RUNNING) {       // no thread to race: made here
        fold_apply();
        fold_publish();
    } else {
        pthread_cond_signal(&g.wake);
    }
    pthread_mutex_unlock(&g.lock);
}

// The main thread's, from on_tick() under g.lock: what the thread published, and what a change came to
// into `said` ("" nothing). 1 when the menu's rows are to be made again -- after the lock, as `said` is said.
static int fold_take(char *said, size_t cap) {
    snprintf(said, cap, "%s", g.fold_said);
    g.fold_said[0] = 0;
    if (g.fold_gen == g_fold_seen_gen) return 0;
    g_fold_seen_gen = g.fold_gen;
    // The generation moves on every CD too: the rows are made again only when the drives differ, as an
    // open Drives popup keeps the count it opened with.
    if (!memcmp(g_fold_seen_root, g.fold_root, sizeof g_fold_seen_root) && g_fold_seen_cur == g.fold_cur) return 0;
    memcpy(g_fold_seen_root, g.fold_root, sizeof g_fold_seen_root);
    g_fold_seen_cur = g.fold_cur;
    return 1;
}

// Whether the folder drives may change now: at a DOS prompt, no program running from it.
static int fold_may(void) { return g.kind == W16_DOS_PROMPT && !g.shown_prog[0] && running_now(); }

static void fold_chosen(void *ctx, const char *path) {
    (void)ctx;
    if (!path) return;
    if (!fold_may()) {                                 // a program started while the chooser was open
        say(g_disc_app, "Drives change at the DOS prompt, between programs");
        return;
    }
    if (strlen(path) >= W16_PATH_MAX) {
        say(g_disc_app, "That folder's path is too long for a drive");
        return;
    }
    recent_add(&g_fold_drv, path);
    fold_ask(FOLD_CHANGE, g_fold_choosing, path);
    menu_values();
}

// Change folder... (`letter`), or Mount a folder... (0): the shared chooser, at the drive's folder.
static void fold_choose(struct uapp *a, char letter) {
    if (uui_filedialog_is_open(&g_fold_drv.fd)) return;
    g_disc_app = a;
    g_fold_choosing = letter;
    static char dir[W16_PATH_MAX];
    snprintf(dir, sizeof dir, "%s", letter ? g_fold_seen_root[letter - 'C'] : g_fold_drv.nrecent ? g_fold_drv.recent[0] : "");
    char title[32];
    snprintf(title, sizeof title, letter ? "Drive %c: folder" : "Mount a folder", letter);
    struct uui_filedialog_opts o = { .mode = UUI_FILEDIALOG_FOLDER, .title = title, .start_dir = dir, .no_mount = 1 };
    uui_filedialog_open(a, &g_fold_drv.fd, &o, fold_chosen, 0);
}

// Drives > Mount a folder..., or a folder drive's row's command.
static void fold_act(struct uapp *a, int code) {
    if (code == CMD_MOUNT) {
        fold_choose(a, 0);
        return;
    }
    char l = (char)('C' + (code - CMD_FOLD) / CMD_DRIVE_STEP);
    int op = (code - CMD_FOLD) % CMD_DRIVE_STEP;
    if (op == DRIVE_CHANGE) fold_choose(a, l);
    else if (op == DRIVE_EJECT) fold_ask(FOLD_REMOVE, l, 0);
    else if (op >= DRIVE_PICK && op - DRIVE_PICK < g_fold_drv.nrecent) {
        char path[W16_PATH_MAX];                       // the list changes under the add
        snprintf(path, sizeof path, "%s", g_fold_drv.recent[op - DRIVE_PICK]);
        recent_add(&g_fold_drv, path);
        fold_ask(FOLD_CHANGE, l, path);
        menu_values();
    }
}

// --- the menu bar -------------------------------------------------------------------------------

// View > Size: Like the desktop, then the scale's steps the window offers (1.75x is Retro Launcher's alone).
static const int SIZES[] = { W16_SCALE_AUTO, W16_SCALE_1, W16_SCALE_1_25, W16_SCALE_1_5, W16_SCALE_2,
                             W16_SCALE_2_5, W16_SCALE_3 };
#define NSIZES ((int)(sizeof SIZES / sizeof SIZES[0]))
static char g_auto_pct[8];                            // Like the desktop's own step, "125%"

static struct uui_menu_item m_program[] = {
    UUI_MENU("Run again", CMD_AGAIN, 0),
    UUI_MENU("Lock mouse", CMD_LOCK, "Ctrl+F10"),
    UUI_MENU("Use this picture", CMD_PICTURE, 0),
    UUI_MENU_SEP,
    UUI_MENU("Close", CMD_CLOSE, 0),
};
static struct uui_menu_item m_size[NSIZES] = {
    UUI_MENU("Like the desktop", CMD_SIZE + W16_SCALE_AUTO, g_auto_pct),
    UUI_MENU("100%", CMD_SIZE + W16_SCALE_1, 0),     UUI_MENU("125%", CMD_SIZE + W16_SCALE_1_25, 0),
    UUI_MENU("150%", CMD_SIZE + W16_SCALE_1_5, 0),   UUI_MENU("200%", CMD_SIZE + W16_SCALE_2, 0),
    UUI_MENU("250%", CMD_SIZE + W16_SCALE_2_5, 0),   UUI_MENU("300%", CMD_SIZE + W16_SCALE_3, 0),
};
// Off, ucrt's presets, and -- shown only while the program has a look of its own (Retro Launcher's
// Customise), as w16.c's control menu has it -- Custom: menu_values() sets the count.
static struct uui_menu_item m_fx[2 + UCRT_PRESET_COUNT];
static struct uui_menu_item m_fit[W16_FIT_COUNT];
static struct uui_menu_item m_steady[W16_STEADY_COUNT];
static struct uui_menu_item m_view[] = {
    UUI_SUBMENU("Size", m_size),
    UUI_SUBMENU("Screen effect", m_fx),
    UUI_SUBMENU("Reduce flicker", m_steady),
    UUI_MENU_SEP,
    UUI_MENU("Full screen", CMD_FULL, "Alt+Enter"),
    UUI_SUBMENU("Full screen picture", m_fit),
    UUI_MENU_SEP,
    UUI_MENU("Frame rate", CMD_FPS, "Ctrl+F11"),
};
static struct uui_menu_item m_speed[W16_DOS_SPEED_COUNT], m_sound[W16_DOS_SOUND_COUNT], m_mem[W16_DOS_MEM_COUNT],
    m_mgr[W16_DOS_MGR_COUNT], m_3d[W16_DOS_3D_COUNT], m_video[W16_DOS_VIDEO_COUNT],
    m_sound2[W16_DOS_SOUND2_COUNT];
// Speed changes the running machine; what follows its heading is the machine's to have at its next start.
// MM_*: the rows menu_values() writes each value beside.
enum { MM_SPEED, MM_JIT, MM_NEXT = 3, MM_VIDEO, MM_SOUND, MM_SOUND2, MM_3D, MM_MEM, MM_MGR };
static struct uui_menu_item m_machine[] = {
    UUI_SUBMENU("Speed", m_speed),
    UUI_MENU("Translate code (JIT)", CMD_JIT, 0),
    UUI_MENU_SEP,
    UUI_MENU("At the next run", CMD_NEXT, 0),
    UUI_SUBMENU("Video card", m_video),
    UUI_SUBMENU("Sound card", m_sound),
    UUI_SUBMENU("Second sound card", m_sound2),
    UUI_SUBMENU("3D card", m_3d),
    UUI_SUBMENU("Memory", m_mem),
    UUI_SUBMENU("Memory manager", m_mgr),
    UUI_MENU_SEP,
    UUI_MENU("Run again with these", CMD_RERUN, 0),
};
// Drives: the CD drive and the floppy, each its disc in a submenu of its own, then Ctrl+F4.
static struct uui_menu_item m_disc[DRV_N][4 + RECENT] = {
    { UUI_MENU("Change disc image...", CMD_OF(DRV_CD, DRIVE_CHANGE), 0),
      UUI_MENU("Eject", CMD_OF(DRV_CD, DRIVE_EJECT), 0),
      UUI_MENU_SEP,
      UUI_MENU("Recent", CMD_OF(DRV_CD, DRIVE_RECENT), 0) },        // a heading, as Machine's "At the next run"
    { UUI_MENU("Change floppy image...", CMD_OF(DRV_FLOPPY, DRIVE_CHANGE), 0),
      UUI_MENU("Eject", CMD_OF(DRV_FLOPPY, DRIVE_EJECT), 0),
      UUI_MENU_SEP,
      UUI_MENU("Recent", CMD_OF(DRV_FLOPPY, DRIVE_RECENT), 0) },
};
// ...after a row a folder drive (menu_values() makes them all): Change folder..., Remove, Recent.
static struct uui_menu_item m_fold[FOLD_N][4 + RECENT];
static struct uui_menu_item m_drives[FOLD_N + DRV_N + 3];
static const struct uui_menu_item m_snaps[] = {
    UUI_MENU("Take snapshot", CMD_SNAP_TAKE, "Ctrl+F5"),
    UUI_MENU("Show snapshots", CMD_SNAP_SHOW, "Ctrl+F6"),
};
static const struct uui_menu_item m_help[] = { UUI_MENU("Keys in this window", CMD_KEYS, 0) };
enum { BAR_DRIVES = 2 };                              // m_bar's Drives: its count is menu_values()'s
static struct uui_menu_item m_bar[] = {
    UUI_SUBMENU("Program", m_program), UUI_SUBMENU("View", m_view), UUI_SUBMENU("Drives", m_drives),
    UUI_SUBMENU("Machine", m_machine), UUI_SUBMENU("Snapshots", m_snaps), UUI_SUBMENU("Help", m_help),
};

static void list_items(struct uui_menu_item *it, const char *const *names, int n, int code) {
    for (int i = 0; i < n; i++) it[i] = (struct uui_menu_item)UUI_MENU(names[i], code + i, 0);
}

static int has_custom(void) { return ucrt_preset_of(&g_w16_prefs.crt) < 0 && ucrt_look_on(&g_w16_prefs.crt); }

// The values a row shows beside its arrow, and whether Custom is offered: after every change.
static void menu_values(void) {
    snprintf(g_auto_pct, sizeof g_auto_pct, "%d%%", w16_prefs_auto_q() * 25);
    m_view[1].sub_count = 1 + UCRT_PRESET_COUNT + has_custom();
    m_machine[MM_SPEED].accel = w16_dos_speed_short[g_w16_prefs.dos_speed];
    m_machine[MM_JIT].accel = g_w16_prefs.jit && !g_w16_jit ? "When reopened" : 0;   // choose_jit()'s wait
    m_machine[MM_VIDEO].accel = w16_dos_video_names[g_w16_prefs.dos_video];
    m_machine[MM_SOUND].accel = w16_dos_sound_names[g_w16_prefs.dos_sound];
    m_machine[MM_SOUND2].accel = w16_dos_sound2_names[g_w16_prefs.dos_sound2];
    m_machine[MM_3D].accel = w16_dos_3d_names[g_w16_prefs.dos_3d];
    m_machine[MM_MEM].accel = w16_dos_mem_names[g_w16_prefs.dos_memory];
    m_machine[MM_MGR].accel = w16_dos_mgr_short[g_w16_prefs.dos_manager];
    // Drives: the folder drives, the CD and the floppy, a rule, Mount a folder... and Ctrl+F4.
    int n = 0, nf = g_fold_drv.nrecent;
    for (int k = 0; k < FOLD_N; k++) {
        const char *root = g_fold_seen_root[k];
        if (!root[0]) continue;
        const char *b = strrchr(root, '/');
        char lab[W16_LABEL_MAX];
        dos_label(b && b[1] ? b + 1 : root, lab);
        snprintf(g_fold_row[k], sizeof g_fold_row[k], "%c:  %s", 'C' + k, lab[0] ? lab : "Folder");
        int c = CMD_FOLD + k * CMD_DRIVE_STEP;
        struct uui_menu_item *m = m_fold[k];
        m[0] = (struct uui_menu_item)UUI_MENU("Change folder...", c + DRIVE_CHANGE, 0);
        m[1] = (struct uui_menu_item)UUI_MENU("Remove", c + DRIVE_EJECT, 0);
        m[2] = (struct uui_menu_item)UUI_MENU_SEP;
        m[3] = (struct uui_menu_item)UUI_MENU("Recent", c + DRIVE_RECENT, 0);
        for (int i = 0; i < nf; i++) m[4 + i] = (struct uui_menu_item)UUI_MENU(g_fold_drv.recent[i], c + DRIVE_PICK + i, 0);
        m_drives[n++] = (struct uui_menu_item){ g_fold_row[k], "Folder", c + DRIVE_ROW, m, nf ? 4 + nf : 2, "tb-open", 0, 0, 0, 0, 0 };
    }
    for (int k = 0; k < DRV_N; k++) {
        struct drv *d = &g_drv[k];
        disc_rows(d);
        for (int i = 0; i < d->nrecent; i++)
            m_disc[k][4 + i] = (struct uui_menu_item)UUI_MENU(d->recent_name[i], CMD_OF(k, DRIVE_PICK + i), 0);
        m_drives[n++] = (struct uui_menu_item){ d->row, k == DRV_CD ? "CD" : "Floppy", CMD_OF(k, DRIVE_ROW), m_disc[k],
                                                d->nrecent ? 4 + d->nrecent : 2,   // Recent's heading only over discs
                                                k == DRV_CD ? "tb-disc" : "tb-drive", 0, 0, 0, 0, 0 };
    }
    m_drives[n++] = (struct uui_menu_item)UUI_MENU_SEP;
    m_drives[n++] = (struct uui_menu_item)UUI_MENU("Mount a folder...", CMD_MOUNT, 0);
    m_drives[n++] = (struct uui_menu_item)UUI_MENU("Swap to the next disc", CMD_DISC_NEXT, "Ctrl+F4");
    m_bar[BAR_DRIVES].sub_count = n;
}

static void menu_init(void) {
    static const char *fx_names[2 + UCRT_PRESET_COUNT];
    fx_names[0] = "Off";
    for (int i = 0; i < UCRT_PRESET_COUNT; i++) fx_names[1 + i] = ucrt_preset_names[i];
    fx_names[W16_FX_CUSTOM] = "Custom";
    list_items(m_fx, fx_names, 2 + UCRT_PRESET_COUNT, CMD_FX);
    list_items(m_fit, w16_dos_fit_names, W16_FIT_COUNT, CMD_FIT);
    list_items(m_steady, w16_dos_steady_names, W16_STEADY_COUNT, CMD_STEADY);
    list_items(m_speed, w16_dos_speed_names, W16_DOS_SPEED_COUNT, CMD_SPEED);
    list_items(m_sound, w16_dos_sound_names, W16_DOS_SOUND_COUNT, CMD_SOUND);
    list_items(m_sound2, w16_dos_sound2_names, W16_DOS_SOUND2_COUNT, CMD_SOUND2);
    list_items(m_mem, w16_dos_mem_names, W16_DOS_MEM_COUNT, CMD_MEM);
    list_items(m_mgr, w16_dos_mgr_names, W16_DOS_MGR_COUNT, CMD_MGR);
    list_items(m_3d, w16_dos_3d_names, W16_DOS_3D_COUNT, CMD_3D);
    list_items(m_video, w16_dos_video_names, W16_DOS_VIDEO_COUNT, CMD_VIDEO);
    // Settings from a file are the table's words, so in range; the machine's clamps them anyway.
    if (g_w16_prefs.dos_memory < 0 || g_w16_prefs.dos_memory >= W16_DOS_MEM_COUNT) g_w16_prefs.dos_memory = W16_MEM_16;
    menu_values();
    uui_menubar_init(&g.menu, m_bar, (int)(sizeof m_bar / sizeof m_bar[0]));
}

static int running_now(void) {
    pthread_mutex_lock(&g.lock);
    int r = g.cpu_on && g.state == DOS16_RUNNING;
    pthread_mutex_unlock(&g.lock);
    return r;
}

// A radio item is ticked for the value in force; a heading and what needs a running program are greyed.
static unsigned item_flags(int code) {
    const struct w16_prefs *p = &g_w16_prefs;
    if (code == CMD_NEXT) return UUI_MI_DISABLED;
    if (code == CMD_LOCK) return !running_now() ? UUI_MI_DISABLED : g.locked ? UUI_MI_CHECKED : 0;
    if (code == CMD_PICTURE) return g.kind == W16_DOS_PROMPT ? UUI_MI_DISABLED : 0;   // a prompt is no entry
    if (code == CMD_SNAP_TAKE) return !running_now() || g.taking || !g.snap_dir[0] ? UUI_MI_DISABLED : 0;
    if (code == CMD_SNAP_SHOW) return !g.snap_dir[0] ? UUI_MI_DISABLED : 0;
    if (code == CMD_FPS) return g.fps_on ? UUI_MI_CHECKED : 0;
    if (code == CMD_JIT) return g_w16_prefs.jit ? UUI_MI_CHECKED : 0;
    if (code == CMD_DISC_NEXT) {                       // Ctrl+F4's drive: the floppy first (disc_next())
        const struct drv *d = drv_swaps(&g_drv[DRV_FLOPPY]) ? &g_drv[DRV_FLOPPY] : &g_drv[DRV_CD];
        return d->taken || d->busy || !d->next[0] ? UUI_MI_DISABLED : 0;
    }
    if (code == CMD_MOUNT) {
        int free_letter = 0;                           // a guess: the thread decides (fold_apply())
        for (int k = 1; k < FOLD_N && !free_letter; k++) free_letter = !g_fold_seen_root[k][0] && !fold_cd_letter((char)('C' + k));
        return fold_may() && free_letter ? 0 : UUI_MI_DISABLED;
    }
    if (code >= CMD_FOLD && code < CMD_FOLD + FOLD_N * CMD_DRIVE_STEP) {
        int k = (code - CMD_FOLD) / CMD_DRIVE_STEP, op = (code - CMD_FOLD) % CMD_DRIVE_STEP;
        if (op == DRIVE_ROW) return 0;                 // its submenu says what it is, greyed or not
        if (op == DRIVE_RECENT || !fold_may()) return UUI_MI_DISABLED;
        if (op == DRIVE_EJECT) return 'C' + k == g_fold_seen_cur ? UUI_MI_DISABLED : 0;   // the current drive stays
        int i = op - DRIVE_PICK;
        return i >= 0 && i < g_fold_drv.nrecent && !strcmp(g_fold_drv.recent[i], g_fold_seen_root[k]) ? UUI_MI_CHECKED : 0;
    }
    if (code >= CMD_DRIVE && code < CMD_DRIVE + DRV_N * CMD_DRIVE_STEP) {
        const struct drv *d = &g_drv[(code - CMD_DRIVE) / CMD_DRIVE_STEP];
        int op = (code - CMD_DRIVE) % CMD_DRIVE_STEP;
        if (op == DRIVE_RECENT || d->taken) return UUI_MI_DISABLED;   // a heading; a folder of the program's
        if (op == DRIVE_ROW || op == DRIVE_CHANGE) return d->busy ? UUI_MI_DISABLED : 0;
        if (op == DRIVE_EJECT) return d->busy || !disc_in(d) ? UUI_MI_DISABLED : 0;
        int k = op - DRIVE_PICK;
        return d->busy ? UUI_MI_DISABLED : k < d->nrecent && !strcmp(d->recent[k], d->image) ? UUI_MI_CHECKED : 0;
    }
    int on = 0;
    if (code >= CMD_SIZE && code < CMD_FX) on = !g.user_sized && p->scale == code - CMD_SIZE;
    else if (code >= CMD_FX && code < CMD_FIT) {
        int k = code - CMD_FX, lit = p->effect && ucrt_look_on(&p->crt), pr = ucrt_preset_of(&p->crt);
        on = k == 0 ? !lit : (unsigned)k == W16_FX_CUSTOM ? lit && pr < 0 : lit && pr == k - 1;
    } else if (code >= CMD_FIT && code < CMD_STEADY) on = p->dos_fit == code - CMD_FIT;
    else if (code >= CMD_STEADY && code < CMD_SPEED) on = p->dos_steady == code - CMD_STEADY;
    else if (code >= CMD_SPEED && code < CMD_SOUND) on = p->dos_speed == code - CMD_SPEED;
    else if (code >= CMD_SOUND && code < CMD_MEM) on = p->dos_sound == code - CMD_SOUND;
    else if (code >= CMD_MEM && code < CMD_MGR) on = p->dos_memory == code - CMD_MEM;
    else if (code >= CMD_MGR && code < CMD_3D) on = p->dos_manager == code - CMD_MGR;
    else if (code >= CMD_3D && code < CMD_VIDEO) on = p->dos_3d == code - CMD_3D;
    else if (code >= CMD_VIDEO && code < CMD_SOUND2) on = p->dos_video == code - CMD_VIDEO;
    else if (code >= CMD_SOUND2 && code < CMD_END) on = p->dos_sound2 == code - CMD_SOUND2;
    return on ? UUI_MI_CHECKED : 0;
}

// View > Size: the program's scale from now on, and the window given back to it -- a maximized one
// restored first, the restore's proposal then answered with this size (on_resize).
static void choose_size(struct uapp *a, int scale) {
    g_w16_prefs.scale = scale;
    g_w16_q = scale == W16_SCALE_AUTO ? w16_prefs_auto_q() : w16_prefs_scale_q[scale];
    keep(W16K_SCALE, scale);
    mode_box();
    g.user_sized = 0;
    if (uapp_maximized(a)) {
        g.size_pending = 1;
        uapp_set_maximized(a, 0);
        return;
    }
    to_own_size(a);
}

// Machine > Speed, now: the thread takes it between milliseconds.
static void choose_speed(int k) {
    g_w16_prefs.dos_speed = k;
    keep(W16K_DOS_SPEED, k);
    w16_dos_speed_from(k);
    if (g.cpu_on) to_machine(IN_SPEED, g_w16_dos_speed, (int)g_w16_dos_cycles, 0, 0);
    fprintf(stderr, "w16: %s: speed %s\n", g.dos_path, w16_dos_speed_short[k]);
}

// View > Reduce flicker, and Auto's finding (POST_STEADY): On is kept, so the next start is steady from its
// first picture.
static void choose_steady(int k) {
    g_w16_prefs.dos_steady = k;
    keep(W16K_DOS_STEADY, k);
    if (g.cpu_on) to_machine(IN_STEADY, k, 0, 0, 0);
    menu_values();
    fprintf(stderr, "w16: %s: reduce flicker %s\n", g.dos_path, w16_prefs_word(W16K_DOS_STEADY, k));
}

// Machine > Translate code (JIT). Off at once: the thread drops the translated code between milliseconds and
// the program goes on interpreted. On at once only if this window started with it -- the sandbox gave up
// executable memory otherwise (w16.c's pledge, g_w16_jit_exec), which no later pledge gets back -- else when
// the window is opened again, the row saying so. Kept as the program's `jit`, as Speed is.
static void choose_jit(int on) {
    g_w16_prefs.jit = on;
    keep(W16K_JIT, on);
    g_w16_jit = on && g_w16_jit_exec;
    if (g.cpu_on) to_machine(IN_JIT, g_w16_jit, 0, 0, 0);
    menu_values();
    fprintf(stderr, "w16: %s: jit %s%s\n", g.dos_path, on ? "on" : "off", on && !g_w16_jit ? " when reopened" : "");
}

// Run again while it runs ends this run first -- asked, since what it had not saved is lost.
static void restart(struct uapp *a) {
    if (!running_now()) {                              // ended (its end may still be on its way): Run again's
        if (!g.cpu_on) run_again(a, 0);
        return;
    }
    set_locked(a, 0);
    stop_cpu();
    record_why("to run it again");
    fprintf(stderr, "w16: %s run again by the person (run %u)\n", g.dos_path, g.runs);
    run_again(a, 0);
}

static void restart_answered(void *ctx, int code) {
    if (code == 1) restart(ctx);
}

static void ask_restart(struct uapp *a) {
    if (!running_now()) {
        restart(a);
        return;
    }
    static char msg[200];
    snprintf(msg, sizeof msg, "%s is still running. Running it again ends it first, and anything it has not "
             "saved is lost.", g.kind == W16_DOS_PROMPT ? "The DOS prompt" : g.title);
    uui_ask(a, msg, "Run again", restart_answered, a);
}

// Help > Keys in this window: the window's own keys as keycaps (uui_shortcuts, the maintainer's K1).
static void show_keys(struct uapp *a) {
    static const struct uui_shortcut window[] = {
        { { "Alt", "Enter" }, "Full screen, and back" },
        { { "F10" }, "The menu bar, once the program has ended" },
        { { "Ctrl", "F11" }, "The frame rate and its graph, shown or hidden" },
    };
    static const struct uui_shortcut mouse[] = { { { "Ctrl", "F10" }, "Lock the mouse to the program, and let it go; kept for its next start" } };
    static const struct uui_shortcut drives[] = { { { "Ctrl", "F4" }, "Swap to the next disc" } };
    static const struct uui_shortcut snaps[] = {
        { { "Ctrl", "F5" }, "Take a snapshot of this moment" },
        { { "Ctrl", "F6" }, "Go back to a snapshot; the program waits" },
    };
    static const struct uui_shortcut_group groups[] = {
        { "WINDOW", window, 3 }, { "MOUSE", mouse, 1 }, { "DRIVES", drives, 1 }, { "SNAPSHOTS", snaps, 2 },
    };
    uui_shortcuts_open(a, &(struct uui_shortcuts_sheet){ "Keys in this window", groups, 4,
        "While a program runs every other key is the program's, Alt and F10 too: the menu bar takes the "
        "mouse only.", 0 });
}

// The Machine menu's lists for the next run: a list's first code, its length, the setting and its key.
static const struct { int cmd, n; int *pref; int key; } NEXT_RUN[] = {
    { CMD_SOUND, W16_DOS_SOUND_COUNT, &g_w16_prefs.dos_sound, W16K_DOS_SOUND },
    { CMD_SOUND2, W16_DOS_SOUND2_COUNT, &g_w16_prefs.dos_sound2, W16K_DOS_SOUND2 },
    { CMD_MEM, W16_DOS_MEM_COUNT, &g_w16_prefs.dos_memory, W16K_DOS_MEMORY },
    { CMD_MGR, W16_DOS_MGR_COUNT, &g_w16_prefs.dos_manager, W16K_DOS_MANAGER },
    { CMD_3D, W16_DOS_3D_COUNT, &g_w16_prefs.dos_3d, W16K_DOS_3D },
    { CMD_VIDEO, W16_DOS_VIDEO_COUNT, &g_w16_prefs.dos_video, W16K_DOS_VIDEO },
};

static void next_run_choose(int code) {
    for (unsigned i = 0; i < sizeof NEXT_RUN / sizeof NEXT_RUN[0]; i++)
        if (code >= NEXT_RUN[i].cmd && code < NEXT_RUN[i].cmd + NEXT_RUN[i].n) {
            *NEXT_RUN[i].pref = code - NEXT_RUN[i].cmd;
            keep(NEXT_RUN[i].key, *NEXT_RUN[i].pref);
        }
}

static void act(struct uapp *a, int code) {
    if (code < 0 || (item_flags(code) & UUI_MI_DISABLED)) return;
    const int fx_n = 1 + UCRT_PRESET_COUNT + has_custom();
    if (code == CMD_AGAIN || code == CMD_RERUN) ask_restart(a);
    else if (code == CMD_LOCK) person_lock(a, !g.locked);
    else if (code == CMD_CLOSE) close_window(a);
    else if (code == CMD_FULL) toggle_full(a);
    else if (code == CMD_KEYS) show_keys(a);
    else if (code == CMD_FPS) fps_toggle(a);
    else if (code == CMD_JIT) choose_jit(!g_w16_prefs.jit);
    else if (code == CMD_PICTURE) picture_use(a);
    else if (code == CMD_SNAP_TAKE) snap_take_ask(a);
    else if (code == CMD_SNAP_SHOW) snap_show(a, 1);
    else if (code == CMD_DISC_NEXT) disc_next(a);
    else if (code == CMD_MOUNT || (code >= CMD_FOLD && code < CMD_FOLD + FOLD_N * CMD_DRIVE_STEP)) fold_act(a, code);
    else if (code >= CMD_DRIVE && code < CMD_DRIVE + DRV_N * CMD_DRIVE_STEP) {
        struct drv *d = &g_drv[(code - CMD_DRIVE) / CMD_DRIVE_STEP];
        int op = (code - CMD_DRIVE) % CMD_DRIVE_STEP;
        if (op == DRIVE_CHANGE) disc_choose(a, d);
        else if (op == DRIVE_EJECT) disc_eject(a, d);
        else if (op >= DRIVE_PICK && op - DRIVE_PICK < d->nrecent) {
            char image[W16_PATH_MAX];                  // the list changes under the insert
            snprintf(image, sizeof image, "%s", d->recent[op - DRIVE_PICK]);
            disc_insert(a, d, image);
        }
    }
    else if (code >= CMD_SIZE && code < CMD_SIZE + W16_SCALE_COUNT) choose_size(a, code - CMD_SIZE);
    else if (code >= CMD_FX && code < CMD_FX + fx_n) w16_effect_choose((unsigned)(code - CMD_FX), g.kind != W16_DOS_PROMPT);
    else if (code >= CMD_FIT && code < CMD_FIT + W16_FIT_COUNT) {
        g_w16_prefs.dos_fit = code - CMD_FIT;
        keep(W16K_DOS_FIT, g_w16_prefs.dos_fit);
        place(uapp_width(a), uapp_height(a));
    } else if (code >= CMD_STEADY && code < CMD_STEADY + W16_STEADY_COUNT) choose_steady(code - CMD_STEADY);
    else if (code >= CMD_SPEED && code < CMD_SPEED + W16_DOS_SPEED_COUNT) choose_speed(code - CMD_SPEED);
    else next_run_choose(code);
    menu_values();
    uapp_redraw(a);
}

// F10 and the arrows: the menu's once the program has ended, or while a menu the mouse opened is up.
static void on_key(struct uapp *a, int key, unsigned mods) {
    if (mods & KEY_MOD_ALT) return;                    // Alt+Enter is on_phys_key's; no Alt is a menu key
    if (g.snap.open) return;                           // the overlay's keys are on_phys_key's
    if (g.full || (running_now() && !uui_menubar_is_open(&g.menu))) return;   // the program's
    int code;
    if (uui_menubar_key(&g.menu, key, &code)) {
        uapp_redraw(a);
        act(a, code);
    }
}

static void on_widget(struct uapp *a, int id, int reason) {
    if (id == ID_MENU) {
        if (reason == UUI_REASON_PRESS) {
            if (g.locked) uui_menubar_close(&g.menu);  // a locked pointer's press is the program's
            else g.menu_took = 1;
        }
        act(a, uui_menubar_take_code(&g.menu));
        pointer_shape(a);
        return;
    }
    if (id == ID_SNAPS) {                              // a cell clicked: chosen, its picture shown
        int i = uui_thumbstrip_take(&g.snap.strip);
        if (i >= 0) dos_snapui_select(&g.snap, i);
        uapp_redraw(a);
        return;
    }
    if (id != ID_OFFER) return;
    switch (uui_infobar_take(&g.offer)) {
    case 1: run_himem(a); break;
    case 3:
        g.offer_shut = 1;
        status();
        uapp_redraw(a);
        break;
    case 4: {
        static const struct uui_msgbox_button b[] = {
            { "Run with HIMEM only", 1, UUI_MSGBOX_RETURN }, { "Close", 0, UUI_MSGBOX_ESCAPE } };
        static char msg[600];
        char again[200];
        if (g.kind != W16_DOS_PROMPT)
            snprintf(again, sizeof again, "Run with HIMEM only starts it again without EMM386 and keeps that for "
                     "this program.");
        else if (g.rerun[0])
            snprintf(again, sizeof again, "Run with HIMEM only starts the DOS prompt again without EMM386, with its "
                     "drives, and runs %s again.", g.rerun);
        else
            snprintf(again, sizeof again, "Run with HIMEM only starts the DOS prompt again without EMM386, with its "
                     "drives.");
        snprintf(msg, sizeof msg, "%s\n\n%s Machine > Memory manager changes it back.",
                 g.refused == DOS16_REFUSED_WIN
                     ? "Windows in standard mode does not start while EMM386 is loaded: it needs VCPI, which "
                       "this EMM386 lacks."
                 : g.refused == DOS16_REFUSED_PE
                     ? "Some DOS games, like Ultima VII, refuse to start while EMM386 is loaded: they manage the "
                       "memory themselves.\n\nThis program tried to switch the processor itself, which EMM386 "
                       "does not allow."
                     : "Some DOS games, like Ultima VII, refuse to start while EMM386 is loaded: they manage the "
                       "memory themselves.\n\nThis program checked for EMM386 and quit.",
                 again);
        uui_msgbox_open(a, &(struct uui_msgbox){ "About HIMEM only", msg, UUI_MSGBOX_INFO, b, 2, 0 },
                        help_answered, a);
        break;
    }
    }
}

// Black round the fitted picture in the room (ax, ay, aw, ah), the picture, the effect over it.
static void draw_picture(struct ugfx_surface *s, int ax, int ay, int aw, int ah) {
    int x = g.view_x, y = g.view_y, w = g.view_w, h = g.view_h;
    ugfx_fill_rect(s, ax, ay, aw, y - ay, 0);
    ugfx_fill_rect(s, ax, y + h, aw, ay + ah - y - h, 0);
    ugfx_fill_rect(s, ax, y, x - ax, h, 0);
    ugfx_fill_rect(s, x + w, y, ax + aw - x - w, h, 0);
    if (g.shown_gfx && g.pic_w > 0) w16_scaler_show_to(&g.sc, s, x, y, g.px, g.pic_w, g.pic_h, w, h);
    else w16_scaler_show_to(&g.sc, s, x, y, g.px, DOS16_PIX_W, DOS16_PIX_H, w, h);
    // A scanline per the mode's own line: text's 400, a graphics mode's 200, 350 or 480.
    w16_fx_draw(&g.fx, s, x, y, w, h, g.shown_gfx && g.pic_h > 0 ? g.pic_h : DOS16_PIX_H,
                g_w16_prefs.effect, &g_w16_prefs.crt);
    if (g.fps_on) {
        static struct uui_fpsmeter m;                  // the main thread's copy, read under the lock
        pthread_mutex_lock(&g.lock);
        m = g.fps;
        pthread_mutex_unlock(&g.lock);
        int pad = ugfx_char_h() / 2;
        struct ugfx_clip saved;                        // a small window's picture may be smaller than the pill
        ugfx_clip_save(s, &saved);
        ugfx_clip_intersect(s, x, y, w, h);
        uui_fpsmeter_draw(s, &m, x + pad, y + pad);
        ugfx_clip_restore(s, &saved);
    }
}

static void on_draw(struct uapp *a, struct uapp_draw *dr) {
    struct ugfx_surface *s = uapp_surface(dr);
    if (g.full) {
        draw_picture(s, 0, 0, s->w, s->h);
        if (g.snap.open) dos_snapui_draw(&g.snap, s, g.shown_prog[0] ? g.shown_prog : g.named, running_now());
        // Near the top, clear of a game's status panel: the pill rises out of this box's bottom edge.
        uui_toast_draw(s, &g.hint, 0, 0, s->w, ugfx_char_h() * 5, mono_ns());
        if (!g.items[0].hidden) uui_statusbar_draw(s, &g.sb);   // ended: Run again and Close, on their bar
        return;
    }
    int mb = menu_h(), room = uapp_height(a) - bar_height() - mb;
    draw_picture(s, 0, mb, s->w, room > 0 ? room : 0);
    if (g.snap.open) dos_snapui_draw(&g.snap, s, g.shown_prog[0] ? g.shown_prog : g.named, running_now());
    // A snapshot's word, near the top of the picture as fullscreen's hint is.
    uui_toast_draw(s, &g.hint, 0, mb, s->w, ugfx_char_h() * 5, mono_ns());
    uui_statusbar_draw(s, &g.sb);
    uapp_log_layout(a, "w16-dos");                     // the strip's parts, for a test to click (desktop.layout_log)
    for (int k = 0; k < FOLD_N; k++)                   // what the Drives menu's rows say
        if (g_fold_seen_root[k][0]) uapp_logf_layout("w16-dos: layout drive %s\n", g_fold_row[k]);
    uapp_logf_layout("w16-dos: layout drive %s\n", g_drv[DRV_CD].row);
    uapp_logf_layout("w16-dos: layout drive %s\n", g_drv[DRV_FLOPPY].row);
    uapp_logf_layout("w16-dos: layout info %s\n", g.pane_info);   // the status bar's right half
    if (g.fps_on) {                                    // the frame-rate readout's figure, while it is shown
        pthread_mutex_lock(&g.lock);
        unsigned fps = g.fps.fps;
        pthread_mutex_unlock(&g.lock);
        uapp_logf_layout("w16-dos: layout fps %u\n", fps);
    }
}

int w16_dos_run(const char *path, const char *prog, const uint8_t *img, uint32_t size, const char *tail, int kind) {
    if (strlen(tail) > 125) {                          // PSP:80h counts the blank before it: 126 in all
        fprintf(stderr, "w16: a DOS program's command line holds 125 characters after its name\n");
        return 2;
    }
    int err = kind == W16_DOS_PROGRAM ? mz_open(img, size, &g.m) : 0;
    if (err < 0) {
        fprintf(stderr, "w16: %s: %s\n", path, mz_strerror(err));
        return 1;
    }
    g.kind = kind;
    g.img = img;
    g.path = path;
    g.prog = prog;
    g.size = size;
    g.tail = tail;
    if (w16_host_to_dos(prog, g.dos_path, sizeof g.dos_path) < 0) {
        const char *base = strrchr(prog, '/');
        snprintf(g.dos_path, sizeof g.dos_path, "C:\\%s", base ? base + 1 : prog);
    }
    for (char *p = g.dos_path; *p; p++) *p = (char)toupper((unsigned char)*p);
    // Titled for what was opened: QBasic's window for a .BAS file is the .BAS's.
    char named[W16_PATH_MAX * 2];
    const char *slash = strrchr(path, '/');
    snprintf(named, sizeof named, "%s", slash ? slash + 1 : path);
    for (char *p = named; *p; p++) *p = (char)toupper((unsigned char)*p);
    snprintf(g.named, sizeof g.named, "%s", kind == W16_DOS_PROMPT ? "DOS Prompt" : named);
    if (kind == W16_DOS_PROMPT) snprintf(g.title, sizeof g.title, "DOS Prompt");
    else snprintf(g.title, sizeof g.title, "%s - DOS", named);
    w16_sound_set_name(g.title);                       // the Volume panel's name for its stream

    ugfx_font_init();
    uui_statusbar_init(&g.sb);
    uui_button_set(&g.again, "Run again", ID_AGAIN);
    uui_button_set(&g.close, "Close", ID_CLOSE);
    g.again.outlined = g.close.outlined = 1;
    uui_button_set_default(&g.close, 1);
    g.items[0] = (struct uui_item)UUI_ITEM(button, g.again, "again", .id = ID_AGAIN, .hidden = 1);
    g.items[1] = (struct uui_item)UUI_ITEM(button, g.close, "close", .id = ID_CLOSE, .hidden = 1);
    uui_infobar_init(&g.offer, "tb-info", "", "Run with HIMEM only");
    g.offer.closable = g.offer.help = 1;
    g.items[2] = (struct uui_item)UUI_ITEM(infobar, g.offer, "offer", .id = ID_OFFER, .hidden = 1);
    disc_init();
    g.fps_on = g_w16_prefs.dos_fps;                   // every program's (hlpbroker's DEFAULT)
    menu_init();
    g.menu.item_flags = item_flags;
    g.items[3] = (struct uui_item)UUI_ITEM(menubar, g.menu, "menu", .id = ID_MENU);
    dos_snapui_init(&g.snap, ID_SNAP_RESTORE, ID_SNAP_DELETE, ID_SNAP_BACK);
    g.items[IT_SNAPS] = (struct uui_item)UUI_ITEM(thumbstrip, g.snap.strip, "snapshots", .id = ID_SNAPS,
                                           .hidden = 1);
    g.items[IT_SNAPS + 1] = (struct uui_item)UUI_ITEM(button, g.snap.restore, "snap-restore",
                                               .id = ID_SNAP_RESTORE, .hidden = 1);
    g.items[IT_SNAPS + 2] = (struct uui_item)UUI_ITEM(button, g.snap.del, "snap-delete", .id = ID_SNAP_DELETE,
                                               .hidden = 1);
    g.items[IT_SNAPS + 3] = (struct uui_item)UUI_ITEM(button, g.snap.back, "snap-back", .id = ID_SNAP_BACK,
                                               .hidden = 1);
    // Each program's snapshots in a folder of its own, named as its settings are (w16_prog_key()).
    char key[W16_PATH_MAX];
    w16_prog_key(path, key, sizeof key);
    int rn = snprintf(g.snap_rel, sizeof g.snap_rel, "win16/snapshots/%s", key);
    char *home = rn > 0 && rn < (int)sizeof g.snap_rel ? udatadir_home(g.snap_rel) : 0;
    if (home && strlen(home) < sizeof g.snap_dir) snprintf(g.snap_dir, sizeof g.snap_dir, "%s", home);
    else fprintf(stderr, "w16: %s: no folder for snapshots (its path is past %zu bytes)\n", path, sizeof g.snap_dir - 1);
    free(home);
    int mw = 0;
    uui_menubar_natural_size(&g.menu, &mw, 0);
    const char *app = strrchr(path, '/');
    static struct uapp_desc desc;
    desc = (struct uapp_desc){
        .title = g.title,
        .app_id = kind == W16_DOS_PROMPT ? "dosprompt" : app ? app + 1 : path,
        .on_size = on_size,
        .tick_ms = TICK_MS,
        .widgets = g.items,
        .widget_count = NITEMS,
        .on_open = on_open,
        .on_resize = on_resize,
        .on_tick = on_tick,
        .on_user = on_user,
        .on_action = on_action,
        .on_widget = on_widget,
        .on_close = on_close,
        .on_setting = on_setting,
        .on_draw = on_draw,
        .on_phys_key = on_phys_key,
        .on_key = on_key,
        .on_focus = on_focus,
        .on_motion = on_motion,
        .on_press = on_press,
        .on_release = on_release,
        .on_rel_motion = on_rel_motion,
        .on_wheel = on_wheel,
        .flags = UAPP_EVERY_RELEASE | UAPP_RESIZABLE,
        // A 320x200 picture at 1x under the menu bar's titles, and the status bar.
        .min_w = mw > ugfx_px(320) ? mw : ugfx_px(320),
        .min_h = uui_menubar_height(&g.menu) + ugfx_px(200) + bar_height(),
    };
    int r = uapp_run(&desc);
    stop_cpu();                                        // the compositor gone: nothing closed it first
    if (r) fprintf(stderr, "w16: no window server to show %s in\n", path);
    w16_scaler_free(&g.sc);
    w16_fx_free(&g.fx);
    dos_snapui_free(&g.snap);
    pthread_mutex_lock(&g.lock);
    int code = g.state == DOS16_ENDED ? g.exit_code : 1;
    pthread_mutex_unlock(&g.lock);
    return r ? r : code;
}
