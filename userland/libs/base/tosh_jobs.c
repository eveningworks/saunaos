// The shell's job table -- see tosh_jobs.h for what a job is and why
// this is the shell's problem rather than the kernel's.
//
// Grown on demand, as bash's is. Each job is its own allocation, so a
// pointer from tosh_jobs_get() survives another job being added.
#include "base/tosh_jobs.h"
#include <stdlib.h>
#include <string.h>
#include "base/ugrow.h"
#include "rt/sys.h"
#include "signal_abi.h"

static struct tosh_job **g_jobs; // g_cap of them; NULL until first used
static int g_cap;
static int g_current;   // id, or 0
static int g_previous;  // id, or 0

static struct tosh_job *slot_of(int id) {
    if (id <= 0) return 0;
    for (int i = 0; i < g_cap; i++)
        if (g_jobs[i] && g_jobs[i]->id == id) return g_jobs[i];
    return 0;
}

int tosh_jobs_cap(void) { return g_cap; }

// The lowest id nothing is using. Ids are REUSED once a job is gone,
// which is what keeps them small enough to type -- bash does the same,
// and an ever-increasing counter would have `fg 47` in a shell with two
// jobs in it.
static int next_id(void) {
    for (int id = 1; ; id++)
        if (!slot_of(id)) return id;   // at most g_cap + 1
}

// A free slot, growing the table when none is.
static struct tosh_job *free_slot(void) {
    int i = 0;
    while (i < g_cap && g_jobs[i] && g_jobs[i]->id) i++;
    if (i == g_cap) {
        int was = g_cap;
        if (!UGROW(g_jobs, g_cap, g_cap + 1)) return 0;
        for (int k = was; k < g_cap; k++) g_jobs[k] = 0;   // not zeroed by realloc
    }
    if (!g_jobs[i] && !(g_jobs[i] = calloc(1, sizeof *g_jobs[i]))) return 0;
    return g_jobs[i];
}

int tosh_jobs_add(int pgid, const int *pids, int npid, const char *cmd,
                  int stopped) {
    int id = next_id();
    struct tosh_job *j = free_slot();
    if (!j) return 0;
    size_t cl = cmd ? strlen(cmd) : 0;
    int *pid = malloc((size_t)(npid > 0 ? npid : 1) * sizeof *pid);
    char *c = malloc(cl + 1);
    if (!pid || !c) { free(pid); free(c); return 0; }

    j->id = id;
    j->pgid = pgid;
    j->pid = pid;
    j->npid = 0;
    for (int i = 0; i < npid; i++)
        if (pids[i] > 0) j->pid[j->npid++] = pids[i];
    j->stopped = stopped;
    j->done = j->status = 0;
    static unsigned seq;
    j->seq = seq++;
    if (cl) memcpy(c, cmd, cl);
    c[cl] = '\0';
    j->cmd = c;

    if (g_current != id) g_previous = g_current;
    g_current = id;
    return id;
}

struct tosh_job *tosh_jobs_get(int id) {
    return slot_of(id ? id : g_current);
}

// It ASKS AFTER EACH KNOWN PID rather than scanning: this is a job
// table, not a process table, and `ps` is the program that scans. EVERY
// STAGE, so an earlier one that has finished is reaped rather than left a
// zombie -- but only the LAST one decides that the job is over.
void tosh_job_check(struct tosh_job *job) {
    if (job->done) return;
    for (int i = 0; i < job->npid; i++) {
        int c = 0;
        if (sys_waitpid_check(job->pid[i], &c) != job->pid[i]) continue;
        if (SIGNAL_IS_STOP(c)) { job->stopped = 1; return; }
        if (i == job->npid - 1) { job->done = 1; job->status = c; }
    }
}

void tosh_jobs_poll(void) {
    for (int i = 0; i < g_cap; i++) if (g_jobs[i] && g_jobs[i]->id) tosh_job_check(g_jobs[i]);
}

#define FINISHED_KEPT 256   // POSIX asks for CHILD_MAX, 25 or more

void tosh_jobs_forget(int pid) {
    struct tosh_job *same = tosh_jobs_by_pid(pid), *oldest = 0;
    if (same && same->done) tosh_jobs_remove(same->id);
    int finished = 0;
    for (int i = 0; i < g_cap; i++) {
        struct tosh_job *j = g_jobs[i];
        if (!j || !j->id || !j->done) continue;
        finished++;
        if (!oldest || (int)(j->seq - oldest->seq) < 0) oldest = j;
    }
    if (finished > FINISHED_KEPT) tosh_jobs_remove(oldest->id);
}

struct tosh_job *tosh_jobs_by_pid(int pid) {
    for (int i = 0; i < g_cap; i++)
        if (g_jobs[i] && g_jobs[i]->id && g_jobs[i]->npid && g_jobs[i]->pid[g_jobs[i]->npid - 1] == pid)
            return g_jobs[i];
    return 0;
}

void tosh_jobs_remove(int id) {
    struct tosh_job *j = slot_of(id);
    if (!j) return;
    j->id = 0;
    j->pgid = j->stopped = j->npid = 0;
    free(j->pid);
    free(j->cmd);
    j->pid = 0;
    j->cmd = 0;

    // THE MARKERS HAVE TO BE REPAIRED, not just cleared. A `+` pointing
    // at a job that has exited is worse than no marker: a bare `fg`
    // would find nothing and report an empty shell while `jobs` still
    // listed one. So the previous job is promoted, and if there is no
    // previous, whatever is left takes the mark.
    if (g_current == id) {
        g_current = g_previous;
        g_previous = 0;
    }
    if (g_previous == id) g_previous = 0;
    if (!g_current) {
        for (int i = 0; i < g_cap; i++)
            if (g_jobs[i] && g_jobs[i]->id) { g_current = g_jobs[i]->id; break; }
    }
}

void tosh_jobs_clear(void) {
    for (int i = 0; i < g_cap; i++)
        if (g_jobs[i] && g_jobs[i]->id) tosh_jobs_remove(g_jobs[i]->id);
    g_current = g_previous = 0;
}

int tosh_jobs_any(void) {
    for (int i = 0; i < g_cap; i++) if (g_jobs[i] && g_jobs[i]->id) return 1;
    return 0;
}

int tosh_jobs_current(void) { return g_current; }

void tosh_jobs_each(void (*fn)(void *ctx, const struct tosh_job *job, char marker),
                    void *ctx) {
    if (!fn) return;
    // BY ID, not by slot: the array's order is whichever slots happened
    // to be free, and a list that jumps about between runs reads as a
    // bug in the shell.
    for (int id = 1; id <= g_cap; id++) {
        struct tosh_job *j = slot_of(id);
        if (!j) continue;
        char marker = id == g_current ? '+' : (id == g_previous ? '-' : ' ');
        fn(ctx, j, marker);
    }
}
