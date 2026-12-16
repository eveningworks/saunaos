// See base/usetting_decl.h.
//
// THE INDEX IS REBUILT OUTSIDE THE LOCK: a compositor asks on its frame
// and on its worker, and the frame must never wait out the worker's disk.
// The generation is read BEFORE the file, so a write in between is indexed
// under the old number and rebuilt next time, never the reverse (uconf.c's
// argument).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include "base/usetting_decl.h"
#include "base/uconf.h"
#include "rt/ulock.h"

struct dsec {
    char *name;
    char *body;          // "key=value\n" lines, the section's every run
    uint32_t len, cap;
};

struct ddoc {
    char *path;
    long long gen;
    struct dsec *sec;    // sorted by name once built
    int n, cap;
};

// One per file asked about, both layers: a few dozen at most, and kept.
static struct ddoc *g_docs;
static int g_ndocs, g_capdocs;
static volatile int g_lock;

static void doc_free(struct ddoc *d) {
    for (int i = 0; i < d->n; i++) {
        free(d->sec[i].name);
        free(d->sec[i].body);
    }
    free(d->sec);
    free(d->path);
    memset(d, 0, sizeof *d);
}

struct build { struct ddoc *d; int last; int failed; };

static struct dsec *section_for(struct build *b, const char *s, uint32_t sl) {
    struct ddoc *d = b->d;
    // Keys arrive in runs of one section: the last one first.
    if (b->last >= 0 && strlen(d->sec[b->last].name) == sl &&
        !memcmp(d->sec[b->last].name, s, sl))
        return &d->sec[b->last];
    for (int i = 0; i < d->n; i++)
        if (strlen(d->sec[i].name) == sl && !memcmp(d->sec[i].name, s, sl)) {
            b->last = i;
            return &d->sec[i];
        }
    if (d->n == d->cap) {
        int cap = d->cap ? 2 * d->cap : 32;
        struct dsec *p = realloc(d->sec, (size_t)cap * sizeof *p);
        if (!p) return 0;
        d->sec = p;
        d->cap = cap;
    }
    struct dsec *x = &d->sec[d->n];
    memset(x, 0, sizeof *x);
    if (!(x->name = malloc(sl + 1))) return 0;
    memcpy(x->name, s, sl);
    x->name[sl] = '\0';
    b->last = d->n++;
    return x;
}

static int add_key(const char *s, uint32_t sl, const char *k, uint32_t kl,
                   const char *v, uint32_t vl, void *ctx) {
    struct build *b = ctx;
    if (!sl) return 0;   // a top-level key belongs to no setting
    struct dsec *x = section_for(b, s, sl);
    if (!x) { b->failed = 1; return 1; }
    uint32_t need = x->len + kl + 1 + vl + 2;
    if (need > x->cap) {
        uint32_t cap = x->cap ? x->cap : 256;
        while (cap < need) cap *= 2;
        char *p = realloc(x->body, cap);
        if (!p) { b->failed = 1; return 1; }
        x->body = p;
        x->cap = cap;
    }
    memcpy(x->body + x->len, k, kl);
    x->len += kl;
    x->body[x->len++] = '=';
    memcpy(x->body + x->len, v, vl);
    x->len += vl;
    x->body[x->len++] = '\n';
    x->body[x->len] = '\0';
    return 0;
}

static int by_name(const void *a, const void *b) {
    return strcmp(((const struct dsec *)a)->name, ((const struct dsec *)b)->name);
}

// A file indexed, or an empty index for a missing one. 0 = out of memory.
static int build(const char *path, long long gen, struct ddoc *out) {
    memset(out, 0, sizeof *out);
    out->gen = gen;
    if (!(out->path = strdup(path))) return 0;
    struct etc_config_buf raw = { 0 };
    uconf_load(path, &raw);
    struct build b = { out, -1, 0 };
    etc_config_buf_each_all(&raw, add_key, &b);
    etc_config_buf_free(&raw);
    if (b.failed) { doc_free(out); return 0; }
    if (out->n > 1) qsort(out->sec, (size_t)out->n, sizeof *out->sec, by_name);
    return 1;
}

static struct ddoc *find_doc(const char *path) {
    for (int i = 0; i < g_ndocs; i++)
        if (!strcmp(g_docs[i].path, path)) return &g_docs[i];
    return 0;
}

