// The monitor ring from ring 3 -- base/upmon.h has the contract.
#include "base/upmon.h"
#include "base/utrace.h"
#include "rt/sys.h"
#include "syscall_abi.h"
#include "setting_abi.h"
#include "pmon_abi.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// SYS_PMON from the library itself: rt is linked into each program, so a
// wrapper there would be missing from every program built before it
// (tools/build/lib_exe_symbols.txt).
static int pmon_call(struct pmon_msg *msg) {
    int64_t ret;
    __asm__ volatile ("syscall" : "=a"(ret) : "a"((uint64_t)SYS_PMON), "D"((uint64_t)(uintptr_t)msg),
                      "S"(0ull), "d"(0ull) : "rcx", "r11", "memory");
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
    { SYS_LISTEN, "Listen" }, { SYS_ACCEPT, "Accept" }, { SYS_SEND, "Send" },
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
