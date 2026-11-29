// See base/uworker.h.
#include <stdlib.h>
#include <pthread.h>
#include "base/uworker.h"
#include <sys/resource.h>   // PRIO_PROCESS
#include "rt/sys.h"
#include "base/urace.h"

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static struct uworker_job *g_head, *g_tail;
static int g_started;     // 1 running, -1 could not start (jobs run inline)
static int g_pending;     // jobs not IDLE
static int g_working;     // jobs QUEUED or RUNNING: not yet DONE

// THE WORKER YIELDS THE CPU TO ITS PROGRAM'S OWN THREAD: nice 10, a
// weight below the frame thread's (CFS gives ~1.25x a step). Parked
// between jobs it wakes with a sleeper's credit, and without the lower
// weight its decode outran the compositor's frame under load -- a 3 s
// frame spent waiting for the CPU while its own worker ran. Linux's
// compositors do the same from the other side (KWin's and Mutter's main
// thread at a real-time priority).
#define UWORKER_NICE 10

static void *worker(void *arg) {
    (void)arg;
    // `who` 0 is the calling THREAD here (its own slot), as Linux applies nice.
    sys_setpriority(PRIO_PROCESS, 0, UWORKER_NICE);
    for (;;) {
        pthread_mutex_lock(&g_lock);
        while (!g_head) pthread_cond_wait(&g_cond, &g_lock);
        struct uworker_job *j = g_head;
        g_head = j->next;
        if (!g_head) g_tail = 0;
        j->next = 0;
        j->state = UWORKER_RUNNING;
        pthread_mutex_unlock(&g_lock);
        j->run(j);   // no lock held: this is where the waiting happens
        urace_delay();   // a test's race amplifier (base/urace.h); 0 by default
        pthread_mutex_lock(&g_lock);
        j->state = UWORKER_DONE;
        g_working--;
        pthread_mutex_unlock(&g_lock);
    }
    return 0;
}

int uworker_submit(struct uworker_job *job) {
    if (!job || !job->run) return 0;
    pthread_mutex_lock(&g_lock);
    if (job->state != UWORKER_IDLE) { pthread_mutex_unlock(&g_lock); return 0; }
    if (!g_started) {
        pthread_t t;
        g_started = pthread_create(&t, 0, worker, 0) == 0 ? 1 : -1;
        if (g_started < 0) sys_eprint("uworker: no worker thread -- jobs run inline (said once)\n");
    }
    g_pending++;
    if (g_started < 0) {   // inline: DONE before it returns, never working
        job->state = UWORKER_RUNNING;
        pthread_mutex_unlock(&g_lock);
        job->run(job);
        pthread_mutex_lock(&g_lock);
        job->state = UWORKER_DONE;
        pthread_mutex_unlock(&g_lock);
        return 1;
    }
    job->state = UWORKER_QUEUED;
    g_working++;
    job->next = 0;
    if (g_tail) g_tail->next = job; else g_head = job;
    g_tail = job;
    pthread_cond_signal(&g_cond);
    pthread_mutex_unlock(&g_lock);
    return 1;
}

int uworker_take(struct uworker_job *job) {
    if (!job) return 0;
    pthread_mutex_lock(&g_lock);
    int done = job->state == UWORKER_DONE;
    if (done) { job->state = UWORKER_IDLE; g_pending--; }
    pthread_mutex_unlock(&g_lock);
    return done;
}

int uworker_busy(struct uworker_job *job) {
    if (!job) return 0;
    pthread_mutex_lock(&g_lock);
    int busy = job->state != UWORKER_IDLE;
    pthread_mutex_unlock(&g_lock);
    return busy;
}

int uworker_working(void) {
    pthread_mutex_lock(&g_lock);
    int n = g_working;
    pthread_mutex_unlock(&g_lock);
    return n;
}

int uworker_pending(void) {
    pthread_mutex_lock(&g_lock);
    int n = g_pending;
    pthread_mutex_unlock(&g_lock);
    return n;
}

// ---- one-off calls (uworker.h) -----------------------------------------
//
// Each its own job, on a list the polling thread walks in order: a call
// is freed only by that thread, after its `done`.
struct call {
    struct uworker_job job;   // first: the worker hands this pointer back
    struct call *next;
    void (*run)(void *);
    void (*done)(void *);
    void *ctx;
};
static struct call *g_calls, **g_calls_tail = &g_calls;
static pthread_mutex_t g_calls_lock = PTHREAD_MUTEX_INITIALIZER;

static void call_run(struct uworker_job *j) {
    struct call *c = (struct call *)j;
    c->run(c->ctx);
}

int uworker_call(void (*run)(void *ctx), void (*done)(void *ctx), void *ctx) {
    struct call *c = run ? calloc(1, sizeof *c) : 0;
    if (!c) return 0;
    c->run = run;
    c->done = done;
    c->ctx = ctx;
    c->job.run = call_run;
    pthread_mutex_lock(&g_calls_lock);
    *g_calls_tail = c;
    g_calls_tail = &c->next;
    pthread_mutex_unlock(&g_calls_lock);
    uworker_submit(&c->job);
    return 1;
}

void uworker_calls_poll(void) {
    for (;;) {
        pthread_mutex_lock(&g_calls_lock);
        struct call *c = g_calls;
        int ready = c && uworker_take(&c->job);
        if (ready) {
            g_calls = c->next;
            if (!g_calls) g_calls_tail = &g_calls;
        }
        pthread_mutex_unlock(&g_calls_lock);
        if (!ready) return;   // in order: a later one waits for this one
        if (c->done) c->done(c->ctx);
        free(c);
    }
}
