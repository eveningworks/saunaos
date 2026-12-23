// The desktop's work off the loop, one job at a time -- see desk_internal.h.
// A queue and not a uapp_run_then() each: those are a thread apiece, and a
// listing that overtook the rename before it would show the old name.
#include "desk_internal.h"
#include <stdio.h>
#include <stdlib.h>

struct job {
    struct job *next;
    void (*run)(void *ctx);
    void (*done)(void *ctx);
    void *ctx;
};
static struct job *g_first, **g_last = &g_first;
static int g_busy;

static int run_job(void *arg) {
    struct job *j = arg;
    j->run(j->ctx);
    return 0;
}

static void next(void);

static void ran(struct uapp *a, int rc, int err, void *arg) {
    (void)a; (void)rc; (void)err;
    struct job *j = arg;
    g_busy = 0;
    if (j->done) j->done(j->ctx);
    free(j);
    next();
    shell_rearm();
}

static void next(void) {
    while (!g_busy && g_first) {
        struct job *j = g_first;
        g_first = j->next;
        if (!g_first) g_last = &g_first;
        g_busy = 1;
        if (uapp_run_then(shell_app(), run_job, j, ran) == 0) return;
        run_job(j);   // no thread: slower, never lost
        g_busy = 0;
        if (j->done) j->done(j->ctx);
        free(j);
    }
}

void desk_work(void (*run)(void *ctx), void (*done)(void *ctx), void *ctx) {
    struct job *j = calloc(1, sizeof *j);
    if (!j) {
        fprintf(stderr, "deskshell: no memory for a job, doing it here\n");
        run(ctx);
        if (done) done(ctx);
        return;
    }
    *j = (struct job){ .run = run, .done = done, .ctx = ctx };
    *g_last = j;
    g_last = &j->next;
    next();
}
