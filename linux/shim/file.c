// Files, folders and descriptors.
#include "shim.h"
#include <linux/fcntl.h>
#include <linux/stat.h>
#include "caltime.h"

// --- what a file is ----------------------------------------------------------

static uint8_t dir_or_reg(uint16_t mode) {
    unsigned t = mode & S_IFMT;
    return t == S_IFDIR ? SYS_DT_DIR : t == S_IFCHR ? SYS_DT_CHR : SYS_DT_REG;
}

static void to_time(const struct statx_timestamp *ts, struct rtc_time *out) {
    cal_epoch_to_rtc(ts->tv_sec > 0 ? (uint64_t)ts->tv_sec : 0, out);
}

static void to_stat(const struct statx *h, struct sys_stat *out) {
    lx_zero(out, sizeof *out);
    out->is_dir = (h->stx_mode & S_IFMT) == S_IFDIR;
    out->size = out->is_dir ? 0 : h->stx_size;
    out->ino = h->stx_ino;
    out->flags = SYS_STAT_INODES | SYS_STAT_MODE | (out->is_dir ? 0 : SYS_STAT_SEEKABLE);
    if ((h->stx_mode & S_IFMT) == S_IFCHR) out->flags |= SYS_STAT_CHR;
    out->mode = (uint16_t)(h->stx_mode & 07777);
    out->nlink = h->stx_nlink > 0xFFFF ? 0xFFFF : (uint16_t)h->stx_nlink;
    to_time(&h->stx_mtime, &out->modified);
    out->modified_ns = h->stx_mtime.tv_nsec;
    if (h->stx_mask & STATX_BTIME) to_time(&h->stx_btime, &out->created);
    else out->created = out->modified;
}

static int host_stat(const char *path, struct statx *h) {
    char p[LX_PATH_MAX];
    int rc = lx_path(path, p);
    if (rc < 0) return rc;
    return (int)lx5(__NR_statx, AT_FDCWD, p, 0, STATX_BASIC_STATS | STATX_BTIME, h);
}

static int fd_stat(int fd, struct statx *h, struct sys_stat *out) {
    long rc = lx5(__NR_statx, fd, "", AT_EMPTY_PATH, STATX_BASIC_STATS | STATX_BTIME, h);
    if (rc < 0) return (int)rc;
    to_stat(h, out);
    unsigned type = h->stx_mode & S_IFMT;
    if (type != S_IFREG && type != S_IFDIR) {   // a pipe, a socket, a terminal: no size, no times
        uint32_t keep = out->flags & ~(uint32_t)SYS_STAT_SEEKABLE;
        uint16_t mode = out->mode;
        lx_zero(out, sizeof *out);
        out->flags = keep;
        out->mode = mode;
    }
    long fl = lx3(__NR_fcntl, fd, F_GETFL, 0);
    if (fl >= 0) {
        int acc = (int)(fl & LX_O_RDWR) ? 2 : (int)(fl & LX_O_WRONLY);
        if (acc != 1) out->flags |= SYS_STAT_READS;
        if (acc != 0) out->flags |= SYS_STAT_WRITES;
        if (fl & LX_O_NONBLOCK) out->flags |= SYS_STAT_NONBLOCK;
    }
    char termios[64];
    if (type == S_IFCHR && lx3(__NR_ioctl, fd, 0x5401 /* TCGETS */, termios) == 0) out->flags |= SYS_STAT_TTY;
    return 0;
}

LX_CALL(stat) {
    (void)a3;
    struct statx h;
    int rc = host_stat((const char *)a1, &h);
    if (rc < 0) return rc;
    to_stat(&h, (struct sys_stat *)a2);
    return 0;
}

LX_CALL(fstat) {
    (void)a3;
    struct statx h;
    return fd_stat((int)a1, &h, (struct sys_stat *)a2);
}

LX_CALL(statx) {
    struct statx h;
    struct sys_statx *out = (struct sys_statx *)a3;
    lx_zero(out, sizeof *out);
    int rc;
    if (a1) {
        rc = host_stat((const char *)a1, &h);
        if (rc == 0) to_stat(&h, &out->st);
    } else rc = fd_stat((int)a2, &h, &out->st);
    if (rc < 0) return rc;
    out->uid = h.stx_uid;
    out->gid = h.stx_gid;
    unsigned type = h.stx_mode & S_IFMT;
    if (a1 || type == S_IFREG || type == S_IFDIR)       // a pipe or a socket is on no disk
        out->dev = h.stx_dev_major << 20 | h.stx_dev_minor;
    return 0;
}

// --- descriptors --------------------------------------------------------------

