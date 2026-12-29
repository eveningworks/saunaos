// The monitor ring from ring 3 -- base/upmon.h has the contract.
#include "base/upmon.h"
#include "base/utrace.h"
#include "rt/sys.h"
#include "syscall_abi.h"
#include "setting_abi.h"
#include "pmon_abi.h"
#include "proc_info.h"
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// SYS_PMON through sys_call(), which every program exports: a new rt
// wrapper would be missing from programs built before it
// (tools/build/lib_exe_symbols.txt).
static int pmon_call(struct pmon_msg *msg) {
    int64_t ret = sys_call(SYS_PMON, (uint64_t)(uintptr_t)msg, 0, 0);
    if (ret < 0) { errno = (int)-ret; return -1; }
    return (int)ret;
}

int upmon_start(struct upmon *m, size_t kib, unsigned classes) {
    memset(m, 0, sizeof *m);
    size_t bytes = ((kib * 1024 + 4095) & ~(size_t)4095) + 4096;
    if (bytes < 2 * 4096) bytes = 2 * 4096;
    snprintf(m->ring, sizeof m->ring, "pmon.%d", sys_getpid());
    int fd = sys_shm_open(m->ring, bytes, SHM_CREATE | SHM_EXCL);
    if (fd < 0) return -1;
    void *p = sys_mmap(0, bytes, SYS_PROT_READ | SYS_PROT_WRITE, SYS_MAP_SHARED, fd, 0);
    sys_close(fd);
    if (!p || (intptr_t)p < 0) { sys_shm_unlink(m->ring); errno = ENOMEM; return -1; }
    m->h = p;
    m->bytes = bytes;
    m->h->magic = PMON_RING_MAGIC;
    struct pmon_msg msg = { .op = PMON_START, .classes = classes, .ring = m->ring };
    if (pmon_call(&msg) < 0) {
        int e = errno;
        sys_munmap(p, bytes);
        sys_shm_unlink(m->ring);
        m->h = 0;
        errno = e;
        return -1;
    }
    // The object outlives its name: unlinked now, it goes with the mapping.
    sys_shm_unlink(m->ring);
    return 0;
}

int upmon_classes(struct upmon *m, unsigned classes) {
    (void)m;
    struct pmon_msg msg = { .op = PMON_CLASSES, .classes = classes };
    return pmon_call(&msg);
}

void upmon_stop(struct upmon *m) {
    if (!m->h) return;
    struct pmon_msg msg = { .op = PMON_STOP };
    pmon_call(&msg);
    sys_munmap(m->h, m->bytes);
    m->h = 0;
}

const struct pmon_rec *upmon_next(struct upmon *m) {
    struct pmon_ring_hdr *h = m->h;
    if (!h || !h->size) return 0;
    uint64_t tail = h->tail + m->pending;
    m->pending = 0;
    uint64_t head = __atomic_load_n(&h->head, __ATOMIC_ACQUIRE);
    const uint8_t *data = (const uint8_t *)h + 4096;
    while (tail < head) {
        const struct pmon_rec *r = (const struct pmon_rec *)(data + tail % h->size);
        if (r->len < 8 || (r->len & 7)) { tail = head; break; }   // a ring we cannot read: start over
        if (r->type == PMON_REC_EVENT && r->len >= sizeof *r) {
            __atomic_store_n(&h->tail, tail, __ATOMIC_RELEASE);
            m->pending = r->len;
            return r;
        }
        tail += r->len;
    }
    __atomic_store_n(&h->tail, tail, __ATOMIC_RELEASE);
    return 0;
}

uint64_t upmon_dropped(const struct upmon *m) { return m->h ? m->h->dropped : 0; }

const char *upmon_str(const struct pmon_rec *r, int which, size_t *len) {
    const char *base = (const char *)(r + 1);
    *len = which ? r->s1_len : r->s0_len;
    return which ? base + r->s0_len : base;
}

static const char *const g_class_names[PMON_CLASS_COUNT] = {
    "", "File", "Process", "Settings", "Network", "IPC",
};

