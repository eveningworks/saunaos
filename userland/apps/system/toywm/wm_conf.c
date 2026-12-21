// See wm_conf.h.
#include "wm_conf.h"
#include "base/uconf.h"
#include "rt/sys.h"
#include <string.h>
#include <stdlib.h>
#include "base/uworker.h"   // writes, behind
#include "base/usetting.h"  // wm_setting_set()
#include "wm_log.h"   // wm_logf
#include "wm_internal.h"   // WM_REDRAW()
#include "kapi.h"
#include <time.h>
#include <locale.h>

// THE FILE HALF MOVED TO base/uconf.h when it got a second caller (the
// File Manager's ~/.config/files.conf). These three stay as the WM's own
// names because every call site here reads better for it, and because
// wm_setting_generation() below -- which is about the SETTINGS REGISTRY
// rather than about a file -- has no business in a general config
// helper.

static void overlay_doc(const char *path, struct etc_config_buf *buf);

// THE DOCUMENT WITH WHAT IS QUEUED FOR IT APPLIED: a caller that re-reads
// a whole file (the Start menu's store) and writes it back must not undo a
// write the worker has not done yet.
int wm_conf_load(const char *path, struct etc_config_buf *buf) {
    int ok = uconf_load(path, buf);
    overlay_doc(path, buf);
    return ok || buf->valid;
}

// ---- writes, behind (wm_conf.h) ----------------------------------------
//
// `g_queued` is the frame's alone; `g_job.batch` is the worker's while the
// job runs and is only READ by the frame then (the overlay), so neither
// list needs a lock. A batch is older than everything queued after it.
struct pending {
    struct pending *next;
    char *path, *key, *value;   // value NULL: an unset
};
static struct pending *g_queued, **g_queued_tail = &g_queued;
static struct write_job {
    struct uworker_job job;     // first: the worker hands this pointer back
    struct pending *batch;
} g_job;

static void write_one(const struct pending *p) {
    int ok = p->value ? uconf_set(p->path, p->key, p->value) : (uconf_unset(p->path, p->key), 1);
    if (!ok) wm_logf("wm: could not write %s (%s)\n", p->path, p->key);
}

static void write_run(struct uworker_job *j) {
    for (const struct pending *p = ((struct write_job *)j)->batch; p; p = p->next) write_one(p);
}

static void free_list(struct pending *p) {
    while (p) {
        struct pending *n = p->next;
        free(p->path); free(p->key); free(p->value); free(p);
        p = n;
    }
}

static int queue(const char *path, const char *key, const char *value) {
    struct pending *p = calloc(1, sizeof *p);
    if (p) { p->path = strdup(path); p->key = strdup(key); p->value = value ? strdup(value) : 0; }
    if (!p || !p->path || !p->key || (value && !p->value)) {
        if (p) { free(p->path); free(p->key); free(p->value); free(p); }
        wm_logf("wm: no memory to write %s (%s)\n", path, key);
        return 0;
    }
    *g_queued_tail = p;
    g_queued_tail = &p->next;
    wm_conf_poll();   // to the worker now, if it is free
    return 1;
}

static int names(const struct pending *p, const char *path) {
    for (; p; p = p->next)
        if (!strcmp(p->path, path)) return 1;
    return 0;
}

int wm_conf_writing(const char *path) { return names(g_queued, path) || names(g_job.batch, path); }

void wm_conf_poll(void) {
    if (uworker_take(&g_job.job)) { free_list(g_job.batch); g_job.batch = 0; }
    if (!g_queued || uworker_busy(&g_job.job)) return;
    g_job.batch = g_queued;
    g_queued = 0;
    g_queued_tail = &g_queued;
    g_job.job.run = write_run;
    uworker_submit(&g_job.job);
}

// Everything behind -- these writes, a setting, a rename, a spawn -- runs on
// the one worker in the order asked, so an exit waits for the worker to be
// idle with nothing queued (bounded: a worker stuck on a dead disk must not
// keep the session from ending). `polls` takes the other modules' jobs.
void wm_conf_drain(void (*polls)(void)) {
    for (int ms = 0; ms < 5000; ms++) {
        wm_conf_poll();
        if (polls) polls();
        if (!g_queued && !uworker_working()) {
            if (polls) polls();   // the last ones' frame halves (a done's write)
            wm_conf_poll();
            if (!g_queued && !uworker_working()) return;
        }
        sys_sleep_ms(1);
    }
    wm_logf("wm: the worker is still busy at exit -- some changes may not be saved\n");
}

static void apply_one(const struct pending *p, struct etc_config_buf *buf) {
    uint32_t n = 0;
    char *out = etc_config_buf_set_alloc(buf->valid ? buf->data : "", buf->valid ? buf->size : 0,
                                         0, p->key, p->value, &uconf_mem, &n);
    if (!out) return;   // an unset of a key that is not there: nothing to do
    etc_config_buf_free(buf);
    buf->data = out;
    buf->size = n;
    buf->valid = 1;
    buf->mem = &uconf_mem;
}

