// The path-keyed filesystem syscalls: open, unlink, listdir, mkdir,
// rename, truncate, stat, link, the filesystem's change counter, the
// disk flush -- and the CURRENT DIRECTORY every one of them resolves
// against (see resolve_user_path() near the bottom).
//
// The fd TABLE is not here -- it belongs to the process, not to the
// filesystem, and sockets and pipes share it (kernel/proc/syscall_fd.c).
// What is here is everything that takes a path.
#include "fsdeps.h"    // resolve_user_path() adds each path to the input list (fsdeps=1)
#include "pmon.h"      // resolve_user_path() names the path to the monitor ring
#include "syscalls.h"
#include "syscall_abi.h"
#include "errno.h"
#include "klog.h"
#include "vmm.h"
#include "fs.h"
#include "mount.h"
#include "fs_defer.h" // what an open file writes is settled at its close
#include "caltime.h"
#include "string.h"
#include "tz.h"
#include "fswatch.h"  // SYS_FS_WATCH
#include "win_role.h" // ...which only the compositor may call
#include "kpath.h"    // k_path_resolve() -- one resolution rule, kernel-side
#include "kpath_buf.h" // a path is 4096 now and may not be a kernel local
#include "scheduler.h" // struct sched_cwd -- the per-process current directory
#include "ata.h"       // the ATA write-back cache SYS_SYNC writes back
#include "kfmt.h"      // klog_printf
#include "sandbox.h"   // every path asks the unveil list (resolve_user_path)
#include "sandbox_abi.h"
#include "fsperm.h"      // ...and then the file's owner and mode
#include "devnodes.h"    // /dev/null and friends, found by name
#include "bkl.h"         // a lock-free write's fswatch note takes it
#include <stddef.h>

// SYS_LISTDIR's per-call state, handed to fs_list() as its context and
// back to listdir_collect() per entry. It was file-scope globals, on the
// grounds that "syscalls in this kernel are never reentrant or
// concurrent" -- untrue since a disk wait sleeps: the walk drops the
// mount lock for a data read, another process's SYS_LISTDIR ran in the
// gap and re-armed every global, and one listing's entries were copied
// into the other's buffer (init read the desktop's app list as
// /etc/services.d, 1 boot in 10). Linux's dir_context, for that reason.
struct listdir_ctx {
    uint64_t out;    // a USER address -- typed so it cannot be dereferenced
    uint64_t pml4;
    uint32_t max, count;
    uint32_t start;  // SYS_LISTDIR_AT's offset
    uint32_t seen;   // entries the walk has passed, skipped or not
    const char *dir; // the directory, to build each entry's full path
    char *full;      // kpath scratch for that path, one per call
};

// "<dir>/<name>"'s modification time, through `full` (kpath scratch):
// zeroed when it cannot be read, so a bug shows as 0000-00-00 rather
// than stale bytes. Both listings report it.
static void entry_modified(const char *dir, const char *name, char *full, struct rtc_time *out) {
    size_t dl = k_strlen(dir);
    k_strlcpy(full, dir, FS_PATH_MAX);
    if (dl > 1 && dl + 1 < FS_PATH_MAX) { full[dl] = '/'; full[dl + 1] = '\0'; dl++; }
    size_t nl = k_strlen(name);
    if (dl + nl < FS_PATH_MAX) k_strlcpy(full + dl, name, FS_PATH_MAX - dl);
    struct fs_stat_info st;
    // The dirent ABI keeps struct rtc_time; the epoch shape is
    // kernel-internal, converted here at the boundary.
    if (dl + nl < FS_PATH_MAX && fs_stat(full, &st)) cal_epoch_to_rtc(st.modified, out);
    else k_memset(out, 0, sizeof *out);
}

static void listdir_collect(void *vctx, const char *name, uint32_t size, int is_dir) {
    struct listdir_ctx *x = vctx;
    // SKIP the first `start` entries -- SYS_LISTDIR_AT's offset, applied
    // here because fs_list() has no cursor and walking to it is what a
    // backend does anyway.
    if (x->seen++ < x->start) return;
    if (x->count >= x->max) return;
    struct sys_dirent entry;
    k_memset(&entry, 0, sizeof entry);   // copied out whole: a name's tail, the rtc pad
    struct sys_dirent *e = &entry;
    k_strlcpy(e->name, name, sizeof e->name);
    e->size = size;
    e->is_dir = (uint32_t)is_dir;

    entry_modified(x->dir, name, x->full, &e->modified);

    // The range was validated before fs_list() started, so this cannot
    // fail -- and if it did, dropping the entry beats writing half one.
    if (!vmm_copy_to_user(x->pml4, x->out + (uint64_t)x->count * sizeof entry,
                           &entry, sizeof entry)) {
        return;
    }
    x->count++;
}

// Resolve the PARENT as its own step before creating anything: Linux's
// path_parentat() shape, where ENOENT/ENOTDIR come from the walk and
// ENOSPC from the create. fs.h reports one 0 for all three, so a caller
// that skips this can only guess -- and open() discarded even the 0.
static int parent_dir_err(const char *path) {
    char *parent = kpath_get();
    if (!parent) return -ENOMEM;
    // Sequential rather than an `else if` chain: check_dispatch.py
    // groups those by brace depth, so three here would join sys_open's
    // flag chain below into one 22-branch run.
    int rc = 0;
    if (!k_path_dirname(path, parent, FS_PATH_MAX)) rc = -ENAMETOOLONG;
    if (!rc && !fs_exists(parent))                  rc = -ENOENT;
    if (!rc && !fs_is_dir(parent))                  rc = -ENOTDIR;
    kpath_put(parent);
    return rc;
}

enum fd_mode fs_open_access(uint32_t flags, unsigned *unveil) {
    enum fd_mode m = (flags & SYS_O_RDWR) ? FD_MODE_RDWR
                   : (flags & (SYS_O_WRITE | SYS_O_TRUNC | SYS_O_APPEND)) ? FD_MODE_WRITE
                   : FD_MODE_READ;
    unsigned need = (fd_mode_reads(m) ? UNVEIL_R : 0) | (fd_mode_writes(m) ? UNVEIL_W : 0);
    if (flags & SYS_O_CREAT) need |= UNVEIL_C;
    *unveil = need;
    return m;
}

// A DEVICE (kernel/devnodes.h): the unveil list, unless the device
// reveals nothing, then its mode bits, as a file's open asks them. The
// row's RPATH promise still applies; WPATH and CPATH are for files.
static int64_t open_devnode(uint64_t pml4, const struct devnode *d, const char *path,
                            enum fd_mode mode, unsigned need) {
    int err = 0;
    if (!(d->flags & DEVNODE_UNVEILED) && sandbox_active()) err = sandbox_path(path, need);
    if (!err) {
        struct fs_stat_info st;
        devnode_stat(d, &st);
        err = fsperm_may_node(path, &st, (fd_mode_reads(mode) ? FSP_R : 0) |
                                         (fd_mode_writes(mode) ? FSP_W : 0));
    }
    return err ? err : devnode_open(d, pml4, mode);
}

