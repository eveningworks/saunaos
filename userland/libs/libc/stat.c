// <sys/stat.h>: mkdir(), and stat()/lstat()/fstat() over SYS_STATX
// and SYS_FSTAT.
#include <sys/stat.h>
#include <fcntl.h>   // AT_FDCWD
#include "rt/sys.h"
#include "syscall_abi.h"   // SYS_STATX, SYS_UMASK
#include <errno.h>
#include <string.h>
#include <time.h>
#include "caltime.h"   // cal_rtc_to_epoch -- shared with the kernel
#include <unistd.h>     // access()
#include <utime.h>
#include <sys/time.h>  // utimes()

int mkdir(const char *path, mode_t mode) {
    // Read and discarded: a folder is made 0755 less the umask, whatever
    // is asked (the header says why the mode does not reach the kernel).
    (void)mode;
    // sys_mkdir() already returns 0 or -1 with sys_errno() set, which is
    // exactly POSIX's contract -- there is nothing to translate.
    return sys_mkdir(path);
}


// The block size reported to a caller sizing its I/O. Not asked of the
// filesystem: TFS3's block is 4096 and every other path here is a
// memory copy, so a constant is the truthful answer rather than a
// lookup that would always return the same number.
#define STAT_BLKSIZE 4096

static void fill(struct stat *st, const struct sys_stat *s) {
    memset(st, 0, sizeof *st);
    st->st_ino  = s->ino;
    st->st_size = (off_t)s->size;
    // **THE TYPE COMES FROM is_dir AND THE FLAGS, NOT FROM THE MODE.**
    // The kernel reports permission bits only; the type is a separate
    // fact, and folding them together is this boundary's job rather than
    // the filesystem's. A symlink cannot be distinguished here because
    // the path was already resolved through it (see lstat). A terminal
    // is a character device whether or not the kernel said CHR too.
    mode_t type = s->is_dir ? S_IFDIR
                : (s->flags & (SYS_STAT_CHR | SYS_STAT_TTY)) ? S_IFCHR : S_IFREG;
    st->st_mode = (mode_t)(s->mode & 07777) | type;
    st->st_nlink = s->nlink ? s->nlink : 1;
    st->st_mtim.tv_sec = (time_t)cal_rtc_to_epoch(&s->modified);
    st->st_mtim.tv_nsec = s->modified_ns < 1000000000u ? (long)s->modified_ns : 0;
    st->st_ctim.tv_sec = (time_t)cal_rtc_to_epoch(&s->created);
    st->st_atim = st->st_mtim;        // no access time is recorded
    st->st_blksize = STAT_BLKSIZE;
    // 512-byte units, as every Unix reports regardless of the real
    // block size. Rounded UP: a one-byte file occupies a block.
    st->st_blocks = (blkcnt_t)((s->size + 511) / 512);
}

// SYS_STATX, or a kernel from before it -- a GRUB fallback to kernel.old
// boots this libc -- which answers ENOSYS: then SYS_STAT/SYS_FSTAT, and
// root's ids, which is what every file was on that kernel.
//
// THROUGH sys_call(), as prctl.c says why: a program built before the
// runtime grew sys_statx (an SDK port -- ScummVM) could not load this
// libc otherwise.
static int statx_or_old(const char *path, int fd, struct sys_statx *sx) {
    int64_t r = sys_call(SYS_STATX, (uint64_t)(uintptr_t)path, (uint64_t)(int64_t)(path ? -1 : fd),
                         (uint64_t)(uintptr_t)sx);
    if (r == 0) return 0;
    if (r != -ENOSYS) { errno = (int)-r; return -1; }
    memset(sx, 0, sizeof *sx);
    return path ? sys_stat(path, &sx->st) : sys_fstat(fd, &sx->st);
}

int stat(const char *path, struct stat *st) {
    if (!path || !st) { errno = EINVAL; return -1; }
    struct sys_statx sx;
    if (statx_or_old(path, -1, &sx) < 0) return -1;   // errno set
    fill(st, &sx.st);
    st->st_dev = sx.dev;
    st->st_uid = sx.uid;
    st->st_gid = sx.gid;
    return 0;
}

// IDENTICAL TO stat(), deliberately -- see <sys/stat.h>. Path
// resolution here has no "do not follow the last link" mode, so a
// separate implementation would be the same code with a different name
// and a false promise.
int lstat(const char *path, struct stat *st) { return stat(path, st); }

