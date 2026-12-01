// Every event captured, kept until the store passes its size. The kernel's
// record is copied whole -- head and strings -- into CHUNKS, and the oldest
// chunk goes when the store is full: memory goes back to the allocator a
// chunk at a time, and no record is ever moved. Procmon's history depth,
// dropped from the front as its "Drop oldest events" does.
#include <stdlib.h>
#include <string.h>
#include "pm_internal.h"

#define CHUNK_MAX (1u << 20)   // a chunk, at most; a quarter of a small store

struct chunk {
    uint8_t *mem;
    size_t used, size;
    uint64_t first, n;         // its events' numbers: first .. first + n
};

static struct chunk *g_ch;     // oldest first, from g_ch_start
static size_t g_ch_start, g_ch_n, g_ch_cap;

// Each kept event's record, by number: g_ev[g_ev_start + (ev - g_first)].
static const struct pmon_rec **g_ev;
static size_t g_ev_start, g_ev_n, g_ev_cap;

static uint64_t g_first, g_evicted;
static size_t g_bytes, g_cap = 32u << 20;
static int g_class_n[PMON_CLASS_COUNT];

static size_t chunk_size(void) {
    size_t s = g_cap / 4;
    if (s > CHUNK_MAX) s = CHUNK_MAX;
    // Room for the longest record (two strings of PMON_STR_MAX) at least.
    if (s < 3 * PMON_STR_MAX) s = 3 * PMON_STR_MAX;
    return s;
}

static void drop_oldest(void) {
    if (!g_ch_n) return;
    struct chunk *c = &g_ch[g_ch_start];
    for (uint64_t k = 0; k < c->n; k++) {
        const struct pmon_rec *r = g_ev[g_ev_start + k];
        if (r->cls < PMON_CLASS_COUNT) g_class_n[r->cls]--;
    }
    g_ev_start += c->n;
    g_ev_n -= c->n;
    g_first += c->n;
    g_evicted += c->n;
    g_bytes -= c->size;
    free(c->mem);
    g_ch_start++;
    g_ch_n--;
}

void pm_store_set_cap(size_t bytes) {
    g_cap = bytes;
    while (g_ch_n > 1 && g_bytes > g_cap) drop_oldest();
}

size_t pm_store_cap(void) { return g_cap; }
size_t pm_store_bytes(void) { return g_bytes; }

void pm_store_clear(void) {
    while (g_ch_n) drop_oldest();
    g_ch_start = g_ev_start = 0;
    g_evicted = 0;
    g_first = pm_store_end();   // numbers keep counting: an old number never comes back
}

// Room for one more element at the end of a deque that starts at *start:
// the live part moves to the front once the dead part is half of it all.
static int deque_room(void **arr, size_t *start, size_t *n, size_t *cap, size_t size) {
    if (*start + *n < *cap) return 1;
    if (*start && *start >= *n) {
        memmove(*arr, (char *)*arr + *start * size, *n * size);
        *start = 0;
        return 1;
    }
    size_t want = *cap ? *cap * 2 : 1024;
    void *m = realloc(*arr, want * size);
    if (!m) return 0;
    *arr = m;
    *cap = want;
    return 1;
}

int pm_store_add(const struct pmon_rec *r, int slot) {
    size_t len = r->len;
    struct chunk *c = g_ch_n ? &g_ch[g_ch_start + g_ch_n - 1] : 0;
    if (!c || c->used + len > c->size) {
        size_t size = chunk_size();
        // FULL: the oldest go first, so the new chunk fits under the cap.
        while (g_ch_n && g_bytes + size > g_cap) drop_oldest();
        if (!deque_room((void **)&g_ch, &g_ch_start, &g_ch_n, &g_ch_cap, sizeof *g_ch)) return 0;
        uint8_t *mem = malloc(size);
        if (!mem) return 0;
        c = &g_ch[g_ch_start + g_ch_n++];
        c->mem = mem;
        c->used = 0;
        c->size = size;
        c->first = pm_store_end();
        c->n = 0;
        g_bytes += size;
    }
    if (!deque_room((void **)&g_ev, &g_ev_start, &g_ev_n, &g_ev_cap, sizeof *g_ev)) return 0;
    struct pmon_rec *d = (struct pmon_rec *)(c->mem + c->used);
    memcpy(d, r, len);
    d->pad = (uint32_t)slot;
    c->used += len;
    c->n++;
    g_ev[g_ev_start + g_ev_n++] = d;
    if (r->cls < PMON_CLASS_COUNT) g_class_n[r->cls]++;
    return 1;
}

uint64_t pm_store_first(void) { return g_first; }
uint64_t pm_store_end(void) { return g_first + g_ev_n; }

const struct pmon_rec *pm_store_get(uint64_t ev) {
    if (ev < g_first || ev >= g_first + g_ev_n) return 0;
    return g_ev[g_ev_start + (size_t)(ev - g_first)];
}

uint64_t pm_store_evicted(void) { return g_evicted; }

int pm_store_class_count(int cls) {
    return cls > 0 && cls < PMON_CLASS_COUNT ? g_class_n[cls] : 0;
}
