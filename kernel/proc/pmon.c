// The monitor ring -- kernel/pmon.h has the contract, abi/pmon_abi.h the
// format, docs/design/procmon-design.md the why.
//
// **WHICH CALLS ARE RECORDED IS A TABLE, built at the start from the rows**:
// a row's promise group says its class (rpath/wpath/cpath File, proc
// Process, inet Network, shm IPC, settings Settings), and `g_rules` below
// adds the stdio rows that act on a descriptor or make a thread, drops the
// queries, and says what each call's details are. A syscall added later
// with a promise group is recorded the moment its row exists.
//
// **THE KERNEL RECORDS; RING 3 NAMES** (the strace split): an event carries
// the syscall number and raw details, and userland/libs/base/upmon.c turns
// them into "Stat ... NAME NOT FOUND".
#include "pmon.h"
#include "pmon_abi.h"
#include "sched_internal.h"
#include "syscall_table.h"
#include "syscall_abi.h"
#include "syscalls.h"     // struct syscall_ctx, struct open_file, fd_get()
#include "setting_abi.h"
#include "net_abi.h"
#include "sandbox_abi.h"
#include "shm.h"
#include "futex.h"        // futex_note_ready(): the monitor's wakeword
#include "clocksource.h"
#include "spinlock.h"
#include "heap.h"
#include "vmm.h"
#include "string.h"
#include "errno.h"
#include "klog.h"
#include "kfmt.h"   // klog_printf

volatile int g_pmon_armed;

// The monitor: its ring, who holds it (the pid its wakeword is, and the
// tgid whose calls are never recorded), what it armed. Changed under
// g_lock; the ring's bytes are written under it too.
static struct spinlock g_lock;
static int g_ring = -1;
static int g_owner_pid, g_owner_tgid;
static unsigned g_mask;
static uint64_t g_size;   // the record area's bytes
// THE KERNEL'S OWN COUNTS, published to the header and never read back from
// it: the header page is the monitor's to write, so a head taken from it
// would let ring 3 steer the kernel's writes off the end of a frame.
static uint64_t g_head, g_events, g_dropped;
// Bumped at every start, so a call that began under an earlier monitor (or
// none) is never finished under this one.
static uint32_t g_gen;

// ---- which calls, and what each carries --------------------------------

#define PMON_NR 256

#define H_FD_CLASS 0x01   // a stdio row: the class is the descriptor's kind
#define H_FD_NAME  0x02   // s0 is a0's file, when a0 names one
#define H_RW       0x04   // d[0] bytes moved, d[1] the file position before
#define H_ID       0x08   // d[0] the result: a pid, a tid, a descriptor
#define H_NET1     0x10   // a1 is a struct net_msg: d[2] its address and port
#define H_SETTING0 0x20   // a0 is a struct setting_msg: s0 its name
#define H_SHM0     0x40   // a0 is a struct shm_open_msg: s0 its name
#define H_IMAGE    0x80   // recorded only as an image load (pmon_note_image())
#define H_RAWPATH0 0x100  // a0 is a name no path resolution sees (an shm object)
#define H_SKIP     0x200  // never recorded: a query, or a call that never returns

struct pmon_rule { uint16_t nr; uint8_t cls; uint16_t how; };

