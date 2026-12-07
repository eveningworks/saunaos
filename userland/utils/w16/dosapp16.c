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
// THE PROGRAM'S SETTINGS MAKE THE MACHINE: its sound card, extended memory and EMS (dos16_set_machine()),
// its speed (w16.c's run_dos()), its scale and how a fractional one is drawn (w16_scaler, g_w16_q and
// g_w16_method), and its screen effect over the picture (fx16.c, as a Windows program's client area
// has it). Each end of a program's run is its last-run record, with what it used (dos16_last_lines()).
//
// THE MOUSE IS SEAMLESS (the maintainer's pick): over the picture the
// desktop's pointer is the DOS mouse, hidden once a program uses it so only
// the DOS cursor shows. Ctrl+F10 locks the pointer for a game that steers by
// motion, and again lets go; so do losing the focus and the program's end.
#include "w16_internal.h"
#include "dos16.h"
#include "mz.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "input_keys.h"   // INPUT_KEY_F10: Ctrl+F10, the lock
#include "ui/uapp.h"
#include "ui/ugfx.h"
#include "ui/uui_toast.h"
#include "ui/uui_button.h"
#include "ui/uui_infobar.h"
#include "ui/uui_msgbox.h"
#include "ui/uui_caret.h"   // the cursor blinks at the desktop caret's pace
#include "ui/uui_statusbar.h"
#include "ui/uui_widget.h"
#include "common/w16prefs.h"   // W16_PATH_MAX
#include "base/unum.h"         // the colour count grouped as the locale groups it
#include "media/usnd.h"

#define SHOT_MS 10               // emulated milliseconds between screen copies
#define TICK_MS 16               // the window looks for a new copy, and the blink's phase, this often
#define BEHIND_MS 100            // further behind the wall clock than this, the lost time is let go
#define INQ 64

enum { POST_ENDED = 1 };
enum { IN_KEY, IN_AT, IN_MOVE, IN_BTN, IN_WHEEL };
enum { ID_AGAIN = 1, ID_CLOSE = 2, ID_OFFER = 3 };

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
    enum dos16_state state;
    char stop[160];
    int exit_code;
    double secs;

    // The main thread's.
    unsigned shown_gen, shown_phase;
    uint32_t px[DOS16_GFX_MAX];   // text's 720x400, or a graphics mode's pic_w x pic_h
    int shown_gfx, pic_w, pic_h;  // what px holds
    int box_w, box_h;             // the picture's size in the window (pic_box()); 0 before the first
    char mode_desc[48];           // the status bar's "VGA 320x200, 256 colours"
    struct w16_scaler sc;
    struct w16_fx fx;             // the screen effect over the picture, and where it last ran
    struct uui_statusbar sb;
    char pane_state[200], pane_info[48];
    struct uui_button again, close;
    // THE OFFER (Windows' Program Compatibility Assistant, as an info bar): a program that wants HIMEM
    // only (dos16_refused_emm()) ends with a strip over the last screen's bottom rows offering to run it
    // so. Over the picture, so the window keeps its size; x hides it. Nothing changes without the click.
    struct uui_infobar offer;
    int refused;                  // the thread's word at the end: 1 it looked for EMM386 and quit, 2 it switched the CPU
    int offer_shut;               // x: hidden until the next end
    int himem_note;               // this run was started by the offer: the bar says HIMEM only is kept
    struct uui_item items[3];
    char title[48];
    char shown_prog[9];           // the prompt's title names this program
    int held[16], nheld;          // the main thread's: keys down, released when the focus goes
    int focused;                  // only the focused window's cursor blinks
    int mouse_used;               // the shown snapshot's: a program uses the mouse, the pointer hidden
    unsigned shown_warps;         // the program's 04h moves the pointer has followed
    uint16_t mouse_at[2], mouse_span[2];   // where the DOS mouse is in its ranges, x and y
    int inside;                   // the desktop's pointer is over the picture
    int locked;                   // Ctrl+F10's pointer lock
    int f10_eaten;                // Ctrl+F10 went down: its F10's release is not the program's either
    // FULLSCREEN (Alt+Enter, the window menu): the picture fitted to the screen at (full_x, full_y),
    // full_w x full_h, on black, no bar. Kept per program; a fullscreen left because the program
    // ended is not the person's word, so not kept.
    int full, full_x, full_y, full_w, full_h;
    int mode_gfx, mode_w, mode_h; // the shown mode, which the fit is for
    int full_ended;               // leaving because the program ended
    int full_locked;              // the pointer lock fullscreen took for a mouse program, given back on leaving
    int enter_eaten;              // Alt+Enter went down: its Enter's release is not the program's either
    struct uui_toast hint;        // "Alt+Enter leaves full screen", from hint_ns for HINT_NS
    uint64_t hint_ns;
    unsigned btns;                // the buttons the machine was told are held
} g = { .lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER };

