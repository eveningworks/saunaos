// The directory-attribute cache -- kernel/dirattr.h has the contract.
//
// Direct-mapped and fixed: a CACHE, whose bound is its job -- a path that
// misses is asked of its backend, as every path was before. Each slot is
// its own sequence count, so a reader takes nothing and a writer claims
// the slot with one compare-exchange, skipping the fill if another holds it.
#include "dirattr.h"
#include "fswatch.h"   // fswatch_hash()
#include "mount.h"     // mount_epoch()
#include "string.h"
#include "percpu.h"    // this_cpu_add()
#include "smp.h"       // smp_cpu_at(), for the sums

#define SLOTS 256
#define PATH_INLINE 224   // a 256-byte slot; a longer folder is never cached

struct slot {
    uint32_t seq;   // odd while written
    uint16_t len;   // 0: empty -- no path is empty
    uint16_t mode;
    uint32_t uid, gid;
    struct dirattr_stamp at;
    char path[PATH_INLINE];
};

static struct slot g_slot[SLOTS];
static uint64_t g_bucket[SLOTS];   // dirattr_forget(), one per slot
static uint32_t g_gen;             // dirattr_forget_all()
static uint64_t g_fills, g_too_long;   // hits and misses are per core (percpu.h)

static unsigned slot_of(const char *path) {
    uint64_t h;
    fswatch_hash(path, &h, 0);
    return (unsigned)(h % SLOTS);
}

static void count(uint64_t *c) { __atomic_fetch_add(c, 1, __ATOMIC_RELAXED); }

void dirattr_stamp(const char *path, struct dirattr_stamp *s) {
    s->gen = __atomic_load_n(&g_gen, __ATOMIC_ACQUIRE);
    s->epoch = mount_epoch();
    s->bucket = __atomic_load_n(&g_bucket[slot_of(path)], __ATOMIC_ACQUIRE);
}

int dirattr_get(const char *path, struct fs_stat_info *out) {
    size_t len = k_strlen(path);
    unsigned i = slot_of(path);
    struct slot *e = &g_slot[i];
    uint32_t s = __atomic_load_n(&e->seq, __ATOMIC_ACQUIRE);
    if (len >= PATH_INLINE || (s & 1) || e->len != len || k_memcmp(e->path, path, len)) {
        this_cpu_add(dirattr_misses, 1);
        return 0;
    }
    uint16_t mode = e->mode;
    uint32_t uid = e->uid, gid = e->gid;
    struct dirattr_stamp at = e->at;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);   // every read above before the re-read
    struct dirattr_stamp now;
    dirattr_stamp(path, &now);
    if (__atomic_load_n(&e->seq, __ATOMIC_RELAXED) != s || at.gen != now.gen ||
        at.epoch != now.epoch || at.bucket != now.bucket) {
        this_cpu_add(dirattr_misses, 1);
        return 0;
    }
    k_memset(out, 0, sizeof *out);
    out->mode = mode;
    out->uid = uid;
    out->gid = gid;
    out->is_dir = 1;
    out->nlink = 1;
    this_cpu_add(dirattr_hits, 1);
    return 1;
}

void dirattr_put(const char *path, const struct fs_stat_info *st, const struct dirattr_stamp *s) {
    if (!st->is_dir) return;
    size_t len = k_strlen(path);
    if (!len) return;
    if (len >= PATH_INLINE) { count(&g_too_long); return; }
    struct slot *e = &g_slot[slot_of(path)];
    uint32_t s0 = __atomic_load_n(&e->seq, __ATOMIC_RELAXED);
    if ((s0 & 1) || !__atomic_compare_exchange_n(&e->seq, &s0, s0 + 1, 0, __ATOMIC_ACQ_REL,
                                                  __ATOMIC_RELAXED))
        return;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);   // the odd count before any field store
    e->len = (uint16_t)len;
    k_memcpy(e->path, path, len);
    e->mode = st->mode;
    e->uid = st->uid;
    e->gid = st->gid;
    e->at = *s;
    __atomic_store_n(&e->seq, s0 + 2, __ATOMIC_RELEASE);
    count(&g_fills);
}

void dirattr_forget_all(void) { __atomic_fetch_add(&g_gen, 1, __ATOMIC_RELEASE); }

void dirattr_forget(const char *path) {
    __atomic_fetch_add(&g_bucket[slot_of(path)], 1, __ATOMIC_RELEASE);
}

void dirattr_counts(struct dirattr_counts *out) {
    out->hits = out->misses = 0;
    for (int i = 0; i < smp_cpu_count(); i++) {   // each core's may move under the sum
        const struct cpu *c = smp_cpu_at(i);
        if (!c) continue;
        out->hits += __atomic_load_n(&c->dirattr_hits, __ATOMIC_RELAXED);
        out->misses += __atomic_load_n(&c->dirattr_misses, __ATOMIC_RELAXED);
    }
    out->fills = __atomic_load_n(&g_fills, __ATOMIC_RELAXED);
    out->too_long = __atomic_load_n(&g_too_long, __ATOMIC_RELAXED);
}