int sys_open(struct syscall_ctx *c) {
    uint64_t pml4 = c->pml4;

    // Path length isn't known up front -- validate the max any
    // fs.c name can be (FS_PATH_MAX) rather than dereference an
    // unvalidated pointer to find out. A caller whose actual buffer
    // is shorter than that (but still followed by unmapped memory)
    // would get rejected here even if the real string is safely
    // NUL-terminated well before the end -- an acceptable tradeoff
    // for a path buffer this small.
    // THE SANDBOX'S SECOND BITS, by flag, as pledge's open reads them:
    // the row only promised RPATH.
    uint32_t oflags = (uint32_t)c->a1;
    unsigned need;
    enum fd_mode mode = fs_open_access(oflags, &need);

    char *name = kpath_get();
    if (!name) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int perr = resolve_user_path(pml4, c->a0, name, 0, FSP_ASK_NONE);   // unveil and mode below
    const struct devnode *dev = perr ? 0 : devnode_find(name);
    if (dev) {
        // It exists, as stat() says: O_EXCL cannot create it.
        int64_t r = (oflags & SYS_O_CREAT) && (oflags & SYS_O_EXCL) ? -EEXIST
                  : open_devnode(pml4, dev, name, mode, need);
        c->regs[14] = (uint64_t)r;
        kpath_put(name);
        return 0;
    }
    if (fd_mode_writes(mode) &&
        sandbox_require(PROMISE_WPATH, "open for writing", c->regs)) { kpath_put(name); return 0; }
    if ((oflags & SYS_O_CREAT) &&
        sandbox_require(PROMISE_CPATH, "open to create", c->regs)) { kpath_put(name); return 0; }
    if (!perr && need) perr = sandbox_path(name, need);
    if (perr) {
        klog_write(KLOG_ERR "syscall: open() rejected -- bad path\n");
        c->regs[14] = (uint64_t)(int64_t)perr;
    } else {

        uint32_t flags = (uint32_t)c->a1;
        // SYS_O_RDWR writes too: everything below that a write open does
        // -- create, truncate, settle at close -- a read-write one does.
        int want_write = fd_mode_writes(mode);
        int want_creat = (flags & SYS_O_CREAT) != 0;
        int want_trunc = (flags & SYS_O_TRUNC) != 0;
        int want_append = (flags & SYS_O_APPEND) != 0;

        // fs_exists(), NOT a whole-file fs_read() to see whether the
        // read succeeds. That probe cost a full read of the file on
        // every open -- and worse, it made open() REPORT -ENOENT for a
        // file too large for the staging buffer, since fs_read()
        // returns NULL for "cannot load this whole" exactly as it does
        // for "not there". A libc that opens real files walks into that
        // immediately.
        //
        // A directory is deliberately NOT "exists" here: opening one
        // used to fail as ENOENT (fs_read() refuses a directory), and
        // an fd naming a directory would be a thing SYS_READ and
        // SYS_FSTAT have no answer for.
        int exists = fs_exists(name) && !fs_is_dir(name);

        // **O_EXCL: EXISTS IS THE FAILURE.** Answered by the CREATE
        // below (fs_create_excl(), one backend call), because the whole
        // value of the flag is that no other process can create the file
        // between the test and the open -- fs_exists() here is only the
        // early answer, and on its own is the window that cannot build a
        // lock file.
        //
        // Refused WITHOUT O_CREAT rather than ignored: POSIX leaves the
        // combination undefined, and a caller who wrote it meant
        // something this cannot provide.
        if (flags & SYS_O_EXCL) {
            if (!want_creat) {
                klog_write(KLOG_ERR "syscall: open() rejected -- O_EXCL without O_CREAT\n");
                c->regs[14] = (uint64_t)(int64_t)-EINVAL;
                kpath_put(name);
                return 0;
            }
            if (exists) {
                c->regs[14] = (uint64_t)(int64_t)-EEXIST;
                kpath_put(name);
                return 0;
            }
        }

        // THE FILE'S OWNER AND MODE (kernel/fsperm.h): reading and
        // writing ask the file, creating asks its folder.
        {
            int prc = exists ? fsperm_may(name, (fd_mode_reads(mode) ? FSP_R : 0) |
                                                (want_write ? FSP_W : 0))
                    : (want_write && want_creat) ? fsperm_may_create(name) : 0;
            if (prc) {
                c->regs[14] = (uint64_t)(int64_t)prc;
                kpath_put(name);
                return 0;
            }
        }

        // ENOENT IS NOT LOGGED, unlike every rejection above it. Those
        // are misuse -- a bad path, O_EXCL without O_CREAT, a full fd
        // table; a missing file is the most ordinary outcome open() has,
        // and Linux says nothing about it either. Logging it put a
        // kernel line in the middle of any program that probes for a
        // config file, which broke the console-parsing tools once
        // already (userland/libs/libc/tz.c carries that scar) and costs the
        // klog ring hundreds of lines when a client walks /etc. `strace`
        // reports every syscall with its error, which is the tool for
        // this question.
        if (!exists && !(want_write && want_creat)) {
            c->regs[14] = (uint64_t)(int64_t)-ENOENT;
        } else {
            // A DESCRIPTION plus a descriptor naming it. Two steps
            // rather than one because dup2 can later point a second
            // descriptor at this same open file.
            // What a lock-free lseek touches is set BEFORE the install
            // publishes it to the process's other threads: the position is
            // the claim's zero, and the lock is named here, not after.
            int di = fd_desc_alloc(&file_fd_ops, -1);
            if (di >= 0) kmutex_name(&fd_desc_at(di)->file.pos_lock, "file position");
            int fd = di >= 0 ? fd_install(pml4, di) : -1;
            if (fd < 0) {
                if (di >= 0) fd_desc_unref(di);
                // EMFILE, NOT ENOENT -- these two being the same answer
                // is the concrete failure that motivated error codes at
                // all: /bin/tosh probes each PATH candidate with open()
                // and reads any failure as "not there", so a machine out
                // of descriptors reported "command not found".
                //
                // **AND THE TWO TABLES ARE TWO ERRORS.** `fd_desc_alloc`
                // failing means the SYSTEM's open-file descriptions are
                // gone (ENFILE); `fd_install` failing means this process
                // is out of descriptors (EMFILE). Reporting both as
                // EMFILE tells a caller its own table is full when it is
                // not, and a caller that believes it draws a false
                // conclusion from the next call succeeding -- which is
                // what /tests/errno_test did. sys_pipe() below already
                // separates them.
                int e = di < 0 ? -ENFILE : -EMFILE;
                klog_write(di < 0
                    ? "syscall: open() rejected -- no free open-file description\n"
                    : "syscall: open() rejected -- fd table full\n");
                c->regs[14] = (uint64_t)(int64_t)e;
            } else {
                // The descriptor is reserved BEFORE the file work and
                // put back if that work fails -- Linux's
                // get_unused_fd_flags()/put_unused_fd() order, so a
                // refusal here cannot leak the slot it took.
                int ferr = 0;
                const char *why = 0;
                if (want_write) {
                    int created = 0;
                    if (!exists) {
                        // CREATE FIRST, ASK WHY ONLY IF IT FAILED: every
                        // backend refuses a missing or non-directory
                        // parent, and working out which one is two more
                        // path walks -- a cost every create paid when the
                        // check came first.
                        int made = (flags & SYS_O_EXCL) ? fs_create_excl_deferred(name)
                                                        : fs_touch_deferred(name);
                        if (made > 0) {
                            created = 1;
                        } else if (made == -EEXIST) {
                            ferr = -EEXIST;   // created by someone else since
                        } else {
                            ferr = parent_dir_err(name);
                            if (ferr)
                                why = ferr == -ENOTDIR ? "a path component is not a directory"
                                    : ferr == -ENOENT  ? "no such directory to create it in"
                                                       : "the path is too long";
                            else if (fs_readonly(name)) {
                                ferr = -EROFS; why = "the filesystem is read-only";
                            } else {
                                ferr = -ENOSPC; why = "the record table is full";
                            }
                        }
                    }
                    // 0 = overwrite, not append. Discarding this left an
                    // fd over a file that still held its old contents. A
                    // file just created is empty already: truncating it
                    // again was one more path walk and one more commit.
                    if (!ferr && want_trunc && !created && !fs_write_deferred(name, "", 0)) {
                        ferr = fs_readonly(name) ? -EROFS : -EIO; why = "truncate refused";
                    }
                }
                if (ferr) {
                    if (want_write) fs_settle_path(name);   // a create that went before
                    fd_close(pml4, fd);
                    if (why) klog_printf(KLOG_ERR "syscall: open() rejected -- %s\n", why);
                    c->regs[14] = (uint64_t)(int64_t)ferr;
                    kpath_put(name);
                    return 0;
                }
                struct open_file *nf = fd_desc_at(di);
                k_strlcpy(nf->file.name, name, sizeof nf->file.name);
                nf->file.mode = mode;
                // Read-only fds ignore it, so it is not worth refusing
                // the combination -- but it is worth not SETTING it,
                // since SYS_FSTAT reports nothing about it and a stray
                // flag on a reader would be state nobody could see.
                nf->file.append = (uint8_t)(want_write && want_append);
                // LAST, and RELEASE: what a lock-free call reads first.
                __atomic_store_n(&nf->file.lockless, (uint8_t)fs_lockless_at(name), __ATOMIC_RELEASE);
                c->regs[14] = (uint64_t)fd;
            }
        }
    }
    kpath_put(name);
    return 0;
}

static void count_entry(void *ctx, const char *name, uint32_t size, int is_dir) {
    (void)name; (void)size; (void)is_dir;
    (*(int *)ctx)++;
}

static int dir_has_entries(const char *path) {
    if (!fs_is_dir(path)) return 0;
    int n = 0;
    fs_list(path, count_entry, &n);
    return n > 0;
}