static const struct pmon_rule g_rules[] = {
    { SYS_READ,        0, H_FD_CLASS | H_FD_NAME | H_RW },
    { SYS_WRITE,       0, H_FD_CLASS | H_FD_NAME | H_RW },
    { SYS_CLOSE,       0, H_FD_CLASS | H_FD_NAME },
    { SYS_FSTAT,       0, H_FD_CLASS | H_FD_NAME },
    { SYS_MMAP,        PMON_CLASS_PROCESS, H_IMAGE },
    { SYS_THREAD_CREATE, PMON_CLASS_PROCESS, H_ID },
    { SYS_SPAWN,       PMON_CLASS_PROCESS, H_ID },
    { SYS_FORK,        PMON_CLASS_PROCESS, H_ID },
    { SYS_OPEN,        PMON_CLASS_FILE, H_ID },
    { SYS_FSYNC,       PMON_CLASS_FILE, H_FD_NAME },
    { SYS_FCHMOD,      PMON_CLASS_FILE, H_FD_NAME },
    { SYS_FCHOWN,      PMON_CLASS_FILE, H_FD_NAME },
    { SYS_FUTIMENS,    PMON_CLASS_FILE, H_FD_NAME },
    { SYS_SEND,        PMON_CLASS_NETWORK, H_RW },
    { SYS_RECV,        PMON_CLASS_NETWORK, H_RW },
    { SYS_SENDTO,      PMON_CLASS_NETWORK, H_RW | H_NET1 },
    { SYS_RECVFROM,    PMON_CLASS_NETWORK, H_RW | H_NET1 },
    { SYS_CONNECT,     PMON_CLASS_NETWORK, H_NET1 },
    { SYS_BIND,        PMON_CLASS_NETWORK, H_NET1 },
    { SYS_SOCKET,      PMON_CLASS_NETWORK, H_ID },
    { SYS_ACCEPT,      PMON_CLASS_NETWORK, H_ID },
    { SYS_SETTING,     PMON_CLASS_SETTINGS, H_SETTING0 },
    { SYS_SHM_OPEN,    PMON_CLASS_IPC, H_SHM0 | H_ID },
    { SYS_SHM_UNLINK,  PMON_CLASS_IPC, H_RAWPATH0 },
    { SYS_SHM_GRANT,   PMON_CLASS_IPC, H_RAWPATH0 },
    // Questions, not actions -- and the noisiest calls on the machine.
    { SYS_GETPRIORITY, 0, H_SKIP }, { SYS_SCHED_GETSCHEDULER, 0, H_SKIP },
    { SYS_PROC_INFO,   0, H_SKIP }, { SYS_WAITPID, 0, H_SKIP },
    { SYS_WAIT_READY,  0, H_SKIP }, { SYS_GETCWD, 0, H_SKIP },
    { SYS_FS_GENERATION, 0, H_SKIP },
};

static uint8_t g_cls[PMON_NR];
static uint16_t g_how[PMON_NR];

static uint8_t class_of_promise(uint32_t promise) {
    switch (promise) {   // dispatch-ok: one mapping, group to class
    case PROMISE_RPATH: case PROMISE_WPATH: case PROMISE_CPATH: return PMON_CLASS_FILE;
    case PROMISE_PROC:                                         return PMON_CLASS_PROCESS;
    case PROMISE_INET:                                         return PMON_CLASS_NETWORK;
    case PROMISE_SHM: case PROMISE_PUBLISH:                    return PMON_CLASS_IPC;
    case PROMISE_SETTINGS: case PROMISE_SETTINGS_WRITE:        return PMON_CLASS_SETTINGS;
    default:                                                   return 0;
    }
}

static void build_table(void) {
    for (unsigned nr = 0; nr < PMON_NR; nr++) {
        const struct syscall_desc *d = syscall_desc_at(nr);
        g_cls[nr] = d && d->fn ? class_of_promise(d->promise) : 0;
        g_how[nr] = 0;
    }
    for (unsigned i = 0; i < sizeof g_rules / sizeof g_rules[0]; i++) {
        const struct pmon_rule *r = &g_rules[i];
        if (r->nr >= PMON_NR) continue;
        g_cls[r->nr] = (r->how & H_SKIP) ? 0 : r->cls;
        g_how[r->nr] = r->how;
    }
    g_cls[SYS_EXIT] = g_cls[SYS_THREAD_EXIT] = 0;   // pmon_process_exit() says it
    g_cls[SYS_PMON] = 0;
}

// ---- the call in flight --------------------------------------------------

static struct sched_process *self(void) {
    int i = current_index;
    return i >= 0 && i < g_max_procs ? &procs[i] : 0;
}

