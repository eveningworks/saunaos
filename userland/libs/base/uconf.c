// See base/uconf.h.
#include <stdlib.h>
#include "base/uconf.h"
#include "rt/sys.h"
#include "rt/ulock.h"
#include "base/ulistdir.h"   // uconf_warm()
#include <string.h>
#include <stdio.h>   // snprintf, for the said-once lines
#include <unistd.h>  // geteuid: root has no person's layer

static void *mem_alloc(unsigned long n) { return malloc(n); }
static void mem_free(void *p) { free(p); }
const struct etc_config_mem uconf_mem = { mem_alloc, mem_free };

static void say_once(int *said, const char *fmt, const char *path, unsigned long long a,
                     unsigned long long b) {
    if (*said) return;
    *said = 1;
    char line[200];
    snprintf(line, sizeof line, fmt, path, a, b);
    sys_eprint(line);
}

static int g_over_said;

// THE WHOLE FILE, AT ITS SIZE: fstat() sizes the first allocation, and a
// file that turns out longer (it grew in between) grows the buffer
// rather than being cut. Past ETC_CONFIG_FILE_MAX it is refused -- the
// same contract, and the same reason, as the kernel's fs_read_into():
// half a config file parses as a whole one with keys missing.
static int read_whole(const char *path, struct etc_config_buf *buf) {
    int fd = sys_open(path, 0);
    if (fd < 0) return 0;
    struct sys_stat st;
    uint64_t want = sys_fstat(fd, &st) == 0 ? st.size : 0;
    if (want > ETC_CONFIG_FILE_MAX) {
        sys_close(fd);
        say_once(&g_over_said, "uconf: %s is %llu bytes, over the %llu a config file "
                 "may be -- not read (said once a process)\n", path, want,
                 ETC_CONFIG_FILE_MAX);
        return 0;
    }
    uint32_t cap = (uint32_t)want + 2, total = 0;   // +2: a byte to see growth by, and the NUL
    char *d = malloc(cap);
    for (;;) {
        if (!d) { sys_close(fd); return 0; }
        if (total + 1 >= cap) {
            if (total > ETC_CONFIG_FILE_MAX) {
                free(d);
                sys_close(fd);
                say_once(&g_over_said, "uconf: %s grew past %llu bytes while read, "
                         "over the %llu a config file may be -- not read\n", path,
                         (unsigned long long)total, ETC_CONFIG_FILE_MAX);
                return 0;
            }
            uint32_t ncap = cap * 2 > ETC_CONFIG_FILE_MAX + 2 ? ETC_CONFIG_FILE_MAX + 2 : cap * 2;
            char *g = realloc(d, ncap);
            if (!g) { free(d); d = 0; continue; }
            d = g;
            cap = ncap;
        }
        int64_t n = sys_read(fd, d + total, cap - 1 - total);
        if (n < 0) { free(d); sys_close(fd); return 0; }
        if (n == 0) break;
        total += (uint32_t)n;
    }
    sys_close(fd);
    if (total == 0) { free(d); return 0; }   // empty: no document, as before
    d[total] = '\0';
    buf->data = d;
    buf->size = total;
    buf->valid = 1;
    buf->mem = &uconf_mem;
    return 1;
}

// ---- the per-process cache ---------------------------------------------
//
// A file is re-read only when its fs_generation_of() moved: one syscall
// and a copy instead of an open, the reads and a close -- and a disk read
// each, with no page cache under them. Per key, that was toywm re-reading
// /etc/desktop.conf ~35 times per window opened, and System Settings a
// settings.d file 248 times per launch (the dconf shape: readers keep the
// document and a cheap "is it stale" check). A missing file is cached
// too: creating it moves its generation.
//
// THE GENERATION IS THE PATH'S, NOT THE FILE'S: a write through a HARD
// LINK to the same file moves only the link's, and this keeps answering
// the old text -- the blind spot every fs_generation_of() watcher has.
// The generation is read BEFORE the file, so a write in between is
// cached under the old number and re-read next time, never the reverse.
//
// EACH SLOT HOLDS ITS DOCUMENT AT ITS OWN SIZE, under a total-bytes cap
// (UCONF_CACHE_BYTES): eight 1 MiB files would otherwise be 8 MiB of
// every process that read them. A new document evicts the least
// recently used until it fits, and one over the whole cap is not kept;
// the first time either happens it is said, once a process. THE SLOT
// TABLE GROWS -- a reader of settings touches one /etc/settings.d file
// per setting, and the compositor's sixty-odd thrashed a fixed eight, so
// every lookup was a read again.
#define UCONF_CACHE_BYTES (256u * 1024u)