LX_CALL(open) {
    (void)a3;
    char p[LX_PATH_MAX];
    int rc = lx_path((const char *)a1, p);
    if (rc < 0) return rc;
    unsigned f = (unsigned)a2;
    // CREAT, TRUNC and APPEND mean writing, whether or not WRITE is said.
    int fl = f & SYS_O_RDWR ? LX_O_RDWR
           : f & (SYS_O_WRITE | SYS_O_CREAT | SYS_O_TRUNC | SYS_O_APPEND) ? LX_O_WRONLY : LX_O_RDONLY;
    if (f & SYS_O_CREAT) fl |= LX_O_CREAT;
    if (f & SYS_O_EXCL) fl |= LX_O_EXCL;
    if (f & SYS_O_TRUNC) fl |= LX_O_TRUNC;
    if (f & SYS_O_APPEND) fl |= LX_O_APPEND;
    long fd = lx3(__NR_open, p, fl | LX_O_NOCTTY, 0666);
    if (fd < 0) return fd;
    if (fl == LX_O_RDONLY) {              // SaunaOS opens files, not folders
        struct statx h;
        if (lx5(__NR_statx, fd, "", AT_EMPTY_PATH, STATX_TYPE, &h) == 0 && (h.stx_mode & S_IFMT) == S_IFDIR) {
            lx1(__NR_close, fd);
            return -EISDIR;
        }
    }
    return fd;
}

LX_CALL(close) { (void)a2; (void)a3; return lx1(__NR_close, a1); }
LX_CALL(read)  { return lx3(__NR_read, a1, a2, a3); }
LX_CALL(write) { return lx3(__NR_write, a1, a2, a3); }
LX_CALL(lseek) { return a3 > SYS_SEEK_END ? -EINVAL : lx3(__NR_lseek, a1, a2, a3); }
LX_CALL(dup)   { (void)a2; (void)a3; return lx1(__NR_dup, a1); }
LX_CALL(dup2)  { (void)a3; return lx2(__NR_dup2, a1, a2); }
LX_CALL(dupfd) { (void)a3; return lx3(__NR_fcntl, a1, F_DUPFD, a2); }
LX_CALL(pipe)  { (void)a2; (void)a3; return lx1(__NR_pipe, a1); }
LX_CALL(sync) {     // the root's disk, not every one of the host's
    (void)a1; (void)a2; (void)a3;
    long fd = lx3(__NR_open, lx_root(), LX_O_RDONLY | LX_O_DIRECTORY | LX_O_CLOEXEC, 0);
    if (fd < 0) return fd;
    long rc = lx1(__NR_syncfs, fd);
    lx1(__NR_close, fd);
    return rc;
}

LX_CALL(fsync) { (void)a2; (void)a3; return lx1(__NR_fsync, a1); }

LX_CALL(fd_cloexec) {
    (void)a3;
    long was = lx3(__NR_fcntl, a1, F_GETFD, 0);
    if (was < 0 || (int64_t)a2 < 0) return was < 0 ? was : was & FD_CLOEXEC;
    long rc = lx3(__NR_fcntl, a1, F_SETFD, a2 ? FD_CLOEXEC : 0);
    return rc < 0 ? rc : was & FD_CLOEXEC;
}

LX_CALL(set_nonblock) {
    (void)a3;
    long fl = lx3(__NR_fcntl, a1, F_GETFL, 0);
    if (fl < 0) return fl;
    return lx3(__NR_fcntl, a1, F_SETFL, a2 ? fl | LX_O_NONBLOCK : fl & ~(long)LX_O_NONBLOCK);
}

struct lx_flock { short type, whence; long start, len; int pid; };

LX_CALL(fcntl_lock) {
    struct sys_flock *fl = (struct sys_flock *)a3;
    struct lx_flock h = { .type = fl->type, .whence = fl->whence, .start = fl->start, .len = fl->len };
    // Types 0..2 and whences 0..2 are the same numbers on both.
    int cmd = a2 == SYS_LK_GET ? F_GETLK : a2 == SYS_LK_SET ? F_SETLK : F_SETLKW;
    long rc = lx3(__NR_fcntl, a1, cmd, &h);
    if (rc < 0) return rc == -EACCES ? -EAGAIN : rc;
    if (a2 == SYS_LK_GET) {
        fl->type = h.type;
        fl->whence = h.whence;
        fl->start = h.start;
        fl->len = h.len;
        fl->pid = h.pid;
    }
    return 0;
}

// --- names ---------------------------------------------------------------------

LX_CALL(unlink) {   // a file, or an EMPTY folder: SaunaOS has one call for both
    (void)a2; (void)a3;
    char p[LX_PATH_MAX];
    int rc = lx_path((const char *)a1, p);
    if (rc < 0) return rc;
    long r = lx1(__NR_unlink, p);
    return r == -EISDIR ? lx1(__NR_rmdir, p) : r;
}

