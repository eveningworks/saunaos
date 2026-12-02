// dosapp16.c -- a DOS program's window (docs/design/dos-design.md): the text
// screen at w16's scale over a status bar saying whether the program runs
// and how it ended, with Run again and Close once it has -- a program that
// prints and exits at once stays readable (Windows 3.1's PIF "Close window
// on exit" unticked).
//
// The CPU runs on a thread of its own, in slices; after each it copies the
// screen out under the lock, and the window draws only those copies
// (uapp_post()'s rule: a worker never touches the window). The program has
// no keyboard yet (stage 1), so the window takes no input but its buttons.
#include "w16_internal.h"
#include "dos16.h"
#include "mz.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "ui/uapp.h"
#include "ui/ugfx.h"
#include "ui/uui_button.h"
#include "ui/uui_statusbar.h"
#include "ui/uui_widget.h"
#include "common/w16prefs.h"   // W16_PATH_MAX

#define SLICE 100000u            // instructions between screen copies: a millisecond or two interpreted
#define TICK_MS 16               // the window looks for a new copy, and the blink's phase, this often

enum { POST_ENDED = 1 };
enum { ID_AGAIN = 1, ID_CLOSE = 2 };

static struct {
    // Set before the thread starts, then read-only while it runs.
    struct dos16 d;
    const uint8_t *img;
    uint32_t size;
    struct mz_image m;
    char dos_path[W16_PATH_MAX * 2];
    const char *tail;
    struct uapp *a;
    pthread_t cpu;
    int cpu_on;
    unsigned runs;                // how many times it has started: Run again counts
    int quit;                     // set (atomically) to stop the thread between slices: the window is closing
    struct timespec t0;

    // The CPU thread's copies, under `lock`.
    pthread_mutex_t lock;
    struct dos16_screen shot;
    unsigned gen;
    enum dos16_state state;
    char stop[160];
    int exit_code;
    double secs;

    // The main thread's.
    unsigned shown_gen, shown_phase;
    uint32_t px[DOS16_PIX_W * DOS16_PIX_H];
    struct w16_scaler sc;
    struct uui_statusbar sb;
    char pane_state[200], pane_info[32];
    struct uui_button again, close;
    struct uui_item items[2];
    char title[48];
} g = { .lock = PTHREAD_MUTEX_INITIALIZER };

static double since(const struct timespec *t0) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)(t.tv_sec - t0->tv_sec) + (t.tv_nsec - t0->tv_nsec) / 1e9;
}

static void *cpu_main(void *arg) {
    (void)arg;
    static struct dos16_screen s;                     // the CPU thread's alone
    for (;;) {
        if (__atomic_load_n(&g.quit, __ATOMIC_ACQUIRE)) return 0;   // never posts to a window going away
        enum dos16_state st = dos16_run(&g.d, SLICE);
        dos16_snapshot(&g.d, &s);
        pthread_mutex_lock(&g.lock);
        if (memcmp(&s, &g.shot, sizeof s)) {
            g.shot = s;
            g.gen++;
        }
        if (st != DOS16_RUNNING) {
            g.state = st;
            g.exit_code = g.d.exit_code;
            snprintf(g.stop, sizeof g.stop, "%s", g.d.stop);
            g.secs = since(&g.t0);
        }
        pthread_mutex_unlock(&g.lock);
        if (st != DOS16_RUNNING) {
            uapp_post(g.a, POST_ENDED, 0);
            return 0;
        }
    }
}

// A fresh machine with the program loaded, and its thread started. 0, or -1 with g.stop saying why.
static int start(void) {
    if (dos16_init(&g.d) < 0) {
        snprintf(g.stop, sizeof g.stop, "no memory for the DOS machine");
        return -1;
    }
    if (dos16_load(&g.d, g.img, g.size, &g.m, g.dos_path, g.tail) < 0) {
        snprintf(g.stop, sizeof g.stop, "%s", g.d.stop);
        return -1;
    }
    pthread_mutex_lock(&g.lock);
    g.state = DOS16_RUNNING;
    g.stop[0] = 0;
    dos16_snapshot(&g.d, &g.shot);
    g.gen++;
    pthread_mutex_unlock(&g.lock);
    clock_gettime(CLOCK_MONOTONIC, &g.t0);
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
    if (g.cpu_on) {
        pthread_join(g.cpu, 0);
        g.cpu_on = 0;
    }
}

static int on_close(struct uapp *a) {
    (void)a;
    stop_cpu();
    return 1;
}