struct uconf_slot {
    char *path;             // malloc'd; NULL = empty
    long long gen;
    uint32_t stamp;         // LRU: the smallest goes
    uint32_t size;
    int valid;              // 0: the file was missing, and that is cached
    char *data;             // malloc'd at size + 1 when valid
};

static struct uconf_slot *g_slots;
static int g_nslots, g_capslots;
static uint32_t g_stamp, g_bytes, g_cap = UCONF_CACHE_BYTES;
static unsigned long long g_cap_hits;
static int g_cap_said;               // times the cap was reported: 0 or 1
static volatile int g_lock;          // a process may ask from two threads (webcontent)
// Reads by ONE named thread (uconf_count_thread()): no __thread here --
// libbase.so is built for local-exec TLS, which a shared object cannot use.
static volatile int g_count_tid;
static unsigned long long g_tid_reads;

static void lock(void)   { ulock_take(&g_lock); }
static void unlock(void) { ulock_drop(&g_lock); }

uint32_t uconf_cache_set_cap(uint32_t bytes) {
    lock();
    uint32_t was = g_cap;
    g_cap = bytes;
    unlock();
    return was;
}

unsigned long long uconf_cache_cap_hits(void) { return g_cap_hits; }
int uconf_cache_cap_said(void) { return g_cap_said; }
void uconf_count_thread(void) { g_count_tid = sys_gettid(); }

// THE TRUSTED THREAD (uconf.h): the counted thread, answered from the
// cache without asking whether a file moved.
static volatile int g_trust;
void uconf_trust_cache(int on) { g_trust = on; }
static int trusted_here(void) { return g_trust && g_count_tid && sys_gettid() == g_count_tid; }
int uconf_trusted_here(void) { return trusted_here(); }

// A cached path's generation, or 0 when it is not cached.
static long long cached_gen(const char *path) {
    long long g = 0;
    lock();
    for (int i = 0; i < g_nslots; i++)
        if (g_slots[i].path && !strcmp(g_slots[i].path, path)) { g = g_slots[i].gen; break; }
    unlock();
    return g;
}

// The generation the cache would be checked against: the cached one on the
// trusted thread, the file's own everywhere else.
static long long gen_of(const char *path) {
    long long g = trusted_here() ? cached_gen(path) : 0;
    return g ? g : sys_fs_generation_of(path);
}
unsigned long long uconf_thread_reads(void) { return g_tid_reads; }

int uconf_cache_slots(void) {
    lock();
    int n = 0;
    for (int i = 0; i < g_nslots; i++) n += g_slots[i].path != 0;
    unlock();
    return n;
}

static void drop_slot(struct uconf_slot *s) {
    if (s->valid) g_bytes -= s->size;
    free(s->data);
    free(s->path);
    memset(s, 0, sizeof *s);
}

// Under the lock; the message waits for unlock(), sys_eprint is a syscall.
static int note_cap_hit(void) {
    g_cap_hits++;
    if (g_cap_said) return 0;
    g_cap_said++;           // counts what was SAID: etc_config_test holds it at 1
    return 1;
}

static void say_cap(const char *path, uint32_t size) {
    char line[200];
    snprintf(line, sizeof line, "uconf: the config cache is at its %u-byte cap keeping "
             "%s (%u bytes); older files are dropped and read again (said once)\n",
             (unsigned)g_cap, path, (unsigned)size);
    sys_eprint(line);
}

