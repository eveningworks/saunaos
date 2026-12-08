// See icon_cache.h.
#include "media/icon_cache.h"
// ulog(), not the WM's logger: this moved out of userland/apps/system/toywm/ when the
// toolkit's sidebar needed icons too, and a library that logs through
// one app's helper is a library only that app can link.
#include "base/ulog.h"
#include "string.h"
#include "kfmt.h"
#include <stdlib.h>   // realloc, for a batch

#define ICON_DIR       "/usr/share/icons"
#define ICON_NAME_MAX  24

// THE CACHE GROWS TO FIT the files x the sizes drawn -- every fixed cap
// here has been under the working set. An entry is its own allocation,
// so icon_get()'s pointer stays put however the table grows. A NAME THAT
// IS NOT THERE is the one thing a client chooses freely (a notification's
// icon), so those entries are a pool of ICON_MISSING_MAX, reused oldest
// first -- safe, as icon_get() hands out no pointer for one.
#define ICON_MISSING_MAX 64

struct icon_entry {
    char name[ICON_NAME_MAX];
    int size;
    int missing;          // looked for and not there: remembered, so a
                          // fallback icon costs one failed open, not one
                          // per frame
    struct uimg img;      // scaled to `size`; px is NULL when missing
    int deferred;         // its decode is on a worker: missing until installed
};

static struct icon_entry **g_cache;
static int g_count, g_cap;
static unsigned long g_inline;       // decodes icon_get() did itself
static unsigned long g_misses;       // ...and misses it queued instead: a placeholder drawn
static int g_defer;                  // icon_cache_defer(): a miss is queued, not decoded
static struct icon_batch g_deferred; // ...here, until icon_cache_take_deferred()

void icon_cache_invalidate(void) {
    for (int i = 0; i < g_count; i++) {
        uimg_free(&g_cache[i]->img);
        free(g_cache[i]);
    }
    g_count = 0;
}

int icon_cache_count(void) { return g_count; }

static struct icon_entry *find(const char *name, int size) {
    for (int i = 0; i < g_count; i++)
        if (g_cache[i]->size == size && k_strcmp(g_cache[i]->name, name) == 0)
            return g_cache[i];
    return NULL;
}

// A not-found entry to reuse once ICON_MISSING_MAX of them are kept, or NULL.
static struct icon_entry *reuse_missing(void) {
    static int next;
    int n = 0, first = -1;
    for (int i = 0; i < g_count; i++)
        if (g_cache[i]->missing && !g_cache[i]->deferred) {
            n++;
            if (first < 0 && i >= next) first = i;
        }
    if (n < ICON_MISSING_MAX) return NULL;
    if (first < 0)
        for (int i = 0; i < g_count && first < 0; i++)
            if (g_cache[i]->missing && !g_cache[i]->deferred) first = i;
    static int said;
    if (!said++) ulogf("icons: %d names not found -- reusing their entries\n", n);
    next = first + 1;
    return g_cache[first];
}

// A new entry for (name, size), missing until decoded; NULL when memory
// ran out (logged once -- the caller draws its letter tile).
static struct icon_entry *add(const char *name, int size) {
    struct icon_entry *e = reuse_missing();
    if (e) {
        uimg_free(&e->img);
        k_memset(e, 0, sizeof *e);
        k_strlcpy(e->name, name, sizeof e->name);
        e->size = size;
        e->missing = 1;
        return e;
    }
    if (g_count == g_cap) {
        int cap = g_cap ? 2 * g_cap : 128;
        struct icon_entry **t = realloc(g_cache, (size_t)cap * sizeof *t);
        if (!t) goto oom;
        g_cache = t;
        g_cap = cap;
    }
    e = calloc(1, sizeof *e);
    if (!e) goto oom;
    k_strlcpy(e->name, name, sizeof e->name);
    e->size = size;
    e->missing = 1;
    g_cache[g_count++] = e;
    return e;
oom: {
        static int said;
        if (!said++) ulogf("icons: out of memory caching %s at %d\n", name, size);
        return NULL;
    }
}

