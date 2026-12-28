// Memory, and the shared kind two programs meet in.
//
// A SHARED OBJECT IS A FILE in the session's runtime folder (path.c), its
// data first and one page of `struct meta` after it. SaunaOS's object lives
// while any descriptor OR mapping does, whoever made it; a file would
// outlive them all. So every opener holds a shared flock() on its own open
// of the file, and Linux drops that lock exactly when the last descriptor
// and mapping of that open are gone, a crash included. A file nobody holds
// a lock on is an object that has ended, and the next look removes it.
// ITS NAME goes sooner, with the program that made it, whoever still maps it:
// that is how a channel's server learns that a client died.
#include "shim.h"
#include <linux/fcntl.h>
#include <linux/stat.h>
#include "clock_abi.h"
#include "query_abi.h"

#define PAGE 4096u
#define LOCK_SH 1
#define LOCK_EX 2
#define LOCK_NB 4
#define META_MAGIC 0x4D485358u
#define LX_MAP_SHARED 1

#define GRANTS_MAX 4       // SaunaOS's own number

struct meta {
    uint32_t magic;
    int32_t creator;
    uint64_t bytes;
    uint32_t flags;      // SHM_* it was made with
    uint32_t serial;
    int32_t granted[GRANTS_MAX];   // pids, 0 a free place
};

// An object's own record; `nlink`, when asked for, is 0 once it is unlinked.
static int read_meta(int fd, struct meta *m, uint32_t *nlink) {
    struct statx h;
    long rc = lx5(__NR_statx, fd, "", AT_EMPTY_PATH, STATX_BASIC_STATS, &h);
    if (rc < 0) return (int)rc;
    if (h.stx_size < PAGE) return -ENOENT;
    if (nlink) *nlink = h.stx_nlink;
    rc = lx4(__NR_pread64, fd, m, sizeof *m, h.stx_size - PAGE);
    return rc == (long)sizeof *m && m->magic == META_MAGIC ? 0 : -ENOENT;
}

// --- private memory -------------------------------------------------------------

LX_CALL(sbrk) {   // under the heap's own lock (libc's heap_os.c)
    (void)a2; (void)a3;
    static long brk;
    if (!brk) brk = lx1(__NR_brk, 0);
    long was = brk;
    if (a1 && lx1(__NR_brk, was + (long)a1) != was + (long)a1) return -1;
    brk = was + (long)a1;
    return was;
}

LX_CALL(mmap) {
    (void)a2; (void)a3;
    const struct mmap_msg *m = (const struct mmap_msg *)a1;
    if ((m->prot & SYS_PROT_WRITE) && (m->prot & SYS_PROT_EXEC)) return -EACCES;   // W^X, SaunaOS's rule
    if (m->flags & SYS_MAP_SHARED) {
        // A shared OBJECT only, and only its own bytes: past them is its meta page.
        struct meta o;
        if ((m->flags & SYS_MAP_ANONYMOUS) || read_meta(m->fd, &o, 0) < 0) return -EINVAL;
        if (m->offset > o.bytes || m->length > o.bytes - m->offset) return -EINVAL;
    }
    int fl = m->flags & (SYS_MAP_SHARED | SYS_MAP_PRIVATE | SYS_MAP_FIXED | SYS_MAP_ANONYMOUS | SYS_MAP_NORESERVE);
    // FIXED refuses a place already taken here; Linux's plain one unmaps it.
    if (fl & SYS_MAP_FIXED) fl |= 0x100000;   // MAP_FIXED_NOREPLACE
    return lx6(__NR_mmap, (long)m->addr, (long)m->length, m->prot, fl,
               fl & SYS_MAP_ANONYMOUS ? -1 : m->fd, (long)m->offset);
}

LX_CALL(munmap) { (void)a3; return lx2(__NR_munmap, a1, a2); }

LX_CALL(mprotect) {
    if ((a3 & SYS_PROT_WRITE) && (a3 & SYS_PROT_EXEC)) return -EACCES;
    return lx3(__NR_mprotect, a1, a2, a3);
}

LX_CALL(mlockall) { (void)a1; (void)a2; (void)a3; return 0; }   // Linux keeps a hot page; nothing to ask