// 1 = answered from the cache into `buf`.
// `any`: whatever generation the slot holds (the trusted thread's ask).
static int cache_get(const char *path, long long gen, int any, struct etc_config_buf *buf) {
    int hit = 0;
    lock();
    for (int i = 0; i < g_nslots; i++) {
        struct uconf_slot *s = &g_slots[i];
        if (s->path && (any || s->gen == gen) && !strcmp(s->path, path)) {
            // A copy the caller frees: the slot may be dropped while the
            // caller still parses, and the caller may be another thread.
            if (s->valid && !etc_config_buf_copy(buf, s->data, s->size, &uconf_mem)) break;
            s->stamp = ++g_stamp;
            hit = 1;
            break;
        }
    }
    unlock();
    return hit;
}

// Under the lock: the path's slot, else an empty one, else a new one;
// NULL only when the table could not grow (the LRU is reused then).
static struct uconf_slot *slot_for(const char *path) {
    for (int i = 0; i < g_nslots; i++)
        if (g_slots[i].path && !strcmp(g_slots[i].path, path)) return &g_slots[i];   // its stale copy
    for (int i = 0; i < g_nslots; i++)
        if (!g_slots[i].path) return &g_slots[i];
    if (g_nslots == g_capslots) {
        int cap = g_capslots ? 2 * g_capslots : 16;
        struct uconf_slot *g = realloc(g_slots, (size_t)cap * sizeof *g);
        if (g) { g_slots = g; g_capslots = cap; }
    }
    if (g_nslots < g_capslots) {
        memset(&g_slots[g_nslots], 0, sizeof g_slots[0]);
        return &g_slots[g_nslots++];
    }
    struct uconf_slot *v = g_nslots ? &g_slots[0] : 0;
    for (int i = 1; i < g_nslots; i++)
        if (g_slots[i].stamp < v->stamp) v = &g_slots[i];
    return v;
}

static void cache_put(const char *path, long long gen, const struct etc_config_buf *buf) {
    uint32_t size = buf->valid ? buf->size : 0;
    char *copy = 0;
    if (buf->valid) {
        if (size > g_cap) {
            lock();
            int say = note_cap_hit();
            unlock();
            if (say) say_cap(path, size);
            return;
        }
        copy = malloc(size + 1);
        if (!copy) return;
        memcpy(copy, buf->data, size);
        copy[size] = '\0';
    }
    char *name = strdup(path);
    if (!name) { free(copy); return; }
    int say = 0;
    lock();
    struct uconf_slot *v = slot_for(path);
    if (!v) { unlock(); free(copy); free(name); return; }
    // A slot already holding a NEWER copy (another thread read the file
    // after this one sampled its generation) is left alone.
    if (v->path && v->gen > gen && !strcmp(v->path, path)) {
        unlock(); free(copy); free(name); return;
    }
    drop_slot(v);
    while (g_bytes + size > g_cap) {
        struct uconf_slot *o = 0;
        for (int i = 0; i < g_nslots; i++)
            if (g_slots[i].valid && (!o || g_slots[i].stamp < o->stamp)) o = &g_slots[i];
        if (!o) break;
        drop_slot(o);
        say |= note_cap_hit();
    }
    v->path = name;
    v->gen = gen;
    v->stamp = ++g_stamp;
    v->valid = buf->valid;
    v->size = size;
    v->data = copy;
    g_bytes += size;
    unlock();
    if (say) say_cap(path, size);
}

static void load_and_put(const char *path, long long gen, struct etc_config_buf *buf) {
    if (g_count_tid && sys_gettid() == g_count_tid)
        __atomic_add_fetch(&g_tid_reads, 1, __ATOMIC_RELAXED);
    read_whole(path, buf);
    if (gen > 0) cache_put(path, gen, buf);
}

static int load_own(const char *name, struct etc_config_buf *buf);
static int own_name(const char *path) { return path && path[0] && path[0] != '/'; }

static int load_impl(const char *path, struct etc_config_buf *buf, int may_trust);

