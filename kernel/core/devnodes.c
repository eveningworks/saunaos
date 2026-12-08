// The device table -- kernel/devnodes.h has the contract. The stateless
// kinds are Linux's drivers/char/mem.c and random.c in the small: random
// and urandom are one source here, as on Linux since 5.18 (krandom_bytes(),
// whose quality QUERY_RANDOM reports). The others open what their
// subsystem owns: a terminal, the watchdog, a descriptor already held.
#include "syscalls.h"
#include "syscall_abi.h"  // SYS_WRITE_MAX
#include "errno.h"
#include "vmm.h"
#include "krandom.h"
#include "string.h"
#include "fs.h"           // struct fs_stat_info
#include "devnodes.h"
#include "tty.h"          // tty_ctty_desc() -- /dev/tty
#include "vt.h"           // vt_open_desc() -- /dev/tty1../dev/ttyN
#include "fsdeps.h"     // /dev/fsdeps, with fsdeps=1
#include "watchdog.h"     // /dev/watchdog, when a device registered

#define CHUNK 256   // on the stack, as sys_do_getrandom()'s

// --- the stateless kinds ----------------------------------------------

// A read is capped at SYS_WRITE_MAX, as a write is, so a 1 GiB read of
// /dev/zero is many calls rather than one that holds the CPU.
static uint64_t capped(uint64_t len) { return len > SYS_WRITE_MAX ? SYS_WRITE_MAX : len; }

static int fill_read(struct syscall_ctx *c, uint64_t ubuf, uint64_t len, int random) {
    len = capped(len);
    if (len && !vmm_validate_user_range(c->pml4, ubuf, len)) {
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
        return 0;
    }
    unsigned char chunk[CHUNK];
    if (!random) k_memset(chunk, 0, sizeof chunk);
    for (uint64_t done = 0; done < len;) {
        uint64_t n = len - done > CHUNK ? CHUNK : len - done;
        if (random) krandom_bytes(chunk, (size_t)n);
        if (!vmm_copy_to_user(c->pml4, ubuf + done, chunk, n)) {
            c->regs[14] = (uint64_t)(int64_t)-EFAULT;
            return 0;
        }
        done += n;
    }
    c->regs[14] = len;
    return 0;
}

static int null_read(struct syscall_ctx *c, struct open_file *f, uint64_t ubuf, uint64_t len) {
    (void)f; (void)ubuf; (void)len;
    c->regs[14] = 0;   // end of file, always
    return 0;
}

static int zero_read(struct syscall_ctx *c, struct open_file *f, uint64_t ubuf, uint64_t len) {
    (void)f;
    return fill_read(c, ubuf, len, 0);
}

static int random_read(struct syscall_ctx *c, struct open_file *f, uint64_t ubuf, uint64_t len) {
    (void)f;
    return fill_read(c, ubuf, len, 1);
}

// Every write is taken whole and dropped -- random's included, which on
// Linux mixes the bytes in without crediting them; here they are ignored.
static int sink_write(struct syscall_ctx *c, struct open_file *f, uint64_t ubuf, uint64_t len) {
    (void)f; (void)ubuf;
    c->regs[14] = len;
    return 0;
}

// /dev/full: a device with no room, for testing what a program does
// when a write fails.
static int full_write(struct syscall_ctx *c, struct open_file *f, uint64_t ubuf, uint64_t len) {
    (void)f; (void)ubuf; (void)len;
    c->regs[14] = (uint64_t)(int64_t)-ENOSPC;
    return 0;
}

static int64_t dev_seek(struct open_file *f, int64_t off, uint64_t whence) {
    (void)f; (void)off; (void)whence;
    return 0;   // Linux's null/zero answer 0 to any seek
}

#define STATELESS(n, r, w) { .name = n, .read = r, .write = w, .seek = dev_seek, \
                             .flags = FD_OPS_CHARDEV }
static const struct fd_ops null_fd_ops   = STATELESS("null",   null_read,   sink_write);
static const struct fd_ops zero_fd_ops   = STATELESS("zero",   zero_read,   sink_write);
static const struct fd_ops full_fd_ops   = STATELESS("full",   zero_read,   full_write);
static const struct fd_ops random_fd_ops = STATELESS("random", random_read, sink_write);