static void overlay_doc(const char *path, struct etc_config_buf *buf) {
    for (const struct pending *p = g_job.batch; p; p = p->next)
        if (!strcmp(p->path, path)) apply_one(p, buf);
    for (const struct pending *p = g_queued; p; p = p->next)
        if (!strcmp(p->path, path)) apply_one(p, buf);
}

// The newest queued or in-flight write of `key` in `path`: 1 with its
// value in `out`, -1 for an unset, 0 for none.
static int overlay(const char *path, const char *key, char *out, uint32_t cap) {
    const struct pending *hit = 0;
    for (const struct pending *p = g_job.batch; p; p = p->next)
        if (!strcmp(p->path, path) && !strcmp(p->key, key)) hit = p;
    for (const struct pending *p = g_queued; p; p = p->next)
        if (!strcmp(p->path, path) && !strcmp(p->key, key)) hit = p;
    if (!hit) return 0;
    if (!hit->value) return -1;
    if (strlen(hit->value) >= cap) return 0;   // as uconf_get() refuses one too long
    memcpy(out, hit->value, strlen(hit->value) + 1);
    return 1;
}

int wm_conf_get(const char *path, const char *key, char *out, uint32_t out_size) {
    int o = out && out_size ? overlay(path, key, out, out_size) : 0;
    if (o) return o > 0;
    return uconf_get(path, key, out, out_size);
}

// ---- settings, behind ----------------------------------------------------
struct set_job { char *name, *value; void (*done)(int, void *); void *ctx; int rc; };
static void set_run(void *ctx) {
    struct set_job *j = ctx;
    j->rc = usetting_set(j->name, j->value);
    // A kernel setting's new value reaches the frame through the snapshot
    // (base/usetting.h): taken again now, so `done` reads it back -- not at
    // the next refresh. A declared one's file is in the config cache already.
    if (j->rc > 0) usetting_kernel_prefetch();
}
static void set_done(void *ctx) {
    struct set_job *j = ctx;
    if (j->done) j->done(j->rc, j->ctx);
    else if (j->rc == SETTING_INVALID) wm_logf("wm: %s=%s refused\n", j->name, j->value);
    free(j->name); free(j->value); free(j);
}
int wm_setting_set(const char *name, const char *value, void (*done)(int rc, void *ctx), void *ctx) {
    struct set_job *j = calloc(1, sizeof *j);
    if (j) { j->name = strdup(name); j->value = strdup(value); j->done = done; j->ctx = ctx; }
    if (!j || !j->name || !j->value || !uworker_call(set_run, set_done, j)) {
        wm_logf("wm: no memory to set %s\n", name);
        if (j) { free(j->name); free(j->value); free(j); }
        return 0;
    }
    return 1;
}

int wm_conf_set(const char *path, const char *key, const char *value) {
    return value ? queue(path, key, value) : 0;
}

int wm_conf_unset(const char *path, const char *key) {
    return queue(path, key, 0);
}

// wm_setting_generation() is in wm_watch.c: it is published with the
// topics, a config refresh after the change.

// The compositor is not a uapp, so it follows the zone and the region itself
// whenever the settings registry moves -- one compare per call, the shape
// cursor_theme_poll() uses. libc caches both, so without this a date toywm
// writes would keep the old zone and spelling until the desktop restarted.
//
// BOTH ARE READ ON THE WORKER: libc reads its databases with stdio. The
// region becomes a newlocale() there and THIS thread's uselocale() here,
// so the frame never sees a half-built one. tzset() has no such object:
// it runs on the worker only when the zone's VALUE changed, and a date
// drawn during it may show the old offset for that one frame.
struct locale_job { locale_t loc; int zone; };
static void locale_run(void *ctx) {
    struct locale_job *j = ctx;
    if (j->zone) tzset();
    j->loc = newlocale(LC_ALL_MASK, "", 0);
}
static void locale_done(void *ctx) {
    struct locale_job *j = ctx;
    if (j->loc) {
        locale_t was = uselocale(j->loc);
        if (was != LC_GLOBAL_LOCALE) freelocale(was);
    }
    free(j);
    WM_REDRAW();   // anything dated, in its new spelling
}

void wm_locale_sync(void) {
    static uint32_t seen_gen;
    static int primed;
    static char seen_zone[SETTING_ABI_VALUE_MAX];
    uint32_t gen = wm_setting_generation();
    if (primed && gen == seen_gen) return;
    seen_gen = gen;
    // The zone's value -- through usetting, whose kernel snapshot answers
    // this thread (the kernel's own getter reads the zone's file).
    char z[SETTING_ABI_VALUE_MAX];
    int zone = usetting_get("system.timezone", z, sizeof z) && k_strcmp(z, seen_zone) != 0;
    if (zone) k_strlcpy(seen_zone, z, sizeof seen_zone);
    if (!primed) {   // at start, before the first frame: here
        primed = 1;
        tzset();
        setlocale(LC_ALL, "");
        return;
    }
    struct locale_job *j = calloc(1, sizeof *j);
    if (j) j->zone = zone;
    if (!j || !uworker_call(locale_run, locale_done, j)) free(j);
}