const char *upmon_class_name(int cls) {
    return cls > 0 && cls < PMON_CLASS_COUNT ? g_class_names[cls] : "?";
}

int upmon_class_lookup(const char *name) {
    for (int i = 1; i < PMON_CLASS_COUNT; i++)
        if (!strcasecmp(name, g_class_names[i])) return i;
    if (!strcasecmp(name, "net")) return PMON_CLASS_NETWORK;
    if (!strcasecmp(name, "proc")) return PMON_CLASS_PROCESS;
    return 0;
}

// What a person calls each call. A syscall not here is named by its row.
static const struct { uint16_t nr; const char *name; } g_ops[] = {
    { SYS_OPEN, "Open" }, { SYS_READ, "Read" }, { SYS_WRITE, "Write" }, { SYS_CLOSE, "Close" },
    { SYS_STAT, "Stat" }, { SYS_FSTAT, "Stat" }, { SYS_LISTDIR, "List folder" },
    { SYS_LISTDIR_AT, "List folder" }, { SYS_GETDENTS, "List folder" },
    { SYS_MKDIR, "Create folder" }, { SYS_UNLINK, "Delete" }, { SYS_RENAME, "Rename" },
    { SYS_RENAME2, "Rename" }, { SYS_TRUNCATE, "Truncate" }, { SYS_LINK, "Link" },
    { SYS_CHMOD, "Set mode" }, { SYS_FCHMOD, "Set mode" }, { SYS_CHOWN, "Set owner" },
    { SYS_FCHOWN, "Set owner" }, { SYS_UTIME, "Set times" }, { SYS_UTIMENS, "Set times" },
    { SYS_FUTIMENS, "Set times" }, { SYS_SYNC, "Sync" }, { SYS_FSYNC, "Flush" },
    { SYS_CHDIR, "Change folder" }, { SYS_FS_WATCH, "Watch" },
    { SYS_FS_GENERATION_OF, "Query changed" },
    { SYS_SPAWN, "Spawn" }, { SYS_FORK, "Fork" }, { SYS_EXEC, "Exec" },
    { SYS_THREAD_CREATE, "Thread create" }, { SYS_SETPGID, "Set group" },
    { SYS_SETSID, "New session" }, { SYS_SETPRIORITY, "Set priority" },
    { SYS_SCHED_SETSCHEDULER, "Set scheduler" },
    { SYS_SOCKET, "Socket" }, { SYS_CONNECT, "Connect" }, { SYS_BIND, "Bind" },
    { SYS_LISTEN, "Listen" }, { SYS_SOCK_SETOPT, "Set socket option" },
    { SYS_SOCK_GETOPT, "Get socket option" }, { SYS_ACCEPT, "Accept" }, { SYS_SEND, "Send" },
    { SYS_RECV, "Receive" }, { SYS_SENDTO, "UDP send" }, { SYS_RECVFROM, "UDP receive" },
    { SYS_NET_RESOLVED, "Resolve" },
    { SYS_SHM_OPEN, "Shm open" }, { SYS_SHM_UNLINK, "Shm unlink" }, { SYS_SHM_GRANT, "Shm grant" },
};

static const char *setting_op(uint64_t op) {
    switch (op) {   // dispatch-ok: names of one enum
    case SETTING_OP_GET:        return "Setting get";
    case SETTING_OP_SET:        return "Setting set";
    case SETTING_OP_INFO:       return "Setting info";
    case SETTING_OP_CHOICE:     return "Setting choice";
    case SETTING_OP_COUNT:      return "Setting count";
    case SETTING_OP_RELOAD:     return "Setting reload";
    default:                    return "Setting";
    }
}

const char *upmon_op_name(const struct pmon_rec *r, char *out, size_t cap) {
    const char *n = 0;
    if (r->op == PMON_OP_EXIT) n = "Exit";
    else if (r->op == PMON_OP_IMAGE) n = "Load image";
    else if (r->op == SYS_SETTING) n = setting_op(r->d[0]);
    for (size_t i = 0; !n && i < sizeof g_ops / sizeof g_ops[0]; i++)
        if (g_ops[i].nr == r->op) n = g_ops[i].name;
    if (!n) n = utrace_name(r->op);
    snprintf(out, cap, "%s", n ? n : "?");
    return out;
}

