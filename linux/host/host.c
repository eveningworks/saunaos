// saunaos-host -- the desktop's half of SaunaOS on Linux.
//
//     saunaos-host [--frames DIR] [--seconds N] PROGRAM [ARGUMENT...]
//
// Starts fontd, serves the window protocol (abi/win_proto.h) on the channel
// toywm serves on SaunaOS, runs PROGRAM (a SaunaOS path, "/bin/w16") and ends
// with its exit status. HEADLESS for now: a window's frames are kept in
// memory, and written to DIR as window-<n>.ppm when the program ends -- the
// smoke test's eyes. Putting them on the screen is stage 1
// (docs/design/linux-port-design.md).
//
// One program per host, so its windows are named by their slot alone.
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base/uchan.h"
#include "base/ugrow.h"
#include "base/uwmchan.h"
#include "font_shm.h"
#include "rt/sys.h"
#include "win_proto.h"

struct pane {
    int open, w, h, frames;
    int front, front_gen;       // the buffer on show, -1 none
    uint32_t front_seq;
    uint32_t *px;
    uint64_t period_ns, due_ns; // its repeating timer
    char title[WIN_TITLE_LEN];
};

static struct uchan_server g_srv;
static struct pane *g_pane;
static int g_panes, g_pane_cap;
static const char *g_frames_dir;

static struct pane *pane(uint32_t slot) {
    if (slot > 4096 || !UGROW(g_pane, g_pane_cap, (int)slot + 1)) return NULL;
    while (g_panes <= (int)slot) {
        memset(&g_pane[g_panes], 0, sizeof *g_pane);
        g_pane[g_panes++].front = -1;
    }
    return &g_pane[slot];
}

static void send(int conn, uint32_t window, uint32_t type, int a, int b, uint32_t mods) {
    struct win_event e;
    memset(&e, 0, sizeof e);
    e.type = type;
    e.window = window;
    e.a = a;
    e.b = b;
    e.mods = mods;
    uchan_server_send(&g_srv, conn, &e, sizeof e);
}

static void reply(int conn, int a) {
    struct wmchan_msg r;
    memset(&r, 0, sizeof r);
    r.a = a;
    uchan_server_reply(&g_srv, conn, &r, sizeof r);
}

static void create(int conn, uint32_t slot) {
    struct pane *p = pane(slot);
    if (!p) { reply(conn, -1); return; }
    p->open = 1;
    p->front = -1;
    reply(conn, (int)slot);
    send(conn, slot, WIN_EV_FOCUS, 1, 0, 0);
}

static void present(int conn, const struct wmchan_msg *m) {
    struct pane *p = pane(m->window);
    int buf = WIN_PRESENT_BUF(m->a), gen = (int)WIN_PRESENT_GEN(m->a);
    int w = WIN_PRESENT_W(m->b), h = WIN_PRESENT_H(m->b), pid = uchan_server_peer_pid(&g_srv, conn);
    if (!p || w <= 0 || h <= 0) return;
    size_t bytes = (size_t)w * (size_t)h * 4;
    char name[WIN_BUF_NAME_MAX];
    snprintf(name, sizeof name, WIN_BUF_NAME_FMT, pid, (int)m->window, buf);
    int fd = sys_shm_open_from(name, pid);
    void *src = fd >= 0 ? sys_mmap(0, bytes, SYS_PROT_READ, SYS_MAP_SHARED, fd, 0) : (void *)-1;
    if (fd >= 0) sys_close(fd);
    if (src == (void *)-1) {
        printf("host: window %u: %s did not map\n", (unsigned)m->window, name);
        return;
    }
    if (w != p->w || h != p->h || !p->px) {
        uint32_t *px = realloc(p->px, bytes);
        if (!px) { sys_munmap(src, bytes); return; }
        p->px = px;
        p->w = w;
        p->h = h;
    }
    memcpy(p->px, src, bytes);
    sys_munmap(src, bytes);
    p->frames++;
    // The buffer that WAS on show may be drawn into again.
    if (p->front >= 0 && p->front != buf)
        send(conn, m->window, WIN_EV_BUF_RELEASE, p->front, p->front_gen, p->front_seq);
    p->front = buf;
    p->front_gen = gen;
    p->front_seq = (uint32_t)m->c;
}

