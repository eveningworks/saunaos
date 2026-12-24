// A full-screen terminal program's screen and keys -- uscreen.h. Moved
// out of the pager when `top` wanted the same raw mode, alternate screen
// and resize handling: two copies would be two ideas of when a terminal
// is put back.
//
// WHY NOT /dev/tty: Unix opens it because the fd-1 fallback is
// unreliable THERE -- a process can be backgrounded away from its
// terminal. Neither case applies here: if fd 1 is not a terminal the
// output is going to a file, and the program writes plainly.
#include "base/uscreen.h"
#include "rt/sys.h"
#include <keyboard.h>  // KEY_*
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int uscreen_term(int *rows, int *cols) {
    int r = 0, c = 0;
    int fd = sys_isatty(0) ? 0 : (sys_isatty(1) ? 1 : -1);
    struct tty_winsize ws;
    if (fd >= 0 && sys_tcgetwinsz(fd, &ws) == 0 && ws.rows > 1 && ws.cols > 1) {
        r = ws.rows;
        c = ws.cols;
    } else if (fd >= 0) {
        c = 80;
        r = sys_console_size(&c);
    }
    if (r < 4) r = 24;
    if (c < 8) c = 80;
    if (rows) *rows = r;
    if (cols) *cols = c;
    return fd;
}

// **THE WINDOW CHANGED SIZE.** The handler only says so -- it may not
// print or touch the state the program's loop is halfway through. One
// flag per process, as there is one SIGWINCH.
static volatile int g_resized;

static void on_sigwinch(int sig) { (void)sig; g_resized = 1; }

static volatile int g_quit;
static const int QUIT_SIGS[3] = { SIGINT, SIGTERM, SIGHUP };

static void on_quit(int sig) { (void)sig; g_quit = 1; }
int uscreen_quitting(void) { return g_quit; }

static void put(const char *s) { write(1, s, strlen(s)); }

// THE TERMIOS2 PAIR THROUGH sys_call(), which every program exports: rt's
// sys_tcgetattr2() would be missing from a program built before it
// (tools/build/lib_exe_symbols.txt).
static int tc2_get(int fd, struct tty_termios2 *t) {
    return sys_call(SYS_TCGETATTR2, (uint64_t)(int64_t)fd, (uint64_t)(uintptr_t)t, 0) < 0 ? -1 : 0;
}

static int tc2_set(int fd, const struct tty_termios2 *t) {
    return sys_call(SYS_TCSETATTR2, (uint64_t)(int64_t)fd, (uint64_t)(uintptr_t)t, 0) < 0 ? -1 : 0;
}

int uscreen_open(struct uscreen *s) {
    memset(s, 0, sizeof *s);
    s->fd = uscreen_term(&s->rows, &s->cols);
    if (s->fd < 0) return -1;
    s->vtime = -1;   // the timing has not been set by this module
    s->restore = tc2_get(s->fd, &s->saved) == 0;
    if (s->restore) sys_tty_raw(s->fd);

    // **NO SA_RESTART, AND THAT IS THE POINT.** With it the kernel
    // rewinds the interrupted read and the loop never learns anything
    // happened; the interruption IS the message. `sys_signal()` would set
    // the flag, so the action is installed by hand.
    struct k_sigaction winch = {
        .handler  = (uint64_t)(uintptr_t)on_sigwinch,
        .restorer = (uint64_t)(uintptr_t)__sigrestore,
        .flags    = 0,
    };
    g_resized = 0;
    s->had_winch = sys_sigaction(SIGWINCH, &winch, &s->winch_saved) == 0;
    g_quit = 0;
    for (int i = 0; i < 3; i++) {
        struct k_sigaction q = winch;
        q.handler = (uint64_t)(uintptr_t)on_quit;
        s->had_quit[i] = sys_sigaction(QUIT_SIGS[i], &q, &s->quit_saved[i]) == 0;
    }
    // THE ALTERNATE SCREEN, so quitting leaves the terminal as it was
    // found, and no cursor blinking wherever the last frame ended. A
    // terminal without either swallows the sequence.
    put("\x1b[?1049h\x1b[?25l");
    return 0;
}

void uscreen_close(struct uscreen *s) {
    if (s->fd < 0) return;
    // The screen first, then the mode: leaving raw mode while still on
    // the alternate screen would show the shell's echo on a screen about
    // to be thrown away.
    put("\x1b[?25h\x1b[?1049l");
    if (s->had_winch) sys_sigaction(SIGWINCH, &s->winch_saved, 0);
    for (int i = 0; i < 3; i++)
        if (s->had_quit[i]) sys_sigaction(QUIT_SIGS[i], &s->quit_saved[i], 0);
    if (s->restore) tc2_set(s->fd, &s->saved);
    free(s->frame);
    s->frame = 0;
    s->len = s->cap = 0;
    s->fd = -1;
}

int uscreen_resized(struct uscreen *s) {
    if (!g_resized) return 0;
    g_resized = 0;
    uscreen_term(&s->rows, &s->cols);
    return 1;
}