static void note(struct sched_process *p, int which, const char *s, size_t n) {
    if (!p->pmon_buf && !(p->pmon_buf = kmalloc(2 * PMON_STR_MAX))) return;
    if (n > PMON_STR_MAX) { n = PMON_STR_MAX; p->pmon_flags |= which ? PMON_F_CUT1 : PMON_F_CUT0; }
    k_memcpy(p->pmon_buf + which * PMON_STR_MAX, s, n);
    p->pmon_len[which] = (uint16_t)n;
}

static uint8_t class_of_fd(const struct open_file *f) {
    if (f->ops == &file_fd_ops)   return PMON_CLASS_FILE;
    if (f->ops == &socket_fd_ops) return PMON_CLASS_NETWORK;
    if (f->ops == &shm_fd_ops)    return PMON_CLASS_IPC;
    return 0;   // a pipe, a terminal, /dev/null: not what a monitor is for
}

void pmon_call_begin(uint64_t nr, const struct syscall_desc *d, const struct syscall_ctx *c) {
    (void)d;
    struct sched_process *p = self();
    if (!p) return;
    p->pmon_cls = 0;
    if (nr >= PMON_NR || (!g_cls[nr] && !(g_how[nr] & H_FD_CLASS))) return;
    if (scheduler_current_tgid() == __atomic_load_n(&g_owner_tgid, __ATOMIC_RELAXED)) return;
    uint8_t cls = g_cls[nr];
    uint16_t how = g_how[nr];
    const struct open_file *f = 0;
    if (how & (H_FD_CLASS | H_FD_NAME)) {
        f = fd_get(c->pml4, (int)c->a0);
        uint8_t fc = f ? class_of_fd(f) : 0;
        if (how & H_FD_CLASS) cls = fc;
        if (fc != PMON_CLASS_FILE && fc != PMON_CLASS_IPC) f = 0;
    }
    // The mask before any copy: an unarmed class costs a lookup, no more.
    if (!cls || !(__atomic_load_n(&g_mask, __ATOMIC_RELAXED) & (1u << cls))) return;
    p->pmon_len[0] = p->pmon_len[1] = 0;
    p->pmon_flags = p->pmon_image = 0;
    p->pmon_d[0] = p->pmon_d[1] = p->pmon_d[2] = 0;
    if (f && f->ops == &file_fd_ops) {
        note(p, 0, f->file.name, k_strlen(f->file.name));
    } else if (f) {
        char name[SHM_NAME_MAX];
        shm_name_copy(f->shm.idx, name);
        note(p, 0, name, k_strlen(name));
    }
    p->pmon_nr = (uint16_t)nr;
    p->pmon_gen = __atomic_load_n(&g_gen, __ATOMIC_RELAXED);
    p->pmon_cls = cls;
    p->pmon_t0 = clocksource_now_ns();
}

void pmon_note_path(const char *path) {
    struct sched_process *p = self();
    if (!p || !p->pmon_cls) return;
    size_t n = k_strlen(path);
    if (!p->pmon_len[0]) { note(p, 0, path, n); return; }
    // A call that resolves its one path twice (a permission check, then
    // the act) names it once.
    if (p->pmon_buf && p->pmon_len[0] == n && !k_memcmp(p->pmon_buf, path, n)) return;
    if (!p->pmon_len[1]) note(p, 1, path, n);
}

void pmon_note_image(int fd, uint64_t length) {
    struct sched_process *p = self();
    if (!p || !p->pmon_cls) return;
    const struct open_file *f = fd_get(vmm_current_pml4(), fd);
    if (!f || f->ops != &file_fd_ops) return;
    note(p, 0, f->file.name, k_strlen(f->file.name));
    p->pmon_d[1] = length;
    p->pmon_image = 1;
}

// ---- the ring --------------------------------------------------------------

static struct pmon_ring_hdr *hdr(void) {
    return (struct pmon_ring_hdr *)(uintptr_t)shm_frame(g_ring, 0);
}

