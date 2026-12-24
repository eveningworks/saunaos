#ifndef ULIB_USTOP_H
#define ULIB_USTOP_H

// Ctrl+C FOR A COMMAND WITH SOMETHING HALF WRITTEN -- an archive or a
// member under its ".part" name. The signal only sets a flag; the work
// sees it at its next progress call, stops as if cancelled and removes
// what is unfinished. A second one ends the program there and then.

#include <signal.h>

static volatile sig_atomic_t ustop_now;

static inline void ustop_on(int sig) {
    ustop_now = 1;
    signal(sig, SIG_DFL);
}

static inline void ustop_catch(void) {
    signal(SIGINT, ustop_on);
    signal(SIGTERM, ustop_on);
}

// A progress callback for base/utar.h and base/uzip.h: non-zero stops.
static inline int ustop_progress(void *ctx, unsigned long done, unsigned long total) {
    (void)ctx; (void)done; (void)total;
    return ustop_now;
}

#define USTOP_STATUS 130   // the exit status after it: 128 + SIGINT

#endif