int uconf_load(const char *path, struct etc_config_buf *buf) { return load_impl(path, buf, 1); }

static int load_impl(const char *path, struct etc_config_buf *buf, int may_trust) {
    if (!buf) return 0;
    buf->data = 0;
    buf->size = 0;
    buf->valid = 0;
    buf->mem = 0;
    if (!path) return 0;
    if (own_name(path)) return load_own(path, buf);

    if (may_trust && trusted_here() && cache_get(path, 0, 1, buf)) return buf->valid;
    long long gen = sys_fs_generation_of(path);
    if (gen > 0 && cache_get(path, gen, 0, buf)) return buf->valid;
    load_and_put(path, gen, buf);
    return buf->valid;
}

static char *join(const char *dir, const char *name);
static const char *config_home(void);

int uconf_warm(const char *dir, const char *suffix) {
    struct ulist_entry *ents;
    int n = dir ? ulistdir(dir, &ents) : -1, got = 0;
    size_t sl = suffix ? strlen(suffix) : 0;
    for (int i = 0; i < n; i++) {
        size_t nl = strlen(ents[i].name);
        if (ents[i].is_dir || (sl && (nl < sl || strcmp(ents[i].name + nl - sl, suffix)))) continue;
        char *path = join(dir, ents[i].name);
        if (!path) continue;
        struct etc_config_buf buf = { 0 };
        got += uconf_load(path, &buf) != 0;
        etc_config_buf_free(&buf);
        free(path);
    }
    if (n > 0) free(ents);
    return got;
}

int uconf_warm_home(const char *suffix) { return uconf_warm(config_home(), suffix); }

int uconf_cache_refresh(void) {
    int n = 0;
    for (int i = 0;; i++) {
        // One path at a time, copied out: the read happens with no lock
        // held, and the table may grow or shuffle meanwhile.
        char *path = 0;
        long long had = 0;
        lock();
        if (i < g_nslots && g_slots[i].path) {
            path = strdup(g_slots[i].path);
            had = g_slots[i].gen;
        }
        int more = i < g_nslots;
        unlock();
        if (!more) break;
        if (!path) continue;
        long long gen = sys_fs_generation_of(path);
        if (gen > 0 && gen != had) {
            struct etc_config_buf buf = { 0 };
            load_and_put(path, gen, &buf);
            etc_config_buf_free(&buf);
            n++;
        }
        free(path);
    }
    return n;
}

// A per-key read: a load, one parse, a free.
struct dup_ask { const char *key; char *out; int found; };

static int dup_one(const char *key, uint32_t klen, const char *val, uint32_t vlen, void *ctx) {
    struct dup_ask *a = ctx;
    if (strlen(a->key) != klen || memcmp(a->key, key, klen)) return 0;
    a->found = 1;
    a->out = malloc(vlen + 1);
    if (a->out) { memcpy(a->out, val, vlen); a->out[vlen] = '\0'; }
    return 1;   // the first, as a lookup answers
}

char *uconf_buf_dup(const struct etc_config_buf *buf, const char *section, const char *key) {
    struct dup_ask a = { key, 0, 0 };
    etc_config_buf_each_in(buf, section, dup_one, &a);
    return a.out;
}

char *uconf_buf_dup_in_or_top(const struct etc_config_buf *buf, const char *section,
                              const char *key) {
    struct dup_ask a = { key, 0, 0 };
    etc_config_buf_each_in(buf, section, dup_one, &a);
    if (!a.found) etc_config_buf_each_in(buf, 0, dup_one, &a);
    return a.out;
}

int uconf_get_in(const char *path, const char *section, const char *key,
                 char *out, uint32_t out_size) {
    struct etc_config_buf buf;
    int ok = uconf_load(path, &buf);
    int rc = ok ? etc_config_buf_get_in(&buf, section, key, out, out_size) : 0;
    if (!ok && out && out_size) out[0] = '\0';
    etc_config_buf_free(&buf);
    return rc;
}

