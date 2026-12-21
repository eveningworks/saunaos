// See base/uwinview.h.
#include "base/uwinview.h"
#include "rt/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAGE 4096u
#define HEAD sizeof(struct win_view)

static void view_name(char *out, int cap, int pid, uint32_t gen) {
    snprintf(out, (size_t)cap, WIN_VIEW_FMT, pid, (unsigned)gen);
}

struct win_view *win_view_create(uint32_t gen, uint32_t rows) {
    // WHOLE PAGES: SYS_MUNMAP refuses a length that is not. The rows the
    // rounding leaves room for are the object's too.
    uint64_t bytes = (HEAD + (uint64_t)(rows ? rows : 1) * sizeof(struct win_view_row) + PAGE - 1) &
                     ~(uint64_t)(PAGE - 1);
    char nm[SHM_NAME_MAX];
    view_name(nm, sizeof nm, sys_getpid(), gen);
    sys_shm_unlink(nm);   // a pid reused after a crash leaves its name behind
    int fd = sys_shm_open(nm, bytes, SHM_CREATE | SHM_EXCL);
    if (fd < 0) return 0;
    void *p = sys_mmap(0, bytes, SYS_PROT_READ | SYS_PROT_WRITE, SYS_MAP_SHARED, fd, 0);
    sys_close(fd);
    if (p == (void *)-1) { sys_shm_unlink(nm); return 0; }
    struct win_view *v = p;
    memset(v, 0, HEAD);
    v->cap = (uint32_t)((bytes - HEAD) / sizeof(struct win_view_row));
    v->gen = gen;
    v->bytes = bytes;
    __atomic_store_n(&v->magic, WIN_VIEW_MAGIC, __ATOMIC_RELEASE);
    return v;
}

int win_view_grant(const struct win_view *v, int pid) {
    char nm[SHM_NAME_MAX];
    if (!v || pid <= 0) return 0;
    view_name(nm, sizeof nm, sys_getpid(), v->gen);
    return sys_shm_grant(nm, pid) == 0;
}

void win_view_release(struct win_view *v) {
    if (!v) return;
    char nm[SHM_NAME_MAX];
    view_name(nm, sizeof nm, sys_getpid(), v->gen);
    sys_shm_unlink(nm);
    sys_munmap(v, v->bytes);
}

void win_view_begin(struct win_view *v) { __atomic_store_n(&v->seq, v->seq + 1u, __ATOMIC_RELEASE); }

void win_view_commit(struct win_view *v) {
    v->serial++;
    __atomic_store_n(&v->seq, v->seq + 1u, __ATOMIC_RELEASE);
}

// The object's own size, from its header: fixed when it was made, so it
// needs no seqlock. 0 for one that is not a view.
static uint64_t size_of(int fd) {
    const volatile struct win_view *h = sys_mmap(0, PAGE, SYS_PROT_READ, SYS_MAP_SHARED, fd, 0);
    if (h == (void *)-1) return 0;
    uint64_t bytes = __atomic_load_n(&h->magic, __ATOMIC_ACQUIRE) == WIN_VIEW_MAGIC ? h->bytes : 0;
    sys_munmap((void *)h, PAGE);
    return bytes >= PAGE && bytes % PAGE == 0 ? bytes : 0;
}

int win_view_read(int writer, uint32_t gen, struct win_view_list *out) {
    char nm[SHM_NAME_MAX];
    view_name(nm, sizeof nm, writer, gen);
    int fd = sys_shm_open_from(nm, writer);
    if (fd < 0) return 0;
    uint64_t bytes = size_of(fd);
    const volatile struct win_view *v =
        bytes ? sys_mmap(0, bytes, SYS_PROT_READ, SYS_MAP_SHARED, fd, 0) : (void *)-1;
    sys_close(fd);
    if (v == (void *)-1) return 0;
    uint32_t cap = (uint32_t)((bytes - HEAD) / sizeof(struct win_view_row));
    // INTO A COPY OF ITS OWN, swapped in only when it is whole: a read that
    // fails changes nothing.
    struct win_view_row *rows = 0;
    int ok = 0, n = 0;
    uint32_t serial = 0;
    for (int tries = 0; tries < 64 && !ok; tries++) {
        uint32_t s1 = __atomic_load_n(&v->seq, __ATOMIC_ACQUIRE);
        if (s1 & 1u) continue;
        uint32_t c = v->count;
        if (c > cap) continue;   // torn, or not ours to trust
        if ((int)c > n || !rows) {
            struct win_view_row *g = realloc(rows, (c ? c : 1) * sizeof *rows);
            if (!g) break;
            rows = g;
        }
        memcpy(rows, (const void *)v->r, c * sizeof *rows);
        n = (int)c;
        serial = v->serial;
        ok = __atomic_load_n(&v->seq, __ATOMIC_ACQUIRE) == s1;
    }
    sys_munmap((void *)v, bytes);
    if (!ok) { free(rows); return 0; }
    for (int i = 0; i < n; i++) {
        struct win_view_row *r = &rows[i];
        r->title[sizeof r->title - 1] = r->app_id[sizeof r->app_id - 1] = 0;
        r->app_key[sizeof r->app_key - 1] = r->path[sizeof r->path - 1] = 0;
    }
    free(out->r);
    out->r = rows;
    out->count = n;
    out->serial = serial;
    out->gen = gen;
    return 1;
}

void win_view_list_free(struct win_view_list *l) {
    free(l->r);
    memset(l, 0, sizeof *l);
}