// Procmon's words for the failures a person meets; the rest by errno name.
static const struct { int e; const char *name; } g_results[] = {
    { ENOENT, "NAME NOT FOUND" }, { EACCES, "ACCESS DENIED" }, { EPERM, "ACCESS DENIED" },
    { EEXIST, "NAME COLLISION" }, { ENOTDIR, "NOT A DIRECTORY" }, { EISDIR, "IS A DIRECTORY" },
    { EBADF, "INVALID HANDLE" }, { EAGAIN, "WOULD BLOCK" }, { ENOTEMPTY, "NOT EMPTY" },
    { ENOSPC, "DISK FULL" }, { EROFS, "READ-ONLY" }, { ENAMETOOLONG, "NAME TOO LONG" },
    { ECONNREFUSED, "CONNECTION REFUSED" }, { ETIMEDOUT, "TIMED OUT" }, { EINTR, "INTERRUPTED" },
};

int upmon_failed(const struct pmon_rec *r) {
    return r->op != PMON_OP_IMAGE && r->result < 0 && r->result > -4096;
}

const char *upmon_result(const struct pmon_rec *r, char *out, size_t cap) {
    if (!upmon_failed(r)) { snprintf(out, cap, "SUCCESS"); return out; }
    int e = (int)-r->result;
    for (size_t i = 0; i < sizeof g_results / sizeof g_results[0]; i++)
        if (g_results[i].e == e) { snprintf(out, cap, "%s", g_results[i].name); return out; }
    const char *n = sys_errname(e);
    snprintf(out, cap, "%s", n ? n : "FAILED");
    return out;
}

const char *upmon_path(const struct pmon_rec *r, char *out, size_t cap) {
    size_t n0, n1;
    const char *s0 = upmon_str(r, 0, &n0), *s1 = upmon_str(r, 1, &n1);
    const char *cut0 = (r->flags & PMON_F_CUT0) ? "..." : "";
    if (n1) snprintf(out, cap, "%.*s%s -> %.*s%s", (int)n0, s0, cut0, (int)n1, s1,
                     (r->flags & PMON_F_CUT1) ? "..." : "");
    else snprintf(out, cap, "%.*s%s", (int)n0, s0, cut0);
    return out;
}

static void size_text(char *out, size_t cap, uint64_t b) {
    if (b < 10 * 1024) snprintf(out, cap, "%lu B", (unsigned long)b);
    else if (b < 10ull * 1024 * 1024) snprintf(out, cap, "%lu KiB", (unsigned long)(b / 1024));
    else snprintf(out, cap, "%lu MiB", (unsigned long)(b >> 20));
}