int uconf_get(const char *path, const char *key, char *out, uint32_t out_size) {
    return uconf_get_in(path, 0, key, out, out_size);
}

static char *own_write_path(const char *name, int *person);
static int own_set(const char *name, const char *section, const char *key, const char *value);

int uconf_set_in(const char *path, const char *section,
                 const char *key, const char *value) {
    if (own_name(path)) return own_set(path, section, key, value);
    // A missing file is not an error: the key is appended to an empty
    // document and the file created. Same behaviour as the kernel's
    // etc_config_set(), because it is the same rewriter underneath.
    //
    // A file that EXISTS but could not be read whole is not a missing
    // one: rewriting it from an empty document would replace it with a
    // single key.
    // CHECKED, never trusted: a rewrite from a stale copy would undo the
    // last write the worker has not refreshed yet.
    struct etc_config_buf in;
    if (!load_impl(path, &in, 0)) {
        struct sys_stat st;
        if (sys_stat(path, &st) == 0 && st.size > 0) return 0;
    }

    // An unset of a key that is not there is a refusal (NULL), and so is
    // a section that could not be read back; an unset that empties the
    // file is a document of length 0, and is written.
    uint32_t n = 0;
    char *out = etc_config_buf_set_alloc(in.data, in.size, section, key, value,
                                         &uconf_mem, &n);
    int rc = 0;
    if (!out) goto done;

    // A WRITE THAT CHANGES NOTHING IS NOT PERFORMED, which is what
    // `config` already does for a setting. It stopped being free when
    // /bin/dhcp started running at boot: the nameserver is usually the
    // one already on disk, and every write here is a real filesystem
    // transaction.
    if (in.valid && in.size == n && !memcmp(in.data, out, n)) { rc = 1; goto done; }

    int fd = sys_open(path, SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC);
    if (fd < 0) goto done;
    int64_t w = sys_write(fd, out, n);
    sys_close(fd);

    // A short write is a failed write. A config file half-rewritten is
    // worse than one not rewritten at all -- it parses, with the tail
    // of the document missing.
    rc = (w == (int64_t)n);
    // ...and what was written is the cache's now, so a trusted read back
    // sees it before the worker's refresh does.
    if (rc) {
        struct etc_config_buf now = { 0 };
        now.data = out;
        now.size = n;
        now.valid = 1;
        cache_put(path, sys_fs_generation_of(path), &now);
    }

done:
    free(out);
    etc_config_buf_free(&in);
    return rc;
}

int uconf_set(const char *path, const char *key, const char *value) {
    return uconf_set_in(path, 0, key, value);
}

int uconf_unset(const char *path, const char *key) {
    return uconf_set_in(path, 0, key, 0);
}

// ---- the person's layer --------------------------------------------------

static int g_long_said;
static volatile int g_path_lock;
static void path_lock(void)   { ulock_take(&g_path_lock); }
static void path_unlock(void) { ulock_drop(&g_path_lock); }

static const char *config_home(void) {
    if (geteuid() == 0) return 0;               // root: the machine's values only
    const char *home = getenv("XDG_CONFIG_HOME");
    return home && home[0] == '/' ? home : 0;       // XDG: a relative value is ignored
}

int uconf_user_path(const char *etc_path, char *out, uint32_t cap) {
    if (out && cap) out[0] = '\0';
    if (!etc_path || !out || !cap || strncmp(etc_path, "/etc/", 5) != 0) return 0;
    const char *base = etc_path + 5;
    if (!base[0] || strchr(base, '/')) return 0;   // a file directly in /etc only
    const char *home = config_home();
    if (!home) return 0;
    int n = snprintf(out, cap, "%s/%s", home, base);
    if (n <= 0 || (uint32_t)n >= cap) { out[0] = '\0'; return -1; }
    return 1;
}