int sys_unlink(struct syscall_ctx *c) {
    uint64_t pml4 = c->pml4;
    char *name = kpath_get();
    if (!name) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int err = resolve_user_path(pml4, c->a0, name, UNVEIL_C, FSP_ASK_DELETE);
    if (err) {
        // 0 success / -errno failure since the polarity flip -- the
        // last of the boolean-returning syscalls converted, with every
        // caller in the same commit (docs/design/errno-design.md).
        klog_write(KLOG_ERR "syscall: unlink() rejected -- invalid path pointer\n");
        c->regs[14] = (uint64_t)(int64_t)err;
    } else if (!fs_exists(name)) {
        klog_write("syscall: unlink() rejected -- no such file\n");
        c->regs[14] = (uint64_t)(int64_t)-ENOENT;
    } else if (!fs_delete_deferred(name)) {
        // Exists and still refused, and it does not say why:
        // asked here, on the failure path only, so a delete that works
        // pays for no directory walk.
        int e = fs_readonly(name) ? -EROFS : mount_backing_under(name, 0, 0) ? -EBUSY
                : dir_has_entries(name) ? -ENOTEMPTY : -EIO;
        if (e == -EIO) klog_write(KLOG_ERR "syscall: unlink() failed\n");
        c->regs[14] = (uint64_t)(int64_t)e;
    } else {
        c->regs[14] = 0;
    }
    kpath_put(name);
    return 0;
}

// SYS_LISTDIR and SYS_LISTDIR_AT are one function: the second is the
// first with an offset, and duplicating the validation, the timestamp
// lookup and the empty-vs-missing disambiguation would be two copies of
// the subtle half.
static int listdir_common(struct syscall_ctx *c, uint64_t path_ptr,
                          uint64_t out, uint32_t max, uint32_t start) {
    uint64_t pml4 = c->pml4;
    if (max > SYS_LISTDIR_MAX) max = SYS_LISTDIR_MAX;

    char *path = kpath_get();
    if (!path) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int perr = 0;
    if (!vmm_validate_user_range(pml4, out, (uint64_t)max * sizeof(struct sys_dirent)) ||
        (perr = resolve_user_path(pml4, path_ptr, path, UNVEIL_R, FSP_ASK_READ)) != 0) {
        // The path's own answer (ENOENT for "", ENAMETOOLONG, a sandbox
        // refusal) where there is one; EFAULT only for the buffer.
        if (!perr) klog_write(KLOG_ERR "syscall: listdir() rejected -- invalid pointer\n");
        c->regs[14] = (uint64_t)(int64_t)(perr ? perr : -EFAULT);
    } else {
        // The output array stays a USER address here, and
        // listdir_collect() copies each entry out individually --
        // fs_list() calls back per entry, so there is no single
        // moment when the whole array could be copied at once, and
        // SYS_LISTDIR_MAX of them is far too much to bounce through
        // an 8 KiB kernel stack. The range is validated up front so
        // each per-entry copy is a walk, not a second check.
        struct listdir_ctx x = { .out = out, .pml4 = pml4, .max = max,
                                 .start = start, .dir = path, .full = kpath_get() };
        if (!x.full) {
            kpath_put(path);
            c->regs[14] = (uint64_t)(int64_t)-ENOMEM;
            return 0;
        }
        fs_list(path, listdir_collect, &x);
        kpath_put(x.full);
        c->regs[14] = x.count;

        // AN EMPTY DIRECTORY AND A MISSING ONE BOTH LEAVE THE COUNT AT
        // ZERO, because fs_list() returns void and "does nothing" is its
        // documented behaviour for a path that is not a listable
        // directory (fs.h). So `ls /nope` printed an empty listing and
        // exited 0, which is the one thing a caller must not conclude.
        //
        // Disambiguated HERE rather than by giving fs_list() a return
        // value: every backend would have to grow one, and the VFS is
        // not where this matters -- a syscall is, because ring 3 is the
        // only caller that cannot look for itself. Same shape as
        // opendir(), which is where ENOENT/ENOTDIR come from.
        //
        // Only on the zero path, so an ordinary listing pays nothing:
        // the two probes are directory walks, and a non-empty result has
        // already proved the directory exists by producing its children.
        // ...but only for the FIRST page. A later page legitimately
        // comes back empty -- that is how a caller learns it has read
        // the whole directory -- and reporting ENOENT for it would turn
        // the end of a listing into a missing directory.
        if (x.count == 0 && start == 0) {
            if (!fs_exists(path))      c->regs[14] = (uint64_t)(int64_t)-ENOENT;
            else if (!fs_is_dir(path)) c->regs[14] = (uint64_t)(int64_t)-ENOTDIR;
        }
    }
    kpath_put(path);
    return 0;
}

int sys_listdir(struct syscall_ctx *c) {
    return listdir_common(c, c->a0, c->a1, (uint32_t)c->a2, 0);
}

// --- SYS_GETDENTS: variable-length records ---------------------------

struct getdents_ctx {
    uint64_t out, pml4;     // the USER buffer
    uint32_t len, used;     // its size, and the bytes written so far
    uint32_t start, seen;   // the entries to skip, and passed
    int full;               // a record did not fit: the walk takes no more
    int devices;            // the directory's files are devices (FS_CAP_DEVICES)
    const char *dir;
    char *path;             // kpath scratch for entry_modified()
};

static void getdents_collect(void *vctx, const char *name, uint32_t size, int is_dir) {
    struct getdents_ctx *x = vctx;
    if (x->seen++ < x->start || x->full) return;
    uint32_t nl = (uint32_t)k_strlen(name);
    uint32_t head = (uint32_t)offsetof(struct sys_dirent64, d_name);
    uint32_t reclen = (head + nl + 1 + 7) & ~7u;
    if (reclen > 0xFFFF || reclen > x->len - x->used) { x->full = 1; return; }

    struct sys_dirent64 h;
    k_memset(&h, 0, sizeof h);
    h.d_off = x->seen;              // the index just past this entry
    h.d_size = is_dir ? 0 : size;
    h.d_reclen = (uint16_t)reclen;
    h.d_type = is_dir ? SYS_DT_DIR : x->devices ? SYS_DT_CHR : SYS_DT_REG;
    entry_modified(x->dir, name, x->path, &h.d_modified);

    // Header, name, then NULs to the record's end: three copies into a
    // range validated before the walk began.
    static const char zeros[8];
    uint64_t at = x->out + x->used;
    if (!vmm_copy_to_user(x->pml4, at, &h, head) ||
        !vmm_copy_to_user(x->pml4, at + head, name, nl) ||
        !vmm_copy_to_user(x->pml4, at + head + nl, zeros, reclen - head - nl)) {
        x->full = 1;
        return;
    }
    x->used += reclen;
}

int sys_getdents(struct syscall_ctx *c) {
    struct getdents_request req;
    if (!vmm_copy_from_user(c->pml4, &req, c->a0, sizeof req)) {
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
        return 0;
    }
    char *path = kpath_get(), *scratch = kpath_get();
    int64_t rc;
    if (!path || !scratch) {
        rc = -ENOMEM;
    } else if (!vmm_validate_user_range(c->pml4, req.buf, req.len)) {
        rc = -EFAULT;
    } else if ((rc = resolve_user_path(c->pml4, req.path, path, UNVEIL_R, FSP_ASK_READ)) != 0) {
        // the path's own errno: opendir("") is ENOENT, which
        // std::filesystem::remove_all("") reads as "nothing to remove"
    } else {
        struct getdents_ctx x = { .out = req.buf, .pml4 = c->pml4, .len = req.len,
                                  .start = req.start, .dir = path, .path = scratch,
                                  .devices = fs_path_has(path, FS_CAP_DEVICES) };
        fs_list(path, getdents_collect, &x);
        rc = x.used;
        // Something was left and not even it fitted: Linux's EINVAL.
        if (x.used == 0 && x.full) rc = -EINVAL;
        // Empty and missing both leave nothing written (listdir_common()
        // says why); asked only for the first page.
        if (x.used == 0 && !x.full && req.start == 0) {
            if (!fs_exists(path))      rc = -ENOENT;
            else if (!fs_is_dir(path)) rc = -ENOTDIR;
        }
    }
    if (path) kpath_put(path);
    if (scratch) kpath_put(scratch);
    c->regs[14] = (uint64_t)rc;
    return 0;
}

int sys_listdir_at(struct syscall_ctx *c) {
    struct listdir_request req;
    if (!vmm_copy_from_user(c->pml4, &req, c->a0, sizeof req)) {
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
        return 0;
    }
    return listdir_common(c, req.path, req.entries, req.max, req.start);
}