static void handle(int conn, const struct wmchan_msg *m) {
    struct pane *p;
    switch (m->type) {
    case WIN_REQ_CREATE:
    case WIN_REQ_DIALOG:  create(conn, m->window); break;
    case WIN_REQ_PRESENT: present(conn, m); break;
    case WIN_REQ_DESTROY:
        if ((p = pane(m->window))) { p->open = 0; p->period_ns = 0; p->front = -1; }
        break;
    case WIN_REQ_TITLE:
        if ((p = pane(m->window))) strlcpy(p->title, m->text, sizeof p->title);
        break;
    case WIN_REQ_TIMER:
        if ((p = pane(m->window))) {
            p->period_ns = m->a > 0 ? (uint64_t)m->a * 1000000ull : 0;
            p->due_ns = sys_monotonic_ns() + p->period_ns;
        }
        break;
    // Calls a client waits on and has its own path for when refused: a popup
    // is drawn in its window, a notice is not shown.
    case WIN_REQ_POPUP: case WIN_REQ_NOTICE: case WIN_REQ_NOTIFY: case WIN_REQ_CURSOR_IMAGE:
    case WIN_REQ_LAUNCH: case WIN_REQ_ACTIVATE: case WIN_REQ_WORK_AREA: case WIN_REQ_POINTER_LOCK:
    case WIN_REQ_ACTIVATION_TOKEN: case WIN_REQ_CLOSE_PID: case WIN_REQ_LEAVE: case WIN_REQ_SCREENSHOT:
        reply(conn, -1);
        break;
    default: break;      // hints, cursors, the widget map: nothing to do without a screen
    }
}

// Fires what is due, and answers how long until the next: at most `most` ms.
static int timers(int conn, int most) {
    uint64_t now = sys_monotonic_ns();
    for (int i = 0; i < g_panes; i++) {
        struct pane *p = &g_pane[i];
        if (!p->open || !p->period_ns) continue;
        if (now >= p->due_ns) {
            send(conn, (uint32_t)i, WIN_EV_TIMER, 0, 0, 0);
            p->due_ns = now + p->period_ns;
        }
        int left = (int)((p->due_ns - now + 999999) / 1000000);
        if (left < most) most = left;
    }
    return most < 1 ? 1 : most;
}