// 1 with the person's path in `out`; 0 for no layer. A path too long to
// open is said once and read as no layer.
static int user_path_for_read(const char *etc_path, char *out, uint32_t cap) {
    int r = uconf_user_path(etc_path, out, cap);
    if (r < 0) say_once(&g_long_said, "uconf: the person's half of %s is past %llu bytes "
                        "-- its settings are not read (said once a process)\n",
                        etc_path, (unsigned long long)cap, 0);
    return r == 1;
}

int uconf_load_layered(const char *etc_path, struct uconf_layers *l) {
    if (!l) return 0;
    memset(l, 0, sizeof *l);
    static char user[UCONF_USER_PATH_MAX];   // under g_path_lock: 4 KiB is too much stack
    path_lock();
    if (user_path_for_read(etc_path, user, sizeof user)) uconf_load(user, &l->user);
    path_unlock();
    uconf_load(etc_path, &l->machine);
    return l->user.valid || l->machine.valid;
}

// AN EMPTY VALUE IN THE PERSON'S FILE IS NO VALUE: it falls through to the
// machine's, as every caller's `&& v[0]` would otherwise skip both.
int uconf_layers_get(const struct uconf_layers *l, const char *key, char *out,
                     uint32_t out_size) {
    if (!l) return 0;
    if (etc_config_buf_get(&l->user, key, out, out_size) && out[0]) return 1;
    return etc_config_buf_get(&l->machine, key, out, out_size);
}

void uconf_layers_free(struct uconf_layers *l) {
    if (!l) return;
    etc_config_buf_free(&l->user);
    etc_config_buf_free(&l->machine);
}

int uconf_get_layered(const char *etc_path, const char *key, char *out, uint32_t out_size) {
    struct uconf_layers l;
    uconf_load_layered(etc_path, &l);
    int rc = uconf_layers_get(&l, key, out, out_size);
    if (!rc && out && out_size) out[0] = '\0';
    uconf_layers_free(&l);
    return rc;
}

int uconf_user_dir_ensure(void) {
    const char *home = config_home();
    if (!home) return 0;
    struct sys_stat st;
    if (sys_stat(home, &st) == 0) return 1;
    if (sys_mkdir(home) != 0) return sys_stat(home, &st) == 0;   // lost a race: fine
    sys_chmod(home, 0700);
    return 1;
}

// ---- an app's own file, by its bare name (users stage D1c) --------------

static int g_own_long_said;

// "savers/starfield.conf": relative, no empty, `.` or `..` component.
static int name_ok(const char *name) {
    if (!own_name(name)) return 0;
    for (const char *c = name; *c; ) {
        const char *e = strchr(c, '/');
        size_t n = e ? (size_t)(e - c) : strlen(c);
        if (n == 0 || (n == 1 && c[0] == '.') || (n == 2 && c[0] == '.' && c[1] == '.')) return 0;
        if (!e) break;
        c = e + 1;
    }
    return 1;
}

// `<dir>/<name>`, malloc'd; NULL when out of memory or past PATH_MAX.
static char *join(const char *dir, const char *name) {
    size_t n = strlen(dir) + 1 + strlen(name) + 1;
    if (n > UCONF_USER_PATH_MAX) return 0;
    char *p = malloc(n);
    if (p) snprintf(p, n, "%s/%s", dir, name);
    return p;
}

// The person's half, malloc'd: 1 with *out set, 0 when there is no
// person's layer, -1 when it cannot be named (too long, no memory).
static int person_of(const char *name, char **out) {
    *out = 0;
    const char *home = config_home();
    if (!home) return 0;
    *out = join(home, name);
    if (*out) return 1;
    say_once(&g_own_long_said, "uconf: the person's %s cannot be named (past %llu "
             "bytes, or no memory) -- read from /etc, not written (said once)\n",
             name, UCONF_USER_PATH_MAX, 0);
    return -1;
}

// The person's keys over the machine's: a copy of the machine's document
// with each of the person's values set into it, section by section --
// the same answer, key by key, as uconf_layers_get() gives -- and each key
// the person TOMBSTONED (`<key>[$d]=1`, KConfig's deletion mark) taken
// out of it. The tombstones themselves are not in the answer.
#define TOMB "[$d]"
#define TOMB_LEN 4
struct merge_ctx {
    const struct etc_config_buf *user;
    const char *section;
    char *doc;
    uint32_t len;
    char *value;              // user->size + 1: no value is longer than its file
    int failed;
};