static void pointer_shape(struct uapp *a);
static void pointer_to_mouse(struct uapp *a);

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
// full speed is paced on a window"). A window that ended late and further behind than it began is cut
// by a quarter at least; one the machine spent mostly halted was waiting, not slow.
#define MAX_BUSY_NS 900000ull
#define PACE_MS 32
#define PACE_LATE_NS 20000000ull     // behind the wall clock by this much at a window's end: late
static struct { uint64_t busy_ns, cycles, idle, lag0_ns; unsigned ms; } g_pace;
static void max_pace(uint64_t busy_ns, uint32_t idle, uint64_t lag_ns) {
    if (!g_pace.ms) g_pace.lag0_ns = lag_ns;
    g_pace.busy_ns += busy_ns;
    g_pace.cycles += g.d.cycles;
    g_pace.idle += idle;
    if (++g_pace.ms < PACE_MS) return;
    uint64_t cyc = g.d.cycles, busy = g_pace.busy_ns < 10000 ? 10000 : g_pace.busy_ns;
    int waiting = g_pace.idle * 2 > g_pace.cycles;
    // Late only if it lost ground: a window already catching up from an earlier one is not cut again.
    int late = lag_ns > PACE_LATE_NS && lag_ns > g_pace.lag0_ns;
    memset(&g_pace, 0, sizeof g_pace);
    if (waiting && !late) return;
    uint64_t want = cyc * (PACE_MS * MAX_BUSY_NS) / busy;
    if (late && want > cyc * 3 / 4) want = cyc * 3 / 4;
    if (want > cyc * 3 / 2) want = cyc * 3 / 2;               // up by half a window at most
    if (want < cyc / 2) want = cyc / 2;
    if (want < DOS16_CYCLES_DEFAULT) want = DOS16_CYCLES_DEFAULT;
    if (want > DOS16_CYCLES_MAX) want = DOS16_CYCLES_MAX;
    g.d.cycles = (uint32_t)want;
}