static uint8_t *at(uint64_t pos) {
    uint64_t off = pos % g_size;
    return (uint8_t *)(uintptr_t)(shm_frame(g_ring, 1 + off / 4096) + off % 4096);
}

// One event into the ring, or counted as dropped. The caller fills
// everything but len, type, seq and the string lengths.
static void put(struct pmon_rec *r, const char *s0, uint16_t n0, const char *s1, uint16_t n1) {
    uint32_t len = (uint32_t)((sizeof *r + n0 + n1 + 7) & ~7u);
    uint64_t f = spin_lock_irqsave(&g_lock);
    if (g_ring < 0) { spin_unlock_irqrestore(&g_lock, f); return; }
    struct pmon_ring_hdr *h = hdr();
    uint64_t head = g_head, tail = __atomic_load_n(&h->tail, __ATOMIC_ACQUIRE);
    // A tail the monitor moved past the head, or more than a ring behind,
    // is nonsense: no room, which costs only its own view.
    uint64_t used = head - tail;
    uint64_t room = used > g_size ? 0 : g_size - used;
    uint64_t left = 4096 - head % 4096;   // the record area is whole pages
    uint64_t need = len + (len > left ? left : 0);
    if (room < need) {
        __atomic_store_n(&h->dropped, ++g_dropped, __ATOMIC_RELAXED);
        spin_unlock_irqrestore(&g_lock, f);
        return;
    }
    if (len > left) {
        struct pmon_rec *pad = (struct pmon_rec *)at(head);
        pad->len = (uint16_t)left;
        pad->type = PMON_REC_PAD;
        pad->cls = 0;
        head += left;
    }
    r->len = (uint16_t)len;
    r->type = PMON_REC_EVENT;
    r->seq = g_events;
    r->s0_len = n0;
    r->s1_len = n1;
    r->pad = 0;
    uint8_t *dst = at(head);
    k_memcpy(dst, r, sizeof *r);
    if (n0) k_memcpy(dst + sizeof *r, s0, n0);
    if (n1) k_memcpy(dst + sizeof *r + n0, s1, n1);
    k_memset(dst + sizeof *r + n0 + n1, 0, len - sizeof *r - n0 - n1);
    g_head = head + len;
    __atomic_store_n(&h->events, ++g_events, __ATOMIC_RELAXED);
    __atomic_store_n(&h->head, g_head, __ATOMIC_RELEASE);   // the record before the head
    int owner = g_owner_pid;
    spin_unlock_irqrestore(&g_lock, f);
    futex_note_ready(owner);
}

static void details_at_end(struct sched_process *p, uint8_t cls, uint16_t how,
                           const struct syscall_ctx *c, int64_t ret) {
    if ((how & H_RW) && ret > 0) {
        p->pmon_d[0] = (uint64_t)ret;
        // WHERE THE BYTES WENT is the position after, less the count: an
        // append's lands at the end, whatever the position was before.
        const struct open_file *f = cls == PMON_CLASS_FILE ? fd_get(c->pml4, (int)c->a0) : 0;
        if (f && f->ops == &file_fd_ops && f->file.pos >= (uint64_t)ret)
            p->pmon_d[1] = f->file.pos - (uint64_t)ret;
    }
    if ((how & H_ID) && ret >= 0) p->pmon_d[0] = (uint64_t)ret;
    if (how & H_NET1) {
        struct net_msg m;
        if (vmm_copy_from_user(c->pml4, &m, c->a1, sizeof m))
            p->pmon_d[2] = (uint64_t)m.addr << 16 | m.port;
    }
    if (how & H_SETTING0) {
        struct setting_msg m;
        if (vmm_copy_from_user(c->pml4, &m, c->a0, sizeof m)) {
            m.name[sizeof m.name - 1] = '\0';
            p->pmon_d[0] = m.op;
            p->pmon_d[1] = (uint64_t)(int64_t)m.index;
            note(p, 0, m.name, k_strlen(m.name));
        }
    }
    if (how & H_SHM0) {
        struct shm_open_msg m;
        char name[SHM_NAME_MAX + 1];
        if (vmm_copy_from_user(c->pml4, &m, c->a0, sizeof m)) {
            p->pmon_d[1] = m.length;
            if (vmm_copy_string_from_user(c->pml4, name, (uint64_t)(uintptr_t)m.name, sizeof name))
                note(p, 0, name, k_strlen(name));
        }
    }
    if ((how & H_RAWPATH0) && !p->pmon_len[0]) {
        char name[SHM_NAME_MAX + 1];
        if (vmm_copy_string_from_user(c->pml4, name, c->a0, sizeof name)) note(p, 0, name, k_strlen(name));
    }
}