static int merge_one(const char *key, uint32_t key_len, const char *v, uint32_t v_len,
                     void *ctx) {
    (void)v; (void)v_len;
    struct merge_ctx *m = ctx;
    char *k = malloc(key_len + 1);
    if (!k) { m->failed = 1; return 1; }
    memcpy(k, key, key_len);
    k[key_len] = '\0';
    if (key_len > TOMB_LEN && !memcmp(k + key_len - TOMB_LEN, TOMB, TOMB_LEN)) {
        k[key_len - TOMB_LEN] = '\0';
        uint32_t n = 0;
        char *d = etc_config_buf_set_alloc(m->doc, m->len, m->section, k, 0, &uconf_mem, &n);
        if (d) {   // NULL: the machine has no such key -- nothing to hide
            free(m->doc);
            m->doc = d;
            m->len = n;
        }
        free(k);
        return 0;
    }
    // The FIRST of a repeated key, as a lookup answers; an empty value is
    // none (uconf_layers_get()'s rule).
    if (etc_config_buf_get_in(m->user, m->section, k, m->value, m->user->size + 1) &&
        m->value[0]) {
        uint32_t n = 0;
        char *d = etc_config_buf_set_alloc(m->doc, m->len, m->section, k, m->value,
                                           &uconf_mem, &n);
        if (!d) { free(k); m->failed = 1; return 1; }
        free(m->doc);
        m->doc = d;
        m->len = n;
    }
    free(k);
    return 0;
}

// 1 with `out` filled, 0 for an EMPTY result (every key tombstoned), -1
// when out of memory. `machine` may be invalid: the person's tombstones
// are then all that is taken out.
static int merge(const struct etc_config_buf *user, const struct etc_config_buf *machine,
                 struct etc_config_buf *out) {
    uint32_t msize = machine->valid ? machine->size : 0;
    struct merge_ctx m = { user, 0, malloc(msize + 1), msize, malloc(user->size + 1), 0 };
    if (!m.doc || !m.value) { free(m.doc); free(m.value); return -1; }
    if (msize) memcpy(m.doc, machine->data, msize);
    m.doc[msize] = '\0';
    etc_config_buf_each_in(user, 0, merge_one, &m);
    char sec[ETC_CONFIG_SECTION_MAX];
    int count = etc_config_section_count(user);
    for (int i = 0; i < count && !m.failed; i++) {
        if (!etc_config_section_name(user, i, sec, sizeof sec)) continue;
        m.section = sec;
        etc_config_buf_each_in(user, sec, merge_one, &m);
    }
    free(m.value);
    if (m.failed || !m.len) { free(m.doc); return m.failed ? -1 : 0; }
    out->data = m.doc;
    out->size = m.len;
    out->valid = 1;
    out->mem = &uconf_mem;
    return 1;
}

static int load_own(const char *name, struct etc_config_buf *buf) {
    if (!name_ok(name)) return 0;
    char *machine_path = join("/etc", name), *user_path = 0;
    if (!machine_path) return 0;
    struct etc_config_buf user = { 0 }, machine = { 0 };
    if (person_of(name, &user_path) == 1) uconf_load(user_path, &user);
    uconf_load(machine_path, &machine);
    free(user_path);
    free(machine_path);
    // Merged when both layers have a file, or the person's alone carries a
    // tombstone (one whose machine key has since gone). A merge out of
    // memory answers the person's file alone.
    if (user.valid && (machine.valid || strstr(user.data, TOMB "="))) {
        int r = merge(&user, &machine, buf);
        if (r >= 0) {
            etc_config_buf_free(&user);
            etc_config_buf_free(&machine);
            return r;
        }
        etc_config_buf_free(&machine);
        *buf = user;
        return 1;
    }
    *buf = user.valid ? user : machine;
    return buf->valid;
}

