#ifndef ULIB_USCREEN_H
#define ULIB_USCREEN_H

// A full-screen terminal program's screen and keys: raw mode, the
// alternate screen, the window's size and its changes, a key read that
// may time out, and the frame a repaint is built in -- what curses gives
// a program on Linux, cut to what the pager (`less`, `doc`) and `top`
// share.
//
// **THE KEY SOURCE IS THE FIRST OF fd 0 AND fd 1 THAT IS A TERMINAL**:
// in `cmd | less` fd 0 is the text and fd 1 the terminal. Unix reaches
// the same place through /dev/tty; uscreen.c says why that is not needed
// here.
//
// **EVERYTHING IS PUT BACK BY uscreen_close()** -- the screen, the mode,
// SIGWINCH's old action. A program that leaves the terminal raw hands
// the shell a prompt with no echo, which looks exactly like a hung
// machine, so every way out of the program's loop must reach it.
#include "tty_abi.h"
#include "signal_abi.h"
#include "termkey.h"

#ifdef __cplusplus
extern "C" {
#endif

struct uscreen {
    int fd;                     // the terminal keys are read from
    int rows, cols;             // its size in cells, as of the last ask
    char *frame;                // the repaint being built
    int len, cap;
    // the module's own -----------------------------------------------
    struct tty_termios2 saved;
    int restore, had_winch, vtime, refeed, row;
    int cursor_row, cursor_col;         // uscreen_cursor()'s, -1: hidden
    struct k_sigaction winch_saved;
    struct k_sigaction quit_saved[3];   // SIGINT, SIGTERM, SIGHUP
    int had_quit[3];
    struct termkey_state keys;
};

// The terminal's size in cells, asked of the key descriptor -- not of
// the physical console, which is not the screen a Terminal window's
// program is drawing on. Returns that descriptor, or -1 when neither fd 0
// nor fd 1 is a terminal (sizes are then a 24x80 guess).
int uscreen_term(int *rows, int *cols);

// Raw mode, the alternate screen, SIGWINCH watched -- and SIGINT, SIGTERM
// and SIGHUP CAUGHT, so Ctrl-C ends the program through uscreen_close()
// rather than killing it with the terminal still raw (USCREEN_QUIT). 0,
// or -1 when there is no terminal: nothing was changed and the caller
// writes plainly.
int uscreen_open(struct uscreen *s);
void uscreen_close(struct uscreen *s);

// Did the window change size since this was last asked? 1 with `rows`
// and `cols` updated: repaint everything.
int uscreen_resized(struct uscreen *s);

// The next key: a byte or codepoint, or a KEY_* (keyboard.h) for a
// special key decoded from its escape sequence -- or one of these.
// `timeout_ms` below 0 waits for a key; 0 polls; otherwise it is rounded
// UP to the terminal's tenths of a second, at most 25.5 s.
#define USCREEN_TIMEOUT (-1)    // no key in the time given
#define USCREEN_RESIZE  (-2)    // interrupted by a size change: ask uscreen_resized()
#define USCREEN_GONE    (-3)    // the terminal went away: end the program
#define USCREEN_QUIT    (-4)    // Ctrl-C, SIGTERM or SIGHUP arrived: end the program
int uscreen_key(struct uscreen *s, int timeout_ms);
// Has one of the signals behind USCREEN_QUIT arrived? For a program
// waiting on something other than a key, whose wait it interrupted.
int uscreen_quitting(void);

// THE FRAME: home, paint rows, flush. A repaint REPLACES the screen
// rather than clearing it first, which would flicker -- so every row ends
// with uscreen_eol(), which erases what the last frame left past it.
// The frame grows as it is written; out of memory, the rest of a frame
// is dropped rather than written past.
void uscreen_begin(struct uscreen *s);
void uscreen_add(struct uscreen *s, const char *bytes, int n);
void uscreen_puts(struct uscreen *s, const char *str);
void uscreen_printf(struct uscreen *s, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
// End a row: erase to its end, and move to the start of the next unless
// it is the LAST row. **THE MOVE IS ABSOLUTE, NOT A NEWLINE**: the kernel
// console wraps the moment a row's last column is written (no deferred
// wrap, terminfo's missing `xenl`), so a full-width row and a newline
// were two line feeds -- curses positions each row for the same reason.
// **AND NEVER WRITE THE LAST ROW'S LAST COLUMN**: there it scrolls the
// whole screen.
void uscreen_eol(struct uscreen *s, int last_row);
// Erase below the last row written, and send the frame.
void uscreen_flush(struct uscreen *s);
// Show the terminal's own cursor at `row`, `col` (from 0) once this frame
// is sent -- a text field's caret, which then blinks and takes the shape
// the terminal is set to. Every frame starts with it hidden.
void uscreen_cursor(struct uscreen *s, int row, int col);

#ifdef __cplusplus
}
#endif

#endif
