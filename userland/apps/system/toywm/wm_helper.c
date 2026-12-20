// A program the desktop runs for itself -- see wm_helper.h.
#include "wm_helper.h"

#include "wm_internal.h"
#include "wm_log.h"
#include "wm_spawn.h"
#include "rt/sys.h"
#include <unistd.h>

#define RETRY_TICKS 200          // 2 s between a death and the restart
#define QUICK_TICKS 1000         // dying within 10 s of starting counts
#define FAILURES_MAX 3           // then stop until asked again

static void give_up(struct wm_helper *h) {
    h->failures = FAILURES_MAX;
    if (h->gave_up) h->gave_up();
}

static void started(int pid, void *ctx) {
    struct wm_helper *h = ctx;
    h->starting = 0;
    if (pid <= 0) {
        wm_logf("wm: %s %s FAILED to start\n", h->what, h->path);
        give_up(h);   // a missing program will not appear by retrying
        return;
    }
    if (h->pid != pid) {   // not already known by asking (wm_helper_is())
        h->pid = pid;
        h->verified = 0;
        h->started_at = sys_ticks();
    }
    wm_track_launched(pid);   // wm.c's reaper owns the zombie
    wm_logf("wm: %s started as pid %d\n", h->what, pid);
}

int wm_helper_given_up(const struct wm_helper *h) { return h->failures >= FAILURES_MAX; }

int wm_helper_may_start(const struct wm_helper *h) {
    return !h->pid && !h->starting && !wm_helper_given_up(h) &&
           (!h->retry_at || sys_ticks() >= h->retry_at);
}

void wm_helper_start(struct wm_helper *h) {
    h->retry_at = 0;
    h->starting = 1;
    wm_spawn(h->path, 0, started, h);
}

int wm_helper_is(struct wm_helper *h, int pid) {
    // IT MAY ASK BEFORE ITS SPAWN HAS REPORTED BACK: the pid comes on a later
    // frame, and the child runs at once. A child of this process running that
    // program is it, and turning it away would be for good.
    if (pid && !h->pid && h->starting && wm_ppid_of(pid) == getpid() && wm_pid_exec_is(pid, h->path)) {
        h->pid = pid;
        h->verified = 1;
        h->started_at = sys_ticks();
    }
    if (!pid || pid != h->pid) return 0;
    if (!h->verified) h->verified = wm_pid_exec_is(pid, h->path) ? 1 : -1;
    return h->verified > 0;
}

int wm_helper_gone(struct wm_helper *h, int pid) {
    if (!pid || pid != h->pid) return 0;
    h->pid = 0;
    h->verified = 0;
    int quick = sys_ticks() - h->started_at < QUICK_TICKS;
    wm_logf("wm: %s (pid %d) exited\n", h->what, pid);
    h->failures = quick ? h->failures + 1 : 0;
    if (!wm_helper_given_up(h)) {
        h->retry_at = sys_ticks() + RETRY_TICKS;
        return 1;
    }
    wm_logf("wm: %s keeps failing -- not restarted until %s\n", h->what, h->until);
    give_up(h);
    return 1;
}

void wm_helper_left(struct wm_helper *h) {
    h->pid = 0;
    h->verified = 0;
    h->failures = 0;
}

void wm_helper_ask_again(struct wm_helper *h) {
    h->retry_at = 0;
    if (wm_helper_given_up(h)) h->failures = 0;
}