int fstat(int fd, struct stat *st) {
    if (fd < 0 || !st) { errno = EINVAL; return -1; }
    struct sys_statx sx;
    if (statx_or_old(0, fd, &sx) < 0) return -1;
    struct sys_stat s = sx.st;
    fill(st, &s);
    st->st_dev = sx.dev;
    st->st_uid = sx.uid;
    st->st_gid = sx.gid;
    // A pipe and a socket are not regular files either, and saying so is
    // what stops a caller seeking on one because S_ISREG was true.
    if (!(s.flags & SYS_STAT_SEEKABLE) && S_ISREG(st->st_mode))
        st->st_mode = (mode_t)((st->st_mode & 07777) | S_IFIFO);
    return 0;
}

// The process's file-creation mask, the kernel's (SYS_UMASK).
// A kernel from before SYS_UMASK answers -ENOSYS: the mask is then only
// remembered, as it was before the kernel kept one.
mode_t umask(mode_t mask) {
    static mode_t kept = 022;
    long r = (long)sys_call(SYS_UMASK, (uint64_t)(mask & 0777), 0, 0);   // sys_call: prctl.c
    mode_t old = r < 0 ? kept : (mode_t)r;
    kept = mask & 0777;
    return old;
}

int chmod(const char *path, mode_t mode) {
    if (!path) { errno = EINVAL; return -1; }
    // The kernel masks the type bits off; masking here too means a
    // caller passing a whole st_mode back gets what it expects rather
    // than an error.
    return sys_chmod(path, (unsigned)(mode & 07777));
}

// <utime.h> says what is set and what has nowhere to go.
// `t` NULL: now.
static int set_mtime(const char *path, const long long *t) {
    if (t && *t < 0) { errno = EINVAL; return -1; }
    return sys_utime(path, t ? (unsigned long long)*t : SYS_UTIME_NOW);
}

int utime(const char *path, const struct utimbuf *times) {
    long long t = times ? (long long)times->modtime : 0;
    return set_mtime(path, times ? &t : NULL);
}

int utimes(const char *path, const struct timeval tv[2]) {
    if (!tv) return set_mtime(path, NULL);
    // [1] is the modification time, to the microsecond.
    if (tv[1].tv_sec < 0 || tv[1].tv_usec < 0 || tv[1].tv_usec >= 1000000) { errno = EINVAL; return -1; }
    return sys_utimens(path, (unsigned long long)tv[1].tv_sec, (unsigned)tv[1].tv_usec * 1000u);
}

// times[1] is the one there is somewhere to keep. -1 = nothing to do.
static int mtime_of(const struct timespec times[2], unsigned long long *sec, unsigned *nsec) {
    if (!times || times[1].tv_nsec == UTIME_NOW) { *sec = SYS_UTIME_NOW; *nsec = 0; return 0; }
    if (times[1].tv_nsec == UTIME_OMIT) return -1;
    if (times[1].tv_sec < 0 || times[1].tv_nsec < 0 || times[1].tv_nsec >= 1000000000l) {
        errno = EINVAL;
        return -2;
    }
    *sec = (unsigned long long)times[1].tv_sec;
    *nsec = (unsigned)times[1].tv_nsec;
    return 0;
}

int utimensat(int dirfd, const char *path, const struct timespec times[2], int flags) {
    if (!path || flags) { errno = EINVAL; return -1; }
    if (dirfd != AT_FDCWD && path[0] != '/') { errno = ENOTSUP; return -1; }
    unsigned long long sec;
    unsigned nsec;
    int m = mtime_of(times, &sec, &nsec);
    if (m == -2) return -1;
    if (m == -1) { struct stat st; return stat(path, &st); }   // OMIT: still a missing file is ENOENT
    return sys_utimens(path, sec, nsec);
}

int futimens(int fd, const struct timespec times[2]) {
    unsigned long long sec;
    unsigned nsec;
    int m = mtime_of(times, &sec, &nsec);
    if (m == -2) return -1;
    if (m == -1) { struct stat st; return fstat(fd, &st); }
    return sys_futimens(fd, sec, nsec);
}

int fchmod(int fd, mode_t mode) {
    return sys_fchmod(fd, (unsigned)(mode & 07777));
}