static void *cpu_main(void *arg) {
    (void)arg;
    static struct dos16_screen s;                     // the CPU thread's alone
    uint64_t base = mono_ns();                        // the wall clock at emulated millisecond 0
    for (;;) {
        if (__atomic_load_n(&g.quit, __ATOMIC_ACQUIRE)) {           // never posts to a window going away
            w16_stats_close(&g.d.cpu);
            return 0;
        }
        pthread_mutex_lock(&g.lock);
        if (g.relayout && !g.d.keyb.chosen) keyb16_load(&g.d, g.layout);   // KEYB's choice outranks it
        g.relayout = 0;
        for (unsigned i = 0; i < g.nin; i++) {
            const struct in_ev *e = &g.in[i];
            if (e->kind == IN_KEY) dos16_key(&g.d, e->a, e->b);
            else if (e->kind == IN_AT) mouse16_at(&g.d, e->a, e->b, e->c, e->d);
            else if (e->kind == IN_MOVE) mouse16_move(&g.d, e->a, e->b);
            else if (e->kind == IN_WHEEL) mouse16_wheel(&g.d, e->a);
            else mouse16_buttons(&g.d, (unsigned)e->a);
        }
        g.nin = 0;
        pthread_mutex_unlock(&g.lock);
        uint32_t idle;
        uint64_t t_run = mono_ns();
        enum dos16_state st = dos16_run_ms(&g.d, &idle);
        uint64_t spent = mono_ns() - t_run;
        g_w16_stats_run_ns += spent;
        g_w16_stats_slow_ms += spent > 1000000;
        g_w16_stats_cycles += g.d.cycles;
        g_w16_stats_idle += idle;
        w16_stats_tick(&g.d.cpu);
        if (st == DOS16_RUNNING && g.d.audio.used) {
            w16_stats_enter(W16_STATS_SOUND);
            snd_feed(g.d.audio.frame);
            w16_stats_leave();
        }
        int shot = st != DOS16_RUNNING || g.d.ms % SHOT_MS == 0;
        // g.shot is written by this thread alone, so it is compared without the lock: up to 5 MB a
        // shot in a 32-bit SVGA mode the window thread need not wait behind.
        w16_stats_enter(W16_STATS_SCREEN);
        if (shot) dos16_snapshot(&g.d, &s);
        int changed = shot && !dos16_screen_same(&s, &g.shot);
        w16_stats_leave();
        pthread_mutex_lock(&g.lock);
        g_w16_stats_emulated_ms = g.d.ms;
        if (changed) {
            dos16_screen_copy(&g.shot, &s);
            g.gen++;
            g_w16_stats_pictures++;
        }
        if (st != DOS16_RUNNING) {
            g.state = st;
            g.exit_code = g.d.exit_code;
            g.refused = !dos16_refused_emm(&g.d) ? 0 : g.d.cpu.pe_refused ? 2 : 1;
            snprintf(g.stop, sizeof g.stop, "%s", g.d.stop);
            g.secs = since(&g.t0);
        }
        if (st != DOS16_RUNNING) {
            pthread_mutex_unlock(&g.lock);
            w16_stats_close(&g.d.cpu);
            snd_flush();
            uapp_post(g.a, POST_ENDED, 0);
            return 0;
        }
        // Keep to the wall clock: a millisecond ahead waits for it, and a machine idle for the whole
        // millisecond (waiting for a key) sleeps on to its next timer tick, or until a key comes.
        uint64_t now = mono_ns(), due = base + g.d.ms * 1000000ull;
        if (dos16_max_speed(&g.d)) max_pace(now - t_run, idle, now > due ? now - due : 0);
        else memset(&g_pace, 0, sizeof g_pace);   // a window starts afresh when full speed does
        if (now > due + BEHIND_MS * 1000000ull) base = now - g.d.ms * 1000000ull;   // too slow: let it go
        else if (!g.nin && !__atomic_load_n(&g.quit, __ATOMIC_ACQUIRE)) {
            if (idle == g.d.cycles) {                  // at most BEHIND_MS / 2, or waking would count as falling behind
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

// A fresh machine with the program loaded, and its thread started. 0, or -1 with g.stop saying why.
static int start(void) {
    w16_dos_start(g.path);                            // a run that changed folder leaves none behind
    if (dos16_init(&g.d) < 0) {
        snprintf(g.stop, sizeof g.stop, "no memory for the DOS machine");
        return -1;
    }
    memset(&g_pace, 0, sizeof g_pace);                 // a window is this run's own
    g.d.no_jit = !g_w16_jit;                          // a DPMI program's protected-mode code, translated
    g.d.jit_threshold = g_w16_jit_threshold;
    g.d.speed = g_w16_dos_speed;
    g.d.speed_cycles = g_w16_dos_cycles;
    _Static_assert((int)W16_SB16 == (int)DOS16_CARD_SB16 && (int)W16_SBPRO2 == (int)DOS16_CARD_SBPRO2 &&
                   (int)W16_SB2 == (int)DOS16_CARD_SB2 &&
                   (int)W16_ADLIB == (int)DOS16_CARD_ADLIB && (int)W16_SPEAKER == (int)DOS16_CARD_SPEAKER,
                   "the settings' cards are the machine's");
    int mem = g_w16_prefs.dos_memory >= 0 && g_w16_prefs.dos_memory < W16_DOS_MEM_COUNT ? g_w16_prefs.dos_memory : W16_MEM_16;
    _Static_assert((int)W16_MGR_EMM386 == (int)DOS16_EMM386 && (int)W16_MGR_NOEMS == (int)DOS16_NOEMS &&
                   (int)W16_MGR_HIMEM == (int)DOS16_HIMEM, "the settings' managers are the machine's");
    dos16_set_machine(&g.d, &(struct dos16_machine){ (uint8_t)g_w16_prefs.dos_sound, (uint8_t)g_w16_prefs.dos_manager,
                                                     w16_dos_mem_mb[mem] });
    keyb16_session(g.layout, sizeof g.layout);        // the thread is not running: the layout is ours to load
    keyb16_load(&g.d, g.layout);
    g.relayout = 0;
    if (dos16_boot_shell(&g.d, g.kind == W16_DOS_PROMPT ? 0 : g.dos_path, g.tail) < 0) {
        snprintf(g.stop, sizeof g.stop, "%s", g.d.stop);
        return -1;
    }
    pthread_mutex_lock(&g.lock);
    g.state = DOS16_RUNNING;
    g.stop[0] = 0;
    g.nin = 0;
    g.shown_warps = 0;
    g.btns = 0;
    dos16_snapshot(&g.d, &g.shot);
    g.gen++;
    pthread_mutex_unlock(&g.lock);
    clock_gettime(CLOCK_MONOTONIC, &g.t0);
    uui_caret_reset();
    if (pthread_create(&g.cpu, 0, cpu_main, 0) != 0) {
        snprintf(g.stop, sizeof g.stop, "cannot start the program's thread");
        return -1;
    }
    g.cpu_on = 1;
    g.runs++;
    return 0;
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
static void record(void) {
    if (g.kind == W16_DOS_PROMPT) return;
    char what[200], lines[1024];
    pthread_mutex_lock(&g.lock);
    if (g.state == DOS16_STOPPED) snprintf(what, sizeof what, "stopped %s", g.stop);
    else if (g.state == DOS16_RUNNING) snprintf(what, sizeof what, "stopped by closing its window");
    else snprintf(what, sizeof what, "ended");
    pthread_mutex_unlock(&g.lock);
    dos16_last_lines(&g.d, lines, sizeof lines);       // the thread has stopped: the machine is ours to read
    w16_record_last(what, 0, lines);
}

static int on_close(struct uapp *a) {
    (void)a;
    int running = g.cpu_on;
    stop_cpu();
    if (running) record();                             // closed while it ran: what it used so far
    return 1;
}

// The status bar's words and the buttons, from the state the thread left.
static void status(void) {
    pthread_mutex_lock(&g.lock);
    enum dos16_state st = g.state;
    if (st == DOS16_RUNNING && g.locked) {
        snprintf(g.pane_state, sizeof g.pane_state, "Mouse locked \xC2\xB7 Ctrl+F10 releases it");
        snprintf(g.pane_info, sizeof g.pane_info, "%s", g.mode_desc[0] ? g.mode_desc : "Text 80\xC3\x97" "25");
    } else if (st == DOS16_RUNNING) {
        snprintf(g.pane_state, sizeof g.pane_state, g.himem_note ? "Running \xC2\xB7 HIMEM only from now on" : "Running");
        snprintf(g.pane_info, sizeof g.pane_info, "%s", g.mode_desc[0] ? g.mode_desc : "Text 80\xC3\x97" "25");
    } else if (st == DOS16_ENDED) {
        snprintf(g.pane_state, sizeof g.pane_state, "Ended, exit code %d", g.exit_code);
        snprintf(g.pane_info, sizeof g.pane_info, "%.2f s", g.secs);
    } else {
        snprintf(g.pane_state, sizeof g.pane_state, "Stopped: %s", g.stop);
        g.pane_info[0] = 0;
    }
    pthread_mutex_unlock(&g.lock);
    g.sb.panes[0] = (struct uui_status_pane){ g.pane_state, 0 };
    g.sb.panes[1] = (struct uui_status_pane){ g.pane_info, g.pane_info[0] ? 12 : 1 };
    g.sb.count = 2;
    g.items[0].hidden = g.items[1].hidden = st == DOS16_RUNNING;
    g.items[2].hidden = st == DOS16_RUNNING || !g.refused || g.offer_shut || g.kind == W16_DOS_PROMPT;
    g.offer.text = g.refused == 2 ? "It switches the processor itself and needs HIMEM only."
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

static void place(int w, int h) {
    int bar = bar_height(), y = h - bar, bh = button_h();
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
}

// The picture's size on the screen, at w16's scale: text's 720x400; a VGA mode at 4:3 in one 640x480
// box, as a VGA monitor showed 320x200 and 640x350 alike (G3); and -- the maintainer's pick, V1 -- a
// mode larger than that box, an SVGA one, at its own size, its pixels square, shrunk to fit the screen.
static void pic_box(int gfx, int w, int h, int *bw, int *bh) {
    if (!gfx) w = DOS16_PIX_W, h = DOS16_PIX_H;
    else if (w <= DOS16_GFX_W && h <= DOS16_GFX_H) w = DOS16_GFX_W, h = DOS16_GFX_H;
    *bw = w16_up(w);
    *bh = w16_up(h);
    struct query_display q;
    if (!gfx || sys_query_record(QUERY_DISPLAY, 0, &q, sizeof q) < (int)sizeof q || !q.width || !q.height) return;
    // Room for the frame, the title bar (~26), the status bar and the taskbar (~48): the work area is the
    // WM's alone to know, so this is a margin, not a measurement.
    int room_w = (int)q.width - ugfx_px(16), room_h = (int)q.height - bar_height() - ugfx_px(80);
    if (room_w <= 0 || room_h <= 0 || (*bw <= room_w && *bh <= room_h)) return;
    if ((int64_t)*bw * room_h > (int64_t)*bh * room_w) {
        *bh = (int)((int64_t)*bh * room_w / *bw);
        *bw = room_w;
    } else {
        *bw = (int)((int64_t)*bw * room_h / *bh);
        *bh = room_h;
    }
}

static int win_w(void) {
    if (!g.box_w) pic_box(0, 0, 0, &g.box_w, &g.box_h);
    return g.box_w;
}
static int win_h(void) {
    if (!g.box_w) pic_box(0, 0, 0, &g.box_w, &g.box_h);
    return g.box_h;
}

// Where the picture is in the window: its own box at 0, 0, or fullscreen's fit.
static int pic_x(void) { return g.full ? g.full_x : 0; }
static int pic_y(void) { return g.full ? g.full_y : 0; }
static int pic_w(void) { return g.full ? g.full_w : win_w(); }
static int pic_h(void) { return g.full ? g.full_h : win_h(); }

// Fullscreen's picture on an sw x sh screen: the window's box (text's 720x400, VGA's 4:3, an SVGA
// mode's own) as large as fits, or -- W16_FIT_WHOLE -- its lines a whole number of the screen's each,
// the width at the box's shape. A screen too small for one of each line fits instead.
static void full_fit(int sw, int sh) {
    int bw = DOS16_PIX_W, bh = DOS16_PIX_H, lines = DOS16_PIX_H;
    if (g.mode_gfx && g.mode_w > 0 && g.mode_h > 0) {
        int big = g.mode_w > DOS16_GFX_W || g.mode_h > DOS16_GFX_H;
        bw = big ? g.mode_w : DOS16_GFX_W;
        bh = big ? g.mode_h : DOS16_GFX_H;
        lines = g.mode_h;
    }
    int w = sw, h = (int)((int64_t)bh * sw / bw);
    if (h > sh) {
        h = sh;
        w = (int)((int64_t)bw * sh / bh);
    }
    if (g_w16_prefs.dos_fit == W16_FIT_WHOLE && h >= lines) {
        h = h / lines * lines;
        w = (int)((int64_t)bw * h / bh);
    }
    g.full_w = w > 0 ? w : 1;
    g.full_h = h > 0 ? h : 1;
    g.full_x = (sw - g.full_w) / 2;
    g.full_y = (sh - g.full_h) / 2;
}

// The window's own size: what it goes back to from fullscreen too.
static void on_size(int *w, int *h) {
    *w = win_w();
    *h = win_h() + bar_height();
}

#define HINT_NS 3000000000ull
static void set_locked(struct uapp *a, int on);

// Into or out of fullscreen, however it came (Alt+Enter, the window menu): the hint, a mouse
// program's pointer lock, and -- unless the program's end did it -- the choice kept for its next start.
static void full_changed(struct uapp *a, int on) {
    g.full = on;
    if (on) {
        if (g.mouse_used && g.focused && !g.locked) set_locked(a, 1);
        g.full_locked = g.locked;
        g.hint_ns = mono_ns();
        uui_toast_show(&g.hint, g.locked ? "Alt+Enter leaves full screen \xC2\xB7 Ctrl+F10 frees the mouse"
                                         : "Alt+Enter leaves full screen", 0, 0);
    } else {
        uui_toast_hide(&g.hint);
        if (g.full_locked && g.locked) set_locked(a, 0);
        g.full_locked = 0;
    }
    pthread_mutex_lock(&g.lock);
    int running = g.cpu_on && g.state == DOS16_RUNNING;
    pthread_mutex_unlock(&g.lock);
    // Kept only for a running program: an ended one's window put fullscreen says nothing of its next start.
    if (running && !g.full_ended && g.kind != W16_DOS_PROMPT && on != g_w16_prefs.dos_fullscreen) {
        g_w16_prefs.dos_fullscreen = on;
        // The sandbox keeps this process from its settings: hlpbroker saves them, for this program only.
        char line[16];
        int n = snprintf(line, sizeof line, "FULLSCREEN\t%d\n", on);
        if (g_w16_help_fd < 0 || write(g_w16_help_fd, line, (size_t)n) < 0)
            fprintf(stderr, "w16: could not keep fullscreen for the next start\n");
    }
    g.full_ended = 0;
    uapp_redraw(a);
}

// Alt+Enter. Ended here, the proposal that answers is declined (a fixed window), so the window's own
// size comes back now; entered, on_resize hears it with the screen's size.
static void toggle_full(struct uapp *a) {
    int on = !uapp_fullscreen(a);                      // the last asked: a second press before the answer counts
    uapp_set_fullscreen(a, on);
    if (on) return;
    if (g.full) full_changed(a, 0);
    uapp_resize(a, win_w(), win_h() + bar_height());
    place(uapp_width(a), uapp_height(a));
}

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
    // Asked before the first frame, which then waits for the screen's size: it opens fullscreen.
    if (g_w16_prefs.dos_fullscreen && g.kind != W16_DOS_PROMPT) uapp_set_fullscreen(a, 1);
}

static void on_resize(struct uapp *a, int w, int h) {
    int full = uapp_fullscreen(a);
    if (full) full_fit(w, h);
    if (full != g.full) full_changed(a, full);
    place(w, h);
}

// Blinking text's phase as the VGA has it at 70 frames a second: what vga16_render_text() reads of it.
static unsigned frame_now(void) { return (unsigned)(since(&g.t0) * 70.0); }

// The cursor lit: the desktop caret's pace and setting (Windows' console follows the system caret's
// blink time; the VGA's own 16 frames read as a flicker), lit from each key, and -- the maintainer's
// pick -- never stopping while focused, as a DOS program may wait at its prompt for as long as it
// likes. Solid while another window has the focus, so a background prompt sits still.
static int cursor_lit(void) { return !g.focused || uui_caret_lit_endless(); }

static int on_tick(struct uapp *a) {
    unsigned frame = frame_now();
    int lit = cursor_lit();
    unsigned phase = (frame & 16) | (unsigned)lit;
    pthread_mutex_lock(&g.lock);
    int ended = g.state != DOS16_RUNNING, fresh = g.gen != g.shown_gen;
    static struct dos16_screen s;                     // the main thread's alone: the last shot taken
    if (fresh) dos16_screen_copy(&s, &g.shot);
    g.shown_gen = g.gen;
    pthread_mutex_unlock(&g.lock);
    if (s.mouse_used != g.mouse_used) {               // a program took the mouse up, or ended: the pointer's shape
        g.mouse_used = s.mouse_used;
        if (g.full && g.mouse_used && g.focused && !g.locked && !ended) {   // fullscreen's lock, as on entering
            set_locked(a, 1);
            g.full_locked = g.locked;
        }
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
    if (strcmp(desc, g.mode_desc)) {                 // a mode set: the bar says so, and a new picture box resizes
        snprintf(g.mode_desc, sizeof g.mode_desc, "%s", desc);
        g.shown_gfx = s.gfx != 0;
        g.mode_gfx = g.shown_gfx;
        g.mode_w = (int)s.w;
        g.mode_h = (int)s.h;
        int bw, bh;
        pic_box(g.shown_gfx, s.w, s.h, &bw, &bh);
        if (bw != win_w() || bh != win_h()) {
            g.box_w = bw;
            g.box_h = bh;
            if (!g.full) uapp_resize(a, bw, bh + bar_height());   // fullscreen: the size it goes back to
        }
        if (g.full) full_fit(uapp_width(a), uapp_height(a));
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
    uapp_set_cursor(a, running && (g.locked || (g.inside && g.mouse_used)) ? WIN_CURSOR_NONE : WIN_CURSOR_DEFAULT);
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
    if (!g.locked && g.cpu_on && (g.inside || (held && g.btns)))   // a drag out of the picture keeps going
        to_machine(IN_AT, x, y, pic_w(), pic_h());
    pointer_shape(a);
}

static void on_rel_motion(struct uapp *a, int dx, int dy) {
    (void)a;
    if (g.locked && g.cpu_on) to_machine(IN_MOVE, dx, dy, 0, 0);
}

// The wheel over the picture, or anywhere while locked; the WheelAPI counts toward the user up.
static void on_wheel(struct uapp *a, int notches) {
    (void)a;
    if (g.cpu_on && (g.locked || g.inside)) to_machine(IN_WHEEL, -notches, 0, 0, 0);
}

static void on_press(struct uapp *a, int x, int y, unsigned buttons) {
    (void)a;
    x -= pic_x();
    y -= pic_y();
    if (!g.locked && (x < 0 || y < 0 || x >= pic_w() || y >= pic_h())) return;   // the status bar's, or the margin's
    buttons_to_machine(g.btns | (buttons & 7));
}

static void on_release(struct uapp *a, int x, int y, unsigned buttons) {
    (void)a; (void)x; (void)y;
    buttons_to_machine(WIN_MOUSE_BUTTONS(buttons));
}

static void on_phys_key(struct uapp *a, int code, int down, unsigned mods) {
    if (code == INPUT_KEY_F10 && (down ? (mods & KEY_MOD_CTRL) != 0 : g.f10_eaten)) {   // the lock's key
        if (down) set_locked(a, !g.locked);
        if (down && g.full) g.full_locked = g.locked;   // given back on leaving, as fullscreen's own
        g.f10_eaten = down;
        return;
    }
    // Alt+Enter: fullscreen, as Windows' DOS box and DOSBox take it; the program hears neither Enter.
    int i = 0;
    while (i < g.nheld && g.held[i] != code) i++;
    // An Enter already held is the program's, its repeats and release too, Alt or not.
    if ((code == INPUT_KEY_ENTER || code == INPUT_KEY_KPENTER)
        && (down ? (mods & KEY_MOD_ALT) && i == g.nheld : g.enter_eaten)) {
        if (down && !g.enter_eaten) toggle_full(a);
        g.enter_eaten = down;
        return;
    }
    if (down && i == g.nheld && g.nheld < (int)(sizeof g.held / sizeof g.held[0])) g.held[g.nheld++] = code;
    if (down) uui_caret_reset();                       // typing: the cursor lit, its blink afresh
    if (!down && i < g.nheld) g.held[i] = g.held[--g.nheld];
    if (g.cpu_on) key_to_machine(code, down);
}

static void on_focus(struct uapp *a, int focused) {
    g.focused = focused;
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

static int on_user(struct uapp *a, int code, int arg) {
    (void)arg;
    if (code != POST_ENDED) return 0;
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
    g.refused = g.offer_shut = 0;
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

static void on_action(struct uapp *a, int code) {
    if (code == ID_CLOSE) {
        int running = g.cpu_on;
        stop_cpu();
        if (running) record();
        uapp_quit(a, 0);
        return;
    }
    if (code == ID_AGAIN) run_again(a, 0);
}

// The offer taken: HIMEM only for this program from now on -- kept by hlpbroker, since the sandbox keeps
// this process from its settings -- and the program run again under it.
static void run_himem(struct uapp *a) {
    if (g.cpu_on) return;
    g_w16_prefs.dos_manager = W16_MGR_HIMEM;
    int kept = g_w16_help_fd >= 0 && write(g_w16_help_fd, "HIMEM\n", 6) == 6;
    if (!kept) fprintf(stderr, "w16: could not keep HIMEM only for the next start\n");
    fprintf(stderr, "w16: %s: memory manager HIMEM only\n", g.dos_path);
    run_again(a, kept);                                // the bar says "from now on" only when it is
}

static void help_answered(void *ctx, int code) {
    if (code == 1) run_himem(ctx);
}

static void on_widget(struct uapp *a, int id, int reason) {
    (void)reason;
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
        static char msg[400];
        snprintf(msg, sizeof msg,
                 "Some DOS games, like Ultima VII, refuse to start while EMM386 is loaded: they manage the "
                 "memory themselves.\n\n%s Run with HIMEM only starts it again without EMM386 and keeps that "
                 "for this program. Retro Launcher's Memory manager row changes it back.",
                 g.refused == 2 ? "This program tried to switch the processor itself, which EMM386 does not allow."
                                : "This program checked for EMM386 and quit.");
        uui_msgbox_open(a, &(struct uui_msgbox){ "About HIMEM only", msg, UUI_MSGBOX_INFO, b, 2, 0 },
                        help_answered, a);
        break;
    }
    }
}

// Fullscreen: black round the fitted picture, the picture, the effect over it, the hint.
static void draw_full(struct ugfx_surface *s) {
    int x = g.full_x, y = g.full_y, w = g.full_w, h = g.full_h;
    ugfx_fill_rect(s, 0, 0, s->w, y, 0);
    ugfx_fill_rect(s, 0, y + h, s->w, s->h - y - h, 0);
    ugfx_fill_rect(s, 0, y, x, h, 0);
    ugfx_fill_rect(s, x + w, y, s->w - x - w, h, 0);
    if (g.shown_gfx && g.pic_w > 0) w16_scaler_show_to(&g.sc, s, x, y, g.px, g.pic_w, g.pic_h, w, h);
    else w16_scaler_show_to(&g.sc, s, x, y, g.px, DOS16_PIX_W, DOS16_PIX_H, w, h);
    w16_fx_draw(&g.fx, s, x, y, w, h, g.shown_gfx && g.pic_h > 0 ? g.pic_h : DOS16_PIX_H,
                g_w16_prefs.effect, &g_w16_prefs.crt);
    // Near the top, clear of a game's status panel: the pill rises out of this box's bottom edge.
    uui_toast_draw(s, &g.hint, 0, 0, s->w, ugfx_char_h() * 5, mono_ns());
    if (!g.items[0].hidden) uui_statusbar_draw(s, &g.sb);   // ended: Run again and Close, on their bar
}

static void on_draw(struct uapp *a, struct uapp_draw *dr) {
    struct ugfx_surface *s = uapp_surface(dr);
    if (g.full) {
        draw_full(s);
        return;
    }
    int room = uapp_height(a) - bar_height();
    ugfx_fill_rect(s, 0, 0, s->w, room > 0 ? room : 0, 0);     // black round the picture in a larger window
    if (g.shown_gfx && g.pic_w > 0) w16_scaler_show_to(&g.sc, s, 0, 0, g.px, g.pic_w, g.pic_h, pic_w(), pic_h());
    else w16_scaler_show(&g.sc, s, 0, 0, g.px, DOS16_PIX_W, DOS16_PIX_H);
    // A scanline per the mode's own line: text's 400, a graphics mode's 200, 350 or 480.
    w16_fx_draw(&g.fx, s, 0, 0, pic_w(), pic_h(), g.shown_gfx && g.pic_h > 0 ? g.pic_h : DOS16_PIX_H,
                g_w16_prefs.effect, &g_w16_prefs.crt);
    uui_statusbar_draw(s, &g.sb);
    uapp_log_layout(a, "w16-dos");                     // the strip's parts, for a test to click (desktop.layout_log)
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
    if (kind == W16_DOS_PROMPT) snprintf(g.title, sizeof g.title, "DOS Prompt");
    else snprintf(g.title, sizeof g.title, "%s - DOS", named);
    w16_sound_set_name(g.title);                       // the Volume panel's name for its stream

    ugfx_font_init();
    uui_statusbar_init(&g.sb);
    uui_button_init(&g.again, 0, 0, 0, 0, "Run again", UUI_COLOR_UNSET, UUI_COLOR_UNSET, ID_AGAIN);
    uui_button_init(&g.close, 0, 0, 0, 0, "Close", UUI_COLOR_UNSET, UUI_COLOR_UNSET, ID_CLOSE);
    g.again.outlined = g.close.outlined = 1;
    uui_button_set_default(&g.close, 1);
    g.items[0] = (struct uui_item){ .ops = &uui_button_ops, .widget = &g.again, .id = ID_AGAIN, .hidden = 1,
                                    .name = "again" };
    g.items[1] = (struct uui_item){ .ops = &uui_button_ops, .widget = &g.close, .id = ID_CLOSE, .hidden = 1,
                                    .name = "close" };
    uui_infobar_init(&g.offer, "tb-info", "", "Run with HIMEM only");
    g.offer.closable = g.offer.help = 1;
    g.items[2] = (struct uui_item){ .ops = &uui_infobar_ops, .widget = &g.offer, .id = ID_OFFER, .hidden = 1,
                                    .name = "offer" };
    const char *app = strrchr(path, '/');
    static struct uapp_desc desc;
    desc = (struct uapp_desc){
        .title = g.title,
        .app_id = kind == W16_DOS_PROMPT ? "dosprompt" : app ? app + 1 : path,
        .on_size = on_size,
        .tick_ms = TICK_MS,
        .widgets = g.items,
        .widget_count = 3,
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
        .on_focus = on_focus,
        .on_motion = on_motion,
        .on_press = on_press,
        .on_release = on_release,
        .on_rel_motion = on_rel_motion,
        .on_wheel = on_wheel,
        .flags = UAPP_EVERY_RELEASE | UAPP_FULLSCREEN,   // the window menu offers Fullscreen too
    };
    int r = uapp_run(&desc);
    stop_cpu();                                        // the compositor gone: nothing closed it first
    if (r) fprintf(stderr, "w16: no window server to show %s in\n", path);
    w16_scaler_free(&g.sc);
    w16_fx_free(&g.fx);
    pthread_mutex_lock(&g.lock);
    int code = g.state == DOS16_ENDED ? g.exit_code : 1;
    pthread_mutex_unlock(&g.lock);
    return r ? r : code;
}
