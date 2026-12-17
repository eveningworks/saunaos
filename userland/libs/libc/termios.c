// <termios.h>: POSIX's struct converted to the TTY layer's.
//
// The conversion is the substance. Everything the kernel implements
// lives in `c_lflag`, `c_oflag` and `c_cc`; `c_iflag` and `c_cflag` are
// the caller's own memory and never leave this file -- which means a
// tcgetattr() cannot report back what a tcsetattr() was given for them.
// Stated in the header rather than hidden: they are ignored, and a
// round trip through the terminal is where that becomes visible.
#include <termios.h>
#include <string.h>
#include "rt/sys.h"
#include <errno.h>

// THE TERMIOS2 PAIR THROUGH sys_call(), which every program exports: rt's
// sys_tcgetattr2() would be missing from a program built before it, and
// libc.so would then fail to load there (tools/build/lib_exe_symbols.txt).
static int tc2(uint64_t nr, int fd, void *t) {
    int64_t r = sys_call(nr, (uint64_t)(int64_t)fd, (uint64_t)(uintptr_t)t, 0);
    if (r < 0) { errno = (int)-r; return -1; }
    return 0;
}

int tcgetattr(int fd, struct termios *t) {
    struct tty_termios2 k;
    if (!t) return -1;
    if (tc2(SYS_TCGETATTR2, fd, &k) < 0) return -1;

    memset(t, 0, sizeof *t);
    t->c_lflag = k.base.lflag;
    t->c_oflag = k.base.oflag;
    for (int i = 0; i < TTY_NCCS; i++) t->c_cc[i] = k.base.cc[i];
    t->c_cc[VMIN] = k.vmin;
    t->c_cc[VTIME] = k.vtime;
    return 0;
}

int tcsetattr(int fd, int when, const struct termios *t) {
    struct tty_termios2 k = {0};
    if (!t) return -1;
    (void)when;   // see <termios.h>: nothing to drain, nothing to flush

    // MASKED TO WHAT THE TERMINAL IMPLEMENTS. Passing the caller's
    // whole c_lflag through would hand the kernel the inert bits this
    // header defines (ECHOE, IEXTEN, ...) as if they were real ones,
    // and tty_abi.h's flag space is not reserved above ISIG -- a future
    // TTY_* bit would land inside them and start being set by every
    // program that ever cleared IEXTEN.
    k.base.lflag = t->c_lflag & (ICANON | ECHO | ISIG | ECHOCTL);
    k.base.oflag = (uint16_t)(t->c_oflag & (OPOST | ONLCR | TAB3));
    k.base.have_oflag = TTY_HAVE_OFLAG;
    for (int i = 0; i < TTY_NCCS; i++) k.base.cc[i] = t->c_cc[i];
    k.vmin = t->c_cc[VMIN];
    k.vtime = t->c_cc[VTIME];
    return tc2(SYS_TCSETATTR2, fd, &k);
}

void cfmakeraw(struct termios *t) {
    if (!t) return;
    t->c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG);
    // OPOST OFF, as glibc's and musl's: a raw terminal sends every byte
    // as written, so a `\n` is a bare line feed and a program that wants
    // the left edge writes `\r\n`. The rest of c_oflag is kept -- inert
    // without OPOST.
    t->c_oflag &= ~(tcflag_t)OPOST;
    t->c_iflag = 0;
    t->c_cc[VMIN] = 1;    // as glibc's: a read waits for one byte
    t->c_cc[VTIME] = 0;
}

int tcgetwinsize(int fd, struct winsize *ws) {
    struct tty_winsize k;
    if (!ws) return -1;
    if (sys_tcgetwinsz(fd, &k) < 0) return -1;
    ws->ws_row = k.rows;
    ws->ws_col = k.cols;
    return 0;
}

int tcsetwinsize(int fd, const struct winsize *ws) {
    struct tty_winsize k;
    if (!ws) return -1;
    k.rows = ws->ws_row;
    k.cols = ws->ws_col;
    return sys_tcsetwinsz(fd, &k);
}

pid_t tcgetsid(int fd) { return sys_tcgetsid(fd); }