// The status bar's words and the buttons, from the state the thread left.
static void status(void) {
    pthread_mutex_lock(&g.lock);
    enum dos16_state st = g.state;
    if (st == DOS16_RUNNING) {
        snprintf(g.pane_state, sizeof g.pane_state, "Running");
        snprintf(g.pane_info, sizeof g.pane_info, "Text 80\xC3\x97" "25");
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
}

// The bar: the status bar's own height, or the buttons' with a margin when they are taller.
static int bar_height(void) {
    int bw, bh;
    uui_button_natural_size(&g.again, &bw, &bh);
    int h = uui_statusbar_height(&g.sb);
    return h > bh + ugfx_px(4) ? h : bh + ugfx_px(4);
}

static void place(int w, int h) {
    int bar = bar_height(), y = h - bar;
    int aw, ah, cw, chh;
    uui_button_natural_size(&g.again, &aw, &ah);
    uui_button_natural_size(&g.close, &cw, &chh);
    int gap = ugfx_px(6), right = w - ugfx_px(6);
    uui_button_set_geometry(&g.close, right - cw, y + (bar - chh) / 2, cw, chh);
    uui_button_set_geometry(&g.again, right - cw - gap - aw, y + (bar - ah) / 2, aw, ah);
    // The panes stop short of the buttons, so a long "Stopped: ..." never runs under them.
    uui_statusbar_set_geometry(&g.sb, 0, y, g.items[0].hidden ? w : right - cw - gap - aw - gap, bar);
}

static void on_size(int *w, int *h) {
    *w = w16_up(DOS16_PIX_W);
    *h = w16_up(DOS16_PIX_H) + bar_height();
}

static void on_open(struct uapp *a) {
    g.a = a;
    if (start() < 0) {
        pthread_mutex_lock(&g.lock);
        g.state = DOS16_STOPPED;
        pthread_mutex_unlock(&g.lock);
    }
    status();
    place(uapp_width(a), uapp_height(a));
}

static void on_resize(struct uapp *a, int w, int h) {
    (void)a;
    place(w, h);
}

// The blink's phase as the VGA has it at 70 frames a second: what vga16_render_text() reads of it.
static unsigned frame_now(void) { return (unsigned)(since(&g.t0) * 70.0); }

static int on_tick(struct uapp *a) {
    (void)a;
    unsigned frame = frame_now(), phase = frame & 24;
    pthread_mutex_lock(&g.lock);
    int ended = g.state != DOS16_RUNNING, fresh = g.gen != g.shown_gen;
    static struct dos16_screen s;                     // the main thread's alone
    s = g.shot;
    g.shown_gen = g.gen;
    pthread_mutex_unlock(&g.lock);
    if (!fresh && (phase == g.shown_phase || ended)) return 0;
    g.shown_phase = phase;
    vga16_render_text(&s, ended ? 0 : frame, g.px);   // an ended program's screen holds still
    return 1;
}

static int on_user(struct uapp *a, int code, int arg) {
    (void)arg;
    if (code != POST_ENDED) return 0;
    if (g.cpu_on) {
        pthread_join(g.cpu, 0);
        g.cpu_on = 0;
    }
    // Each end in the log, so dmesg says what a program did when the window is gone.
    pthread_mutex_lock(&g.lock);
    if (g.state == DOS16_ENDED) fprintf(stderr, "w16: %s ended, exit code %d (run %u)\n", g.dos_path, g.exit_code, g.runs);
    else fprintf(stderr, "w16: %s stopped: %s (run %u)\n", g.dos_path, g.stop, g.runs);
    pthread_mutex_unlock(&g.lock);
    status();
    place(uapp_width(a), uapp_height(a));
    g.shown_gen--;                                     // draw the last screen whatever the phase
    on_tick(a);
    return 1;
}

static void on_action(struct uapp *a, int code) {
    if (code == ID_CLOSE) {
        stop_cpu();
        uapp_quit(a, 0);
        return;
    }
    if (code != ID_AGAIN || g.cpu_on) return;
    if (start() < 0) {
        pthread_mutex_lock(&g.lock);
        g.state = DOS16_STOPPED;
        pthread_mutex_unlock(&g.lock);
    }
    status();
    place(uapp_width(a), uapp_height(a));
    uapp_redraw(a);
}

static void on_draw(struct uapp *a, struct uapp_draw *dr) {
    struct ugfx_surface *s = uapp_surface(dr);
    int room = uapp_height(a) - bar_height();
    ugfx_fill_rect(s, 0, 0, s->w, room > 0 ? room : 0, 0);     // black round the picture in a larger window
    w16_scaler_show(&g.sc, s, 0, 0, g.px, DOS16_PIX_W, DOS16_PIX_H);
    uui_statusbar_draw(s, &g.sb);
}

int w16_dos_run(const char *path, const uint8_t *img, uint32_t size, const char *tail) {
    if (strlen(tail) > 125) {                          // PSP:80h counts the blank before it: 126 in all
        fprintf(stderr, "w16: a DOS program's command line holds 125 characters after its name\n");
        return 2;
    }
    int err = mz_open(img, size, &g.m);
    if (err < 0) {
        fprintf(stderr, "w16: %s: %s\n", path, mz_strerror(err));
        return 1;
    }
    g.img = img;
    g.size = size;
    g.tail = tail;
    if (w16_host_to_dos(path, g.dos_path, sizeof g.dos_path) < 0) {
        const char *base = strrchr(path, '/');
        snprintf(g.dos_path, sizeof g.dos_path, "C:\\%s", base ? base + 1 : path);
    }
    for (char *p = g.dos_path; *p; p++) *p = (char)toupper((unsigned char)*p);
    const char *base = strrchr(g.dos_path, '\\');
    snprintf(g.title, sizeof g.title, "%s - DOS", base ? base + 1 : g.dos_path);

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
    const char *app = strrchr(path, '/');
    static struct uapp_desc desc;
    desc = (struct uapp_desc){
        .title = g.title,
        .app_id = app ? app + 1 : path,
        .on_size = on_size,
        .tick_ms = TICK_MS,
        .widgets = g.items,
        .widget_count = 2,
        .on_open = on_open,
        .on_resize = on_resize,
        .on_tick = on_tick,
        .on_user = on_user,
        .on_action = on_action,
        .on_close = on_close,
        .on_draw = on_draw,
    };
    int r = uapp_run(&desc);
    stop_cpu();                                        // the compositor gone: nothing closed it first
    if (r) fprintf(stderr, "w16: no window server to show %s in\n", path);
    w16_scaler_free(&g.sc);
    pthread_mutex_lock(&g.lock);
    int code = g.state == DOS16_ENDED ? g.exit_code : 1;
    pthread_mutex_unlock(&g.lock);
    return r ? r : code;
}