// The file for `name`, decoded and scaled into *out: 0, or -1 (logged).
// Touches no cache state, so any thread may call it.
static int decode(const char *name, int size, struct uimg *out) {
    char path[64];
    k_snprintf(path, sizeof path, "%s/%s.qoi", ICON_DIR, name);
    struct uimg master;
    if (uimg_load(path, &master) < 0) {
        // Logged ONCE per (name, size), because the entry is kept as a
        // negative result -- an icon that is missing must not produce a
        // line per repaint.
        ulogf("icons: %s not loaded -- %s\n", path, uimg_last_error());
        return -1;
    }
    int rc = uimg_scale(&master, size, size, out);
    uimg_free(&master);
    if (rc < 0) {
        ulogf("icons: %s could not be scaled to %d -- %s\n", path, size,
                uimg_last_error());
        return -1;
    }
    return 0;
}

const struct uimg *icon_get(const char *name, int size) {
    if (!name || !name[0] || size <= 0) return NULL;

    struct icon_entry *e = find(name, size);
    if (e) return e->missing ? NULL : &e->img;
    if (!(e = add(name, size))) return NULL;

    // DEFERRED: missing until the batch it joined is installed -- the
    // caller draws its letter tile meanwhile, as for an icon with no file.
    // A batch that could not take it decodes here after all.
    if (g_defer && icon_batch_add(&g_deferred, name, size)) { e->deferred = 1; g_misses++; return NULL; }
    g_inline++;
    if (decode(name, size, &e->img) == 0) e->missing = 0;
    return e->missing ? NULL : &e->img;
}

void icon_cache_defer(int on) { g_defer = on; }

int icon_cache_take_deferred(struct icon_batch *out) {
    *out = g_deferred;
    g_deferred.items = 0;
    g_deferred.n = g_deferred.cap = 0;
    return out->n;
}

// ---- batches -------------------------------------------------------------

struct icon_batch_item {
    char name[ICON_NAME_MAX];
    int size;
    int rc;               // decode()'s answer, once decoded
    struct uimg img;
};

int icon_batch_add(struct icon_batch *b, const char *name, int size) {
    if (!b || !name || !name[0] || size <= 0) return 0;
    for (int i = 0; i < b->n; i++)
        if (b->items[i].size == size && k_strcmp(b->items[i].name, name) == 0) return 1;
    if (b->n == b->cap) {
        int cap = b->cap ? 2 * b->cap : 32;
        struct icon_batch_item *g = realloc(b->items, (size_t)cap * sizeof *g);
        if (!g) return 0;
        b->items = g;
        b->cap = cap;
    }
    struct icon_batch_item *it = &b->items[b->n++];
    k_memset(it, 0, sizeof *it);
    k_strlcpy(it->name, name, sizeof it->name);
    it->size = size;
    it->rc = -1;
    return 1;
}

int icon_cache_sizes(int *out, int max) {
    int n = 0;
    for (int i = 0; i < g_count; i++) {
        int seen = 0;
        for (int k = 0; k < n; k++) seen |= out[k] == g_cache[i]->size;
        if (!seen && n < max) out[n++] = g_cache[i]->size;
    }
    return n;
}

void icon_batch_decode(struct icon_batch *b) {
    for (int i = 0; b && i < b->n; i++)
        b->items[i].rc = decode(b->items[i].name, b->items[i].size, &b->items[i].img);
}

void icon_cache_install(struct icon_batch *b) {
    for (int i = 0; b && i < b->n; i++) {
        struct icon_batch_item *it = &b->items[i];
        struct icon_entry *e = find(it->name, it->size);
        if (!e) {
            if (!(e = add(it->name, it->size))) continue;   // its pixels freed with the batch
        } else {
            uimg_free(&e->img);
        }
        e->missing = it->rc != 0;
        e->deferred = 0;
        e->img = it->img;           // the batch's pixels move into the cache
        k_memset(&it->img, 0, sizeof it->img);
    }
    icon_batch_free(b);
}

void icon_batch_free(struct icon_batch *b) {
    if (!b) return;
    for (int i = 0; i < b->n; i++) uimg_free(&b->items[i].img);
    free(b->items);
    b->items = 0;
    b->n = b->cap = 0;
}

unsigned long icon_cache_inline_decodes(void) { return g_inline; }
unsigned long icon_cache_deferred_misses(void) { return g_misses; }
