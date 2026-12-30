#ifndef ULIB_SYS_STAT_H
#define ULIB_SYS_STAT_H

// Directory creation, and the permission bits that come with the
// signature.
//
// **stat() IS HERE NOW, and this header used to explain at length why it
// could not be.** The old argument was that `struct stat` is the union
// of everything a filesystem might report, TFS3 has almost none of it,
// and a struct of invented zeroes lets ported code compile and then take
// wrong branches on `st_mode`.
//
// The objection was right about ZEROES and wrong about invention. Most
// of this struct is not invented: TFS3 carries the type, the link count,
// the size, and both timestamps, and it grew real permission bits at
// inode offset 92, and owners at 100 and 104 (users stage C). A volume
// with no owners -- FAT, exFAT, ISO, a share -- reports its mount's, as
// Linux's own FAT and NTFS drivers synthesise uid/gid/mode from mount
// options: a consistent documented value is usable and a zero is not.
//
// What is NOT here: `st_blocks`, `st_blksize`, `st_rdev` and the
// nanosecond timestamp fields. Nothing in this system can answer them
// and no caller has asked.

#include <sys/types.h>
#include <time.h> // struct timespec, in struct stat below
#ifdef __cplusplus
extern "C" {
#endif

// **THE MODE IS ACCEPTED AND IGNORED, and that is not the same as being
// dishonoured.** There are no permission bits on this filesystem at all,
// so 0755 does not fail to be applied -- there is nothing for it to
// mean. That is why this does not follow CLAUDE.md's usual rule of
// REFUSING what it cannot honour (<termios.h>'s VMIN/VTIME are
// undefined on purpose): those refuse
// because obeying halfway would change behaviour a caller depends on.
// Here the caller depends on a directory existing, and it does.
//
// Returns 0, or -1 with errno set -- EEXIST if the name is taken,
// ENOENT if a parent directory is missing. Creates ONE level, as POSIX
// says: `mkdir("/a/b/c")` fails with ENOENT if `/a/b` does not exist.
int mkdir(const char *path, mode_t mode);

// THE KERNEL'S, per process and inherited (SYS_UMASK), 022 to start. A
// new file or folder is the filesystem's default for its type, 0755
// (kernel/fs/tfs3_internal.h's T3_MODE_DEFAULT), with the mask taken off:
// the mode open() and mkdir() are given does not reach the kernel yet,
// because the tools that write programs (a shell's `>`, the updater)
// never chmod what they write (docs/roadmap/roadmap.md, Multi-user & file
// permissions).
//
// Returns the PREVIOUS mask, as POSIX says.
mode_t umask(mode_t mask);

// Change `path`'s permission bits. Returns 0, or -1 with errno --
// ENOENT, or ENOTSUP on a filesystem whose format has nowhere to keep
// them (ramfs, FAT32; ask stat's SYS_STAT_MODE flag if you want to know
// first).
//
// **THE TYPE BITS ARE IGNORED**, as POSIX requires: chmod changes
// permissions, and one that could turn a file into a directory would be
// a corruption primitive rather than a convenience.
int chmod(const char *path, mode_t mode);

// The same on the file `fd` is open on -- the path it was opened by,
// which a description keeps (SYS_FCHMOD). EBADF for a descriptor that
// is not a file.
int fchmod(int fd, mode_t mode);

// The mode bits themselves, so that a caller writing 0755 in symbols
// compiles. Standard octal values; nothing here reads them.

// The type bits of st_mode, in the usual octal. Values are Unix's, so
// code that masks with 0170000 by hand rather than using S_ISDIR still
// works.
#define S_IFMT   0170000
#define S_IFREG  0100000
#define S_IFDIR  0040000
#define S_IFLNK  0120000
#define S_IFCHR  0020000
#define S_IFBLK  0060000
#define S_IFIFO  0010000
#define S_IFSOCK 0140000

#define S_ISREG(m)  (((m) & S_IFMT) == S_IFREG)
#define S_ISDIR(m)  (((m) & S_IFMT) == S_IFDIR)
#define S_ISLNK(m)  (((m) & S_IFMT) == S_IFLNK)
// **S_ISCHR is true for a device under /dev and a terminal; the other
// three are ALWAYS FALSE by path** -- there are no block devices, no FIFOs
// on the filesystem and no Unix-domain sockets. fstat() of a pipe or a
// socket says S_IFIFO. They exist so that ported code branching on them
// compiles and takes the branch that is true here.
#define S_ISCHR(m)  (((m) & S_IFMT) == S_IFCHR)
#define S_ISBLK(m)  (((m) & S_IFMT) == S_IFBLK)
#define S_ISFIFO(m) (((m) & S_IFMT) == S_IFIFO)
#define S_ISSOCK(m) (((m) & S_IFMT) == S_IFSOCK)

#define S_ISUID 04000
#define S_ISGID 02000
#define S_ISVTX 01000

struct stat {
    dev_t     st_dev;      // which mounted disk; with st_ino it names one file. 0 on a kernel before 0.7.1
    ino_t     st_ino;      // the filesystem's own, where it has them
    mode_t    st_mode;     // type bits | permission bits
    nlink_t   st_nlink;
    uid_t     st_uid;      // the owner (SYS_STATX); the mount's on FAT
    gid_t     st_gid;      // and its group
    dev_t     st_rdev;     // always 0 -- there are no device nodes
    off_t     st_size;
    // **st_atim IS st_mtim.** Nothing records an access time, and
    // reporting a made-up one would be the invented zero this header
    // spent years refusing. Linux's `noatime` produces the same shape on
    // purpose and nobody notices.
    //
    // TIMESPECS, POSIX.1-2008's shape and Linux's, with the old names as
    // macros below: st_mtim.tv_nsec is what GNU make's configure looks
    // for, and with it make orders two edits within one second. 0 on a
    // filesystem that keeps whole seconds (FAT32, exFAT).
    struct timespec st_atim;
    struct timespec st_mtim;
    struct timespec st_ctim;   // TFS3's `created`, which is what it stores; whole seconds
    blksize_t st_blksize;  // the filesystem's block size
    blkcnt_t  st_blocks;   // 512-byte units, derived from st_size
};
#define st_atime st_atim.tv_sec
#define st_mtime st_mtim.tv_sec
#define st_ctime st_ctim.tv_sec

// utimensat()/futimens()'s tv_nsec values that are not a time: "now",
// and "leave this one" -- Linux's numbers.
#define UTIME_NOW  ((1l << 30) - 1l)
#define UTIME_OMIT ((1l << 30) - 2l)

// Set a file's times to the nanosecond: times[0] is the access time
// (accepted, and with nowhere to go -- st_atim is st_mtim), times[1] the
// modification time; NULL is now for both. `dirfd` is AT_FDCWD, or any
// descriptor with an absolute path (a relative one against another
// directory is ENOTSUP: there is no openat() family). `flags` must be 0.
// 0, or -1 with errno; ENOTSUP from a filesystem that cannot be told a
// time (a disc, a network share). FAT32 keeps it to two seconds, exFAT to one.
int utimensat(int dirfd, const char *path, const struct timespec times[2], int flags);
int futimens(int fd, const struct timespec times[2]);

// Fill *st for `path`, or for an open descriptor. Returns 0, or -1 with
// errno -- ENOENT for a path that does not exist, EBADF for a bad fd.
//
// **lstat() IS stat(), and says so rather than pretending.** It differs
// only for a symlink, and this system's path resolution has no way to
// ask for the link rather than its target (api/fs.h). A separate name
// that behaved identically without saying so would be the more
// dangerous of the two options.
int stat(const char *path, struct stat *st);
int lstat(const char *path, struct stat *st);
int fstat(int fd, struct stat *st);

#define S_IRWXU 0700
#define S_IRUSR 0400
#define S_IWUSR 0200
#define S_IXUSR 0100
#define S_IRWXG 0070
#define S_IRGRP 0040
#define S_IWGRP 0020
#define S_IXGRP 0010
#define S_IRWXO 0007
#define S_IROTH 0004
#define S_IWOTH 0002
#define S_IXOTH 0001

#ifdef __cplusplus
}
#endif

#endif
