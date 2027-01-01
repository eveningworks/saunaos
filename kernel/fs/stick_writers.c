// See stick_writers.h. A flat table: a handful of entries on a machine with
// a stick in it, none on one without.
#include "stick_writers.h"
#include "mount.h"
#include "heap.h"
#include "spinlock.h"
#include "string.h"

struct writer {
    const struct mount *m;
    uint32_t gen;
    int tgid;
    uint32_t flight;   // the settle carrying its changes, 0 for none
    uint8_t owed, failed;
};

static struct spinlock g_lock;
static struct writer *g_w;
static int g_n, g_cap;
static uint32_t g_flight;

static int idle(const struct writer *w) { return !w->owed && !w->flight && !w->failed; }

// Entry `i` goes when nothing is left to say; 1 when it did, and another
// entry may now be at `i`.
static int drop_idle(int i) {
    if (!idle(&g_w[i])) return 0;
    g_w[i] = g_w[--g_n];
    return 1;
}

int stick_wrote(const struct mount *m, int tgid) {
    struct writer *more = 0;
    for (;;) {
        uint64_t fl = spin_lock_irqsave(&g_lock);
        struct writer *w = 0;
        for (int i = 0; i < g_n && !w; i++)
            if (g_w[i].m == m && g_w[i].gen == m->gen && g_w[i].tgid == tgid) w = &g_w[i];
        int cap = g_cap;
        struct writer *old = 0;
        if (!w && g_n == g_cap && more) {
            if (g_n) k_memcpy(more, g_w, (size_t)g_n * sizeof *more);
            old = g_w;
            g_w = more;
            g_cap = cap = cap ? cap * 2 : 8;
            more = 0;
        }
        if (!w && g_n < g_cap) {
            w = &g_w[g_n++];
            *w = (struct writer){ .m = m, .gen = m->gen, .tgid = tgid };
        }
        if (w) w->owed = 1;
        spin_unlock_irqrestore(&g_lock, fl);
        kfree(old);
        if (w) { kfree(more); return 1; }
        // Full: a bigger one, made with the lock down. The table may grow
        // meanwhile, and then this one is of the wrong size.
        kfree(more);
        more = kmalloc((size_t)(cap ? cap * 2 : 8) * sizeof *more);
        if (!more) return 0;
        fl = spin_lock_irqsave(&g_lock);
        int same = g_cap == cap;
        spin_unlock_irqrestore(&g_lock, fl);
        if (!same) { kfree(more); more = 0; }
    }
}

uint32_t stick_settle_begin(const struct mount *m) {
    uint64_t fl = spin_lock_irqsave(&g_lock);
    uint32_t id = ++g_flight ? g_flight : ++g_flight;
    for (int i = 0; i < g_n; i++) {
        struct writer *w = &g_w[i];
        if (w->m != m || w->gen != m->gen || !(w->owed || w->flight)) continue;
        w->owed = 0;
        w->flight = id;
    }
    spin_unlock_irqrestore(&g_lock, fl);
    return id;
}

void stick_settle_end(uint32_t flight, int ok) {
    uint64_t fl = spin_lock_irqsave(&g_lock);
    for (int i = 0; i < g_n; ) {
        struct writer *w = &g_w[i];
        if (w->flight == flight) {
            w->flight = 0;
            if (!ok) w->failed = 1;
            if (drop_idle(i)) continue;
        }
        i++;
    }
    spin_unlock_irqrestore(&g_lock, fl);
}

const struct mount *stick_waits(int tgid, const struct mount *but, uint32_t *gen) {
    if (!__atomic_load_n(&g_n, __ATOMIC_RELAXED)) return 0;   // its own entry, it made itself
    const struct mount *m = 0;
    uint64_t fl = spin_lock_irqsave(&g_lock);
    for (int i = 0; i < g_n && !m; i++)
        if (g_w[i].tgid == tgid && g_w[i].m != but) { m = g_w[i].m; *gen = g_w[i].gen; }
    spin_unlock_irqrestore(&g_lock, fl);
    return m;
}

int stick_unsettled(int tgid, const struct mount *m) {
    int yes = 0;
    uint64_t fl = spin_lock_irqsave(&g_lock);
    for (int i = 0; i < g_n; i++)
        if (g_w[i].tgid == tgid && g_w[i].m == m && (g_w[i].owed || g_w[i].flight)) yes = 1;
    spin_unlock_irqrestore(&g_lock, fl);
    return yes;
}

int stick_take_failure(int tgid, const struct mount *m) {
    if (!__atomic_load_n(&g_n, __ATOMIC_RELAXED)) return 0;
    int failed = 0;
    uint64_t fl = spin_lock_irqsave(&g_lock);
    for (int i = 0; i < g_n; ) {
        struct writer *w = &g_w[i];
        if (w->tgid == tgid && (!m || w->m == m) && w->failed) {
            failed = 1;
            w->failed = 0;
            if (drop_idle(i)) continue;
        }
        i++;
    }
    spin_unlock_irqrestore(&g_lock, fl);
    return failed;
}

static void forget(int tgid, const struct mount *m) {
    uint64_t fl = spin_lock_irqsave(&g_lock);
    for (int i = 0; i < g_n; ) {
        if (m ? g_w[i].m == m : g_w[i].tgid == tgid) g_w[i] = g_w[--g_n];
        else i++;
    }
    spin_unlock_irqrestore(&g_lock, fl);
}
void stick_forget_process(int tgid) { forget(tgid, 0); }
void stick_forget_mount(const struct mount *m) { forget(0, m); }