const char *upmon_detail(const struct pmon_rec *r, char *out, size_t cap) {
    char sz[24];
    out[0] = '\0';
    if (r->op == PMON_OP_EXIT) { snprintf(out, cap, "status %ld", (long)(int64_t)r->d[0]); return out; }
    if (r->op == PMON_OP_IMAGE) {
        size_text(sz, sizeof sz, r->d[1]);
        snprintf(out, cap, "%s at %#lx", sz, (unsigned long)r->d[0]);
        return out;
    }
    switch (r->cls) {   // dispatch-ok: what each class's d[] means (pmon_abi.h)
    case PMON_CLASS_FILE:
        if ((r->op == SYS_READ || r->op == SYS_WRITE) && !upmon_failed(r)) {
            size_text(sz, sizeof sz, r->d[0]);
            snprintf(out, cap, "offset %lu, %s", (unsigned long)r->d[1], sz);
        } else if (r->op == SYS_OPEN && !upmon_failed(r)) {
            snprintf(out, cap, "fd %ld", (long)r->result);
        }
        break;
    case PMON_CLASS_PROCESS:
        if (!upmon_failed(r) && r->d[0]) snprintf(out, cap, "%s %lu",
                                                  r->op == SYS_THREAD_CREATE ? "tid" : "pid",
                                                  (unsigned long)r->d[0]);
        break;
    case PMON_CLASS_NETWORK: {
        uint32_t a = (uint32_t)(r->d[2] >> 16);
        unsigned port = (unsigned)(r->d[2] & 0xFFFF);
        size_text(sz, sizeof sz, r->d[0]);
        // Host byte order, as every address in abi/net_abi.h is.
        if (r->d[2]) snprintf(out, cap, "%u.%u.%u.%u:%u%s%s", a >> 24, (a >> 16) & 0xFF,
                              (a >> 8) & 0xFF, a & 0xFF, port, r->d[0] ? ", " : "", r->d[0] ? sz : "");
        else if (r->d[0]) snprintf(out, cap, "%s", sz);
        break;
    }
    case PMON_CLASS_SETTINGS:
        if ((r->d[0] == SETTING_OP_INFO || r->d[0] == SETTING_OP_CHOICE) && !r->s0_len)
            snprintf(out, cap, "index %ld", (long)(int64_t)r->d[1]);
        break;
    case PMON_CLASS_IPC:
        if (r->d[1]) { size_text(sz, sizeof sz, r->d[1]); snprintf(out, cap, "%s", sz); }
        break;
    default:
        break;
    }
    return out;
}

// --- who each pid was ---------------------------------------------------------

static char g_unknown[] = "?";
static char g_empty[] = "";

static void set_str(char **f, const char *s, size_t n, char *fallback) {
    if (*f != g_unknown && *f != g_empty) free(*f);
    char *d = n ? malloc(n + 1) : 0;
    if (d) { memcpy(d, s, n); d[n] = '\0'; }
    *f = d ? d : fallback;
}

// pid -> the slot of its NEWEST entry: open addressing, a quarter full at most.
static int map_find(const struct upmon_procs *t, int pid) {
    if (!t->map_cap) return -1;
    for (size_t i = (unsigned)pid * 2654435761u & (t->map_cap - 1);; i = (i + 1) & (t->map_cap - 1)) {
        int s = t->map[i];
        if (s < 0) return -1;
        if (t->p[s].pid == pid) return s;
    }
}

static int map_put(struct upmon_procs *t, int pid, int slot) {
    if ((t->n + 1) * 4 > t->map_cap) {
        size_t cap = t->map_cap ? t->map_cap * 2 : 256;
        int *m = malloc(cap * sizeof *m);
        if (!m) return 0;
        for (size_t i = 0; i < cap; i++) m[i] = -1;
        free(t->map);
        t->map = m;
        t->map_cap = cap;
        // Every pid's newest entry again: the oldest first, so newer win.
        for (size_t k = 0; k < t->n; k++) {
            if ((int)k == slot) continue;
            size_t i = (unsigned)t->p[k].pid * 2654435761u & (cap - 1);
            while (m[i] >= 0 && t->p[m[i]].pid != t->p[k].pid) i = (i + 1) & (cap - 1);
            m[i] = (int)k;
        }
    }
    size_t i = (unsigned)pid * 2654435761u & (t->map_cap - 1);
    while (t->map[i] >= 0 && t->p[t->map[i]].pid != pid) i = (i + 1) & (t->map_cap - 1);
    t->map[i] = slot;
    return 1;
}

// A new entry for `pid`, which becomes its newest; its slot, or -1.
static int add(struct upmon_procs *t, int pid) {
    if (t->n == t->cap) {
        size_t cap = t->cap ? t->cap * 2 : 64;
        struct upmon_proc *n = realloc(t->p, cap * sizeof *n);
        if (!n) return -1;
        t->p = n;
        t->cap = cap;
    }
    struct upmon_proc *e = &t->p[t->n];
    memset(e, 0, sizeof *e);
    e->pid = pid;
    e->ppid = e->uid = -1;
    e->name = g_unknown;
    e->program = g_empty;
    if (!map_put(t, pid, (int)t->n)) return -1;
    return (int)t->n++;
}