// --- how each row opens -----------------------------------------------

static int open_plain(const struct devnode *d, uint64_t pml4, enum fd_mode mode) {
    (void)pml4; (void)mode;
    int di = fd_desc_alloc(d->ops, -1);
    return di >= 0 ? di : -ENFILE;
}

static int open_vt(const struct devnode *d, uint64_t pml4, enum fd_mode mode) {
    (void)pml4; (void)mode;
    return vt_open_desc(d->arg);
}

static int open_ctty(const struct devnode *d, uint64_t pml4, enum fd_mode mode) {
    (void)d; (void)pml4; (void)mode;
    return tty_ctty_desc();
}

static int open_watchdog(const struct devnode *d, uint64_t pml4, enum fd_mode mode) {
    (void)d; (void)pml4; (void)mode;
    return watchdog_open_desc();
}

// The SAME description as the caller's fd `arg`, as FreeBSD's fdescfs
// opens one -- a shared offset, not Linux's reopen of the file.
static int open_std(const struct devnode *d, uint64_t pml4, enum fd_mode mode) {
    return fd_desc_share(pml4, d->arg, mode);
}

#define PLAIN(n, m, o, fl) { .name = n, .mode = m, .flags = fl, .open = open_plain, .ops = o }
#define VT(n, i)           { .name = n, .mode = 0600, .open = open_vt, .arg = i }
#define STD(n, i)          { .name = n, .mode = 0666, .flags = DEVNODE_UNVEILED, \
                             .open = open_std, .arg = i }

// /dev's listing, in this order. tty1 is the console's VT; the others
// exist once shown (vt_open_desc() answers ENXIO until then), but are
// listed always, as Linux lists tty1..tty63.
static const struct devnode g_nodes[] = {
    PLAIN("console", 0600, &console_fd_ops, 0),
    { .name = "fsdeps", .mode = 0444, .present = fsdeps_on, .open = fsdeps_open },
    PLAIN("full",    0666, &full_fd_ops,    0),
    PLAIN("null",    0666, &null_fd_ops,    DEVNODE_UNVEILED),
    PLAIN("random",  0666, &random_fd_ops,  0),
    STD("stderr", 2),
    STD("stdin",  0),
    STD("stdout", 1),
    { .name = "tty", .mode = 0666, .flags = DEVNODE_UNVEILED, .open = open_ctty },
    VT("tty1", 1), VT("tty2", 2), VT("tty3", 3), VT("tty4", 4),
    PLAIN("urandom", 0666, &random_fd_ops,  0),
    { .name = "watchdog", .mode = 0600, .present = watchdog_present,
      .open = open_watchdog, .unopened = watchdog_open_failed },
    PLAIN("zero",    0666, &zero_fd_ops,    0),
};
_Static_assert(VGA_VC_COUNT == 4, "one VT row per virtual terminal");
#define NODES ((int)(sizeof g_nodes / sizeof g_nodes[0]))

// --- the contract -----------------------------------------------------

const struct devnode *devnode_at(int i) { return i >= 0 && i < NODES ? &g_nodes[i] : 0; }

int devnode_present(const struct devnode *d) { return !d->present || d->present(); }

const struct devnode *devnode_find(const char *path) {
    if (k_strncmp(path, "/dev/", 5) != 0) return 0;
    for (int i = 0; i < NODES; i++)
        if (!k_strcmp(path + 5, g_nodes[i].name) && devnode_present(&g_nodes[i]))
            return &g_nodes[i];
    return 0;
}

void devnode_stat(const struct devnode *d, struct fs_stat_info *out) {
    k_memset(out, 0, sizeof *out);
    out->ino = (uint64_t)(d - g_nodes) + 2;
    out->mode = d->mode;
    out->nlink = 1;
}

int devnode_open(const struct devnode *d, uint64_t pml4, enum fd_mode mode) {
    int di = d->open(d, pml4, mode);
    if (di < 0) return di;
    int fd = fd_install(pml4, di);
    if (fd >= 0) return fd;
    if (d->unopened) d->unopened();
    fd_desc_unref(di);
    return -EMFILE;
}
