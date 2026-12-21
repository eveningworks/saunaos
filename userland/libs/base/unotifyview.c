// See base/unotifyview.h.
#include "base/unotifyview.h"
#include "rt/sys.h"
#include <stdio.h>
#include <string.h>

// WHOLE PAGES: SYS_MUNMAP refuses a length that is not.
#define VIEW_BYTES ((sizeof(struct notify_view) + 4095) & ~(size_t)4095)

static void view_name(char *out, int cap, int pid) { snprintf(out, (size_t)cap, NOTIFY_VIEW_FMT, pid); }

struct notify_view *notify_view_create(void) {
    char nm[SHM_NAME_MAX];
    view_name(nm, sizeof nm, sys_getpid());
    sys_shm_unlink(nm);   // a pid reused after a crash leaves its name behind
    int fd = sys_shm_open(nm, VIEW_BYTES, SHM_CREATE | SHM_EXCL);
    if (fd < 0) return 0;
    void *p = sys_mmap(0, VIEW_BYTES, SYS_PROT_READ | SYS_PROT_WRITE, SYS_MAP_SHARED, fd, 0);
    sys_close(fd);
    if (p == (void *)-1) { sys_shm_unlink(nm); return 0; }
    struct notify_view *v = p;
    memset(v, 0, sizeof *v);
    __atomic_store_n(&v->magic, NOTIFY_VIEW_MAGIC, __ATOMIC_RELEASE);
    return v;
}

int notify_view_grant(int pid) {
    char nm[SHM_NAME_MAX];
    view_name(nm, sizeof nm, sys_getpid());
    return pid > 0 && sys_shm_grant(nm, pid) == 0;
}

void notify_view_release(struct notify_view *v) {
    if (v) sys_munmap(v, VIEW_BYTES);
}

void notify_view_begin(struct notify_view *v) { __atomic_store_n(&v->seq, v->seq + 1u, __ATOMIC_RELEASE); }

void notify_view_commit(struct notify_view *v) {
    v->serial++;
    __atomic_store_n(&v->seq, v->seq + 1u, __ATOMIC_RELEASE);
}

int notify_view_read(int writer, struct notify_view *out) {
    memset(out, 0, sizeof *out);
    char nm[SHM_NAME_MAX];
    view_name(nm, sizeof nm, writer);
    int fd = sys_shm_open_from(nm, writer);
    if (fd < 0) return 0;
    const volatile struct notify_view *v =
        sys_mmap(0, VIEW_BYTES, SYS_PROT_READ, SYS_MAP_SHARED, fd, 0);
    sys_close(fd);
    if (v == (void *)-1) return 0;
    int ok = 0;
    for (int tries = 0; tries < 64 && !ok; tries++) {
        uint32_t s1 = __atomic_load_n(&v->seq, __ATOMIC_ACQUIRE);
        if (s1 & 1u) continue;
        uint32_t n = v->count < NOTIFY_VIEW_ROWS ? v->count : NOTIFY_VIEW_ROWS;
        memcpy(out, (const void *)v, sizeof *out - sizeof out->r + n * sizeof out->r[0]);
        out->count = n;
        ok = __atomic_load_n(&v->seq, __ATOMIC_ACQUIRE) == s1 && out->magic == NOTIFY_VIEW_MAGIC;
    }
    sys_munmap((void *)v, VIEW_BYTES);
    if (!ok) { memset(out, 0, sizeof *out); return 0; }
    out->dnd_for[sizeof out->dnd_for - 1] = 0;
    if (out->ntoasts > NOTIFY_VIEW_TOASTS) out->ntoasts = NOTIFY_VIEW_TOASTS;
    for (uint32_t i = 0; i < out->ntoasts; i++) {
        struct notify_view_toast *t = &out->t[i];
        t->icon[sizeof t->icon - 1] = t->title[sizeof t->title - 1] = t->body[sizeof t->body - 1] = 0;
        t->path[sizeof t->path - 1] = 0;
        for (int b = 0; b < 4; b++) t->button[b][sizeof t->button[b] - 1] = 0;
    }
    for (uint32_t i = 0; i < out->count; i++) {
        struct notify_view_row *r = &out->r[i];
        r->app[sizeof r->app - 1] = r->icon[sizeof r->icon - 1] = 0;
        r->title[sizeof r->title - 1] = r->body[sizeof r->body - 1] = 0;
    }
    return 1;
}