// Where a write of an app's own file goes, malloc'd: the person's, with
// every folder above it made (the config folder 0700, XDG's rule), or
// /etc's when there is no person's layer. NULL refuses the write -- never
// a fallback to /etc for a person whose own path could not be named.
static void make_folders(char *p, size_t base_len) {
    for (char *s = strchr(p + base_len + 1, '/'); s; s = strchr(s + 1, '/')) {
        *s = 0;
        sys_mkdir(p);   // exists already: fine
        *s = '/';
    }
}

static char *own_write_path(const char *name, int *person) {
    if (person) *person = 0;
    if (!name_ok(name)) return 0;
    char *p = 0;
    int r = person_of(name, &p);
    if (r < 0) return 0;
    if (r == 0) {
        if ((p = join("/etc", name))) make_folders(p, 4);
        return p;
    }
    if (!uconf_user_dir_ensure()) { free(p); return 0; }
    make_folders(p, strlen(config_home()));
    if (person) *person = 1;
    return p;
}

// THE PERSON'S WRITE. An unset of a key the MACHINE also has leaves a
// tombstone in the person's file, or the machine's value would show
// again -- a "forget" that forgets nothing; a set takes the tombstone
// away. An unset is a success once the key reads as absent, whether or
// not either file had it.
static int own_set(const char *name, const char *section, const char *key, const char *value) {
    int person;
    char *at = own_write_path(name, &person), *tomb = 0;
    if (!at) return 0;
    if (!person || asprintf(&tomb, "%s" TOMB, key) < 0) {
        int rc = uconf_set_in(at, section, key, value);
        free(at);
        return rc;
    }
    int rc;
    if (value) {
        rc = uconf_set_in(at, section, key, value);
        char v[2];
        if (rc && uconf_get_in(at, section, tomb, v, sizeof v)) rc = uconf_set_in(at, section, tomb, 0);
    } else {
        char *machine = join("/etc", name), v[2];
        struct etc_config_buf mdoc;
        int machine_has = machine && uconf_load(machine, &mdoc) &&
                          etc_config_buf_get_in(&mdoc, section, key, v, sizeof v) && v[0];
        if (machine) etc_config_buf_free(&mdoc);
        free(machine);
        char mine[2];
        rc = !uconf_get_in(at, section, key, mine, sizeof mine) || uconf_set_in(at, section, key, 0);
        if (rc && machine_has) rc = uconf_set_in(at, section, tomb, "1");
    }
    free(tomb);
    free(at);
    return rc;
}

int uconf_own_write_path(const char *name, char *out, uint32_t cap) {
    if (out && cap) out[0] = '\0';
    char *p = own_write_path(name, 0);
    int ok = p && out && strlen(p) < cap;
    if (ok) memcpy(out, p, strlen(p) + 1);
    free(p);
    return ok;
}

int uconf_own_read_path(const char *name, char *out, uint32_t cap) {
    if (out && cap) out[0] = '\0';
    if (!name_ok(name) || !out) return 0;
    char *p = 0;
    struct sys_stat st;
    if (person_of(name, &p) != 1 || sys_stat(p, &st) != 0) {
        free(p);
        p = join("/etc", name);
    }
    int ok = p && strlen(p) < cap;
    if (ok) memcpy(out, p, strlen(p) + 1);
    free(p);
    return ok;
}

long long uconf_generation(const char *path) {
    if (!own_name(path)) return gen_of(path);
    if (!name_ok(path)) return 0;
    char *machine = join("/etc", path), *user = 0;
    long long g = machine ? gen_of(machine) : 0, u = 0;
    if (person_of(path, &user) == 1) u = gen_of(user);
    free(machine);
    free(user);
    // MIXED, not summed: a sum repeats when one layer's number falls (the
    // person's file deleted) as the other's rises.
    return (long long)((unsigned long long)(g > 0 ? g : 0) * 0x9E3779B97F4A7C15ull +
                       (unsigned long long)(u > 0 ? u : 0));
}
