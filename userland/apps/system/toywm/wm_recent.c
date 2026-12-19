// The recent-files list, held for the jump lists -- see wm_recent.h.
#include "wm_recent.h"
#include "wm_watch.h"
#include "base/urecent.h"
#include "base/uworker.h"
#include "kapi.h"
#include "rt/sys.h"
#include <stdlib.h>
#include <string.h>

// The history, newest first, and the pins, in pin order.
struct list { struct urecent_item *items, *pins; int n, npins; };
// The list the frame reads, and the one the worker fills: the worker
// owns g_next from submit to take, and only the take swaps them.
static struct list g_have, g_next;
static struct uworker_job g_read;
static uint64_t g_read_gen;
static int g_started;
// THE FILE AS LAST READ, and whether this read found it changed. A read
// takes urecent's lock file in the watched folder, which fires the watch
// again: without the stat first, every read would start the next one.
static struct sys_stat g_seen;
static int g_seen_ok, g_changed;
// FORCED: a read past an unchanged file, for a listed file deleted since
// (urecent_list() drops it); DISCARD: a read in flight when a file was
// forgotten, whose answer still lists it -- the next read follows the
// forget's rewrite on the same worker.
static int g_force, g_read_force, g_discard;

static void list_free(struct list *l) {
    urecent_list_free(l->items, l->n);
    urecent_list_free(l->pins, l->npins);
    free(l->items);
    free(l->pins);
    *l = (struct list){ 0 };
}

static void read_run(struct uworker_job *j) {
    (void)j;
    struct sys_stat st;
    int ok = sys_stat(urecent_file(), &st) == 0;
    int same = ok == g_seen_ok && (!ok || (st.ino == g_seen.ino && st.size == g_seen.size &&
                                            !memcmp(&st.modified, &g_seen.modified, sizeof st.modified)));
    g_changed = g_read_force || !same;
    g_seen_ok = ok;
    if (ok) g_seen = st;
    if (!g_changed) return;
    g_next.items = malloc(sizeof *g_next.items * URECENT_MAX);
    g_next.n = g_next.items ? urecent_list(g_next.items, URECENT_MAX) : 0;
    g_next.pins = malloc(sizeof *g_next.pins * URECENT_MAX);
    g_next.npins = g_next.pins ? urecent_pinned_of(0, g_next.pins, URECENT_MAX) : 0;
}

void wm_recent_poll(void) {
    if (uworker_take(&g_read)) {
        if (g_discard) {
            list_free(&g_next);
            g_force = 1;
        } else if (g_changed) {
            list_free(&g_have);
            g_have = g_next;
            g_next = (struct list){ 0 };
        }
        g_discard = 0;
    }
    if (uworker_busy(&g_read)) return;
    uint64_t gen = wm_watch_gen(WM_TOPIC_RECENT);
    if (g_started && gen == g_read_gen && !g_force) return;
    g_started = 1;
    g_read_gen = gen;   // a change during the read moves it again: read again
    g_read_force = g_force;
    g_force = 0;
    g_read.run = read_run;
    uworker_submit(&g_read);
}

int wm_recent_of(const char *app, const char **paths, int cap) {
    int n = 0;
    for (int i = 0; i < g_have.n && n < cap; i++)
        if (!k_strcmp(g_have.items[i].app, app)) paths[n++] = g_have.items[i].path;
    return n;
}

int wm_recent_pinned_of(const char *app, const char **paths, int cap) {
    int n = 0;
    for (int i = 0; i < g_have.npins && n < cap; i++)
        if (!k_strcmp(g_have.pins[i].app, app)) paths[n++] = g_have.pins[i].path;
    return n;
}

// One-off jobs: their argument is theirs to free, so no frame half is owed.
static void forget_run(void *ctx) {
    urecent_forget(ctx);
    free(ctx);
}

void wm_recent_refresh(void) { g_force = 1; }

void wm_recent_forget(const char *path) {
    if (uworker_busy(&g_read)) g_discard = 1;
    for (int i = 0; i < g_have.n; i++) {
        if (k_strcmp(g_have.items[i].path, path)) continue;
        char *copy = g_have.items[i].path;   // the caller's `path` may be this very string
        memmove(&g_have.items[i], &g_have.items[i + 1], sizeof *g_have.items * (size_t)(g_have.n - i - 1));
        g_have.n--;
        if (!uworker_call(forget_run, 0, copy)) free(copy);
        return;
    }
    char *copy = strdup(path);
    if (copy && !uworker_call(forget_run, 0, copy)) free(copy);
}

struct add { char *path; char app[URECENT_APP]; int pin; };

static void add_run(void *ctx) {
    struct add *a = ctx;
    urecent_add(a->path, a->app);
    free(a->path);
    free(a);
}

static void pin_run(void *ctx) {
    struct add *a = ctx;
    urecent_pin(a->path, a->app, a->pin > 0);
    free(a->path);
    free(a);
}

void wm_recent_pin(const char *path, const char *app, int on) {
    struct add *a = calloc(1, sizeof *a);
    if (!a || !(a->path = strdup(path))) { free(a); return; }
    k_strlcpy(a->app, app, sizeof a->app);
    a->pin = on ? 1 : -1;
    if (uworker_busy(&g_read)) g_discard = 1;   // its answer is from before the pin
    // Here at once, so the list reopened this frame shows it.
    int at = -1;
    for (int i = 0; i < g_have.npins && at < 0; i++)
        if (!k_strcmp(g_have.pins[i].path, path) && !k_strcmp(g_have.pins[i].app, a->app)) at = i;
    if (!on && at >= 0) {
        free(g_have.pins[at].path);
        memmove(&g_have.pins[at], &g_have.pins[at + 1], sizeof *g_have.pins * (size_t)(g_have.npins - at - 1));
        g_have.npins--;
    } else if (on && at < 0) {
        struct urecent_item *grown = realloc(g_have.pins, sizeof *grown * (size_t)(g_have.npins + 1));
        char *copy = strdup(path);
        if (grown) g_have.pins = grown;
        if (grown && copy) {
            g_have.pins[g_have.npins] = (struct urecent_item){ .path = copy, .pinned = 1 };
            k_strlcpy(g_have.pins[g_have.npins].app, a->app, URECENT_APP);
            g_have.npins++;
        } else {
            free(copy);
        }
    }
    if (!uworker_call(pin_run, 0, a)) { free(a->path); free(a); }
}

void wm_recent_add(const char *path, const char *app) {
    struct add *a = calloc(1, sizeof *a);
    if (!a || !(a->path = strdup(path))) { free(a); return; }
    k_strlcpy(a->app, app, sizeof a->app);
    if (!uworker_call(add_run, 0, a)) { free(a->path); free(a); }
}
