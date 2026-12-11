// lin16.c -- w16's LINEAR address space: one reservation every byte a program
// can reach through a selector lives in, and the allocator over it.
//
// Windows 3.1 in enhanced mode gave every selector a 32-bit LINEAR base, and
// a 386 program leans on that: DPMI hands out memory by linear address, and a
// Watcom Win386 program turns a 16:16 pointer into a flat one by subtracting
// selector bases. So w16 keeps one: linear LIN16_ORIGIN + n is byte n of the
// arena, a selector's linear base is where its host base sits in it, and a
// descriptor whose base was SET as a linear address (DPMI 0007h) reaches the
// arena modulo 2^32 -- through cpu16.c's mem(), which bounds every such access
// to the arena, so a 4 GiB flat selector still cannot touch host memory.
//
// THE ARENA NEVER MOVES: host pointers into it (a descriptor's base, a C
// caller's cpu16_ptr()) stay good for the program's life. It is RESERVED, not
// committed -- an anonymous mapping whose pages arrive on first touch -- so
// its size costs only what a program writes. The block list is HOST-SIDE, as
// mem16.c's local heap is, so a program writing past a block corrupts its own
// memory but never the allocator's.
#include "cpu16.h"
#include "lin16.h"
#include "snap16.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

// Windows 3.1's own arena sat above 2 GiB; a program sees bases there, and a
// linear address below it (a NULL turned flat) is outside the arena.
#define LIN16_ORIGIN 0x80000000u
// The reservation: what a 1996 game asking for 8 MB, with room for its
// copies, never comes near. It is the one fixed bound because the arena cannot
// move; running out of it LOGS, naming the request.
#define LIN16_SIZE (256u << 20)
#define LIN16_ALIGN 16u

struct lin16_ext {
    uint32_t off, size;
    uint8_t used;
};

static struct {
    uint8_t *base;
    struct lin16_ext *ext;       // every extent, used and free, in address order, tiling the arena
    unsigned n, cap;
    int warned;
} g_lin;

int lin16_init(struct cpu16 *c) { return lin16_init_at(c, LIN16_ORIGIN, 0x10000); }

int lin16_init_at(struct cpu16 *c, uint32_t origin, uint32_t reserved) {
    if (reserved < 0x10000 || reserved >= LIN16_SIZE) return -1;
    if (!g_lin.base) {
        void *p = mmap(0, LIN16_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) return -1;
        g_lin.ext = malloc(sizeof *g_lin.ext * 64);
        if (!g_lin.ext) { munmap(p, LIN16_SIZE); return -1; }
        g_lin.base = p;
        g_lin.cap = 64;
        g_lin.n = 1;
        // The first 64 KiB at least are never handed out: linear ORIGIN itself is no block's.
        g_lin.ext[0] = (struct lin16_ext){ reserved, LIN16_SIZE - reserved, 0 };
    }
    c->lin = g_lin.base;
    c->lin_size = LIN16_SIZE;
    c->lin_origin = origin;
    return 0;
}

// Room for two more extents: what one allocation can add.
static int grow_list(void) {
    if (g_lin.n + 2 <= g_lin.cap) return 0;
    struct lin16_ext *g = realloc(g_lin.ext, sizeof *g * (size_t)g_lin.cap * 2);
    if (!g) return -1;
    g_lin.ext = g;
    g_lin.cap *= 2;
    return 0;
}

static void insert_at(unsigned i, struct lin16_ext e) {
    memmove(&g_lin.ext[i + 1], &g_lin.ext[i], sizeof *g_lin.ext * (g_lin.n - i));
    g_lin.ext[i] = e;
    g_lin.n++;
}

static void remove_at(unsigned i) {
    memmove(&g_lin.ext[i], &g_lin.ext[i + 1], sizeof *g_lin.ext * (g_lin.n - i - 1));
    g_lin.n--;
}

// The used extent starting at arena offset `off`, or -1.
static int find_used(uint32_t off) {
    unsigned lo = 0, hi = g_lin.n;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (g_lin.ext[mid].off < off) lo = mid + 1;
        else hi = mid;
    }
    return lo < g_lin.n && g_lin.ext[lo].off == off && g_lin.ext[lo].used ? (int)lo : -1;
}