// MIN and TIME for the wait asked: MIN 1 to wait for a key, MIN 0 with
// TIME in tenths otherwise. Set only when it changes -- a program
// refreshing every second would otherwise pay a call per refresh.
static void set_wait(struct uscreen *s, int timeout_ms) {
    int vtime = timeout_ms < 0 ? -2 : (timeout_ms + 99) / 100;
    if (vtime > 255) vtime = 255;
    if (vtime == s->vtime) return;
    struct tty_termios2 t;
    if (tc2_get(s->fd, &t) < 0) return;
    t.vmin = vtime == -2 ? 1 : 0;
    t.vtime = vtime == -2 ? 0 : (uint8_t)vtime;
    if (tc2_set(s->fd, &t) == 0) s->vtime = vtime;
}

// A lone ESC waits for the byte after it (termkey.h); this long without
// one, it is the Esc key -- curses' ESCDELAY, shorter, as no line here
// is slow enough to split a sequence for that long.
#define ESC_WAIT_MS 100

static int lone_esc(const struct termkey_state *k) {
    int n = 0;
    const char *p = termkey_pending(k, &n);
    return n == 1 && p && p[0] == 0x1b;
}

int uscreen_key(struct uscreen *s, int timeout_ms) {
    for (;;) {
        unsigned char ch;
        if (s->refeed) {
            // A byte the decoder handed back (a lone ESC resolved by it).
            ch = (unsigned char)(s->refeed - 1);
            s->refeed = 0;
        } else {
            if (g_quit) return USCREEN_QUIT;
            if (g_resized) return USCREEN_RESIZE;
            int esc = lone_esc(&s->keys);
            int wait = esc && (timeout_ms < 0 || timeout_ms > ESC_WAIT_MS) ? ESC_WAIT_MS : timeout_ms;
            set_wait(s, wait);
            uint64_t t0 = wait > 0 ? sys_monotonic_ns() : 0;
            int64_t n = read(s->fd, &ch, 1);
            // INTERRUPTED, NOT BROKEN: a resize lands here as EINTR.
            if (n < 0 && sys_errno() == EINTR) return g_quit ? USCREEN_QUIT : USCREEN_RESIZE;
            if (n == 0 && esc) {
                memset(&s->keys, 0, sizeof s->keys);
                return 27;
            }
            // A 0 well before the time asked is not a timeout: the far end
            // hung up, and every later read would answer at once.
            if (n == 0 && wait > 0 && sys_monotonic_ns() - t0 < (uint64_t)wait * 500000ULL)
                return USCREEN_GONE;
            if (n == 0 && wait >= 0) return USCREEN_TIMEOUT;
            if (n <= 0) return USCREEN_GONE;   // do not spin on a dead terminal
        }
        int k = termkey_feed(&s->keys, ch);
        if (termkey_refeed(&s->keys)) s->refeed = ch + 1;
        if (k == TERMKEY_MORE || k == TERMKEY_NONE) continue;
        return k;
    }
}

void uscreen_add(struct uscreen *s, const char *b, int n) {
    if (n <= 0) return;
    if (s->len + n > s->cap) {
        int want = s->cap ? s->cap : 4096;
        while (want < s->len + n) want *= 2;
        char *bigger = realloc(s->frame, (size_t)want);
        if (!bigger) return;   // the rest of this frame is lost, not overrun
        s->frame = bigger;
        s->cap = want;
    }
    memcpy(s->frame + s->len, b, (size_t)n);
    s->len += n;
}

void uscreen_puts(struct uscreen *s, const char *str) { uscreen_add(s, str, (int)strlen(str)); }

void uscreen_printf(struct uscreen *s, const char *fmt, ...) {
    char small[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(small, sizeof small, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n < (int)sizeof small) { uscreen_add(s, small, n); return; }
    char *big = malloc((size_t)n + 1);
    if (!big) return;
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    uscreen_add(s, big, n);
    free(big);
}

void uscreen_begin(struct uscreen *s) {
    s->len = 0;
    s->row = 0;
    s->cursor_row = -1;
    uscreen_puts(s, "\x1b[H");
}

void uscreen_eol(struct uscreen *s, int last_row) {
    uscreen_puts(s, "\x1b[K");
    if (!last_row) uscreen_printf(s, "\x1b[%d;1H", ++s->row + 1);
}

void uscreen_cursor(struct uscreen *s, int row, int col) {
    s->cursor_row = row;
    s->cursor_col = col;
}

void uscreen_flush(struct uscreen *s) {
    uscreen_puts(s, "\x1b[J");
    if (s->cursor_row >= 0) uscreen_printf(s, "\x1b[%d;%dH\x1b[?25h", s->cursor_row + 1, s->cursor_col + 1);
    else uscreen_puts(s, "\x1b[?25l");
    for (int off = 0; off < s->len; ) {
        int64_t n = write(1, s->frame + off, (size_t)(s->len - off));
        if (n <= 0) break;
        off += (int)n;
    }
    s->len = 0;
}