int sys_fs_watch(struct syscall_ctx *c) {
    // The COMPOSITOR's: the event lands on the kernel's one event
    // queue, which is its (abi/syscall_abi.h).
    if (scheduler_current_tgid() != win_server_compositor_pid()) {
        c->regs[14] = (uint64_t)(int64_t)-EPERM;
        return 0;
    }
    char *path = kpath_get();
    if (!path) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int rc = resolve_user_path(c->pml4, c->a0, path, UNVEIL_R, FSP_ASK_SEARCH);
    if (!rc) rc = fswatch_add(scheduler_current_tgid(), path);
    kpath_put(path);
    c->regs[14] = (uint64_t)(int64_t)rc;
    return 0;
}

// THE LOCK-FREE ANSWER (an MPSAFE row): the poll every config cache
// makes, on any core at once. Only the common case -- an absolute path
// under LOCKLESS_PATH bytes (on the stack: the frame stays under 1 KiB) whose folders are all in the directory-attribute cache
// and searchable -- and nothing it reads needs the kernel lock: the
// string through the no-fault copy FIRST (no lock may come between its
// walk and its read, vmm.h), no cwd (a sibling's chdir writes it under
// the lock), creds set at spawn, the counters atomic. The dispatcher has
// already declined for strace, a monitor ring and a sandbox, which the
// locked resolve consults. Everything else declines, before any write.
#define LOCKLESS_PATH 192
static int generation_of_lockless(struct syscall_ctx *c) {
    char raw[LOCKLESS_PATH], out[LOCKLESS_PATH], scratch[KPATH_SCRATCH_FOR(LOCKLESS_PATH)];
    if (!vmm_copy_string_from_user_nofault(c->pml4, raw, c->a0, sizeof raw) || raw[0] != '/')
        return SYSCALL_DECLINE;
    struct kpath_scratch sc = { scratch, sizeof scratch };
    if (!k_path_resolve("/", raw, out, sizeof out, &sc) || !fsperm_may_search_cached(out))
        return SYSCALL_DECLINE;
    c->regs[14] = fs_generation_of(out);
    return 0;
}

int sys_fs_generation_of(struct syscall_ctx *c) {
    if (c->lockless) return generation_of_lockless(c);
    char *path = kpath_get();
    if (!path) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int rc = resolve_user_path(c->pml4, c->a0, path, UNVEIL_R, FSP_ASK_SEARCH);   // the VFS's own spelling
    c->regs[14] = rc ? (uint64_t)(int64_t)rc : fs_generation_of(path);
    kpath_put(path);
    return 0;
}

int sys_fs_generation(struct syscall_ctx *c) {
    // One integer, no user pointer to validate -- see
    // syscall_abi.h for why this is not a SYS_SYSINFO field.
    c->regs[14] = fs_generation();
    return 0;
}

// ---- the current directory -------------------------------------------
//
// The cwd itself lives in the scheduler (api/scheduler.h) beside the
// heap, for the same reason: a scheduler slot holds one and the kernel
// context holds a single one of the same type. What is here is the
// syscall half -- and resolve_user_path(), which EVERY path argument in
// this file goes through.

// Copies a path argument out of user memory and resolves it against the
// caller's cwd into `out` (FS_PATH_MAX). Returns 0, or the negative
// errno to hand back.
//
// EVERY path-taking syscall goes through this, including the three that
// predate the cwd. That is the point: a relative path used to be
// silently root-relative, so `cat notes.txt` meant a different file
// depending on whether the shell that typed it resolved first. An
// absolute path is unchanged by resolution, so nothing that already
// passed one behaves differently.
//
// **AND "EVERY" WAS ONLY EVER TRUE OF THIS FILE.** SYS_SPAWN and
// SYS_EXEC take a path too, in kernel/proc/proc_syscalls.c, and copied
// it raw -- so `./prog` from a shell whose cwd held it failed with
// ENOENT while the same program spawned fine by absolute path. What
// made that expensive rather than merely wrong is what a SHELL does
// with a failed exec: dash falls back to reading the file as a script,
// so running a binary printed `Syntax error: ")" unexpected` and an
// exit status of 2. It is not static any more, and the claim above is
// true again.
//
// **`need` IS THE SANDBOX'S QUESTION** (UNVEIL_*, kernel/sandbox.h): a
// path the caller's unveil list hides answers -ENOENT, or -EACCES when
// it is there without that right. A parameter rather than a separate
// call so no path-taking syscall can forget to ask; 0 asks nothing, for
// SYS_UNVEIL itself.
//
// **`ask` IS THE FILE PERMISSIONS' QUESTION** (kernel/fsperm.h), for the
// same reason and asked after the sandbox's: a path the sandbox hides is
// ENOENT before any mode bit is looked at.
int resolve_user_path(uint64_t pml4, uint64_t uaddr, char *out, unsigned need, enum fsp_ask ask) {
    // Three buffers, none of them a local: the raw copy, the scratch
    // k_path_resolve() joins into, and the caller's `out`. At
    // FS_PATH_MAX = 4096 that is 16 KiB, a whole kernel stack.
    char *raw = kpath_get();
    if (!raw) return -ENOMEM;
    struct kpath_scratch sc;
    if (!kpath_scratch_get(&sc)) { kpath_put(raw); return -ENOMEM; }

    int rc = 0;
    if (!vmm_copy_string_from_user(pml4, raw, uaddr, FS_PATH_MAX)) {
        rc = -EFAULT;
    } else if (!raw[0]) {
        // EMPTY IS NO FILE (POSIX, Linux's ENOENT), not the current
        // directory it would resolve to: remove("") tried the cwd.
        rc = -ENOENT;
    } else if (!k_path_resolve(scheduler_cwd(), raw, out, FS_PATH_MAX, &sc)) {
        // k_path_resolve() refuses rather than truncates -- a shortened
        // path names a different file, which is the failure mode worth
        // avoiding.
        rc = -ENAMETOOLONG;
    } else {
        if (pmon_any()) pmon_note_path(out);   // refused or not, the monitor names it
        fsdeps_note(out);                       // and so does the suite's input list
        if (need) rc = sandbox_path(out, need);
    }
    if (!rc && ask != FSP_ASK_NONE) rc = fsperm_ask(out, ask);
    kpath_scratch_put(&sc);
    kpath_put(raw);
    return rc;
}

int sys_chdir(struct syscall_ctx *c) {
    char *path = kpath_get();
    if (!path) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int err = resolve_user_path(c->pml4, c->a0, path, UNVEIL_R, FSP_ASK_EXEC);
    if (err) {
        klog_write(KLOG_ERR "syscall: chdir() rejected -- bad path\n");
        c->regs[14] = (uint64_t)(int64_t)err;
        kpath_put(path);
        return 0;
    }
    if (!fs_exists(path) && k_strcmp(path, "/") != 0) {
        // "/" has no entry of its own (fs.h), so it would fail an
        // existence test while being the one directory always present.
        klog_write("syscall: chdir() rejected -- no such directory\n");
        c->regs[14] = (uint64_t)(int64_t)-ENOENT;
    } else if (k_strcmp(path, "/") != 0 && !fs_is_dir(path)) {
        klog_write("syscall: chdir() rejected -- not a directory\n");
        c->regs[14] = (uint64_t)(int64_t)-ENOTDIR;
    } else {
        struct sched_cwd *cw = scheduler_current_cwd();
        if (cw) k_strlcpy(cw->path, path, sizeof cw->path);
        else scheduler_set_kernel_cwd(path);
        c->regs[14] = 0;
    }
    kpath_put(path);
    return 0;
}

int sys_getcwd(struct syscall_ctx *c) {
    const char *cwd = scheduler_cwd();
    size_t len = k_strlen(cwd);
    if (c->a1 <= len) {
        // -ERANGE, never a truncated path: half a path is a different
        // directory, not a shorter answer to the same question.
        c->regs[14] = (uint64_t)(int64_t)-ERANGE;
    } else if (!vmm_copy_to_user(c->pml4, c->a0, cwd, len + 1)) {
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
    } else {
        c->regs[14] = (uint64_t)len;
    }
    return 0;
}