static uint32_t round_up(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

void *lin16_alloc(uint32_t size, uint32_t align) {
    if (!g_lin.base || size == 0) return 0;
    if (align < LIN16_ALIGN) align = LIN16_ALIGN;
    if (size > LIN16_SIZE) goto full;
    size = round_up(size, LIN16_ALIGN);
    for (unsigned i = 0; i < g_lin.n; i++) {
        struct lin16_ext *e = &g_lin.ext[i];
        if (e->used) continue;
        uint32_t at = round_up(e->off, align), pad = at - e->off;
        if (pad > e->size || e->size - pad < size) continue;
        // Up to two new extents (the padding before, the rest after): room in the list first.
        if (grow_list() < 0) return 0;
        e = &g_lin.ext[i];
        uint32_t rest = e->size - pad - size;
        if (pad) {
            e->size = pad;
            insert_at(++i, (struct lin16_ext){ at, size, 1 });
        } else {
            *e = (struct lin16_ext){ at, size, 1 };
        }
        if (rest) insert_at(i + 1, (struct lin16_ext){ at + size, rest, 0 });
        uint8_t *p = g_lin.base + at;
        memset(p, 0, size);
        return p;
    }
full:
    if (!g_lin.warned) {
        g_lin.warned = 1;
        fprintf(stderr, "w16: the linear arena (%u MiB) has no room for %u bytes\n", LIN16_SIZE >> 20,
                (unsigned)size);
    }
    return 0;
}

static int owned(const void *p, int *at) {
    if (!p || !g_lin.base) return 0;
    const uint8_t *b = p;
    if (b < g_lin.base || b >= g_lin.base + LIN16_SIZE) return 0;
    *at = find_used((uint32_t)(b - g_lin.base));
    return *at >= 0;
}

uint32_t lin16_size_of(const void *p) {
    int i;
    return owned(p, &i) ? g_lin.ext[i].size : 0;
}

void (*lin16_on_release)(void *p, uint32_t size);

void lin16_free(void *p) {
    int i;
    if (!owned(p, &i)) return;
    if (lin16_on_release) lin16_on_release(p, g_lin.ext[i].size);
    g_lin.ext[i].used = 0;
    if ((unsigned)i + 1 < g_lin.n && !g_lin.ext[i + 1].used) {     // merge with the next free one
        g_lin.ext[i].size += g_lin.ext[i + 1].size;
        remove_at((unsigned)i + 1);
    }
    if (i > 0 && !g_lin.ext[i - 1].used) {                          // ...and the one before
        g_lin.ext[i - 1].size += g_lin.ext[i].size;
        remove_at((unsigned)i);
    }
}

// Grown in place when the extent after it is free and big enough, else moved;
// the new bytes are zero either way.
void *lin16_realloc(void *p, uint32_t size) {
    if (!p) return lin16_alloc(size, 0);
    int i;
    if (!owned(p, &i) || size == 0) return 0;
    uint32_t old = g_lin.ext[i].size;
    size = round_up(size, LIN16_ALIGN);
    if (size <= old) return p;
    unsigned nx = (unsigned)i + 1;
    if (nx < g_lin.n && !g_lin.ext[nx].used && old + g_lin.ext[nx].size >= size) {
        uint32_t more = size - old;
        memset((uint8_t *)p + old, 0, more);
        g_lin.ext[i].size = size;
        if (g_lin.ext[nx].size == more) remove_at(nx);
        else { g_lin.ext[nx].off += more; g_lin.ext[nx].size -= more; }
        return p;
    }
    uint8_t *n = lin16_alloc(size, 0);
    if (!n) return 0;
    memcpy(n, p, old);
    lin16_free(p);
    return n;
}

int lin16_take_at(uint32_t off, uint32_t size) {
    if (!g_lin.base || size == 0 || (size & 0xFFF) || (off & 0xFFF)) return -1;
    for (unsigned i = 0; i < g_lin.n; i++) {
        struct lin16_ext *e = &g_lin.ext[i];
        if (off - e->off >= e->size) continue;            // not this extent
        if (e->used) return e->off == off && e->size == size ? 0 : -1;   // taken already, or something else's
        if (size > e->off + e->size - off || grow_list() < 0) return -1;
        e = &g_lin.ext[i];
        uint32_t end = e->off + e->size, below = off - e->off;
        if (end > off + size) insert_at(i + 1, (struct lin16_ext){ off + size, end - off - size, 0 });
        if (below) {
            g_lin.ext[i].size = below;
            insert_at(i + 1, (struct lin16_ext){ off, size, 1 });
        } else {
            g_lin.ext[i] = (struct lin16_ext){ off, size, 1 };
        }
        return 0;
    }
    return -1;
}

void *lin16_take_top(uint32_t size, uint32_t align) {
    if (!g_lin.base || !g_lin.n || size == 0 || (size & 0xFFF) || (align & (align - 1)) || align < 4096) return 0;
    unsigned i = g_lin.n;                            // the highest free extent: below what an earlier take holds
    while (i && g_lin.ext[i - 1].used) i--;
    if (!i || g_lin.ext[i - 1].size < size) return 0;
    const struct lin16_ext *e = &g_lin.ext[i - 1];
    uint32_t at = (e->off + e->size - size) & ~(align - 1);
    if (at < e->off || lin16_take_at(at, size) < 0) return 0;
    return g_lin.base + at;
}

uint32_t lin16_free_bytes(void) {
    uint64_t t = 0;
    for (unsigned i = 0; i < g_lin.n; i++)
        if (!g_lin.ext[i].used) t += g_lin.ext[i].size;
    return (uint32_t)t;
}

uint32_t lin16_largest_free(void) {
    uint32_t m = 0;
    for (unsigned i = 0; i < g_lin.n; i++)
        if (!g_lin.ext[i].used && g_lin.ext[i].size > m) m = g_lin.ext[i].size;
    return m;
}

// --- snapshots (dossnap16.h) ------------------------------------------------------------------

void lin16_snap_save_list(struct snap16_w *w) {
    snap16_tag(w, "LIST");
    snap16_u32(w, sizeof *g_lin.ext);
    snap16_u32(w, g_lin.n);
    snap16_put(w, g_lin.ext, g_lin.n * sizeof *g_lin.ext);
}

int lin16_snap_load_list(struct snap16_r *r) {
    if (snap16_rtag(r, "LIST") < 0 || snap16_rsize(r, sizeof *g_lin.ext, "the memory list") < 0) return -1;
    uint32_t n = snap16_ru32(r);
    if (r->err) return -1;
    if (!g_lin.base || !n || n > (r->n - r->at) / sizeof *g_lin.ext) {
        snap16_bad(r, "the snapshot's memory list is damaged");
        return -1;
    }
    unsigned cap = g_lin.cap;
    while (cap < n + 2) cap *= 2;
    struct lin16_ext *e = malloc(sizeof *e * cap);
    if (!e) { snap16_bad(r, "no memory to restore the snapshot"); return -1; }
    snap16_get(r, e, n * sizeof *e);
    // The extents must tile the arena from where its first one starts, as the allocator keeps them.
    uint64_t at = e[0].off;
    for (uint32_t i = 0; i < n && !r->err; i++) {
        if (e[i].off != at || !e[i].size) snap16_bad(r, "the snapshot's memory list is damaged");
        at += e[i].size;
    }
    if (!r->err && at != LIN16_SIZE) snap16_bad(r, "the snapshot's memory list is damaged");
    if (r->err) { free(e); return -1; }
    free(g_lin.ext);
    g_lin.ext = e;
    g_lin.n = n;
    g_lin.cap = cap;
    return 0;
}

// A page of the arena, zero or written: zero pages are only marked, so an untouched block costs a byte
// a page and its reservation stays uncommitted.
#define SNAP_PAGE 4096u

static int zero_page(const uint8_t *p, uint32_t n) {
    static const uint8_t z[SNAP_PAGE];
    return !memcmp(p, z, n);
}

static void save_span(struct snap16_w *w, uint32_t off, uint32_t len) {
    snap16_u32(w, off);
    snap16_u32(w, len);
    for (uint32_t at = 0; at < len; at += SNAP_PAGE) {
        uint32_t n = len - at < SNAP_PAGE ? len - at : SNAP_PAGE;
        uint8_t zero = (uint8_t)zero_page(g_lin.base + off + at, n);
        snap16_put(w, &zero, 1);
        if (!zero) snap16_put(w, g_lin.base + off + at, n);
    }
}

void lin16_snap_save_bytes(struct snap16_w *w, uint32_t skip_off, uint32_t skip_len) {
    snap16_tag(w, "BYTE");
    uint32_t spans = 1;
    for (unsigned i = 0; i < g_lin.n; i++)
        spans += g_lin.ext[i].used && !(skip_len && g_lin.ext[i].off == skip_off);
    snap16_u32(w, spans);
    save_span(w, 0, g_lin.ext[0].off);               // what lies below the first extent: DOS's megabyte
    for (unsigned i = 0; i < g_lin.n; i++)
        if (g_lin.ext[i].used && !(skip_len && g_lin.ext[i].off == skip_off))
            save_span(w, g_lin.ext[i].off, g_lin.ext[i].size);
}

int lin16_snap_load_bytes(struct snap16_r *r) {
    if (snap16_rtag(r, "BYTE") < 0) return -1;
    uint32_t spans = snap16_ru32(r);
    for (uint32_t s = 0; s < spans && !r->err; s++) {
        uint32_t off = snap16_ru32(r), len = snap16_ru32(r);
        if (r->err) break;
        if (off > LIN16_SIZE || len > LIN16_SIZE - off) { snap16_bad(r, "the snapshot's memory is damaged"); break; }
        for (uint32_t at = 0; at < len && !r->err; at += SNAP_PAGE) {
            uint32_t n = len - at < SNAP_PAGE ? len - at : SNAP_PAGE;
            uint8_t zero = 0;
            snap16_get(r, &zero, 1);
            // A page already zero is left alone: reading an untouched page commits nothing, writing would.
            if (zero) { if (!zero_page(g_lin.base + off + at, n)) memset(g_lin.base + off + at, 0, n); }
            else snap16_get(r, g_lin.base + off + at, n);
        }
    }
    return r->err ? -1 : 0;
}