// The program's file name: what a person calls the process.
static void name_from_path(struct upmon_proc *e, const char *s, size_t n) {
    const char *base = s;
    for (size_t i = 0; i < n; i++) if (s[i] == '/') base = s + i + 1;
    set_str(&e->name, base, (size_t)(s + n - base), g_unknown);
    set_str(&e->program, s, n, g_empty);
}

static void copy_from(struct upmon_proc *e, const struct upmon_proc *from) {
    set_str(&e->name, from->name, strlen(from->name), g_unknown);
    set_str(&e->program, from->program, strlen(from->program), g_empty);
}

void upmon_procs_learn(struct upmon_procs *t, const struct pmon_rec *r) {
    if (r->op == PMON_OP_EXIT) {
        int s = upmon_procs_slot(t, r->tgid);
        if (s >= 0) { t->p[s].exited = 1; t->p[s].status = (int64_t)r->d[0]; }
        return;
    }
    if (upmon_failed(r)) return;
    if (r->op != SYS_SPAWN && r->op != SYS_FORK && r->op != SYS_EXEC) return;
    size_t n;
    const char *str = upmon_str(r, 0, &n);
    if (r->op == SYS_EXEC && !n) return;
    // The parent's slot: for an exec, the process before it.
    int ps = upmon_procs_slot(t, r->tgid);
    int child = r->op == SYS_SPAWN ? (int)r->d[0] : r->op == SYS_FORK ? (int)r->result : r->tgid;
    if (child <= 0) return;
    // A NEW ENTRY, never a rename: the events before it keep the entry they
    // were stored with (upmon_procs_slot()), so an exec or a cycled pid
    // does not rename what that pid did earlier.
    int s = add(t, child);
    if (s < 0) return;
    struct upmon_proc *e = &t->p[s];
    const struct upmon_proc *parent = ps >= 0 ? &t->p[ps] : 0;
    if (r->op == SYS_EXEC) {   // the same process, a new program
        if (parent) {
            e->ppid = parent->ppid;
            e->uid = parent->uid;
            e->started_ns = parent->started_ns;
        }
        name_from_path(e, str, n);
        return;
    }
    e->ppid = r->tgid;
    e->started_ns = r->time_ns;
    e->uid = parent ? parent->uid : -1;
    if (r->op == SYS_SPAWN) name_from_path(e, str, n);
    else if (parent) copy_from(e, parent);   // a fork's child is its parent's copy until it execs
}

int upmon_procs_slot(struct upmon_procs *t, int pid) {
    int s = map_find(t, pid);
    if (s >= 0) return s;
    s = add(t, pid);
    if (s < 0) return -1;
    struct upmon_proc *e = &t->p[s];
    struct proc_info p;
    for (int i = 0; sys_proc_info(i, &p) == 0; i++) {
        if (p.pid != pid) continue;
        set_str(&e->name, p.name, strnlen(p.name, sizeof p.name), g_unknown);
        e->ppid = p.ppid;
        e->uid = (int)p.uid;
        break;
    }
    return s;
}

const struct upmon_proc *upmon_procs_at(const struct upmon_procs *t, int slot) {
    return slot >= 0 && (size_t)slot < t->n ? &t->p[slot] : 0;
}

const struct upmon_proc *upmon_procs_get(struct upmon_procs *t, int pid) {
    return upmon_procs_at(t, upmon_procs_slot(t, pid));
}

const char *upmon_procs_name(struct upmon_procs *t, int pid) {
    const struct upmon_proc *e = upmon_procs_get(t, pid);
    return e ? e->name : g_unknown;
}

void upmon_procs_free(struct upmon_procs *t) {
    for (size_t i = 0; i < t->n; i++) {
        set_str(&t->p[i].name, 0, 0, g_unknown);
        set_str(&t->p[i].program, 0, 0, g_empty);
    }
    free(t->p);
    free(t->map);
    memset(t, 0, sizeof *t);
}