// The five that are one fs.h call each. They share a shape: resolve,
// call, map "it returned 0" onto a reason. The reasons are guesses only
// where fs.h genuinely cannot say more -- fs_mkdir() reports one 0 for
// "exists", "no parent" and "the disk refused", so the ones this CAN
// distinguish are checked first (fs_exists(), then parent_dir_err())
// rather than collapsed into one code.
int sys_mkdir(struct syscall_ctx *c) {
    char *path = kpath_get();
    if (!path) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int err = resolve_user_path(c->pml4, c->a0, path, UNVEIL_C, FSP_ASK_CREATE);
    if (err) {
        klog_write(KLOG_ERR "syscall: mkdir() rejected -- bad path\n");
        c->regs[14] = (uint64_t)(int64_t)err;
    } else if (fs_exists(path)) {
        c->regs[14] = (uint64_t)(int64_t)-EEXIST;
    } else if ((err = parent_dir_err(path)) != 0) {
        klog_write(err == -ENOTDIR
                   ? "syscall: mkdir() rejected -- a path component is not a directory\n"
                   : "syscall: mkdir() rejected -- no such parent directory\n");
        c->regs[14] = (uint64_t)(int64_t)err;
    } else if (!fs_mkdir(path)) {
        int ro = fs_readonly(path);
        klog_write(ro ? KLOG_ERR "syscall: mkdir() failed -- the filesystem is read-only\n"
                      : KLOG_ERR "syscall: mkdir() failed -- the record table is full\n");
        c->regs[14] = (uint64_t)(int64_t)(ro ? -EROFS : -ENOSPC);
    } else {
        c->regs[14] = 0;
    }
    kpath_put(path);
    return 0;
}

// Whether `to` is inside the folder `from`, however either is spelled: the
// caller must hear EINVAL, since EIO is what `mv` copies instead for.
static int into_itself(const char *from, const char *to) {
    char *up = kpath_get();
    if (!up) return 0;   // the backend refuses it as well
    int inside = 0;
    for (size_t i = 1; to[i] && !inside; i++) {
        if (to[i] != '/') continue;
        k_strlcpy(up, to, i + 1);
        inside = fs_same_entry(from, up);
    }
    kpath_put(up);
    return inside;
}

// What a rename answers, once both paths are known to be good. Early
// returns rather than an else-if ladder: each refusal is independent.
static int64_t rename_errno(const char *from, const char *to, uint64_t flags) {
    if (!fs_exists(from)) return -ENOENT;
    if (flags & ~(uint64_t)RENAME2_REPLACE) return -EINVAL;
    if (!k_strcmp(from, to)) return 0;   // POSIX: the same file, nothing to do
    if (fs_is_dir(from) && into_itself(from, to)) return -EINVAL;
    int over_dir = 0;
    // `Foo` is there when `foo` is renamed to it on FAT: nothing in the way.
    if (fs_exists(to) && !fs_same_entry(from, to)) {
        if (!(flags & RENAME2_REPLACE)) return -EEXIST;
        int fdir = fs_is_dir(from), tdir = fs_is_dir(to);
        if (fdir != tdir) return tdir ? -EISDIR : -ENOTDIR;
        if (tdir) {
            if (dir_has_entries(to)) return -ENOTEMPTY;
            over_dir = 1;
        } else if (!fs_path_has(to, FS_CAP_REPLACE)) {
            return -ENOTSUP;
        }
    }
    if (mount_backing_under(from, 0, 0) || mount_backing_under(to, 0, 0)) return -EBUSY;
    // A directory over an EMPTY directory, as POSIX's rename() allows: the
    // empty one goes first. Not atomic as Linux's is -- a failure between
    // the two leaves `from` whole and only the empty directory gone.
    if (over_dir && !fs_delete(to)) return fs_readonly(to) ? -EROFS : -EIO;
    int ok = (flags & RENAME2_REPLACE) && !over_dir ? fs_rename_replace(from, to)
                                                    : fs_rename(from, to);
    if (!ok) {
        // Includes the one case a v1 TFS3 journal genuinely cannot do
        // (a cross-parent directory move needs five credits) -- see
        // fs.h. -EIO rather than a guess at which of several it was.
        klog_write(KLOG_ERR "syscall: rename() failed\n");
        return fs_readonly(from) ? -EROFS : -EIO;
    }
    return 0;
}