static void write_frames(void) {
    for (int i = 0; i < g_panes; i++) {
        const struct pane *p = &g_pane[i];
        if (!p->frames) continue;
        printf("host: window %d \"%s\" %dx%d, %d frames\n", i, p->title, p->w, p->h, p->frames);
        if (!g_frames_dir) continue;
        char path[1024];
        snprintf(path, sizeof path, "%s/window-%d.ppm", g_frames_dir, i);
        FILE *f = fopen(path, "w");
        if (!f) { printf("host: cannot write %s\n", path); continue; }
        fprintf(f, "P6\n%d %d\n255\n", p->w, p->h);
        for (long k = 0; k < (long)p->w * p->h; k++) {
            uint32_t c = p->px[k];
            uint8_t rgb[3] = { (uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c };
            fwrite(rgb, 1, 3, f);
        }
        fclose(f);
    }
}

// The fonts are published before the first program looks for them: a
// program sizes its window by one.
static int start_fonts(void) {
    char *argv[] = { (char *)"/bin/fontd", NULL };
    int pid = sys_spawn_argv(argv[0], argv);
    if (pid < 0) { printf("host: cannot start /bin/fontd: %s\n", sys_strerror(sys_errno())); return -1; }
    for (int i = 0; i < 500; i++) {
        int fd = sys_shm_open(FONT_BEACON_NAME, 0, 0), code;
        if (fd >= 0) {
            const struct font_beacon *b = sys_mmap(0, sizeof *b, SYS_PROT_READ, SYS_MAP_SHARED, fd, 0);
            sys_close(fd);
            int up = b != (void *)-1 && b->magic == FONT_BEACON_MAGIC && b->generation;
            if (b != (void *)-1) sys_munmap((void *)(uintptr_t)b, sizeof *b);
            if (up) return pid;
        }
        if (sys_waitpid_nohang(pid, &code) == pid) { printf("host: fontd ended (%d)\n", code); return -1; }
        sys_sleep_ms(10);
    }
    printf("host: fontd published nothing in 5 s\n");
    return pid;
}

static volatile int g_desktop;       // the one that serves, for watch()'s handler
static void pass_on(int sig) { if (g_desktop > 0) kill(g_desktop, sig); }

// THE DESKTOP RUNS AS A CHILD, so that its end is seen whatever ended it: the
// reap moves the session's change counter (linux/shim/proc.c), which is how its
// programs learn that their desktop has died and close. Started from a shell,
// nobody else would. Returns in the child alone.
static void watch(void) {
    int code = 1;
    g_desktop = sys_fork();
    if (g_desktop <= 0) return;      // the child -- or no fork, and it serves unwatched
    signal(SIGTERM, pass_on);
    signal(SIGHUP, pass_on);
    signal(SIGINT, SIG_IGN);         // a terminal's Ctrl-C reaches the child itself
    sys_waitpid(g_desktop, &code);
    exit(code);
}

int main(int argc, char **argv) {
    int at = 1;
    uint64_t limit_ns = 0;
    while (at + 1 < argc && !strncmp(argv[at], "--", 2)) {
        if (!strcmp(argv[at], "--frames")) g_frames_dir = argv[at + 1];
        else if (!strcmp(argv[at], "--seconds")) limit_ns = strtoull(argv[at + 1], NULL, 10) * 1000000000ull;
        else break;
        at += 2;
    }
    if (at >= argc || argv[at][0] != '/') {
        fprintf(stderr, "Usage: saunaos-host [--frames DIR] [--seconds N] PROGRAM [ARGUMENT...]\n"
                        "PROGRAM is a SaunaOS path, such as /bin/w16.\n");
        return 2;
    }
    watch();
    int other = sys_shm_open(WMCHAN_SERVICE, 0, 0);
    if (other >= 0) {
        sys_close(other);
        fprintf(stderr, "host: this SaunaOS root has a desktop running already\n");
        return 1;
    }
    if (uchan_server_open(&g_srv, WMCHAN_SERVICE) < 0) {
        fprintf(stderr, "host: cannot open the window channel\n");
        return 1;
    }
    int fontd = start_fonts();
    int pid = sys_spawn_argv(argv[at], argv + at), code = 1, conn = 0;
    if (pid < 0) {
        fprintf(stderr, "host: %s: %s\n", argv[at], sys_strerror(sys_errno()));
    } else {
        uint64_t end = limit_ns ? sys_monotonic_ns() + limit_ns : 0;
        int asked = 0;
        for (;;) {
            struct wmchan_msg m;
            int gone[8], c;
            uchan_server_scan(&g_srv, gone, 8);
            while ((c = uchan_server_recv(&g_srv, &m, sizeof m)) > 0) { conn = c; handle(c, &m); }
            if (sys_waitpid_nohang(pid, &code) == pid) break;
            if (end && sys_monotonic_ns() >= end) {
                // Asked to close, as a person would; then made to.
                if (asked++) sys_kill(pid, asked > 2 ? SIGKILL : SIGTERM);
                else for (int i = 0; i < g_panes; i++) if (g_pane[i].open) send(conn, (uint32_t)i, WIN_EV_CLOSE, 0, 0, 0);
                end = sys_monotonic_ns() + 3000000000ull;
            }
            uchan_server_wait(&g_srv, timers(conn, 100));
        }
        write_frames();
        printf("host: %s ended with %d%s\n", argv[at], code, asked > 1 ? " (it did not close when asked)" : "");
    }
    if (fontd > 0) { sys_kill(fontd, SIGTERM); sys_waitpid(fontd, NULL); }
    uchan_server_close(&g_srv);
    return code;
}
