#ifndef WM_HELPER_H
#define WM_HELPER_H

#include <stdint.h>

// A PROGRAM THIS DESKTOP RUNS FOR ITSELF -- the desklet host
// (wm_desklets.c), the shell (wm_shell.c): started off the frame, known for
// certain to be the program it was started as, and started again when it
// dies, until it has died too quickly too often. WHEN one is wanted is its
// owner's to say; this only says whether it may be started now.
struct wm_helper {
    const char *path;         // the program
    const char *what;         // how the log names it: "desklet host"
    const char *until;        // what brings it back once given up: "a widget is added"
    void (*gave_up)(void);    // told when it will not be tried again; NULL for nothing to do

    int pid;                  // 0 while it is not running
    int starting;             // asked for, its pid not back yet
    int verified;             // pid's program checked: 1 ours, -1 not
    int failures;             // quick deaths in a row
    uint64_t started_at, retry_at;   // ticks; retry_at 0 = none pending
};

// Not running, not on its way, not given up, and past the pause after a death.
int  wm_helper_may_start(const struct wm_helper *h);
void wm_helper_start(struct wm_helper *h);
// Is `pid` it? Asked of the kernel once per pid, then remembered: what a
// request only it may make is checked against.
int  wm_helper_is(struct wm_helper *h, int pid);
// `pid` went. 1 when it was this one: cleared, and to be tried again unless
// it gives up here.
int  wm_helper_gone(struct wm_helper *h, int pid);
// It went because it was let go: no death to count. Call it in place of
// wm_helper_gone().
void wm_helper_left(struct wm_helper *h);
int  wm_helper_given_up(const struct wm_helper *h);
// The person asks for it: tried again at once, however often it has died.
void wm_helper_ask_again(struct wm_helper *h);

#endif