static const struct dsec *find_sec(const struct ddoc *d, const char *name) {
    int lo = 0, hi = d->n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, c = strcmp(name, d->sec[mid].name);
        if (!c) return &d->sec[mid];
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return 0;
}

// Under the lock: `fresh` replaces the cached index of its path.
static struct ddoc *install(struct ddoc *fresh) {
    struct ddoc *d = find_doc(fresh->path);
    if (d) {
        doc_free(d);
        *d = *fresh;
        return d;
    }
    if (g_ndocs == g_capdocs) {
        int cap = g_capdocs ? 2 * g_capdocs : 16;
        struct ddoc *p = realloc(g_docs, (size_t)cap * sizeof *p);
        if (!p) { doc_free(fresh); return 0; }
        g_docs = p;
        g_capdocs = cap;
    }
    g_docs[g_ndocs] = *fresh;
    return &g_docs[g_ndocs++];
}

// RETURNS WITH THE LOCK HELD and the file's current index (0 when memory
// ran out). `check` 0 trusts what is cached -- a walk that has just
// checked every file.
static struct ddoc *doc_locked(const char *path, int check) {
    long long gen = 0;
    if (check) gen = uconf_generation(path);
    ulock_take(&g_lock);
    struct ddoc *d = find_doc(path);
    if (d && (!check || d->gen == gen)) return d;
    ulock_drop(&g_lock);
    if (!check) gen = uconf_generation(path);
    struct ddoc fresh;
    if (!build(path, gen, &fresh)) { ulock_take(&g_lock); return 0; }
    ulock_take(&g_lock);
    return install(&fresh);
}

static int path_of(char *out, size_t cap, const char *dir, const char *stem) {
    if (!stem || !stem[0] || stem[0] == '.' || strchr(stem, '/')) return 0;
    int n = snprintf(out, cap, "%s/%s" USETTING_DECL_SUFFIX, dir, stem);
    return n > 0 && (size_t)n < cap;
}

// One layer's section into `out`. 1 if the file has it.
static int layer(const char *dir, const char *stem, const char *section, int check,
                 struct etc_config_buf *out) {
    char path[160];
    if (!path_of(path, sizeof path, dir, stem)) return 0;
    struct ddoc *d = doc_locked(path, check);
    const struct dsec *s = d ? find_sec(d, section) : 0;
    int ok = s != 0;
    if (s && s->len) ok = etc_config_buf_copy(out, s->body, s->len, &uconf_mem);
    ulock_drop(&g_lock);
    return ok;
}

static int open_impl(const char *stem, const char *section, struct usetting_decl *d,
                     int check) {
    memset(d, 0, sizeof *d);
    if (!section || !section[0]) return 0;
    int a = layer(USETTING_DECL_LOCAL_DIR, stem, section, check, &d->local);
    int b = layer(USETTING_DECL_SHIPPED_DIR, stem, section, check, &d->shipped);
    return a || b;
}

int usetting_decl_open(const char *stem, const char *section, struct usetting_decl *d) {
    if (!d) return 0;
    return open_impl(stem, section, d, 1);
}

int usetting_decl_open_qualified(const char *qualified, struct usetting_decl *d) {
    if (!d) return 0;
    memset(d, 0, sizeof *d);
    const char *dot = qualified ? strchr(qualified, '.') : 0;
    if (!dot || dot == qualified || !dot[1]) return 0;
    char stem[64];
    size_t n = (size_t)(dot - qualified);
    if (n >= sizeof stem) return 0;
    memcpy(stem, qualified, n);
    stem[n] = '\0';
    return open_impl(stem, dot + 1, d, 1);
}

int usetting_decl_get(const struct usetting_decl *d, const char *key, char *out,
                      uint32_t cap) {
    if (!out || !cap) return 0;
    out[0] = '\0';
    if (!d || !key) return 0;
    return etc_config_buf_get(&d->local, key, out, cap) ||
           etc_config_buf_get(&d->shipped, key, out, cap);
}

void usetting_decl_close(struct usetting_decl *d) {
    if (!d) return;
    etc_config_buf_free(&d->local);
    etc_config_buf_free(&d->shipped);
}