void pmon_call_end(uint64_t nr, const struct syscall_ctx *c, int parked) {
    struct sched_process *p = self();
    if (!p || !p->pmon_cls) return;
    uint8_t cls = p->pmon_cls;
    p->pmon_cls = 0;
    // Begun under this monitor, as this call -- not left over from one that
    // stopped mid-call while another has started since.
    if (nr >= PMON_NR || p->pmon_nr != nr || p->pmon_gen != __atomic_load_n(&g_gen, __ATOMIC_RELAXED))
        return;
    uint16_t how = g_how[nr];
    int64_t ret = (int64_t)c->regs[14];
    if ((how & H_IMAGE) && !p->pmon_image) return;   // an mmap that is not an image load
    details_at_end(p, cls, how, c, ret);
    struct pmon_rec r = {
        .cls = cls,
        .op = (how & H_IMAGE) ? PMON_OP_IMAGE : (uint16_t)nr,
        .flags = (uint16_t)(p->pmon_flags | (parked ? PMON_F_PARKED : 0)),
        .time_ns = p->pmon_t0,
        .dur_ns = clocksource_now_ns() - p->pmon_t0,
        .tgid = scheduler_current_tgid(),
        .tid = scheduler_current_pid(),
        .result = ret,
        .d = { p->pmon_d[0], p->pmon_d[1], p->pmon_d[2] },
    };
    if (how & H_IMAGE) r.d[0] = (uint64_t)ret;   // where it landed
    const char *b = p->pmon_buf;
    put(&r, b, b ? p->pmon_len[0] : 0, b ? b + PMON_STR_MAX : 0, b ? p->pmon_len[1] : 0);
}

void pmon_process_exit(int tgid, int tid, int code) {
    if (!pmon_any()) return;
    if (tgid == __atomic_load_n(&g_owner_tgid, __ATOMIC_RELAXED)) {
        uint64_t f = spin_lock_irqsave(&g_lock);
        int ring = -1;
        if (g_owner_tgid == tgid) {
            ring = g_ring;
            g_ring = -1;
            g_owner_pid = g_owner_tgid = 0;
            g_pmon_armed = 0;
        }
        spin_unlock_irqrestore(&g_lock, f);
        if (ring >= 0) shm_put(ring);
        return;
    }
    if (!(__atomic_load_n(&g_mask, __ATOMIC_RELAXED) & (1u << PMON_CLASS_PROCESS))) return;
    uint64_t now = clocksource_now_ns();
    struct pmon_rec r = {
        .cls = PMON_CLASS_PROCESS, .op = PMON_OP_EXIT, .time_ns = now,
        .tgid = tgid, .tid = tid, .result = 0,
        .d = { (uint64_t)(int64_t)code, 0, 0 },
    };
    put(&r, 0, 0, 0, 0);
}

void pmon_slot_reset(int slot) {
    struct sched_process *p = &procs[slot];
    p->pmon_cls = p->pmon_flags = p->pmon_image = 0;
    p->pmon_len[0] = p->pmon_len[1] = 0;
    if (p->pmon_buf) { kfree(p->pmon_buf); p->pmon_buf = 0; }
}

// ---- starting and stopping --------------------------------------------------

