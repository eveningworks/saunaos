// Spawns off the frame, pids back on a frame (wm_spawn.h).
//
// ITS OWN THREAD, NOT THE SHARED WORKER: a child takes the nice value of
// the THREAD that spawned it, and the worker runs at nice 10
// (base/uworker.h) -- every app the desktop launched ran at low priority
// (Linux's rule is the same). Only init may raise a priority again, so the
// spawning thread is one started from the frame thread, at its priority.
// Requests run in the order asked, so two launches start in the order
// they were clicked.
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "wm_internal.h"
#include "wm_spawn.h"
#include <pthread.h>
#include "rt/sys.h"
#include "wm_log.h"   // wm_logf
#include "base/uopen.h"

extern char **environ;

struct req {
    struct req *next;
    int done_;                // the spawn thread has run it (under g_lock)
    char **argv;              // one block: the pointers, then the strings; or
    char *path, *args;        // ...sys_spawn()'s path and argument string
    char *const *env;
    int open;                 // `path` is a file to open, not a program
    int file_arg;             // > 0: argv[file_arg] must be a regular file
    wm_spawn_done done;
    void *ctx;
    int pid;
};

static struct req *g_reqs;   // in order asked; the frame frees from the head
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cond = PTHREAD_COND_INITIALIZER;
static int g_started, g_waiting;   // the thread is up; requests not yet run

static void run(struct req *r) {
    if (r->open) { r->pid = uopen_spawn(r->path); return; }
    if (r->file_arg > 0) {
        struct stat st;
        if (stat(r->argv[r->file_arg], &st) != 0) { r->pid = -ENOENT; return; }
        if (!S_ISREG(st.st_mode)) { r->pid = -EPERM; return; }
    }
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.env = r->env ? (char **)r->env : environ;
    if (r->argv) {
        o.argv = r->argv;
        r->pid = sys_spawn_opts(r->argv[0], &o);
    } else {
        o.args = r->args;   // split by the kernel, quotes and all, as sys_spawn()'s
        r->pid = sys_spawn_opts(r->path, &o);
    }
}

static void *spawner(void *arg) {
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&g_lock);
        struct req *r;
        for (;;) {
            for (r = g_reqs; r && r->done_; r = r->next) {}
            if (r) break;
            pthread_cond_wait(&g_cond, &g_lock);
        }
        pthread_mutex_unlock(&g_lock);
        run(r);   // the list only grows at its tail meanwhile; r stays
        pthread_mutex_lock(&g_lock);
        r->done_ = 1;
        g_waiting--;
        pthread_mutex_unlock(&g_lock);
    }
    return 0;
}

int wm_spawn_pending(void) {
    pthread_mutex_lock(&g_lock);
    int n = 0;
    for (struct req *r = g_reqs; r; r = r->next) n++;
    pthread_mutex_unlock(&g_lock);
    return n;
}

// The vector and its strings in one allocation, so a request frees in one.
static char **copy_argv(char *const *argv) {
    size_t n = 0, bytes = 0;
    while (argv[n]) bytes += strlen(argv[n++]) + 1;
    char **v = malloc((n + 1) * sizeof *v + bytes);
    if (!v) return 0;
    char *s = (char *)(v + n + 1);
    for (size_t i = 0; i < n; i++) {
        size_t l = strlen(argv[i]) + 1;
        memcpy(s, argv[i], l);
        v[i] = s;
        s += l;
    }
    v[n] = 0;
    return v;
}

static void enqueue(struct req *r, wm_spawn_done done, void *ctx) {
    r->done = done;
    r->ctx = ctx;
    pthread_mutex_lock(&g_lock);
    if (!g_started) {
        pthread_t t;
        g_started = pthread_create(&t, 0, spawner, 0) == 0 ? 1 : -1;
        if (g_started < 0) wm_logf("wm: no spawn thread -- programs start on the frame\n");
    }
    // Appended: the frame hands pids back in the order they were asked.
    struct req **tail = &g_reqs;
    while (*tail) tail = &(*tail)->next;
    *tail = r;
    int inline_ = g_started < 0;
    if (!inline_) { g_waiting++; pthread_cond_signal(&g_cond); }
    pthread_mutex_unlock(&g_lock);
    if (inline_) { run(r); r->done_ = 1; }
}

void wm_spawn_argv(char *const *argv, char *const *env, wm_spawn_done done, void *ctx) {
    wm_spawn_argv_file(argv, env, 0, done, ctx);
}

void wm_spawn_argv_file(char *const *argv, char *const *env, int file_arg, wm_spawn_done done,
                        void *ctx) {
    int n = 0;
    while (argv && argv[n]) n++;
    if (file_arg >= n) {   // no such argument to check: refused, not read past the end
        if (done) done(-EINVAL, ctx);
        return;
    }
    struct req *r = argv && argv[0] ? calloc(1, sizeof *r) : 0;
    char **v = r ? copy_argv(argv) : 0;
    if (!v) {
        free(r);
        wm_logf("wm: no memory to start %s\n", argv && argv[0] ? argv[0] : "a program");
        if (done) done(-1, ctx);
        return;
    }
    r->argv = v;
    r->env = env;
    r->file_arg = file_arg;
    enqueue(r, done, ctx);
}

void wm_spawn(const char *path, const char *arg, wm_spawn_done done, void *ctx) {
    struct req *r = path ? calloc(1, sizeof *r) : 0;
    if (r) {
        r->path = strdup(path);
        r->args = arg ? strdup(arg) : 0;
    }
    if (!r || !r->path || (arg && !r->args)) {
        if (r) { free(r->path); free(r->args); free(r); }
        wm_logf("wm: no memory to start %s\n", path ? path : "a program");
        if (done) done(-1, ctx);
        return;
    }
    enqueue(r, done, ctx);
}

void wm_spawn_open(const char *path, wm_spawn_done done, void *ctx) {
    struct req *r = calloc(1, sizeof *r);
    if (!r || !(r->path = strdup(path))) {
        free(r);
        wm_logf("wm: no memory to open %s\n", path);
        if (done) done(-1, ctx);
        return;
    }
    r->open = 1;
    enqueue(r, done, ctx);
}

void wm_spawn_poll(void) {
    for (;;) {
        pthread_mutex_lock(&g_lock);
        struct req *r = g_reqs;
        // In order: a later one waits for this one, as its click did.
        if (!r || !r->done_) { pthread_mutex_unlock(&g_lock); return; }
        g_reqs = r->next;
        pthread_mutex_unlock(&g_lock);
        if (r->done) r->done(r->pid, r->ctx);
        else if (r->pid > 0) wm_track_launched(r->pid);
        else wm_logf("wm: could not start %s\n", r->argv ? r->argv[0] : r->path);
        free(r->argv);
        free(r->path);
        free(r->args);
        free(r);
    }
}