int usetting_decl_get1(const char *stem, const char *section, const char *key, char *out,
                       uint32_t cap) {
    struct usetting_decl d;
    if (out && cap) out[0] = '\0';
    usetting_decl_open(stem, section, &d);
    int ok = usetting_decl_get(&d, key, out, cap);
    usetting_decl_close(&d);
    return ok;
}

// --- the walk ----------------------------------------------------------

struct names { char **v; int n, cap; };

static int names_add(struct names *l, const char *s, size_t len) {
    for (int i = 0; i < l->n; i++)
        if (strlen(l->v[i]) == len && !memcmp(l->v[i], s, len)) return 1;
    if (l->n == l->cap) {
        int cap = l->cap ? 2 * l->cap : 16;
        char **p = realloc(l->v, (size_t)cap * sizeof *p);
        if (!p) return 0;
        l->v = p;
        l->cap = cap;
    }
    char *c = malloc(len + 1);
    if (!c) return 0;
    memcpy(c, s, len);
    c[len] = '\0';
    l->v[l->n++] = c;
    return 1;
}

static void names_free(struct names *l) {
    for (int i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    memset(l, 0, sizeof *l);
}

static int by_str(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static void stems_in(const char *dir, struct names *l) {
    DIR *d = opendir(dir);
    if (!d) return;   // no directory is a layer with nothing in it
    struct dirent *e;
    size_t sl = strlen(USETTING_DECL_SUFFIX);
    while ((e = readdir(d))) {
        size_t n = strlen(e->d_name);
        if (e->d_type == DT_DIR || e->d_name[0] == '.' || n <= sl ||
            strcmp(e->d_name + n - sl, USETTING_DECL_SUFFIX))
            continue;
        if (!names_add(l, e->d_name, n - sl)) break;
    }
    closedir(d);
}

// The sections of one layer of `stem`, checked against the disk, added.
static void sections_of(const char *dir, const char *stem, struct names *l) {
    char path[160];
    if (!path_of(path, sizeof path, dir, stem)) return;
    struct ddoc *d = doc_locked(path, 1);
    for (int i = 0; d && i < d->n; i++)
        if (!names_add(l, d->sec[i].name, strlen(d->sec[i].name))) break;
    ulock_drop(&g_lock);
}

int usetting_decl_each(usetting_decl_each_fn fn, void *ctx) {
    if (!fn) return 0;
    struct names stems = { 0 };
    stems_in(USETTING_DECL_SHIPPED_DIR, &stems);
    stems_in(USETTING_DECL_LOCAL_DIR, &stems);
    if (stems.n > 1) qsort(stems.v, (size_t)stems.n, sizeof *stems.v, by_str);
    int r = 0;
    for (int i = 0; !r && i < stems.n; i++) {
        struct names secs = { 0 };
        sections_of(USETTING_DECL_SHIPPED_DIR, stems.v[i], &secs);
        sections_of(USETTING_DECL_LOCAL_DIR, stems.v[i], &secs);
        if (secs.n > 1) qsort(secs.v, (size_t)secs.n, sizeof *secs.v, by_str);
        for (int k = 0; !r && k < secs.n; k++) {
            struct usetting_decl d;
            open_impl(stems.v[i], secs.v[k], &d, 0);
            r = fn(stems.v[i], secs.v[k], &d, ctx);
            usetting_decl_close(&d);
        }
        names_free(&secs);
    }
    names_free(&stems);
    return r;
}

int usetting_decl_warm(void) {
    struct names stems = { 0 };
    stems_in(USETTING_DECL_SHIPPED_DIR, &stems);
    stems_in(USETTING_DECL_LOCAL_DIR, &stems);
    int files = 0;
    for (int i = 0; i < stems.n; i++) {
        static const char *const DIRS[] = { USETTING_DECL_SHIPPED_DIR, USETTING_DECL_LOCAL_DIR };
        for (int k = 0; k < 2; k++) {
            char path[160];
            if (!path_of(path, sizeof path, DIRS[k], stems.v[i])) continue;
            struct ddoc *d = doc_locked(path, 1);
            files += d && d->n > 0;
            ulock_drop(&g_lock);
        }
    }
    names_free(&stems);
    return files;
}