static int start(int ring, int owner_pid, int owner_tgid, unsigned classes) {
    uint64_t npages = shm_npages(ring);
    if (npages < 2) return -EINVAL;
    struct pmon_ring_hdr *h = (struct pmon_ring_hdr *)(uintptr_t)shm_frame(ring, 0);
    if (h->magic != PMON_RING_MAGIC) return -EINVAL;
    shm_get(ring);   // ours until the stop, whatever the monitor does
    uint64_t f = spin_lock_irqsave(&g_lock);
    if (g_ring >= 0) {
        spin_unlock_irqrestore(&g_lock, f);
        shm_put(ring);
        return -EBUSY;
    }
    build_table();
    g_gen++;
    g_head = g_events = g_dropped = 0;
    h->version = PMON_VERSION;
    h->head = h->tail = h->events = h->dropped = 0;
    h->size = (npages - 1) * 4096;
    h->start_ns = clocksource_now_ns();
    g_ring = ring;
    g_size = h->size;
    g_owner_pid = owner_pid;
    g_owner_tgid = owner_tgid;
    g_mask = classes & PMON_CLASS_ALL;
    g_pmon_armed = 1;
    spin_unlock_irqrestore(&g_lock, f);
    klog_printf("pmon: pid %d started the monitor ring (%lu KiB, classes %#x)\n", owner_tgid,
                (unsigned long)(h->size / 1024), g_mask);
    return 0;
}

static int stop(int owner_tgid) {
    uint64_t f = spin_lock_irqsave(&g_lock);
    if (g_ring < 0 || g_owner_tgid != owner_tgid) {
        spin_unlock_irqrestore(&g_lock, f);
        return -ESRCH;
    }
    int ring = g_ring;
    g_ring = -1;
    g_owner_pid = g_owner_tgid = 0;
    g_pmon_armed = 0;
    spin_unlock_irqrestore(&g_lock, f);
    shm_put(ring);
    return 0;
}

int sys_pmon(struct syscall_ctx *c) {
    struct pmon_msg m;
    int64_t rc;
    char name[SHM_NAME_MAX + 1];
    int tgid = scheduler_current_tgid();
    if (!vmm_copy_from_user(c->pml4, &m, c->a0, sizeof m)) {
        rc = -EFAULT;
    } else if (m.op == PMON_START) {
        int idx;
        if (!vmm_copy_string_from_user(c->pml4, name, (uint64_t)(uintptr_t)m.ring, sizeof name))
            rc = -EFAULT;
        else if ((idx = shm_lookup(name)) < 0)
            rc = -ENOENT;
        else if (shm_creator(idx) != scheduler_current_pid() && shm_creator(idx) != tgid)
            rc = -EPERM;   // a ring somebody else made would have the kernel fill their memory
        else
            rc = start(idx, scheduler_current_pid(), tgid, m.classes);
    } else if (m.op == PMON_STOP) {
        rc = stop(tgid);
    } else if (m.op == PMON_CLASSES) {
        uint64_t f = spin_lock_irqsave(&g_lock);
        rc = g_ring >= 0 && g_owner_tgid == tgid ? 0 : -ESRCH;
        if (!rc) g_mask = m.classes & PMON_CLASS_ALL;
        spin_unlock_irqrestore(&g_lock, f);
    } else {
        rc = -EINVAL;
    }
    c->regs[14] = (uint64_t)rc;
    return 0;
}

// ---- the KTESTs' levers -------------------------------------------------------

int pmon_test_start(int shm_idx, int owner, unsigned classes) {
    return start(shm_idx, owner, owner, classes);
}

void pmon_test_event(uint8_t cls, uint16_t op, int64_t result, const char *s0, const char *s1) {
    struct pmon_rec r = { .cls = cls, .op = op, .result = result, .tgid = 1, .tid = 1 };
    put(&r, s0, s0 ? (uint16_t)k_strlen(s0) : 0, s1, s1 ? (uint16_t)k_strlen(s1) : 0);
}

void pmon_test_stop(void) {
    uint64_t f = spin_lock_irqsave(&g_lock);
    int tgid = g_owner_tgid;
    spin_unlock_irqrestore(&g_lock, f);
    stop(tgid);
}