// --- the session's page -----------------------------------------------------------
//
// SaunaOS's clock page: here its two change counters alone, shared by every
// program of the session (base/uchange.h polls them). Its clock is left in
// CLOCK_MODE_SYSCALL: time.c has Linux's own fast clock.

static struct clock_page *g_state;
static volatile int g_state_lock;

struct clock_page *lx_state_page(void) {
    struct clock_page *s = __atomic_load_n(&g_state, __ATOMIC_ACQUIRE);
    if (s) return s;
    char path[LX_PATH_MAX], dir[LX_PATH_MAX];
    lx_lock(&g_state_lock);
    if (!g_state && lx_runtime_dir(dir) == 0 && lx_cat(path, sizeof path, dir, "/state", 0) == 0) {
        long fd = lx3(__NR_open, path, LX_O_RDWR | LX_O_CREAT | LX_O_CLOEXEC, 0600);
        if (fd >= 0) {
            if (lx2(__NR_ftruncate, fd, PAGE) == 0) {
                long p = lx6(__NR_mmap, 0, PAGE, 3, LX_MAP_SHARED, fd, 0);
                if (p > 0 || p < -4095) {
                    s = (struct clock_page *)p;
                    uint32_t zero = 0;     // never 0 once kept: 0 is "no counter"
                    __atomic_compare_exchange_n(&s->shm_gen, &zero, 1, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
                    zero = 0;
                    __atomic_compare_exchange_n(&s->setting_gen, &zero, 1, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
                    s->version = CLOCK_PAGE_VERSION;
                    s->features = CLOCK_PAGE_F_COUNTERS;
                    s->magic = CLOCK_PAGE_MAGIC;
                    __atomic_store_n(&g_state, s, __ATOMIC_RELEASE);
                }
            }
            lx1(__NR_close, fd);
        }
    }
    s = g_state;
    lx_unlock(&g_state_lock);
    return s;
}

static void moved(volatile uint32_t *gen) {
    if (!__atomic_add_fetch(gen, 1, __ATOMIC_ACQ_REL)) __atomic_add_fetch(gen, 1, __ATOMIC_ACQ_REL);
}

void lx_shm_moved(void) {
    struct clock_page *s = lx_state_page();
    if (s) moved(&s->shm_gen);
}

void lx_setting_moved(void) {
    struct clock_page *s = lx_state_page();
    if (s) moved(&s->setting_gen);
}

uint32_t lx_setting_gen(void) {
    struct clock_page *s = lx_state_page();
    return s ? __atomic_load_n(&s->setting_gen, __ATOMIC_ACQUIRE) : 1;
}

LX_CALL(clock_page) {
    (void)a1; (void)a2; (void)a3;
    struct clock_page *s = lx_state_page();
    return s ? (int64_t)(uintptr_t)s : -ENOSYS;
}

// --- named objects ------------------------------------------------------------------

static int shm_path(const char *name, char *out) {
    char dir[LX_PATH_MAX];
    size_t n = name ? lx_len(name) : 0;
    if (!n || n >= SHM_NAME_MAX || name[0] == '.') return -EINVAL;
    for (size_t i = 0; i < n; i++) if (name[i] == '/') return -EINVAL;
    int rc = lx_runtime_dir(dir);
    return rc < 0 ? rc : lx_cat(out, LX_PATH_MAX, dir, "/shm.", name);
}

static int gone(int pid) { return lx2(__NR_kill, pid, 0) == -ESRCH; }

// The session's names change one at a time, across its programs: looking
// at a file and unlinking its NAME are two steps, and between them a new
// server may have put its own object there. Freed by a crash, as any flock().
static long names_lock(void) {
    char dir[LX_PATH_MAX], path[LX_PATH_MAX];
    if (lx_runtime_dir(dir) < 0 || lx_cat(path, sizeof path, dir, "/names.lock", 0) < 0) return -1;
    long fd = lx3(__NR_open, path, LX_O_RDWR | LX_O_CREAT | LX_O_CLOEXEC, 0600);
    if (fd >= 0) while (lx2(__NR_flock, fd, LOCK_EX) == -EINTR) { }
    return fd;
}

static void names_unlock(long fd) { if (fd >= 0) lx1(__NR_close, fd); }

// Takes the name away, if it still leads to the file `fd` is open on.
static void end_name(const char *path, long fd) {
    struct statx h;
    long l = names_lock();
    if (lx5(__NR_statx, fd, "", AT_EMPTY_PATH, STATX_BASIC_STATS, &h) == 0 && h.stx_nlink) {
        lx1(__NR_unlink, path);
        lx_shm_moved();
    }
    names_unlock(l);
}

// Opens a live object: its descriptor, locked, or -ENOENT. One that has
// ended is removed on the way.
static int open_live(const char *path, struct meta *m) {
    long fd = lx3(__NR_open, path, LX_O_RDWR, 0);
    if (fd < 0) return (int)fd;
    if (lx2(__NR_flock, fd, LOCK_EX | LOCK_NB) == 0) {
        end_name(path, fd);
        lx1(__NR_close, fd);
        return -ENOENT;
    }
    int rc = (int)lx2(__NR_flock, fd, LOCK_SH);
    uint32_t nlink = 0;
    if (rc == 0) rc = read_meta((int)fd, m, &nlink);
    if (rc == 0 && !nlink) rc = -ENOENT;     // unlinked while this waited
    if (rc == 0 && gone(m->creator)) { end_name(path, fd); rc = -ENOENT; }
    if (rc < 0) { lx1(__NR_close, fd); return rc; }
    return (int)fd;
}

// Made whole under a name of its own, then linked: an opener never sees one
// half made, and two creators cannot both win.
static int create(const char *path, uint64_t length, int flags) {
    char dir[LX_PATH_MAX], proc[64];
    int rc = lx_runtime_dir(dir);
    if (rc < 0) return rc;
    uint64_t bytes = (length + PAGE - 1) & ~(uint64_t)(PAGE - 1);
    if (!bytes || bytes > 1ull << 40) return -EINVAL;
    long fd = lx3(__NR_open, dir, LX_O_RDWR | 020000000 | LX_O_DIRECTORY /* O_TMPFILE */, 0600);
    if (fd < 0) return (int)fd;
    struct meta m = { .magic = META_MAGIC, .creator = (int32_t)lx0(__NR_getpid), .bytes = bytes,
                      .flags = (uint32_t)flags };
    struct clock_page *s = lx_state_page();
    static uint32_t local;
    // The page past the counters is this shim's own: the serial's home.
    uint32_t *serial = s ? (uint32_t *)((char *)s + PAGE - 64) : &local;
    do m.serial = __atomic_add_fetch(serial, 1, __ATOMIC_ACQ_REL); while (!m.serial);
    rc = (int)lx2(__NR_ftruncate, fd, bytes + PAGE);
    if (rc == 0) rc = lx4(__NR_pwrite64, fd, &m, sizeof m, bytes) == (long)sizeof m ? 0 : -ENOMEM;
    if (rc == 0) rc = (int)lx2(__NR_flock, fd, LOCK_SH);
    if (rc == 0) {
        char num[24];
        lx_cat(proc, sizeof proc, "/proc/self/fd/", lx_num(fd, num), 0);
        long l = names_lock();
        rc = (int)lx5(__NR_linkat, AT_FDCWD, proc, AT_FDCWD, path, AT_SYMLINK_FOLLOW);
        names_unlock(l);
    }
    if (rc < 0) { lx1(__NR_close, fd); return rc; }
    lx_shm_moved();
    return (int)fd;
}

// SaunaOS's rule for who opens an object. NOT A WALL here -- one person's
// programs can read each other's files on Linux -- but a program that forgot
// to grant fails on both systems instead of on SaunaOS alone.
static int may_open(const struct meta *m) {
    int32_t me = (int32_t)lx0(__NR_getpid);
    if ((m->flags & (SHM_PUBLIC | SHM_USER)) || m->creator == me) return 1;
    for (int i = 0; i < GRANTS_MAX; i++) if (m->granted[i] == me) return 1;
    return 0;
}

LX_CALL(shm_open) {
    (void)a2; (void)a3;
    const struct shm_open_msg *q = (const struct shm_open_msg *)a1;
    char path[LX_PATH_MAX];
    struct meta m;
    int rc = shm_path(q->name, path);
    if (rc < 0) return rc;
    for (int tries = 0; tries < 64; tries++) {
        int fd = open_live(path, &m);
        if (fd >= 0) {
            int bad = (q->flags & SHM_CREATE) && (q->flags & SHM_EXCL) ? -EEXIST
                    : (q->flags & SHM_FROM) && m.creator != q->from_pid ? -ENOENT
                    : !may_open(&m) ? -EPERM : 0;
            if (!bad) return fd;
            lx1(__NR_close, fd);
            return bad;
        }
        if (fd != -ENOENT) return fd;
        if (!(q->flags & SHM_CREATE)) return -ENOENT;
        fd = create(path, q->length, q->flags);
        if (fd != -EEXIST) return fd;      // else somebody made it meanwhile: open theirs
    }
    return -EBUSY;
}

LX_CALL(shm_unlink) {
    (void)a2; (void)a3;
    char path[LX_PATH_MAX];
    int rc = shm_path((const char *)a1, path);
    if (rc < 0) return rc;
    struct meta m;
    int fd = open_live(path, &m);
    if (fd < 0) return fd;
    // Its maker's to take back: a server that starts by clearing its name away
    // must not clear a live one's (base/uchan.c).
    if (m.creator == (int32_t)lx0(__NR_getpid)) end_name(path, fd);
    else rc = -EPERM;
    lx1(__NR_close, fd);
    return rc;
}

LX_CALL(shm_grant) {
    (void)a3;
    char path[LX_PATH_MAX];
    struct meta m;
    static volatile int lock;      // the creator alone grants, so its own threads are all that race
    int rc = shm_path((const char *)a1, path);
    if (rc < 0) return rc;
    int fd = open_live(path, &m);
    if (fd < 0) return fd;
    lx_lock(&lock);
    rc = read_meta(fd, &m, 0);
    if (rc == 0 && m.creator != (int32_t)lx0(__NR_getpid)) rc = -EPERM;
    if (rc == 0) {
        int at = -1;
        for (int i = 0; i < GRANTS_MAX; i++) {
            if (m.granted[i] == (int32_t)a2) { at = i; break; }
            if (at < 0 && (!m.granted[i] || gone(m.granted[i]))) at = i;
        }
        if (at < 0) rc = -ENOSPC;
        else {
            m.granted[at] = (int32_t)a2;
            if (lx4(__NR_pwrite64, fd, &m, sizeof m, m.bytes) != (long)sizeof m) rc = -EIO;
        }
    }
    lx_unlock(&lock);
    lx1(__NR_close, fd);
    return rc;
}

// The `index`th live object, for QUERY_SHM: its size, or 0 past the last.
int64_t lx_shm_record(unsigned index, struct query_shm *out) {
    char dir[LX_PATH_MAX], path[LX_PATH_MAX];
    if (lx_runtime_dir(dir) < 0) return 0;
    long fd = lx3(__NR_open, dir, LX_O_RDONLY | LX_O_DIRECTORY | LX_O_CLOEXEC, 0);
    if (fd < 0) return 0;
    char buf[4096] __attribute__((aligned(8)));
    long n;
    int64_t got = 0;
    while (!got && (n = lx3(__NR_getdents64, fd, buf, sizeof buf)) > 0)
        for (long at = 0; at < n && !got; ) {
            const struct lx_dirent64 *e = (const struct lx_dirent64 *)(buf + at);
            at += e->reclen;
            struct meta m;
            if (!lx_starts(e->name, "shm.") || lx_cat(path, sizeof path, dir, "/", e->name) < 0) continue;
            int o = open_live(path, &m);
            if (o < 0) continue;
            lx1(__NR_close, o);
            if (index--) continue;
            lx_zero(out, sizeof *out);
            lx_cat(out->name, sizeof out->name, e->name + 4, 0, 0);
            out->bytes = m.bytes;
            out->refs = 1;
            out->creator_pid = m.creator;
            out->flags = (m.flags & SHM_PUBLIC ? QUERY_SHM_PUBLIC : 0) | (m.flags & SHM_USER ? QUERY_SHM_ACCOUNT : 0);
            out->serial = m.serial;
            out->uid = (uint32_t)lx0(__NR_getuid);
            got = (int64_t)sizeof *out;
        }
    lx1(__NR_close, fd);
    return got;
}