LX_CALL(mkdir) {
    (void)a2; (void)a3;
    char p[LX_PATH_MAX];
    int rc = lx_path((const char *)a1, p);
    return rc < 0 ? rc : lx2(__NR_mkdir, p, 0777);
}

static int64_t two_paths(uint64_t a, uint64_t b, char *pa, char *pb) {
    int rc = lx_path((const char *)a, pa);
    return rc < 0 ? rc : lx_path((const char *)b, pb);
}

LX_CALL(rename2) {
    char from[LX_PATH_MAX], to[LX_PATH_MAX];
    int64_t rc = two_paths(a1, a2, from, to);
    if (rc < 0) return rc;
    if (a3 & ~(uint64_t)RENAME2_REPLACE) return -EINVAL;
    if (a3 & RENAME2_REPLACE) return lx2(__NR_rename, from, to);
    size_t same = 0;
    while (from[same] && from[same] == to[same]) same++;
    if (from[same] == to[same]) return lx2(__NR_access, from, 0);   // onto itself: nothing to do
    rc = lx5(__NR_renameat2, AT_FDCWD, from, AT_FDCWD, to, 1 /* RENAME_NOREPLACE */);
    if (rc != -EINVAL) return rc;         // a filesystem without the flag: look first
    return lx2(__NR_access, to, 0) == 0 ? -EEXIST : lx2(__NR_rename, from, to);
}

LX_CALL(rename) { (void)a3; return lx_rename2(a1, a2, 0); }

LX_CALL(link) {
    (void)a3;
    char from[LX_PATH_MAX], to[LX_PATH_MAX];
    int64_t rc = two_paths(a1, a2, from, to);
    return rc < 0 ? rc : lx2(__NR_link, from, to);
}

LX_CALL(truncate) {
    (void)a3;
    char p[LX_PATH_MAX];
    int rc = lx_path((const char *)a1, p);
    return rc < 0 ? rc : lx2(__NR_truncate, p, a2);
}

LX_CALL(ftruncate) {
    (void)a3;
    long rc = lx2(__NR_ftruncate, a1, a2);
    if (rc != -EINVAL || (int64_t)a2 < 0) return rc;
    long fl = lx3(__NR_fcntl, a1, F_GETFL, 0);      // Linux's EINVAL for "open for reading only"
    return fl >= 0 && !(fl & (LX_O_WRONLY | LX_O_RDWR)) ? -EBADF : rc;
}

LX_CALL(chmod) {
    (void)a3;
    char p[LX_PATH_MAX];
    int rc = lx_path((const char *)a1, p);
    return rc < 0 ? rc : lx2(__NR_chmod, p, a2);
}

LX_CALL(fchmod) { (void)a3; return lx2(__NR_fchmod, a1, a2); }

LX_CALL(chown) {
    char p[LX_PATH_MAX];
    int rc = lx_path((const char *)a1, p);
    return rc < 0 ? rc : lx3(__NR_chown, p, (uint32_t)a2, (uint32_t)a3);   // KEEP is -1 on both
}

LX_CALL(fchown) { return lx3(__NR_fchown, a1, (uint32_t)a2, (uint32_t)a3); }
LX_CALL(umask)  { (void)a2; (void)a3; return lx1(__NR_umask, a1); }

static void times(uint64_t epoch, uint64_t nsec, int64_t ts[4]) {
    ts[0] = ts[2] = (int64_t)epoch;
    ts[1] = ts[3] = (int64_t)nsec;
    if (epoch == SYS_UTIME_NOW) ts[1] = ts[3] = (1l << 30) - 1;   // UTIME_NOW
}

LX_CALL(utimens) {
    char p[LX_PATH_MAX];
    int64_t ts[4];
    if (a3 > 999999999) return -EINVAL;
    int rc = lx_path((const char *)a1, p);
    times(a2, a3, ts);
    return rc < 0 ? rc : lx4(__NR_utimensat, AT_FDCWD, p, ts, 0);
}

LX_CALL(futimens) {
    int64_t ts[4];
    if (a3 > 999999999) return -EINVAL;
    times(a2, a3, ts);
    return lx4(__NR_utimensat, a1, 0, ts, 0);
}

LX_CALL(getcwd) {
    (void)a3;
    char host[LX_PATH_MAX];
    long n = lx2(__NR_getcwd, host, sizeof host);
    return n < 0 ? n : lx_unpath(host, (char *)a1, a2);
}

LX_CALL(chdir) {
    (void)a2; (void)a3;
    char p[LX_PATH_MAX];
    int rc = lx_path((const char *)a1, p);
    return rc < 0 ? rc : lx1(__NR_chdir, p);
}