// SYS_RENAME refuses an existing destination; SYS_RENAME2 may ask to
// replace it (fs.h's fs_rename_replace()). One body, as listdir's pair.
static int rename_common(struct syscall_ctx *c, uint64_t flags) {
    char *from = kpath_get();
    if (!from) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    char *to = kpath_get();
    if (!to) { kpath_put(from); c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int err = resolve_user_path(c->pml4, c->a0, from, UNVEIL_C, FSP_ASK_DELETE);
    if (!err) err = resolve_user_path(c->pml4, c->a1, to, UNVEIL_C, FSP_ASK_CREATE);
    // Replacing a file there is removing it: the sticky bit's question.
    if (!err && fs_exists(to)) err = fsperm_ask(to, FSP_ASK_DELETE);
    if (err) {
        klog_write(KLOG_ERR "syscall: rename() rejected -- bad path\n");
        c->regs[14] = (uint64_t)(int64_t)err;
    } else {
        c->regs[14] = (uint64_t)rename_errno(from, to, flags);
    }
    kpath_put(from); kpath_put(to);
    return 0;
}

int sys_rename(struct syscall_ctx *c) {
    return rename_common(c, 0);
}

int sys_rename2(struct syscall_ctx *c) {
    return rename_common(c, c->a2);
}

int sys_truncate(struct syscall_ctx *c) {
    char *path = kpath_get();
    if (!path) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int err = resolve_user_path(c->pml4, c->a0, path, UNVEIL_W, FSP_ASK_WRITE);
    if (err) {
        klog_write(KLOG_ERR "syscall: truncate() rejected -- bad path\n");
        c->regs[14] = (uint64_t)(int64_t)err;
    } else if (!fs_exists(path)) {
        c->regs[14] = (uint64_t)(int64_t)-ENOENT;
    } else if (fs_is_dir(path)) {
        c->regs[14] = (uint64_t)(int64_t)-EISDIR;
    } else if (!fs_truncate(path, c->a1)) {
        klog_write(KLOG_ERR "syscall: truncate() failed\n");
        c->regs[14] = (uint64_t)(int64_t)(fs_readonly(path) ? -EROFS : -EIO);
    } else {
        c->regs[14] = 0;
    }
    kpath_put(path);
    return 0;
}

// The descriptor's own path, and only a writer's: what the open already
// allowed is what this may do, so it asks no promise beyond stdio --
// pledge's ftruncate rule.
static int sys_ftruncate_held(struct syscall_ctx *c, struct open_file *f);

int sys_ftruncate(struct syscall_ctx *c) {
    int di;
    int parked = sys_ftruncate_held(c, fd_get_held(c->pml4, (int)c->a0, &di));
    fd_put(di);   // held across the call: it waits on the volume
    return parked;
}

static int sys_ftruncate_held(struct syscall_ctx *c, struct open_file *f) {
    if (!f || f->ops != &file_fd_ops || !fd_mode_writes(f->file.mode)) {
        c->regs[14] = (uint64_t)(int64_t)-EBADF;
        return 0;
    }
    if (!fs_truncate(f->file.name, c->a1)) {
        klog_write(KLOG_ERR "syscall: ftruncate() failed\n");
        c->regs[14] = (uint64_t)(int64_t)(fs_readonly(f->file.name) ? -EROFS : -EIO);
        return 0;
    }
    c->regs[14] = 0;
    return 0;
}

// What SYS_STAT and SYS_STATX answer for a resolved path: 0 and *res,
// or -ENOENT. The owner goes beside it, not in it -- struct sys_stat is
// 48 bytes for good (the assert below).
static int stat_fill(const char *path, struct sys_stat *res, uint32_t *uid, uint32_t *gid) {
    // ONE fs call where the backend can answer everything: each takes the
    // volume's lock, and exists-then-is_dir-then-size-then-stat queued
    // behind whatever else held the volume FOUR times per stat() -- a
    // stat beside a stream of creates waited ~5 ms for a 20 us call.
    // Linux's stat is one lookup and one getattr. fs_attrs() is for what
    // fs_stat() cannot describe: the root of a mount that keeps nothing
    // about it, whose mode and owner are the mount record's.
    struct fs_stat_info st;
    k_memset(&st, 0, sizeof st);
    if (!fs_stat(path, &st) && !fs_attrs(path, &st)) return -ENOENT;

    struct sys_stat out;
    k_memset(&out, 0, sizeof out);
    out.is_dir = st.is_dir;
    if (!out.is_dir) out.size = st.size;
    // THE PATH'S OWN DISK, not the root's (fs_has()): a stick has no modes.
    uint32_t caps = fs_path_caps(path);
    if (caps & FS_CAP_INODES) out.flags |= SYS_STAT_INODES;
    if (caps & FS_CAP_MODE)   out.flags |= SYS_STAT_MODE;
    if (!out.is_dir && (caps & FS_CAP_DEVICES)) out.flags |= SYS_STAT_CHR;

    out.ino = st.ino;
    // Epoch is kernel-internal (fs.h); civil time crosses the
    // boundary, exactly as struct sys_dirent's `modified` does. Such a
    // root has no times: they stay zero, the honest answer.
    if (st.created)  cal_epoch_to_rtc(st.created, &out.created);
    if (st.modified) cal_epoch_to_rtc(st.modified, &out.modified);
    out.modified_ns = st.modified_ns;
    out.mode = st.mode;
    out.nlink = st.nlink;
    *res = out;
    *uid = st.uid;
    *gid = st.gid;
    return 0;
}

int sys_stat(struct syscall_ctx *c) {
    char *path = kpath_get();
    if (!path) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int err = resolve_user_path(c->pml4, c->a0, path, UNVEIL_R, FSP_ASK_SEARCH);
    if (err) {
        klog_write(KLOG_ERR "syscall: stat() rejected -- bad path\n");
        c->regs[14] = (uint64_t)(int64_t)err;
        kpath_put(path);
        return 0;
    }
    struct sys_stat out;
    uint32_t uid, gid;
    int rc = stat_fill(path, &out, &uid, &gid);
    kpath_put(path);
    if (rc) { c->regs[14] = (uint64_t)(int64_t)rc; return 0; }
    if (!vmm_copy_to_user(c->pml4, c->a1, &out, sizeof out)) {
        klog_write(KLOG_ERR "syscall: stat() rejected -- invalid output pointer\n");
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
        return 0;
    }
    c->regs[14] = 0;
    return 0;
}

int sys_statx(struct syscall_ctx *c) {
    struct sys_statx out;
    k_memset(&out, 0, sizeof out);
    int rc;
    if (c->a0) {
        if (sandbox_require(PROMISE_RPATH, "stat a path", c->regs)) return 0;
        char *path = kpath_get();
        if (!path) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
        rc = resolve_user_path(c->pml4, c->a0, path, UNVEIL_R, FSP_ASK_SEARCH);
        if (!rc) rc = stat_fill(path, &out.st, &out.uid, &out.gid);
        if (!rc) out.dev = fs_path_dev(path);
        kpath_put(path);
    } else {
        rc = fstat_fill(c->pml4, (int)c->a1, &out.st, &out.uid, &out.gid, &out.dev);
    }
    if (!rc && !vmm_copy_to_user(c->pml4, c->a2, &out, sizeof out)) rc = -EFAULT;
    c->regs[14] = (uint64_t)(int64_t)rc;
    return 0;
}

int sys_chmod(struct syscall_ctx *c) {
    char *path = kpath_get();
    if (!path) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int err = resolve_user_path(c->pml4, c->a0, path, UNVEIL_C, FSP_ASK_OWN);
    if (err) {
        klog_write(KLOG_ERR "syscall: chmod() rejected -- bad path\n");
        c->regs[14] = (uint64_t)(int64_t)err;
        kpath_put(path);
        return 0;
    }
    // The VFS masks the type bits off and refuses a backend that cannot
    // store permissions -- see fs.h's fs_chmod().
    c->regs[14] = (uint64_t)(int64_t)fs_chmod(path, (uint16_t)c->a1);
    kpath_put(path);
    return 0;
}

// chmod's path rules (unveil 'c', as OpenBSD's fattr is cpath's
// neighbour); the VFS refuses a backend that keeps no times.
int sys_utime(struct syscall_ctx *c) {
    char *path = kpath_get();
    if (!path) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int err = resolve_user_path(c->pml4, c->a0, path, UNVEIL_C, c->a1 == SYS_UTIME_NOW ? FSP_ASK_TOUCH : FSP_ASK_OWN);
    if (err) {
        c->regs[14] = (uint64_t)(int64_t)err;
        kpath_put(path);
        return 0;
    }
    uint64_t t = c->a1 == SYS_UTIME_NOW ? FS_MTIME_NOW : c->a1;
    c->regs[14] = (uint64_t)(int64_t)fs_set_mtime(path, t, 0);
    kpath_put(path);
    return 0;
}

// sys_stat's size is what every program's buffer holds: modified_ns went
// into its tail padding, and a field more must not grow it.
_Static_assert(sizeof(struct sys_stat) == 48, "struct sys_stat grew: older programs' buffers are 48 bytes");

// SYS_UTIME with nanoseconds -- utimensat().
int sys_utimens(struct syscall_ctx *c) {
    if (c->a1 != SYS_UTIME_NOW && c->a2 >= 1000000000u) {
        c->regs[14] = (uint64_t)(int64_t)-EINVAL;
        return 0;
    }
    char *path = kpath_get();
    if (!path) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int err = resolve_user_path(c->pml4, c->a0, path, UNVEIL_C, c->a1 == SYS_UTIME_NOW ? FSP_ASK_TOUCH : FSP_ASK_OWN);
    if (err) {
        c->regs[14] = (uint64_t)(int64_t)err;
        kpath_put(path);
        return 0;
    }
    uint64_t t = c->a1 == SYS_UTIME_NOW ? FS_MTIME_NOW : c->a1;
    c->regs[14] = (uint64_t)(int64_t)fs_set_mtime(path, t, (uint32_t)c->a2);
    kpath_put(path);
    return 0;
}

// The same on a descriptor's file -- futimens(). Its path was allowed
// when it was opened, as fchmod's is.
static int sys_futimens_held(struct syscall_ctx *c, struct open_file *f);

int sys_futimens(struct syscall_ctx *c) {
    int di;
    int parked = sys_futimens_held(c, fd_get_held(c->pml4, (int)c->a0, &di));
    fd_put(di);   // held across the call: it waits on the volume
    return parked;
}

static int sys_futimens_held(struct syscall_ctx *c, struct open_file *f) {
    if (!f || f->ops != &file_fd_ops) { c->regs[14] = (uint64_t)(int64_t)-EBADF; return 0; }
    if (c->a1 != SYS_UTIME_NOW && c->a2 >= 1000000000u) {
        c->regs[14] = (uint64_t)(int64_t)-EINVAL;
        return 0;
    }
    uint64_t t = c->a1 == SYS_UTIME_NOW ? FS_MTIME_NOW : c->a1;
    // "Now" is a writer's; any other time, the owner's (utimensat(2)).
    int err = t == FS_MTIME_NOW ? (fd_mode_writes(f->file.mode) ? 0 : fsperm_may_touch(f->file.name))
                                : fsperm_may_own(f->file.name);
    // A file being written is settled at its close, its date with it.
    if (!err) err = (fd_mode_writes(f->file.mode) ? fs_set_mtime_deferred : fs_set_mtime)(f->file.name, t, (uint32_t)c->a2);
    c->regs[14] = (uint64_t)(int64_t)err;
    return 0;
}

// The descriptor's own path, which the unveil list already allowed when it
// was opened; Linux's fchmod() does not ask the path either.
static int sys_fchmod_held(struct syscall_ctx *c, struct open_file *f);

int sys_fchmod(struct syscall_ctx *c) {
    int di;
    int parked = sys_fchmod_held(c, fd_get_held(c->pml4, (int)c->a0, &di));
    fd_put(di);   // held across the call: it waits on the volume
    return parked;
}

static int sys_fchmod_held(struct syscall_ctx *c, struct open_file *f) {
    if (!f || f->ops != &file_fd_ops) {
        c->regs[14] = (uint64_t)(int64_t)-EBADF;
        return 0;
    }
    int err = fsperm_may_own(f->file.name);
    c->regs[14] = (uint64_t)(int64_t)(err ? err : fs_chmod(f->file.name, (uint16_t)c->a1));
    return 0;
}

int sys_link(struct syscall_ctx *c) {
    char *from = kpath_get();
    if (!from) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    char *to = kpath_get();
    if (!to) { kpath_put(from); c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    int err = resolve_user_path(c->pml4, c->a0, from, UNVEIL_C, FSP_ASK_SEARCH);
    if (!err) err = resolve_user_path(c->pml4, c->a1, to, UNVEIL_C, FSP_ASK_CREATE);
    if (err) {
        klog_write(KLOG_ERR "syscall: link() rejected -- bad path\n");
        c->regs[14] = (uint64_t)(int64_t)err;
    } else if (!fs_has(FS_CAP_HARDLINKS)) {
        // A distinct code, because "this filesystem's FORMAT has no link
        // counts" is a permanent property of the volume rather than
        // something about these two paths -- the `ln` shell command
        // already says so, and a program deserves the same distinction.
        c->regs[14] = (uint64_t)(int64_t)-EPERM;
    } else if (!fs_exists(from)) {
        c->regs[14] = (uint64_t)(int64_t)-ENOENT;
    } else if (fs_is_dir(from)) {
        c->regs[14] = (uint64_t)(int64_t)-EISDIR;
    } else if (fs_exists(to)) {
        c->regs[14] = (uint64_t)(int64_t)-EEXIST;
    } else if (!fs_link(from, to)) {
        klog_write(KLOG_ERR "syscall: link() failed\n");
        c->regs[14] = (uint64_t)(int64_t)(fs_readonly(to) ? -EROFS : -EIO);
    } else {
        c->regs[14] = 0;
    }
    kpath_put(from); kpath_put(to);
    return 0;
}

// The work is fs_sync() (vfs.c), which walks every mount. It used to be
// here and ATA-only:
//
//     if (!ata_cache_active()) { c->regs[14] = 0; return 0; }
//
// so on AHCI or virtio-blk -- every modern machine, and the bare-metal
// laptop -- `sync` returned "nothing was pending" without asking the
// drive for anything. That reads as success and is not: the bytes sat
// in the drive's volatile cache, one power cut from gone. It also left
// `storage.sync = lazy` with nothing able to force durability, which is
// that mode's whole safety story.
// One file's durability, on the volume that holds it -- see
// SYS_FSYNC's ABI comment for why it is scoped to the volume rather
// than to the file, and why fdatasync is the same call.
static int sys_fsync_held(struct syscall_ctx *c, struct open_file *f);

int sys_fsync(struct syscall_ctx *c) {
    int di;
    int parked = sys_fsync_held(c, fd_get_held(c->pml4, (int)c->a0, &di));
    fd_put(di);   // held across the call: it waits on the volume
    return parked;
}

static int sys_fsync_held(struct syscall_ctx *c, struct open_file *f) {
    if (!f || f->ops != &file_fd_ops) {
        c->regs[14] = (uint64_t)(int64_t)-EBADF;
        return 0;
    }
    c->regs[14] = fs_sync_path(f->file.name) ? 0 : (uint64_t)(int64_t)-EIO;
    return 0;
}

int sys_sync(struct syscall_ctx *c) {
    uint32_t wrote = 0;
    if (!fs_sync(&wrote)) {
        // The one disk answer a caller must not read as success.
        c->regs[14] = (uint64_t)(int64_t)-EIO;
        return 0;
    }
    // Sectors written back, as before -- a caller that printed this
    // number keeps meaning the same thing by it.
    c->regs[14] = wrote;
    return 0;
}

// --- an open file as a descriptor ------------------------------------

// file_fd_write() with no kernel lock, on the read's terms
// (file_fd_read_lockless()) until the backend has written: from then on
// the call is answered, never declined (fs_write_range_lockless()).
static int file_fd_write_lockless(struct syscall_ctx *c, struct open_file *f,
                                  uint64_t buf_ptr, uint64_t len) {
    if (!(__atomic_load_n(&f->file.lockless, __ATOMIC_ACQUIRE) & FS_LOCKLESS_WRITE) ||
        !fd_mode_writes(f->file.mode) || len > FS_LOCKLESS_MAX) return SYSCALL_DECLINE;
    char *tmp = fd_bounce_get(c, &len);
    if (!tmp) return SYSCALL_DECLINE;
    int r = SYSCALL_DECLINE;
    if (vmm_copy_from_user_nofault(c->pml4, tmp, buf_ptr, len) &&
        kmutex_trylock(&f->file.pos_lock)) {
        uint64_t size = 0;
        int w = fs_write_range_lockless(f->file.name, f->file.append ? FS_OFFSET_END : f->file.pos,
                                        tmp, (uint32_t)len, &size);
        if (w > 0) f->file.pos = f->file.append ? size : f->file.pos + len;
        kmutex_unlock(&f->file.pos_lock);
        if (w >= 0) {
            // A refusal on a writable mpsafe mount is the backend out of
            // memory or budget -- the locked path's -EIO, never -EROFS.
            c->regs[14] = w > 0 ? len : (uint64_t)(int64_t)-EIO;
            r = 0;
        }
        if (w > 0) scheduler_io_charge(SCHED_IO_FILE_WRITE, len);
        // THE NOTE UNDER THE KERNEL LOCK (fs_note_watchers()), as a last
        // put takes it for a release (syscall_fd.c's put_lockless()) --
        // and the core's buffer back first: the wait for the lock is not
        // a lock-free call's no-sleep window any more.
        if (w == 2) {
            fd_bounce_put(c, tmp);
            tmp = NULL;
            bkl_enter(c->regs);
            fs_note_watchers(f->file.name);
            bkl_exit(c->regs);
        }
    }
    if (tmp) fd_bounce_put(c, tmp);
    return r;
}

static int file_fd_write(struct syscall_ctx *c, struct open_file *f,
                         uint64_t buf_ptr, uint64_t len) {
    if (c->lockless) return file_fd_write_lockless(c, f, buf_ptr, len);
    uint64_t *regs = c->regs;
    uint64_t pml4 = c->pml4;
    if (!fd_mode_writes(f->file.mode)) {
        klog_write(KLOG_ERR "syscall: write() rejected -- fd is read-only\n");
        regs[14] = (uint64_t)(int64_t)-EBADF;
        return 0;
    }
    // fs_write_range(), NOT fs_write(). This used to copy into a
    // NUL-terminated scratch buffer and call fs_write(name, tmp, 1),
    // which treats its argument as a C STRING -- so a write containing
    // a zero byte stopped there, wrote only the prefix, AND RETURNED
    // `len` as if all of it had landed. Text files were unaffected and
    // everything binary was silently truncated: /bin/mkfiles asking for
    // 1207 bytes of a derived pattern got 82, because each of its two
    // chunks stopped at its own first zero.
    //
    // fs_write_range() takes an explicit length and treats the buffer
    // as raw bytes, which is what a write(2) means.
    //
    // Heap, not stack -- see fd_fd_bounce_alloc(). This one sits
    // directly above the whole TFS3 journal and ATA path, which is the
    // deepest chain in the kernel.
    char *tmp = fd_bounce_alloc(&len);
    if (!tmp) { regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    if (!vmm_copy_from_user(pml4, tmp, buf_ptr, len)) {
        klog_write(KLOG_ERR "syscall: write() rejected -- invalid buffer pointer\n");
        regs[14] = (uint64_t)(int64_t)-EFAULT;
        fd_bounce_free(tmp);
        return 0;
    }
    // AT THE FD'S POSITION, which is what write(2) means -- this used
    // to append unconditionally and ignore the position the read path
    // maintained, and a position that writes ignore is not a position
    // to seek. SYS_O_APPEND is how a caller asks for the old behaviour:
    // FS_OFFSET_END, resolved by the backend under the lock it writes
    // under, so two appenders interleave whole writes instead of both
    // reading one size and overwriting each other.
    //
    // Nothing that opens with SYS_O_TRUNC changes behaviour: position 0
    // of an emptied file is its end.
    kmutex_lock(&f->file.pos_lock);
    uint64_t at = f->file.append ? FS_OFFSET_END : f->file.pos;
    int ok = fs_write_range_deferred(f->file.name, at, tmp, (uint32_t)len);
    if (ok) {
        f->file.pos = f->file.append ? fs_size(f->file.name) : at + len;
        scheduler_io_charge(SCHED_IO_FILE_WRITE, len);
    }
    kmutex_unlock(&f->file.pos_lock);
    // The COUNT IS NOW HONEST. Reporting `len` unconditionally is what
    // let the truncation go unnoticed: every caller checked its return
    // value and every one of them was told it had succeeded.
    regs[14] = ok ? len : (uint64_t)(int64_t)(fs_readonly(f->file.name) ? -EROFS : -EIO);
    fd_bounce_free(tmp);
    return 0;
}

// file_fd_read() with no kernel lock: from an fs_ops.mpsafe backend or a
// disk backend's read_range_nowait(), or a decline. NOTHING CHANGES BEFORE THE LAST DECLINE: the position moves
// only once the bytes are in the caller's buffer, so the locked path may
// begin again from scratch. Every lock is trylocked or taken shared
// (fs_read_range_lockless()).
static int file_fd_read_lockless(struct syscall_ctx *c, struct open_file *f,
                                 uint64_t buf_ptr, uint64_t len) {
    unsigned kind = __atomic_load_n(&f->file.lockless, __ATOMIC_ACQUIRE);
    if (!(kind & FS_LOCKLESS_READ) || !fd_mode_reads(f->file.mode) || len > FS_LOCKLESS_MAX)
        return SYSCALL_DECLINE;
    char *kbuf = fd_bounce_get(c, &len);
    if (!kbuf) return SYSCALL_DECLINE;
    int r = SYSCALL_DECLINE;
    if (kmutex_trylock(&f->file.pos_lock)) {
        int n = fs_read_range_lockless(f->file.name, f->file.pos, kbuf, (uint32_t)len, kind);
        if (n >= 0 && vmm_copy_to_user_nofault(c->pml4, buf_ptr, kbuf, (uint64_t)n)) {
            f->file.pos += (uint64_t)n;
            c->regs[14] = (uint64_t)n;
            r = 0;
        }
        kmutex_unlock(&f->file.pos_lock);
    }
    fd_bounce_put(c, kbuf);
    if (r == 0) scheduler_io_charge(SCHED_IO_FILE_READ, c->regs[14]);
    return r;
}

static int file_fd_read(struct syscall_ctx *c, struct open_file *f,
                        uint64_t buf_ptr, uint64_t len) {
    if (c->lockless) return file_fd_read_lockless(c, f, buf_ptr, len);
    uint64_t *regs = c->regs;
    uint64_t pml4 = c->pml4;
    if (!fd_mode_reads(f->file.mode)) {
        klog_write(KLOG_ERR "syscall: read() rejected -- fd is write-only\n");
        regs[14] = (uint64_t)(int64_t)-EBADF;
        return 0;
    }
    // fs_read_range(), NOT fs_read(). fs_read() reads the WHOLE file into
    // a kmalloc'd buffer, so streaming one cost (file size) of disk reads
    // per call -- /bin/lspci reading the 1.6MB pci.ids in 1KB chunks
    // turned that into ~2.6GB of reads and 35 seconds. With a range read
    // it is ~0.6s.
    //
    // fs_read_range() reports 0 both at EOF and on any error (fs.h says
    // so explicitly), which is exactly the behaviour wanted here -- a
    // file deleted mid-read by another shell should read as EOF, not
    // fabricate data or fault. It fills a KERNEL buffer which is then
    // copied out; handing it the user pointer directly is what SMAP
    // forbids (vmm.h). len is capped at SYS_WRITE_MAX by the caller.
    char *kbuf = fd_bounce_alloc(&len);
    if (!kbuf) { regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    kmutex_lock(&f->file.pos_lock);
    uint64_t off = f->file.pos;
    uint32_t n = fs_read_range(f->file.name, off, kbuf, (uint32_t)len);
    if (!vmm_copy_to_user(pml4, buf_ptr, kbuf, n)) {
        kmutex_unlock(&f->file.pos_lock);
        klog_write(KLOG_ERR "syscall: read() rejected -- invalid buffer pointer\n");
        regs[14] = (uint64_t)(int64_t)-EFAULT;
        fd_bounce_free(kbuf);
        return 0;
    }
    f->file.pos += n;
    kmutex_unlock(&f->file.pos_lock);
    scheduler_io_charge(SCHED_IO_FILE_READ, n);
    regs[14] = n;
    fd_bounce_free(kbuf);
    return 0;
}

static int64_t seek_locked(struct open_file *f, int64_t off, uint64_t whence) {
    // SIGNED arithmetic all the way, in 64 bits, because SEEK_END with
    // a negative offset is the ordinary way to read a file's tail and
    // an unsigned base would wrap it into a seek past the end -- which
    // is legal, so nothing downstream would report it.
    int64_t base;
    switch (whence) {
    case SYS_SEEK_SET: base = 0; break;
    case SYS_SEEK_CUR: base = (int64_t)f->file.pos; break;
    case SYS_SEEK_END: base = (int64_t)fs_size(f->file.name); break;
    default:
        return -EINVAL;
    }
    int64_t want = base + off;
    // Before byte zero is the one result that is an ERROR rather than a
    // strange-but-legal position. Past the end is fine: fs_write_range()
    // zero-fills a gap and fs_read_range() reports 0 there, so both
    // halves already behave the way POSIX says a sparse seek behaves.
    if (want < 0) {
        return -EINVAL;
    }
    f->file.pos = (uint64_t)want;
    return want;
}

// 1 with the answer, or 0 to decline: SEEK_END, whose size is the
// filesystem's to give under a sleeping lock, or a position lock held --
// its holder may be mid-read at the old position.
int file_seek_nosleep(struct open_file *f, int64_t off, uint64_t whence, int64_t *out) {
    if (whence == SYS_SEEK_END) return 0;
    uint64_t fl;
    if (!kmutex_unheld_begin(&f->file.pos_lock, &fl)) return 0;
    *out = seek_locked(f, off, whence);
    kmutex_unheld_end(&f->file.pos_lock, fl);
    return 1;
}

static int64_t file_fd_seek(struct open_file *f, int64_t off, uint64_t whence) {
    kmutex_lock(&f->file.pos_lock);
    int64_t r = seek_locked(f, off, whence);
    kmutex_unlock(&f->file.pos_lock);
    return r;
}

static void file_fd_stat(struct open_file *f, struct sys_stat *out) {
    // Deliberately NOT a call into fs_stat() for the timestamps: this is
    // the same path-keyed answer SYS_STAT gives, and duplicating the
    // conversion here is how the two would drift. What an fd adds is the
    // flags; for the rest, a caller that wants an inode and civil
    // timestamps has SYS_STAT and a name.
    out->size = fs_size(f->file.name);
    out->is_dir = 0; // SYS_OPEN refuses a directory, so an fd is never one
}

// The last close of a file opened for writing settles what it changed
// on a removable disk (fs_defer.h) -- a process dying included, which
// closes everything it held.
static void file_fd_release(struct open_file *f) {
    if (fd_mode_writes(f->file.mode)) fs_settle_path(f->file.name);
}

const struct fd_ops file_fd_ops = {
    .name = "file",
    // Its read and write run lock-free on an fs_ops.mpsafe mount, its
    // read on a disk whose backend can answer without blocking
    // (read_range_nowait()), and they decline on any other.
    .flags = FD_OPS_MPSAFE,
    .read = file_fd_read, .write = file_fd_write,
    .seek = file_fd_seek, .stat = file_fd_stat,
    .release = file_fd_release,
};

// ---- owners (users stage C) ------------------------------------------

// The mount point's chown changes its mount record; anything else, the
// file -- fs.h's fs_chown() says which backends keep one.
int sys_chown(struct syscall_ctx *c) {
    char *path = kpath_get();
    if (!path) { c->regs[14] = (uint64_t)(int64_t)-ENOMEM; return 0; }
    uint32_t uid = (uint32_t)c->a1, gid = (uint32_t)c->a2;
    int err = resolve_user_path(c->pml4, c->a0, path, UNVEIL_C, FSP_ASK_NONE);
    if (!err) err = fsperm_may_chown(path, uid, gid);
    if (!err) err = fs_chown(path, uid, gid);
    kpath_put(path);
    c->regs[14] = (uint64_t)(int64_t)err;
    return 0;
}

static int sys_fchown_held(struct syscall_ctx *c, struct open_file *f) {
    if (!f || f->ops != &file_fd_ops) {
        c->regs[14] = (uint64_t)(int64_t)-EBADF;
        return 0;
    }
    uint32_t uid = (uint32_t)c->a1, gid = (uint32_t)c->a2;
    int err = fsperm_may_chown(f->file.name, uid, gid);
    if (!err) err = fs_chown(f->file.name, uid, gid);
    c->regs[14] = (uint64_t)(int64_t)err;
    return 0;
}

int sys_fchown(struct syscall_ctx *c) {
    int di;
    int parked = sys_fchown_held(c, fd_get_held(c->pml4, (int)c->a0, &di));
    fd_put(di);   // held across the call: it waits on the volume
    return parked;
}

int sys_umask(struct syscall_ctx *c) {
    c->regs[14] = (uint64_t)scheduler_set_umask((uint16_t)(c->a0 & 0777));
    return 0;
}
