#ifndef ULIB_UCAPTURE_H
#define ULIB_UCAPTURE_H

#ifdef __cplusplus
extern "C" {
#endif

// ucapture -- run a program and take what it prints: popen("r") without
// a shell. Its standard error goes to the log; the call waits for it to
// end. For asking a helper a question it answers in lines -- `w16
// --check`, a desktop entry's X-Details command.

// `bin` with `argv` (argv[0] its name, NULL-ended). Its standard output,
// NUL-ended, allocated (free() it); NULL when it could not be started or
// memory ran out.
char *ucapture(const char *bin, char *const argv[]);

// The same, HEARD A LINE AT A TIME as the program prints them (without the
// '\n'), for one that says how far it is: `line` runs on this thread, so
// call this from a worker. *pid (NULL if nobody asks) is the program's while
// it runs and 0 when it may no longer be signalled: another thread stops it
// with kill(). The exit status, 128 + the signal that ended it, or -1 when it
// could not be started.
int ucapture_lines(const char *bin, char *const argv[], volatile int *pid,
                   void (*line)(void *ctx, char *line), void *ctx);

#ifdef __cplusplus
}
#endif

#endif