// --- reading a folder ------------------------------------------------------------

static int is_dots(const char *n) { return n[0] == '.' && (!n[1] || (n[1] == '.' && !n[2])); }

// Calls `each` for every entry but "." and "..", which SaunaOS does not list.
static int64_t walk(const char *path, int (*each)(int dirfd, const struct lx_dirent64 *e, void *ctx), void *ctx) {
    char p[LX_PATH_MAX];
    int rc = lx_path(path, p);
    if (rc < 0) return rc;
    long fd = lx3(__NR_open, p, LX_O_RDONLY | LX_O_DIRECTORY | LX_O_CLOEXEC, 0);
    if (fd < 0) return fd;
    char buf[8192] __attribute__((aligned(8)));
    long n;
    int stop = 0;
    while (!stop && (n = lx3(__NR_getdents64, fd, buf, sizeof buf)) > 0)
        for (long at = 0; at < n && !stop; ) {
            const struct lx_dirent64 *e = (const struct lx_dirent64 *)(buf + at);
            at += e->reclen;
            if (!is_dots(e->name)) stop = each((int)fd, e, ctx);
        }
    lx1(__NR_close, fd);
    return stop ? 0 : n;
}

struct fill { struct getdents_request *req; uint32_t i, used; int full; };

static int fill_one(int dirfd, const struct lx_dirent64 *e, void *ctx) {
    struct fill *f = ctx;
    if (f->i++ < f->req->start) return 0;
    size_t nlen = lx_len(e->name) + 1;
    uint32_t rec = (uint32_t)((sizeof(struct sys_dirent64) + nlen + 7) & ~(size_t)7);
    if (f->used + rec > f->req->len) { f->full = 1; return 1; }
    struct sys_dirent64 *d = (struct sys_dirent64 *)(uintptr_t)(f->req->buf + f->used);
    lx_zero(d, rec);
    d->d_off = f->i;
    d->d_reclen = (uint16_t)rec;
    d->d_type = SYS_DT_REG;
    lx_copy(d->d_name, e->name, nlen);
    struct statx h;     // through a link, as SaunaOS's stat of the name will answer
    if (lx5(__NR_statx, dirfd, e->name, 0, STATX_BASIC_STATS, &h) == 0) {
        d->d_type = dir_or_reg(h.stx_mode);
        d->d_size = d->d_type == SYS_DT_DIR ? 0 : h.stx_size;
        to_time(&h.stx_mtime, &d->d_modified);
    }
    f->used += rec;
    return 0;
}

LX_CALL(getdents) {
    (void)a2; (void)a3;
    struct fill f = { .req = (struct getdents_request *)a1 };
    int64_t rc = walk((const char *)(uintptr_t)f.req->path, fill_one, &f);
    if (rc < 0) return rc;
    return f.used || !f.full ? (int64_t)f.used : -EINVAL;
}

// --- has it changed? ---------------------------------------------------------------
//
// SaunaOS counts changes; Linux has no such counter without a watch, so the
// answer is a hash of what a change moves: the path's own identity, size and
// times, and for a folder its children's. Callers only compare it with the
// last one, and the contract allows a needless move, never a missed one.

static uint64_t mix(uint64_t h, uint64_t v) { return (h ^ v) * 0x100000001B3ull; }

static uint64_t mix_stat(uint64_t g, const struct statx *h) {
    g = mix(mix(g, h->stx_ino), h->stx_size);
    g = mix(mix(g, (uint64_t)h->stx_ctime.tv_sec), h->stx_ctime.tv_nsec);
    return mix(mix(g, (uint64_t)h->stx_mtime.tv_sec), h->stx_mtime.tv_nsec);
}

static int mix_one(int dirfd, const struct lx_dirent64 *e, void *ctx) {
    struct statx h;
    uint64_t *g = ctx;
    // SUMMED, so the order a folder is read in cannot move the answer.
    if (lx5(__NR_statx, dirfd, e->name, AT_SYMLINK_NOFOLLOW, STATX_BASIC_STATS, &h) == 0)
        *g += mix_stat(0xCBF29CE484222325ull, &h);
    return 0;
}

LX_CALL(fs_generation_of) {
    (void)a2; (void)a3;
    struct statx h;
    int rc = host_stat((const char *)a1, &h);
    if (rc == -ENOENT || rc == -ENOTDIR) return 1;   // not there, which its creation moves
    if (rc < 0) return rc;
    uint64_t g = mix_stat(0xCBF29CE484222325ull, &h);
    if ((h.stx_mode & S_IFMT) == S_IFDIR) walk((const char *)a1, mix_one, &g);
    g &= 0x7FFFFFFFFFFFFFFFull;
    return g < 2 ? 2 : (int64_t)g;
}
