// libsys -- see sys.h for why this exists.
//
// The syscall ABI, written down exactly once. Everything below is a
// thin typed shell around one of these three.
#include "rt/sys.h"
#include "clock_abi.h"   // the clock page sys_monotonic_ns() reads

// The instruction itself is rt/syscall_entry.h's, the one line of ring 3
// that knows how a kernel is entered.
#include "rt/syscall_entry.h"

static inline int64_t syscall2(uint64_t num, uint64_t a1, uint64_t a2) {
    return syscall3(num, a1, a2, 0);
}

static inline int64_t syscall1(uint64_t num, uint64_t a1) {
    return syscall3(num, a1, 0, 0);
}

static inline int64_t syscall0(uint64_t num) {
    return syscall3(num, 0, 0, 0);
}

// --- errors ----------------------------------------------------------
//
// THE KERNEL RETURNS -ERRNO; THIS IS WHERE IT BECOMES -1 PLUS A REASON.
// A handler that refuses returns the negated error number (abi/errno.h),
// and every wrapper below that has the "-1 on failure" contract runs its
// result through err() -- which records the code and hands the caller
// back the -1 it has always had. So no existing call site changes
// behaviour, and one that wants the reason asks sys_errno().
//
// PER THREAD, which is what `__thread` buys and why TLS existed before
// pthreads did: two threads failing in two different syscalls must not
// overwrite each other's reason, and a shared errno makes every
// diagnostic in a threaded program a race. It is here rather than in
// the kernel because the RETURNED code is the ABI -- see abi/errno.h.
//
// The one thing this declaration costs: it is read on every failing
// syscall, so %fs must already point somewhere real. crt0 installs the
// initial thread's TLS before main() and sys_thread_create()'s callers
// pass a block per thread -- see userland/libs/rt/tls.c.
//
// NOT CLEARED ON SUCCESS, as POSIX specifies: a caller reads it only
// after a call has told it something failed. Clearing it would cost
// every successful syscall a store for the benefit of nobody.
static __thread int g_errno;

int sys_errno(void) { return g_errno; }

// What <errno.h>'s `errno` macro expands through, and the reason it is
// a FUNCTION rather than the variable itself: `errno` has to be an
// lvalue a program can assign to, and exporting a bare global would
// commit this file to a name every ported program also uses. musl does
// exactly this, and the per-thread half of its reason applies here now:
// the address this returns is THIS thread's errno.
int *__errno_location(void) { return &g_errno; }

// THIS thread's uselocale() (libc's locale.c), kept here beside errno
// for the same reason: rt is linked into every program, so its TLS is
// the executable's, and libc.so may not hold a __thread variable of
// its own (local-exec TLS cannot be linked -shared).
static __thread void *g_thread_locale;
void **__toy_locale_location(void) { return &g_thread_locale; }

// Is this return value an error code rather than a result?
//
// The range test is the whole contract, and it is why ERRNO_MAX is small
// (abi/errno.h): a legitimate result must never land inside it. The one
// call that makes this non-obvious is sbrk(), which returns a POINTER --
// a ring-3 heap address is nowhere near the top of the address space, so
// it cannot be mistaken for one of these. SYS_RETRY sits one past the
// top of the range on purpose and is NOT an error: it means the process
// was woken and must ask again, which the loops below handle.
static int is_err(int64_t r) {
    return r < 0 && r >= -(int64_t)ERRNO_MAX;
}

// Record the reason and give the caller the -1 its contract promises.
static int64_t err(int64_t r) {
    if (is_err(r)) { g_errno = (int)-r; return -1; }
    return r;
}

// The name for a code, for a program that has to tell a person.
//
// A TABLE, not a switch, because the set is data and the compiler puts
// it in .rodata where --gc-sections drops it from any binary that never
// asks (CLAUDE.md's note on how each ELF gets only the members it
// references). The strings are the sentence a user reads, not the POSIX
// macro name: "no such file or directory" beats "ENOENT" at a prompt,
// and the macro name is one grep away for anyone who wants it.
//
// An unknown code is reported AS a number rather than as "unknown
// error", so a value this table has not caught up with is still
// diagnosable from the message alone.
static const struct { int code; const char *name; const char *msg; } g_errmsg[] = {
    { EPERM,  "EPERM", "operation not permitted" },
    { ENOENT, "ENOENT", "no such file or directory" },
    { ESRCH,  "ESRCH", "no such process" },
    { EIO,    "EIO", "input/output error" },
    { EBADF,  "EBADF", "bad file descriptor" },
    { ECHILD, "ECHILD", "no child processes" },
    { ENOMEM, "ENOMEM", "out of memory" },
    { EFAULT, "EFAULT", "bad address" },
    { EEXIST, "EEXIST", "file exists" },
    { ENODEV, "ENODEV", "no such device" },
    { ENXIO, "ENXIO", "no such device or address" },
    { EINVAL, "EINVAL", "invalid argument" },
    { ESPIPE, "ESPIPE", "illegal seek" },
    { E2BIG,  "E2BIG", "argument list too long" },
    { ENFILE, "ENFILE", "too many open files in system" },
    { EMFILE, "EMFILE", "too many open files" },
    { ENOTTY, "ENOTTY", "not a terminal" },
    { EDEADLK, "EDEADLK", "would deadlock" },
    { ENOSPC, "ENOSPC", "no space left" },
    { EROFS,  "EROFS", "read-only file system" },
    { ENOTDIR, "ENOTDIR", "not a directory" },
    { EISDIR, "EISDIR", "is a directory" },
    { ENOTEMPTY, "ENOTEMPTY", "directory not empty" },
    { ERANGE, "ERANGE", "out of range" },
    { ENAMETOOLONG, "ENAMETOOLONG", "path too long" },
    { ENOTSUP, "ENOTSUP", "not supported" },
    { ENOLCK, "ENOLCK", "no locks available" },
    { EOVERFLOW, "EOVERFLOW", "value too large" },
    { ENOSYS, "ENOSYS", "not implemented" },
    { ENOEXEC, "ENOEXEC", "exec format error" },
    { EAGAIN, "EAGAIN", "try again" },
    { EBUSY,  "EBUSY", "device or resource busy" },
    { EINTR,  "EINTR", "interrupted by a signal" },
    { EPIPE,  "EPIPE", "the other end is gone" },
    { ECONNRESET,   "ECONNRESET", "connection reset by peer" },
    { ECONNREFUSED, "ECONNREFUSED", "connection refused" },
    { ENOTCONN,     "ENOTCONN", "not connected" },
    { ETIMEDOUT,    "ETIMEDOUT", "timed out" },
    { EADDRNOTAVAIL, "EADDRNOTAVAIL", "no network card has that address" },
    { ENOPROTOOPT,  "ENOPROTOOPT", "no such socket option" },
    { ENETDOWN,     "ENETDOWN", "network is down" },
    { ENETUNREACH,  "ENETUNREACH", "network is unreachable" },
    { EHOSTUNREACH, "EHOSTUNREACH", "no route to host" },
    { EDESTADDRREQ, "EDESTADDRREQ", "destination address required" },
    { EACCES, "EACCES", "permission denied" },
    { ELOOP,  "ELOOP", "too many levels of symbolic links" },
    { ECANCELED, "ECANCELED", "stopped on request" },
};

const char *sys_errname(int e) {
    for (unsigned i = 0; i < sizeof g_errmsg / sizeof g_errmsg[0]; i++)
        if (g_errmsg[i].code == e) return g_errmsg[i].name;
    return 0;
}

const char *sys_strerror(int e) {
    for (unsigned i = 0; i < sizeof g_errmsg / sizeof g_errmsg[0]; i++)
        if (g_errmsg[i].code == e) return g_errmsg[i].msg;
    if (e == 0) return "no error";

    // Static, so the caller can hold it -- and overwritten by the next
    // call, which is exactly what POSIX allows strerror() to do.
    static char unknown[24];
    static const char pfx[] = "unknown error ";
    unsigned n = 0;
    while (pfx[n]) { unknown[n] = pfx[n]; n++; }
    if (e < 0) { unknown[n++] = '-'; e = -e; }
    char digits[12];
    int d = 0;
    do { digits[d++] = (char)('0' + e % 10); e /= 10; } while (e);
    while (d > 0 && n < sizeof unknown - 1) unknown[n++] = digits[--d];
    unknown[n] = '\0';
    return unknown;
}

int64_t sys_call(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3) {
    return syscall3(num, a1, a2, a3);
}

// --- threads ---------------------------------------------------------

int sys_gettid(void) { return (int)syscall0(SYS_GETTID); }

int sys_thread_create(void (*entry)(void *), void *stack_top, void *arg,
                      void *tls, int detached, unsigned stack_size) {
    struct thread_create_msg msg = {
        .entry     = (uint64_t)(uintptr_t)entry,
        .stack_top = (uint64_t)(uintptr_t)stack_top,
        .arg       = (uint64_t)(uintptr_t)arg,
        .tls       = (uint64_t)(uintptr_t)tls,
        .detached  = detached ? 1 : 0,
        .stack_size = stack_size,
    };
    return (int)err(syscall1(SYS_THREAD_CREATE, (uint64_t)(uintptr_t)&msg));
}

void sys_thread_exit(int code) {
    syscall1(SYS_THREAD_EXIT, (uint64_t)(int64_t)code);
    for (;;) { } // does not return -- see sys_exit()
}

int sys_thread_join(int tid) {
    int64_t r;
    // The same retry contract sys_waitpid() documents: SYS_RETRY means
    // "you were woken, ask again", and each pass that finds the thread
    // still running parks again, so the wait costs no CPU. -EINTR is
    // retried for waitpid's reason too -- a signal is not an answer to
    // "has this thread finished".
    do {
        r = syscall1(SYS_THREAD_JOIN, (uint64_t)(int64_t)tid);
    } while (r == SYS_RETRY || r == -EINTR);
    return (int)err(r);
}

int sys_thread_detach(int tid) {
    return (int)err(syscall1(SYS_THREAD_DETACH, (uint64_t)(int64_t)tid));
}

int sys_set_tid_address(volatile int *word) {
    return (int)err(syscall1(SYS_SET_TID_ADDRESS, (uint64_t)(uintptr_t)word));
}

int sys_prctl(int option, unsigned long arg) {
    return (int)err(syscall2(SYS_PRCTL, (uint64_t)(int64_t)option, arg));
}

int sys_set_tls(void *base) {
    return (int)err(syscall1(SYS_SET_TLS, (uint64_t)(uintptr_t)base));
}

// --- process ---------------------------------------------------------

void sys_exit(int code) {
    syscall1(SYS_EXIT, (uint64_t)(int64_t)code);
    // The kernel does not return from this. The infinite loop is here
    // so the compiler can see the noreturn promise is kept even if it
    // somehow did.
    for (;;) { }
}

void sys_yield(void) { syscall0(SYS_YIELD); }

// --- console and files -----------------------------------------------

int64_t sys_write(int fd, const void *buf, size_t len) {
    // TWO LOOPS, AND THEY ARE FOR DIFFERENT THINGS.
    //
    // The inner one retries SYS_RETRY, which a write to a FULL PIPE
    // returns when the process is woken. Re-sending the whole chunk is
    // correct because a pipe write is all-or-nothing (api/pipe.h): a
    // parked write took none of the bytes, so a retry cannot duplicate
    // them. Without it the caller would see -4095 and treat it as a
    // count.
    //
    // **THE OUTER ONE IS THE ONE THAT WAS MISSING, AND IT LOST DATA
    // SILENTLY.** The kernel caps a single write at SYS_WRITE_MAX
    // (abi/syscall_abi.h) -- an artefact of the bounce buffer it copies
    // through, not a promise to the caller. A program handing over more
    // than the cap, then 1024 bytes, got exactly that written, a return
    // value saying so, and no indication that the remainder had gone
    // anywhere. Every caller that ignored the count -- which is most of
    // them, because a write to a terminal "cannot fail" -- silently
    // truncated its output at 1 KB.
    //
    // `less` is how it surfaced: a screenful of ~1.5 KB came out as
    // seventeen lines cut mid-word, with the status line (which sits at
    // the END of the frame it builds) never written at all. It looked
    // like a pager bug, and it was in this function.
    //
    // Asking for 2000 bytes means 2000 bytes. A caller that genuinely
    // wants partial-write semantics -- a non-blocking socket, which
    // this system does not have -- would need a different call, and
    // this project's rule against silently truncating a value (see
    // kfmt.h) points the same way.
    const char *p = (const char *)buf;
    size_t done = 0;
    while (done < len) {
        int64_t r;
        do {
            r = syscall3(SYS_WRITE, (uint64_t)fd,
                          (uint64_t)(uintptr_t)(p + done),
                          (uint64_t)(len - done));
        } while (r == SYS_RETRY);
        // An error, or a kernel that accepted nothing: report it rather
        // than spinning. A caller that has already had some bytes
        // written gets the COUNT, which is what a partial success means
        // and what every read/write pair here does.
        if (r < 0) return done ? (int64_t)done : err(r);
        if (r == 0) break;
        done += (size_t)r;
    }
    return (int64_t)done;
}

int64_t sys_read(int fd, void *buf, size_t len) {
    int64_t r;
    // Loops on SYS_RETRY, which a blocking read (a pipe with no data
    // yet) returns when the process is woken. 0 is NOT the retry
    // signal here -- it is a real end-of-file, which is exactly why
    // SYS_RETRY has its own value. See abi/syscall_abi.h.
    do {
        r = syscall3(SYS_READ, (uint64_t)fd, (uint64_t)(uintptr_t)buf, (uint64_t)len);
    } while (r == SYS_RETRY);
    return err(r);
}

int sys_open(const char *path, int flags) {
    return (int)err(syscall2(SYS_OPEN, (uint64_t)(uintptr_t)path, (uint64_t)(int64_t)flags));
}

int sys_close(int fd) { return (int)err(syscall1(SYS_CLOSE, (uint64_t)fd)); }
int sys_dup(int fd) { return (int)err(syscall1(SYS_DUP, (uint64_t)fd)); }
int sys_dup2(int oldfd, int newfd) {
    return (int)err(syscall2(SYS_DUP2, (uint64_t)oldfd, (uint64_t)newfd));
}

int sys_unlink(const char *path) {
    return (int)err(syscall1(SYS_UNLINK, (uint64_t)(uintptr_t)path));
}

int sys_listdir(const char *path, struct sys_dirent *out, int max) {
    return (int)err(syscall3(SYS_LISTDIR, (uint64_t)(uintptr_t)path,
                              (uint64_t)(uintptr_t)out, (uint64_t)(int64_t)max));
}

int sys_listdir_at(const char *path, struct sys_dirent *out, int max, int start) {
    struct listdir_request req = {
        .path = (uint64_t)(uintptr_t)path,
        .entries = (uint64_t)(uintptr_t)out,
        .max = (uint32_t)max,
        .start = (uint32_t)start,
    };
    return (int)err(syscall1(SYS_LISTDIR_AT, (uint64_t)(uintptr_t)&req));
}

int sys_display_power(int op) {
    return (int)err(syscall1(SYS_DISPLAY_POWER, (uint64_t)op));
}

int sys_getdents(const char *path, void *buf, uint32_t len, uint32_t start) {
    struct getdents_request req = {
        .path = (uint64_t)(uintptr_t)path,
        .buf = (uint64_t)(uintptr_t)buf,
        .len = len,
        .start = start,
    };
    return (int)err(syscall1(SYS_GETDENTS, (uint64_t)(uintptr_t)&req));
}

int sys_chdir(const char *path) {
    return (int)err(syscall1(SYS_CHDIR, (uint64_t)(uintptr_t)path));
}

int sys_getcwd(char *buf, unsigned long cap) {
    return (int)err(syscall2(SYS_GETCWD, (uint64_t)(uintptr_t)buf, (uint64_t)cap));
}

int sys_mkdir(const char *path) {
    return (int)err(syscall1(SYS_MKDIR, (uint64_t)(uintptr_t)path));
}

int sys_rename(const char *oldpath, const char *newpath) {
    return (int)err(syscall2(SYS_RENAME, (uint64_t)(uintptr_t)oldpath,
                              (uint64_t)(uintptr_t)newpath));
}

int sys_rename2(const char *oldpath, const char *newpath, unsigned flags) {
    return (int)err(syscall3(SYS_RENAME2, (uint64_t)(uintptr_t)oldpath,
                              (uint64_t)(uintptr_t)newpath, flags));
}

int sys_truncate(const char *path, unsigned long long size) {
    return (int)err(syscall2(SYS_TRUNCATE, (uint64_t)(uintptr_t)path, (uint64_t)size));
}

int sys_stat(const char *path, struct sys_stat *out) {
    return (int)err(syscall2(SYS_STAT, (uint64_t)(uintptr_t)path,
                              (uint64_t)(uintptr_t)out));
}

long long sys_lseek(int fd, long long offset, int whence) {
    return (long long)err(syscall3(SYS_LSEEK, (uint64_t)fd,
                                    (uint64_t)offset, (uint64_t)whence));
}

int sys_getpid(void) { return (int)syscall0(SYS_GETPID); }
int sys_getcred(struct cred_info *out, uint32_t *groups, uint32_t cap) {
    return (int)err(syscall3(SYS_GETCRED, (uint64_t)(uintptr_t)out,
                             (uint64_t)(uintptr_t)groups, cap));
}
int sys_fork(void)   { return (int)err(syscall0(SYS_FORK)); }
int sys_notify_ready(void) { return (int)err(syscall0(SYS_NOTIFY_READY)); }

// --- the environment --------------------------------------------------

// THE PROCESS'S ENVIRONMENT, set by crt0 from the initial stack.
//
// It lives in libsys rather than in tolibc because libsys already owns
// the whole startup vector: crt0 is this layer, and argc/argv/envp
// arrive together. Putting it here is also what lets sys_spawn() below
// pass it automatically, so every existing caller -- tosh, init, the
// WM -- inherits without being changed.
//
// tolibc's <stdlib.h> getenv/setenv are the C API over this same
// pointer. There is one environment per process and this is it.
char **environ;

// A flattened argv or environment on its way into SYS_SPAWN/SYS_EXEC.
//
// SIZED TO THE CALL. libsys sits BELOW the C library and must not
// depend on the allocator tolibc provides -- a program can link libsys
// alone -- so a blob that fits its small static buffer (nearly every
// spawn) costs nothing, and a bigger one gets an anonymous mapping that
// spawn_blob_release() returns. A static buffer of SPAWN_ARGS_MAX would
// sit in every process's memory.
//
// **THE STATIC BUFFER IS CLAIMED**, and a spawn that finds it taken maps one:
// two threads that shared it started a program with the other's arguments.
struct spawn_blob { char *p; size_t len; size_t mapped; volatile int *held; };

// `n` bytes, from `small` when they fit and `held` says nobody has it. 0
// with g_errno ENOMEM if the mapping is refused.
static int spawn_blob_reserve(struct spawn_blob *b, char *small, size_t small_cap, volatile int *held, size_t n) {
    b->p = small;
    b->len = n;
    b->mapped = 0;
    b->held = 0;
    if (n <= small_cap && !__atomic_exchange_n(held, 1, __ATOMIC_ACQUIRE)) {
        b->held = held;
        return 1;
    }
    size_t bytes = (n + 4095) & ~(size_t)4095;
    void *p = sys_mmap(0, bytes, SYS_PROT_READ | SYS_PROT_WRITE,
                       SYS_MAP_PRIVATE | SYS_MAP_ANONYMOUS, -1, 0);
    if (p == (void *)-1) { g_errno = ENOMEM; return 0; }
    b->p = (char *)p;
    b->mapped = bytes;
    return 1;
}

static void spawn_blob_release(struct spawn_blob *b) {
    if (b->mapped) sys_munmap(b->p, b->mapped);
    if (b->held) __atomic_store_n(b->held, 0, __ATOMIC_RELEASE);
    b->mapped = 0;
    b->held = 0;
}

// The bytes of a NULL-terminated string vector, every NUL included.
static size_t vec_bytes(char *const *v) {
    size_t n = 0;
    if (v)
        for (int i = 0; v[i]; i++) {
            size_t len = 0;
            while (v[i][len]) len++;
            n += len + 1;
        }
    return n;
}

// Lays `v`'s strings back to back into `b`, which vec_bytes() sized.
// Returns where the last one ended.
static size_t spawn_blob_fill(struct spawn_blob *b, char *const *v) {
    size_t at = 0;
    if (v)
        for (int i = 0; v[i]; i++)
            for (size_t k = 0; ; k++) {
                b->p[at++] = v[i][k];
                if (!v[i][k]) break;
            }
    return at;
}

size_t sys_env_bytes(char *const *env) {
    return vec_bytes(env) + 1;   // + the empty string that ends the run
}

// What a common environment fits in without a mapping; init's is a few
// hundred bytes.
static char g_envblob[2048];
static volatile int g_envblob_held;

// Flattens `env` into the blob SYS_SPAWN takes: "K=V\0K=V\0\0", at most
// `cap` bytes -- what the arguments left of SPAWN_ARGS_MAX, the budget
// the two share (the kernel holds the same line).
//
// 1 with `b` filled, or 0 with g_errno E2BIG (past `cap`) or ENOMEM.
// REFUSED rather than truncated: a child missing half its variables is
// worse than a child that failed to start.
static int flatten_env(char *const *env, size_t cap, struct spawn_blob *b) {
    size_t n = sys_env_bytes(env);
    if (n > cap) { g_errno = E2BIG; return 0; }
    if (!spawn_blob_reserve(b, g_envblob, sizeof g_envblob, &g_envblob_held, n)) return 0;
    b->p[spawn_blob_fill(b, env)] = '\0';
    return 1;
}

int sys_fstat(int fd, struct sys_stat *out) {
    return (int)err(syscall2(SYS_FSTAT, (uint64_t)fd, (uint64_t)(uintptr_t)out));
}

int sys_link(const char *existing, const char *newpath) {
    return (int)err(syscall2(SYS_LINK, (uint64_t)(uintptr_t)existing,
                              (uint64_t)(uintptr_t)newpath));
}

int sys_sync(void) {
    return (int)err(syscall0(SYS_SYNC));
}

int sys_fsync(int fd) {
    return (int)err(syscall1(SYS_FSYNC, (uint64_t)(int64_t)fd));
}

// The message is zeroed before each call rather than partly filled: it
// carries out-fields the kernel writes, and a stale `value` from a
// previous call reading as this call's answer is the kind of bug that
// only shows up once two calls happen in the wrong order.
static void query_msg_init(struct query_msg *m, unsigned op, unsigned cls,
                           unsigned index) {
    for (unsigned i = 0; i < sizeof *m; i++) ((char *)m)[i] = 0;
    m->op = op;
    m->cls = cls;
    m->index = index;
}

int sys_query_record(unsigned cls, unsigned index, void *out, unsigned len) {
    struct query_msg m;
    query_msg_init(&m, QUERY_OP_RECORD, cls, index);
    m.buf = (uint64_t)(uintptr_t)out;
    m.len = len;
    if (err(syscall1(SYS_QUERY, (uint64_t)(uintptr_t)&m)) < 0) return -1;
    return (int)m.returned;
}

int sys_query_field_count(unsigned cls) {
    struct query_msg m;
    query_msg_init(&m, QUERY_OP_FIELD_COUNT, cls, 0);
    if (err(syscall1(SYS_QUERY, (uint64_t)(uintptr_t)&m)) < 0) return -1;
    return (int)m.returned;
}

int sys_query_field_info(unsigned cls, unsigned index, char *name, unsigned *out_type) {
    struct query_msg m;
    query_msg_init(&m, QUERY_OP_FIELD_INFO, cls, index);
    if (err(syscall1(SYS_QUERY, (uint64_t)(uintptr_t)&m)) < 0) return -1;
    for (unsigned i = 0; i < sizeof m.name; i++) name[i] = m.name[i];
    if (out_type) *out_type = m.type;
    return 0;
}

int sys_query_field_get(const char *qualified, unsigned long long *out_value,
                        unsigned *out_type) {
    struct query_msg m;
    query_msg_init(&m, QUERY_OP_FIELD_GET, 0, 0);
    unsigned i = 0;
    for (; qualified && qualified[i] && i < sizeof m.name - 1; i++)
        m.name[i] = qualified[i];
    m.name[i] = 0;
    if (err(syscall1(SYS_QUERY, (uint64_t)(uintptr_t)&m)) < 0) return -1;
    if (out_value) *out_value = m.value;
    if (out_type) *out_type = m.type;
    return 0;
}

int64_t sys_print(const char *s) {
    if (!s) return 0;
    size_t n = 0;
    while (s[n]) n++;
    return sys_write(1, s, n);
}

int64_t sys_eprint(const char *s) {
    if (!s) return 0;
    size_t n = 0;
    while (s[n]) n++;
    return sys_write(2, s, n);
}

// --- input and time --------------------------------------------------

int sys_gettime(struct rtc_time *out) {
    return (int)err(syscall1(SYS_GETTIME, (uint64_t)(uintptr_t)out));
}

int sys_settime(uint64_t sec, uint32_t nsec) {
    return (int)err(syscall2(SYS_SETTIME, sec, nsec));
}

// --- memory ----------------------------------------------------------

void *sys_sbrk(int64_t increment) {
    // KEEPS RETURNING (void *)-1 ON FAILURE, unlike every wrapper above.
    // That value is this call's contract -- POSIX sbrk()'s, and what
    // heap_os.c, ugfx.c and the WM already test against -- so err()'s -1
    // would be right by accident and wrong in type. The kernel refuses
    // with a plain -1 here for the same reason (proc_syscalls.c), so
    // there is no code to record; ENOMEM is the only thing it can mean.
    int64_t r = syscall1(SYS_SBRK, (uint64_t)increment);
    if (r == -1) g_errno = ENOMEM;
    return (void *)(uintptr_t)r;
}

void *sys_mmap(void *addr, uint64_t length, int prot, int flags,
               int fd, uint64_t offset) {
    struct mmap_msg m = {
        .addr = (uint64_t)(uintptr_t)addr, .length = length,
        .prot = prot, .flags = flags, .fd = fd, .offset = offset,
    };
    int64_t r = syscall1(SYS_MMAP, (uint64_t)(uintptr_t)&m);
    if (is_err(r)) { g_errno = (int)-r; return (void *)-1; }
    return (void *)(uintptr_t)r;
}

int sys_munmap(void *addr, uint64_t length) {
    return (int)err(syscall2(SYS_MUNMAP, (uint64_t)(uintptr_t)addr, length));
}

int sys_mlockall(int flags) {
    return (int)err(syscall1(SYS_MLOCKALL, (uint64_t)(uint32_t)flags));
}

int sys_mprotect(void *addr, uint64_t length, int prot) {
    return (int)err(syscall3(SYS_MPROTECT, (uint64_t)(uintptr_t)addr, length,
                             (uint64_t)(uint32_t)prot));
}

int sys_futex_wait(volatile uint32_t *word, uint32_t expected, int timeout_ms) {
    return (int)err(syscall3(SYS_FUTEX_WAIT, (uint64_t)(uintptr_t)word,
                              expected, (uint64_t)timeout_ms));
}

int64_t sys_kdfile(int op, uint64_t arg1, uint64_t arg2) {
    return err(syscall3(SYS_KDFILE, (uint64_t)op, arg1, arg2));
}

int64_t sys_userfs(int op, uint64_t arg1, uint64_t arg2) {
    return err(syscall3(SYS_USERFS, (uint64_t)op, arg1, arg2));
}

int sys_shm_grant(const char *name, int pid) {
    return (int)err(syscall2(SYS_SHM_GRANT, (uint64_t)(uintptr_t)name,
                              (uint64_t)pid));
}

int sys_wakeword(volatile uint32_t *word) {
    return (int)err(syscall1(SYS_WAKEWORD, (uint64_t)(uintptr_t)word));
}

int sys_futex_wake(volatile uint32_t *word, int count) {
    return (int)err(syscall2(SYS_FUTEX_WAKE, (uint64_t)(uintptr_t)word,
                              (uint64_t)count));
}

int sys_shm_open(const char *name, uint64_t length, int flags) {
    struct shm_open_msg m = {
        .name = name, .length = length, .flags = flags, .from_pid = 0,
    };
    return (int)err(syscall1(SYS_SHM_OPEN, (uint64_t)(uintptr_t)&m));
}

int sys_shm_open_from(const char *name, int pid) {
    struct shm_open_msg m = { .name = name, .length = 0, .flags = SHM_FROM, .from_pid = pid };
    return (int)err(syscall1(SYS_SHM_OPEN, (uint64_t)(uintptr_t)&m));
}

int sys_pledge(unsigned promises) {
    return (int)err(syscall1(SYS_PLEDGE, promises));
}

int sys_unveil(const char *path, unsigned rights) {
    return (int)err(syscall2(SYS_UNVEIL, (uint64_t)(uintptr_t)path, rights));
}

int sys_shm_unlink(const char *name) {
    return (int)err(syscall1(SYS_SHM_UNLINK, (uint64_t)(uintptr_t)name));
}

// --- windowing -------------------------------------------------------

int sys_win_request(struct win_request_msg *req) {
    return (int)syscall1(SYS_WIN_REQUEST, (uint64_t)(uintptr_t)req);
}

int sys_poll_event(struct win_event *out) {
    return (int)err(syscall1(SYS_POLL_EVENT, (uint64_t)(uintptr_t)out));
}

int sys_wait_ready(uint32_t timeout_ms) {
    // NO retry loop, unlike sys_wait_event() below: a 0 here is an
    // answer ("not known ready"), not a "call again". Looping on it
    // would turn a timeout into a wait that never ends.
    //
    // The DEADLINE wake and the EVENT wake arrive as different numbers
    // -- scheduler_wake_timers() writes SYS_RETRY for a park that was
    // not SCHED_CHAN_TIMER, while win_events_push() wakes with 0 -- and
    // this call's contract is that the caller cannot tell them apart.
    // So fold them here rather than leaking a sentinel that means "call
    // again" to a caller that must not.
    int64_t r = syscall1(SYS_WAIT_READY, timeout_ms);
    if (r == SYS_RETRY) return 0;
    return (int)err(r);
}

int sys_wait_event(struct win_event *out) {
    int64_t r;
    // The kernel's documented retry contract, honoured here once rather
    // than in every client: 0 means "you were woken, ask again", not
    // "no event". See syscall_abi.h for why the kernel cannot hand the
    // event over at wake time. Each pass that finds nothing parks the
    // process again, so this consumes no CPU while waiting.
    do {
        r = syscall1(SYS_WAIT_EVENT, (uint64_t)(uintptr_t)out);
    } while (r == 0);
    return (int)err(r);
}

// --- sockets ---------------------------------------------------------

int sys_socket(int domain, int type, int protocol) {
    return (int)err(syscall3(SYS_SOCKET, (uint64_t)(int64_t)domain,
                             (uint64_t)(int64_t)type, (uint64_t)(int64_t)protocol));
}

int64_t sys_sendto(int fd, const void *buf, size_t len, uint32_t dst_ip, uint16_t dst_port) {
    return sys_sendto_from(fd, buf, len, 0, dst_ip, dst_port);
}

int64_t sys_sendto_from(int fd, const void *buf, size_t len, uint32_t src_ip,
                        uint32_t dst_ip, uint16_t dst_port) {
    struct net_msg m = { .buf = (uint64_t)(uintptr_t)buf, .len = (uint32_t)len,
                         .addr = dst_ip, .port = dst_port, .pad = 0,
                         .timeout_ms = 0, .dev = {0} };
    m.local = src_ip;
    return err(syscall2(SYS_SENDTO, (uint64_t)fd, (uint64_t)(uintptr_t)&m));
}

int64_t sys_recvfrom(int fd, void *buf, size_t cap, uint32_t *out_src,
                     uint16_t *out_port, unsigned timeout_ms) {
    return sys_recvfrom_at(fd, buf, cap, out_src, out_port, 0, timeout_ms);
}

int64_t sys_recvfrom_at(int fd, void *buf, size_t cap, uint32_t *out_src,
                        uint16_t *out_port, uint32_t *out_local, unsigned timeout_ms) {
    struct net_msg m = { .buf = (uint64_t)(uintptr_t)buf, .len = (uint32_t)cap,
                         .addr = 0, .port = 0, .pad = 0,
                         .timeout_ms = timeout_ms, .dev = {0} };
    // SYS_RETRY means "you were woken, ask again" -- from a frame
    // arriving, or from the deadline passing. Each pass re-runs the
    // whole call, which is why the DEADLINE lives on the socket rather
    // than being recomputed from `timeout_ms` here: otherwise every
    // wake would restart the clock and a busy network would make a
    // bounded wait unbounded. -EINTR is NOT retried: a signal is an
    // answer a caller may want to act on.
    int64_t r;
    do {
        r = syscall2(SYS_RECVFROM, (uint64_t)fd, (uint64_t)(uintptr_t)&m);
    } while (r == SYS_RETRY);
    int64_t rc = err(r);
    if (rc < 0 && sys_errno() == EAGAIN) return rc;
    if (rc >= 0 || m.addr) {   // an empty datagram has a sender; a network error a reporter
        if (out_src) *out_src = m.addr;
        if (out_port) *out_port = m.port;
        if (out_local) *out_local = m.local;
    }
    return rc;
}

int sys_connect(int fd, uint32_t ip, uint16_t port, unsigned timeout_ms) {
    struct net_msg m = { .buf = 0, .len = 0, .addr = ip, .port = port,
                         .pad = 0, .timeout_ms = timeout_ms, .dev = {0} };
    int64_t r;
    // Same retry contract as the receive: SYS_RETRY means "you were
    // woken, ask again", and the handler decides from the connection's
    // own state rather than restarting the handshake.
    do {
        r = syscall2(SYS_CONNECT, (uint64_t)fd, (uint64_t)(uintptr_t)&m);
    } while (r == SYS_RETRY);
    return (int)err(r);
}

int sys_listen(int fd, int backlog) {
    return (int)err(syscall2(SYS_LISTEN, (uint64_t)fd, (uint64_t)(int64_t)backlog));
}

int sys_accept(int fd, uint32_t *out_ip, uint16_t *out_port, unsigned timeout_ms) {
    struct net_msg m = { .buf = 0, .len = 0, .addr = 0, .port = 0,
                         .pad = 0, .timeout_ms = timeout_ms, .dev = {0} };
    int64_t r;
    do {
        r = syscall2(SYS_ACCEPT, (uint64_t)fd, (uint64_t)(uintptr_t)&m);
    } while (r == SYS_RETRY);
    int rc = (int)err(r);
    if (rc >= 0) {
        if (out_ip) *out_ip = m.addr;
        if (out_port) *out_port = m.port;
    }
    return rc;
}

int sys_bind(int fd, uint32_t addr, uint16_t port, const char *dev) {
    struct net_msg m = { .buf = 0, .len = 0, .addr = addr, .port = port,
                         .pad = 0, .timeout_ms = 0, .dev = {0} };
    for (unsigned i = 0; dev && dev[i] && i < sizeof m.dev - 1; i++) m.dev[i] = dev[i];
    return (int)err(syscall2(SYS_BIND, (uint64_t)fd, (uint64_t)(uintptr_t)&m));
}

int sys_net_config(const char *dev, uint32_t ip, uint32_t netmask, uint32_t gateway) {
    struct net_ifconfig req;
    for (unsigned i = 0; i < sizeof req.name; i++) req.name[i] = 0;
    for (unsigned i = 0; dev && dev[i] && i < sizeof req.name - 1; i++) req.name[i] = dev[i];
    req.ip = ip;
    req.netmask = netmask;
    req.gateway = gateway;
    req.flags = 0;
    return (int)err(syscall1(SYS_NET_CONFIG, (uint64_t)(uintptr_t)&req));
}

int sys_net_config_replace(const char *dev, uint32_t ip, uint32_t netmask, uint32_t gateway) {
    struct net_ifconfig req;
    for (unsigned i = 0; i < sizeof req.name; i++) req.name[i] = 0;
    for (unsigned i = 0; dev && dev[i] && i < sizeof req.name - 1; i++) req.name[i] = dev[i];
    req.ip = ip;
    req.netmask = netmask;
    req.gateway = gateway;
    req.flags = NET_IFC_CLEAR;
    return (int)err(syscall1(SYS_NET_CONFIG, (uint64_t)(uintptr_t)&req));
}

int sys_net_admin(const char *dev, unsigned flags) {
    struct net_ifconfig req;
    for (unsigned i = 0; i < sizeof req.name; i++) req.name[i] = 0;
    for (unsigned i = 0; dev && dev[i] && i < sizeof req.name - 1; i++) req.name[i] = dev[i];
    req.ip = req.netmask = req.gateway = 0;
    req.flags = flags;
    return (int)err(syscall1(SYS_NET_CONFIG, (uint64_t)(uintptr_t)&req));
}

int sys_net_link(const struct net_linkcfg *req) {
    return (int)err(syscall1(SYS_NET_LINK, (uint64_t)(uintptr_t)req));
}

int sys_input_inject(const struct input_inject *ev, int n) {
    return (int)err(syscall2(SYS_INPUT_INJECT, (uint64_t)(uintptr_t)ev, (uint64_t)n));
}

int sys_net_rename(const char *dev, const char *to) {
    struct net_rename req;
    for (unsigned i = 0; i < sizeof req.name; i++) req.name[i] = 0;
    for (unsigned i = 0; i < sizeof req.to; i++) req.to[i] = 0;
    for (unsigned i = 0; dev && dev[i] && i < sizeof req.name - 1; i++) req.name[i] = dev[i];
    for (unsigned i = 0; to && to[i] && i < sizeof req.to - 1; i++) req.to[i] = to[i];
    return (int)err(syscall1(SYS_NET_RENAME, (uint64_t)(uintptr_t)&req));
}

static int arp_call(uint64_t nr, const char *dev, uint32_t ip) {
    struct net_arp_probe req;
    for (unsigned i = 0; i < sizeof req.name; i++) req.name[i] = 0;
    for (unsigned i = 0; dev && dev[i] && i < sizeof req.name - 1; i++) req.name[i] = dev[i];
    req.ip = ip;
    return (int)err(syscall1(nr, (uint64_t)(uintptr_t)&req));
}

int sys_net_arp_probe(const char *dev, uint32_t ip) { return arp_call(SYS_NET_ARP_PROBE, dev, ip); }
int sys_net_arp_del(const char *dev, uint32_t ip) { return arp_call(SYS_NET_ARP_DEL, dev, ip); }

int sys_net_resolved(const char *name, uint32_t ip) {
    struct net_resolved req;
    for (unsigned i = 0; i < sizeof req.name; i++) req.name[i] = 0;
    for (unsigned i = 0; name && name[i] && i < sizeof req.name - 1; i++)
        req.name[i] = name[i];
    req.ip = ip;
    return (int)err(syscall1(SYS_NET_RESOLVED, (uint64_t)(uintptr_t)&req));
}

int64_t sys_send(int fd, const void *buf, size_t len) {
    return err(syscall3(SYS_SEND, (uint64_t)fd, (uint64_t)(uintptr_t)buf, (uint64_t)len));
}

int64_t sys_recv(int fd, void *buf, size_t len) {
    return err(syscall3(SYS_RECV, (uint64_t)fd, (uint64_t)(uintptr_t)buf, (uint64_t)len));
}

// --- machine info ----------------------------------------------------

int sys_pci_count(void) { return (int)syscall0(SYS_PCI_COUNT); }

int sys_pci_info(int index, struct pci_device *out) {
    return (int)err(syscall2(SYS_PCI_INFO, (uint64_t)(int64_t)index, (uint64_t)(uintptr_t)out));
}

// SYS_DEV_MAP_BAR. Returns the address the register file landed at, or
// -1 with errno set -- this file's usual contract, not the kernel's
// negative-errno one. EBUSY specifically means a ring-0 driver holds
// that device, which a would-be ring-3 driver must handle rather than
// retry (docs/design/umdf-design.md).
int64_t sys_dev_map_bar(int index, int bar) {
    return err(syscall2(SYS_DEV_MAP_BAR, (uint64_t)(int64_t)index,
                        (uint64_t)(int64_t)bar));
}

int sys_dev_claim(int index) {
    return (int)err(syscall1(SYS_DEV_CLAIM, (uint64_t)(int64_t)index));
}

int sys_dev_release(int index, unsigned flags) {
    return (int)err(syscall2(SYS_DEV_RELEASE, (uint64_t)(int64_t)index,
                             (uint64_t)flags));
}

int64_t sys_dev_dma_alloc(int index, uint64_t bytes, uint64_t *phys) {
    return err(syscall3(SYS_DEV_DMA_ALLOC, (uint64_t)(int64_t)index, bytes,
                        (uint64_t)(uintptr_t)phys));
}

int sys_dev_irq_enable(int index) {
    return (int)err(syscall1(SYS_DEV_IRQ_ENABLE, (uint64_t)(int64_t)index));
}

int64_t sys_snd_ring_map(uint64_t *addr) {
    return err(syscall1(SYS_SND_RING_MAP, (uint64_t)(uintptr_t)addr));
}

int sys_usb_isoch_open(struct usb_isoch_msg *m) {
    return (int)err(syscall1(SYS_USB_ISOCH_OPEN, (uint64_t)(uintptr_t)m));
}

int sys_usb_isoch_post(int slot, int ep, unsigned offset, unsigned len,
                       int ioc, unsigned count, unsigned stride) {
    struct usb_isoch_post_msg m;
    __builtin_memset(&m, 0, sizeof m);
    m.slot = (uint32_t)slot; m.ep = (uint32_t)ep;
    m.offset = offset; m.len = len; m.ioc = ioc ? 1 : 0;
    m.count = count; m.stride = stride;
    return (int)err(syscall1(SYS_USB_ISOCH_POST, (uint64_t)(uintptr_t)&m));
}

int sys_usb_isoch_post_lens(int slot, int ep, unsigned offset, unsigned stride,
                            int ioc, unsigned count, const uint16_t *lens) {
    struct usb_isoch_post_msg m;
    __builtin_memset(&m, 0, sizeof m);
    m.slot = (uint32_t)slot; m.ep = (uint32_t)ep;
    m.offset = offset; m.ioc = ioc ? 1 : 0;
    m.count = count; m.stride = stride;
    m.lens = (uint64_t)(uintptr_t)lens;
    return (int)err(syscall1(SYS_USB_ISOCH_POST, (uint64_t)(uintptr_t)&m));
}

int sys_usb_isoch_status(int slot, int ep) {
    return (int)err(syscall2(SYS_USB_ISOCH_STATUS, (uint64_t)slot, (uint64_t)ep));
}

int sys_usb_isoch_reap(int slot, int ep, uint16_t *lens, unsigned max) {
    struct usb_isoch_reap_msg m;
    __builtin_memset(&m, 0, sizeof m);
    m.slot = (uint32_t)slot; m.ep = (uint32_t)ep; m.max = max;
    m.lens = (uint64_t)(uintptr_t)lens;
    return (int)err(syscall1(SYS_USB_ISOCH_REAP, (uint64_t)(uintptr_t)&m));
}

int sys_usb_control(int slot, const uint8_t setup[8], void *buf,
                    unsigned len, int in) {
    struct usb_control_msg m;
    __builtin_memset(&m, 0, sizeof m);
    m.slot = (uint32_t)slot;
    m.len = len;
    m.in = in ? 1 : 0;
    m.buf = (uint64_t)(uintptr_t)buf;
    for (int i = 0; i < 8; i++) m.setup[i] = setup[i];
    return (int)err(syscall1(SYS_USB_CONTROL, (uint64_t)(uintptr_t)&m));
}

int sys_setpriority(int which, int who, int value) {
    return (int)err(syscall3(SYS_SETPRIORITY, (uint64_t)which, (uint64_t)who,
                             (uint64_t)value));
}

int sys_getpriority(int which, int who) {
    int64_t r = syscall2(SYS_GETPRIORITY, (uint64_t)which, (uint64_t)who);
    return is_err(r) ? (int)err(r) : 20 - (int)r;
}

int sys_getrlimit(int resource, struct sys_rlimit *out) {
    return (int)err(syscall2(SYS_GETRLIMIT, (uint64_t)resource, (uint64_t)(uintptr_t)out));
}

int sys_setrlimit(int resource, const struct sys_rlimit *in) {
    return (int)err(syscall2(SYS_SETRLIMIT, (uint64_t)resource, (uint64_t)(uintptr_t)in));
}

int sys_set_abort_msg(const char *buf, size_t cap) {
    return (int)err(syscall2(SYS_SET_ABORT_MSG, (uint64_t)(uintptr_t)buf, (uint64_t)cap));
}

int sys_sched_setscheduler(int pid, int policy, int prio) {
    return (int)err(syscall3(SYS_SCHED_SETSCHEDULER, (uint64_t)pid, (uint64_t)policy,
                             (uint64_t)prio));
}

int sys_sched_getscheduler(int pid) {
    return (int)err(syscall1(SYS_SCHED_GETSCHEDULER, (uint64_t)pid));
}

int sys_usb_claim(int slot) {
    return (int)err(syscall1(SYS_USB_CLAIM, (uint64_t)slot));
}

int sys_usb_release(int slot, unsigned flags) {
    return (int)err(syscall2(SYS_USB_RELEASE, (uint64_t)slot, flags));
}

static int dev_io(struct dev_io_msg *m) {
    return (int)syscall1(SYS_DEV_IO, (uint64_t)(uintptr_t)m);
}

int sys_dev_io_read(int index, int bar, uint32_t offset, int width,
                    uint32_t *out) {
    struct dev_io_msg m = { (uint32_t)index, (uint32_t)bar, offset,
                            (uint32_t)width, 0, 0 };
    int r = dev_io(&m);
    if (r == 0 && out) *out = m.value;
    return r;
}

int sys_dev_io_write(int index, int bar, uint32_t offset, int width,
                     uint32_t value) {
    struct dev_io_msg m = { (uint32_t)index, (uint32_t)bar, offset,
                            (uint32_t)width, 1, value };
    return dev_io(&m);
}

int sys_dev_irq_ack(int index) {
    return (int)err(syscall1(SYS_DEV_IRQ_ACK, (uint64_t)(int64_t)index));
}

int sys_snd_register(struct snd_register_msg *m) {
    return (int)err(syscall1(SYS_SND_REGISTER, (uint64_t)(uintptr_t)m));
}

int sys_snd_period(uint32_t pos) {
    return (int)err(syscall1(SYS_SND_PERIOD, pos));
}

int sys_cpu_info(struct cpu_info *out) {
    return (int)err(syscall1(SYS_CPU_INFO, (uint64_t)(uintptr_t)out));
}

int sys_getrandom(void *buf, unsigned long n) {
    return (int)err(syscall2(SYS_GETRANDOM, (uint64_t)(uintptr_t)buf, (uint64_t)n));
}

int sys_proc_info(int index, struct proc_info *out) {
    return (int)err(syscall2(SYS_PROC_INFO, (uint64_t)(int64_t)index,
                              (uint64_t)(uintptr_t)out));
}

int sys_proc_max(void) {
    struct query_proclimits q;
    if (sys_query_record(QUERY_PROCLIMITS, 0, &q, sizeof q) < (int)sizeof q) return 0;
    return (int)q.max_procs;
}

int sys_setting(struct setting_msg *msg) {
    return (int)err(syscall1(SYS_SETTING, (uint64_t)(uintptr_t)msg));
}

int sys_sysinfo(struct sys_info *out) {
    return (int)err(syscall1(SYS_SYSINFO, (uint64_t)(uintptr_t)out));
}

// THE CLOCK PAGE (abi/clock_abi.h): the kernel's clock conversion, read
// here with no syscall when the counter is the TSC. Asked for once per
// process; a kernel without one (an older one, booted as `previous`
// under a newer /bin) answers -ENOSYS and every read stays a syscall.
// Racing threads ask twice and store the same answer.
static const struct clock_page *g_clock_page;
static int g_clock_asked;

static const struct clock_page *clock_page(void) {
    if (!__atomic_load_n(&g_clock_asked, __ATOMIC_ACQUIRE)) {
        int64_t va = syscall0(SYS_CLOCK_PAGE);
        const struct clock_page *pg = 0;
        if (va > 0) {
            pg = (const struct clock_page *)(uintptr_t)va;
            if (pg->magic != CLOCK_PAGE_MAGIC || pg->version != CLOCK_PAGE_VERSION) pg = 0;
        }
        g_clock_page = pg;
        __atomic_store_n(&g_clock_asked, 1, __ATOMIC_RELEASE);
    }
    return g_clock_page;
}

// LFENCE first, so the counter is read after the loads before it, as
// Linux's vDSO does (rdtsc_ordered()).
static inline uint64_t rdtsc_ordered(void) {
    uint32_t lo, hi;
    __asm__ volatile ("lfence; rdtsc" : "=a"(lo), "=d"(hi) :: "memory");
    return ((uint64_t)hi << 32) | lo;
}

// The page's time and its ns per tick, or 0 when it cannot answer.
static int page_now(uint64_t *ns, uint32_t *coarse_ns) {
    const struct clock_page *pg = clock_page();
    if (!pg) return 0;
    for (;;) {
        uint32_t s = pg->seq;
        __asm__ volatile ("" ::: "memory");
        const struct clock_snap *c = &pg->snap[s & 1];
        if (c->mode != CLOCK_MODE_TSC) return 0;
        uint64_t t = clock_snap_ns(c, rdtsc_ordered());
        uint32_t coarse = c->coarse_ns;
        __asm__ volatile ("" ::: "memory");
        if (pg->seq == s) {
            *ns = t;
            if (coarse_ns) *coarse_ns = coarse;
            return 1;
        }
    }
}

unsigned long sys_ticks(void) {
    uint64_t ns;
    uint32_t coarse;
    if (page_now(&ns, &coarse) && coarse) return (unsigned long)(ns / coarse);
    return (unsigned long)syscall0(SYS_TICKS);
}

unsigned long long sys_monotonic_ns(void) {
    uint64_t ns;
    if (page_now(&ns, 0)) return ns;
    return (unsigned long long)syscall0(SYS_MONOTONIC_NS);
}

unsigned long long sys_monotonic_ns_syscall(void) {
    return (unsigned long long)syscall0(SYS_MONOTONIC_NS);
}

long sys_clock_page(void) {
    return (long)syscall0(SYS_CLOCK_PAGE);
}

int sys_crashtest(struct crash_msg *msg) {
    return (int)err(syscall1(SYS_CRASHTEST, (uint64_t)(uintptr_t)msg));
}

int sys_acpi_eval(struct acpi_eval_msg *msg) {
    return (int)err(syscall1(SYS_ACPI_EVAL, (uint64_t)(uintptr_t)msg));
}

unsigned long long sys_fs_generation(void) {
    return (unsigned long long)syscall0(SYS_FS_GENERATION);
}

int sys_eject(const char *disk) {
    return (int)err(syscall1(SYS_EJECT, (uint64_t)(uintptr_t)disk));
}

int sys_dev_watch(int op) {
    return (int)err(syscall1(SYS_DEV_WATCH, (uint64_t)(int64_t)op));
}

long long sys_fs_generation_of(const char *path) {
    return (long long)err(syscall1(SYS_FS_GENERATION_OF, (uint64_t)(uintptr_t)path));
}

int sys_fs_watch(const char *path) {
    return (int)syscall1(SYS_FS_WATCH, (uint64_t)(uintptr_t)path);
}

int sys_partedit(struct partedit_request *req) {
    return (int)err(syscall1(SYS_PARTEDIT, (uint64_t)(uintptr_t)req));
}

int sys_mkpart(const struct mkpart_request *req) {
    return (int)err(syscall1(SYS_MKPART, (uint64_t)(uintptr_t)req));
}

int sys_mount(const struct mount_request *req) {
    return (int)err(syscall1(SYS_MOUNT, (uint64_t)(uintptr_t)req));
}

int sys_mount_image(struct mount_request *req, const char *image) {
    req->flags |= SYS_MNT_IMAGE;
    return (int)err(syscall2(SYS_MOUNT, (uint64_t)(uintptr_t)req, (uint64_t)(uintptr_t)image));
}

int sys_mkfs(const struct mkfs_request *req) {
    return (int)err(syscall1(SYS_MKFS, (uint64_t)(uintptr_t)req));
}

int sys_mkfs_progress(const char *source, struct fs_check_progress *out) {
    struct mkfs_request req;
    __builtin_memset(&req, 0, sizeof req);
    for (size_t i = 0; source[i] && i + 1 < sizeof req.source; i++) req.source[i] = source[i];
    req.flags = MKFS_PROGRESS;
    return (int)err(syscall2(SYS_MKFS, (uint64_t)(uintptr_t)&req, (uint64_t)(uintptr_t)out));
}

int sys_fs_resize(struct fsresize_request *req) {
    return (int)err(syscall1(SYS_FS_RESIZE, (uint64_t)(uintptr_t)req));
}

int sys_fs_resize_progress(const char *source, struct fs_check_progress *out) {
    struct fsresize_request req;
    __builtin_memset(&req, 0, sizeof req);
    for (size_t i = 0; source[i] && i + 1 < sizeof req.source; i++) req.source[i] = source[i];
    req.flags = FSRESIZE_PROGRESS;
    return (int)err(syscall2(SYS_FS_RESIZE, (uint64_t)(uintptr_t)&req, (uint64_t)(uintptr_t)out));
}

int sys_fs_check(const char *path, unsigned flags, struct fs_check_result *out) {
    return (int)err(syscall3(SYS_FS_CHECK, (uint64_t)(uintptr_t)path, flags,
                             (uint64_t)(uintptr_t)out));
}

int sys_fs_check_progress(const char *path, struct fs_check_progress *out) {
    return (int)err(syscall3(SYS_FS_CHECK, (uint64_t)(uintptr_t)path, FSCK_PROGRESS,
                             (uint64_t)(uintptr_t)out));
}

int sys_fs_check_stop(const char *path) {
    return (int)err(syscall3(SYS_FS_CHECK, (uint64_t)(uintptr_t)path, FSCK_STOP, 0));
}

int sys_install_boot(const struct install_boot_request *req) {
    return (int)err(syscall1(SYS_INSTALL_BOOT, (uint64_t)(uintptr_t)req));
}

int sys_umount(const char *point) {
    return (int)err(syscall1(SYS_UMOUNT, (uint64_t)(uintptr_t)point));
}


int sys_diag(struct diag_msg *msg) {
    return (int)err(syscall1(SYS_DIAG, (uint64_t)(uintptr_t)msg));
}

int sys_modload(const char *path) {
    return (int)err(syscall1(SYS_MODLOAD, (uint64_t)(uintptr_t)path));
}

int sys_modunload(const char *name) {
    return (int)err(syscall1(SYS_MODUNLOAD, (uint64_t)(uintptr_t)name));
}

int sys_poweroff(int reboot) {
    return (int)err(syscall1(SYS_POWEROFF, (uint64_t)reboot));
}

int sys_shutdown_status(int op, struct shutdown_status *st) {
    return (int)err(syscall2(SYS_SHUTDOWN_STATUS, (uint64_t)op, (uint64_t)(uintptr_t)st));
}

int sys_kill(int pid, int sig) {
    return (int)err(syscall2(SYS_KILL, (uint64_t)(int64_t)pid,
                              (uint64_t)(int64_t)sig));
}

int sys_set_color(int fg, int bg) {
    return (int)err(syscall2(SYS_SET_COLOR, (uint64_t)(int64_t)fg, (uint64_t)(int64_t)bg));
}

// --- processes and pipes ----------------------------------------------

int sys_snd_open(void) { return (int)err(syscall0(SYS_SND_OPEN)); }
int sys_snd_ctl(int op) { return (int)err(syscall1(SYS_SND_CTL, (uint64_t)(int64_t)op)); }
int sys_snd_format(uint32_t rate, uint32_t bits) {
    return (int)err(syscall3(SYS_SND_CTL, SND_CTL_FORMAT, rate, bits));
}

int sys_pipe(int fds[2]) {
    return (int)err(syscall1(SYS_PIPE, (uint64_t)(uintptr_t)fds));
}

int sys_spawn(const char *path, const char *args, int stdout_fd) {
    // Passes `environ`, which is what makes a child inherit. This is
    // execv() to sys_spawn_env()'s execve() -- the kernel inherits
    // nothing, the library does it for you (abi/syscall_abi.h).
    return sys_spawn_env(path, args, stdout_fd, environ);
}

int sys_spawn_argv(const char *path, char *const *argv) {
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.argv = argv;
    o.env = environ;
    return sys_spawn_opts(path, &o);
}

int sys_spawn_env(const char *path, const char *args, int stdout_fd, char **env) {
    // 0 = inherit the caller's group, which is what every caller that
    // does not care about job control wants.
    return sys_spawn_group(path, args, stdout_fd, env, 0);
}

int sys_spawn_group(const char *path, const char *args, int stdout_fd,
                     char **env, int pgid) {
    return sys_spawn_flags(path, args, stdout_fd, env, pgid, 0);
}

int sys_spawn_flags(const char *path, const char *args, int stdout_fd,
                     char **env, int pgid, unsigned flags) {
    struct sys_spawn_opts o;
    sys_spawn_opts_init(&o);
    o.args = args;
    o.env = env;
    o.stdout_fd = stdout_fd;
    o.pgid = pgid;
    o.flags = flags;
    return sys_spawn_opts(path, &o);
}

// The argv vector, flattened: "a\0b\0", sized by LENGTH rather than
// env's double NUL, because an argument may be empty.
static char g_argblob[SPAWN_ARGSTR_MAX];
static volatile int g_argblob_held;

// 1 with `b` filled, or 0 with g_errno set: E2BIG past SPAWN_ARGS_MAX
// (or for an empty vector), ENOMEM if the mapping is refused.
static int flatten_argv(char *const *argv, struct spawn_blob *b) {
    size_t n = vec_bytes(argv);
    if (!n || n > SPAWN_ARGS_MAX) { g_errno = E2BIG; return 0; }
    if (!spawn_blob_reserve(b, g_argblob, sizeof g_argblob, &g_argblob_held, n)) return 0;
    spawn_blob_fill(b, argv);
    return 1;
}

void sys_spawn_opts_init(struct sys_spawn_opts *o) {
    o->args = 0;
    o->argv = 0;
    o->env = 0;
    o->stdin_fd = -1;
    o->stdout_fd = -1;
    o->stderr_fd = -1;
    o->pgid = 0;
    o->flags = 0;
    o->trace_ring = 0;
    o->promises = 0;
    o->uid = o->gid = 0;
    o->groups = 0;
    o->ngroups = 0;
    o->cred_flags = 0;
    o->session = 0;
    o->sigdefault = 0;
}

int sys_cred_grant(int pid, const char *path, char *const *argv, char **env) {
    struct spawn_blob blob = { 0 }, envb = { 0 };
    if (!flatten_argv(argv, &blob)) return -1;
    if (!flatten_env(env, SPAWN_ARGS_MAX - blob.len, &envb)) {
        spawn_blob_release(&blob);
        return -1;
    }
    struct cred_grant g;
    __builtin_memset(&g, 0, sizeof g);
    g.pid = pid;
    g.path = path;
    g.args = blob.p;
    g.args_len = (uint32_t)blob.len;
    g.env = envb.p;
    g.env_len = (uint32_t)envb.len;
    int64_t rc = syscall1(SYS_CRED_GRANT, (uint64_t)(uintptr_t)&g);
    spawn_blob_release(&blob);
    spawn_blob_release(&envb);
    return (int)err(rc);
}

int sys_spawn_opts(const char *path, const struct sys_spawn_opts *o) {
    struct spawn_msg msg;
    msg.path = path;
    msg.args = o->args;
    unsigned flags = o->flags;
    msg.args_len = 0;
    struct spawn_blob blob = { 0 }, envb = { 0 };
    if (o->argv) {
        if (!flatten_argv(o->argv, &blob)) return -1;
        msg.args = blob.p;
        msg.args_len = (uint32_t)blob.len;
        flags |= SPAWN_ARGV;
    }
    if (!flatten_env(o->env, SPAWN_ARGS_MAX - blob.len, &envb)) {
        spawn_blob_release(&blob);
        return -1;
    }
    // An EMPTY environment is still an environment: the blob is the
    // single terminating NUL, and the child gets envp[0] == NULL rather
    // than no envp at all. Passing NULL here would be "no environment",
    // which is what a kernel-side spawner means and not what a program
    // with an empty one means.
    msg.env = envb.p;
    msg.stdout_fd = o->stdout_fd;
    msg.stdin_fd = o->stdin_fd;
    msg.stderr_fd = o->stderr_fd;
    if (o->stderr_fd != -1) flags |= SPAWN_STDERR;
    msg.pgid = o->pgid;
    if (o->trace_ring) {
        msg.trace_ring = o->trace_ring;
        flags |= SPAWN_TRACE_RING;
    }
    msg.promises = o->promises;
    msg.reserved_sandbox = 0;
    msg.uid = o->uid;
    msg.gid = o->gid;
    msg.groups = o->groups;
    msg.ngroups = o->ngroups;
    msg.cred_flags = o->cred_flags;
    msg.session = o->session;
    if (o->session && (flags & SPAWN_CREDS)) flags |= SPAWN_SESSION;
    msg.sigdefault = o->sigdefault;
    if (o->sigdefault) flags |= SPAWN_SIGDEFAULT;
    msg.flags = flags;
    int64_t rc = syscall1(SYS_SPAWN, (uint64_t)(uintptr_t)&msg);
    // A KERNEL THAT PREDATES SPAWN_SIGDEFAULT refuses it the same way, and
    // resets every signal at a spawn anyway: drop the flag and go on.
    if (rc == -EINVAL && (flags & SPAWN_SIGDEFAULT)) {
        flags &= ~(unsigned)SPAWN_SIGDEFAULT;
        msg.flags = flags;
        rc = syscall1(SYS_SPAWN, (uint64_t)(uintptr_t)&msg);
    }

    // A KERNEL THAT PREDATES SPAWN_ARGV REFUSES THE FLAG (-EINVAL, its
    // rule for unknown bits). Fall back to the string form it does
    // know -- argv[1..] joined by spaces -- so a new userland on an old
    // kernel spawns as it always did instead of failing every command,
    // which is what stranded a machine mid-flash on 2026-09-10. What
    // the fallback loses is exactly what the vector added: an argument
    // holding a space arrives split.
    spawn_blob_release(&blob);   // the kernel has copied it either way
    if (rc == -EINVAL && (flags & SPAWN_ARGV)) {
        char line[SPAWN_ARGSTR_MAX];
        // A line that does not fit is REFUSED, never cut: a child
        // started with half its arguments is worse than one not started.
        size_t n = 0;
        for (int i = 1; o->argv[i]; i++) {
            const char *a = o->argv[i];
            size_t len = 0;
            while (a[len]) len++;
            if (n + (i > 1) + len + 1 > sizeof line) {
                spawn_blob_release(&envb);
                g_errno = E2BIG;
                return -1;
            }
            if (i > 1) line[n++] = ' ';
            for (size_t k = 0; k < len; k++) line[n++] = a[k];
        }
        line[n] = '\0';
        msg.args = n ? line : 0;
        msg.args_len = 0;
        msg.flags = flags & ~(unsigned)SPAWN_ARGV;
        rc = syscall1(SYS_SPAWN, (uint64_t)(uintptr_t)&msg);
    }
    spawn_blob_release(&envb);
    return (int)err(rc);
}


// `pid` may be -1 for "any child of mine" (SYS_WAITPID's ABI comment).
// Note the -1 RETURN then means "no children at all", which is
// permanent -- looping on it waits for something that cannot happen.
// SYS_EXEC takes SYS_SPAWN's message; the child-only fields stay at
// their "none" values, which the kernel insists on.
int sys_execve(const char *path, char *const argv[], char *const envp[]) {
    struct spawn_msg msg;
    msg.path = path;
    msg.args = 0;
    msg.args_len = 0;
    msg.flags = 0;
    struct spawn_blob blob = { 0 }, envb = { 0 };
    if (argv && argv[0]) {
        if (!flatten_argv(argv, &blob)) return -1;
        msg.args = blob.p;
        msg.args_len = (uint32_t)blob.len;
        msg.flags = SPAWN_ARGV;
    }
    if (!flatten_env(envp, SPAWN_ARGS_MAX - blob.len, &envb)) {
        spawn_blob_release(&blob);
        return -1;
    }
    msg.env = envb.p;
    msg.stdout_fd = -1;
    msg.stdin_fd = -1;
    msg.stderr_fd = -1;
    msg.pgid = 0;
    int64_t rc = syscall1(SYS_EXEC, (uint64_t)(uintptr_t)&msg);
    spawn_blob_release(&blob);   // only a FAILED exec returns here
    spawn_blob_release(&envb);
    return (int)err(rc);
}

int sys_waitpid(int pid, int *out_code) {
    int64_t r;
    // Same retry contract as sys_wait_event(): a 0 return means the
    // process was woken and should ask again, not that the child
    // exited. Each pass that finds it still running parks again, so
    // this consumes no CPU while waiting.
    //
    // **AND -EINTR IS RETRIED HERE RATHER THAN RETURNED**, which became
    // load-bearing the moment the kernel started sending SIGCHLD: a
    // parent with a SIGCHLD handler and no SA_RESTART is woken by its
    // OWN child's death, and returning -1 from the call that was
    // waiting for exactly that would be absurd. The caller asked to
    // wait for a specific child and nothing about a signal changes
    // that, so the wait continues -- which is what an EINTR loop around
    // waitpid() does in every Unix program that installs one.
    //
    // A caller that genuinely wants to be interrupted has
    // sys_waitpid_nohang(); this one blocks until it has an answer.
    do {
        r = syscall3(SYS_WAITPID, (uint64_t)(int64_t)pid,
                     (uint64_t)(uintptr_t)out_code, 0);
    } while (r == SYS_RETRY || r == -EINTR);
    return (int)err(r);
}

// waitpid() that a SIGNAL may interrupt: blocks like sys_waitpid(), but
// returns -EINTR instead of going back to sleep.
//
// **THE ONE WAIT A DOORBELL CAN REACH.** sys_waitpid() retries EINTR,
// which is right for a shell waiting on its own foreground job and
// wrong for a supervisor: init blocks here with nothing to do until a
// child dies, and a request arriving by signal has no child's death
// behind it. Retrying would put init straight back to sleep with the
// flag its handler just set unread -- which it did, silently, and read
// exactly like `service stop` doing nothing.
//
// A SEPARATE ENTRY POINT rather than a flag, for the same reason
// sys_waitpid_untraced() is one: the contracts differ in what a caller
// must handle afterwards, and -EINTR is a return the existing callers
// are written not to expect.
int sys_waitpid_intr(int pid, int *out_code) {
    int64_t r;
    // SYS_RETRY is still looped: it means "you were woken, ask again",
    // which is the kernel's parking contract and not an interruption.
    do {
        r = syscall3(SYS_WAITPID, (uint64_t)(int64_t)pid,
                     (uint64_t)(uintptr_t)out_code, 0);
    } while (r == SYS_RETRY);
    return (int)err(r);
}

// waitpid() that also returns when a child STOPS -- POSIX's WUNTRACED.
//
// A SEPARATE ENTRY POINT rather than a flag on sys_waitpid(), because
// the two have different contracts and the difference is easy to miss:
// this one can return with the child STILL ALIVE and unreaped, and a
// caller that treats every result as an exit would drop a suspended job
// on the floor. SIGNAL_IS_STOP() on the code is how a caller tells.
int sys_waitpid_untraced(int pid, int *out_code) {
    int64_t r;
    // -EINTR retried for the reason sys_waitpid() states: a shell
    // waiting on its foreground job is the process a SIGCHLD is aimed
    // at, and it must not have the wait fail underneath it.
    do {
        r = syscall3(SYS_WAITPID, (uint64_t)(int64_t)pid,
                     (uint64_t)(uintptr_t)out_code, SYS_WUNTRACED);
    } while (r == SYS_RETRY || r == -EINTR);
    return (int)err(r);
}

// Asks whether a child has exited OR stopped, without waiting.
//
// The combination `jobs` needs: a shell about to print a prompt has to
// notice a background job that finished AND one that suspended itself
// (a background reader stopped by SIGTTIN), and must not block on
// either -- there may be nothing to report at all.
int sys_waitpid_check(int pid, int *out_code) {
    return (int)err(syscall3(SYS_WAITPID, (uint64_t)(int64_t)pid,
                             (uint64_t)(uintptr_t)out_code,
                             SYS_WNOHANG | SYS_WUNTRACED));
}

int sys_setpgid(int pid, int pgid) {
    return (int)err(syscall2(SYS_SETPGID, (uint64_t)(int64_t)pid,
                             (uint64_t)(int64_t)pgid));
}

int sys_getpgid(int pid) {
    return (int)err(syscall1(SYS_GETPGID, (uint64_t)(int64_t)pid));
}

int sys_setsid(void) {
    return (int)err(syscall0(SYS_SETSID));
}

int sys_getsid(int pid) {
    return (int)err(syscall1(SYS_GETSID, (uint64_t)(int64_t)pid));
}

// SYS_REMOTE_LOG -- what a remote session did. The kernel KEEPS the
// record only where it can see the caller is remote, or where the
// caller names the peer it is serving, so a local caller costs a
// syscall and changes nothing (abi/syscall_abi.h).
int sys_remote_log(int kind, unsigned ip, const char *text) {
    return (int)syscall3(SYS_REMOTE_LOG, (uint64_t)kind, (uint64_t)ip,
                         (uint64_t)(uintptr_t)text);
}

int sys_sigaction(int sig, const struct k_sigaction *act, struct k_sigaction *old) {
    return (int)err(syscall3(SYS_SIGACTION, (uint64_t)(int64_t)sig,
                             (uint64_t)(uintptr_t)act, (uint64_t)(uintptr_t)old));
}

int sys_sigprocmask(int how, const uint64_t *set, uint64_t *old) {
    return (int)err(syscall3(SYS_SIGPROCMASK, (uint64_t)(int64_t)how,
                             (uint64_t)(uintptr_t)set, (uint64_t)(uintptr_t)old));
}

int sys_sigsuspend(const uint64_t *mask) {
    // ALWAYS FAILS, and -EINTR is the success case: it returns when a
    // signal arrived, which is the only thing it was ever waiting for.
    return (int)err(syscall1(SYS_SIGSUSPEND, (uint64_t)(uintptr_t)mask));
}

sighandler_t sys_signal(int sig, sighandler_t h) {
    struct k_sigaction act = {
        .handler = (uint64_t)(uintptr_t)h,
        // ONLY WITH A REAL HANDLER. SIG_DFL and SIG_IGN never return
        // anywhere, so a restorer beside one is a field the kernel would
        // have to decide to ignore -- and it does, but saying so twice
        // is how the two copies drift.
        .restorer = SIG_IS_HANDLER(h) ? (uint64_t)(uintptr_t)__sigrestore : 0,
        .flags    = SIG_IS_HANDLER(h) ? SA_RESTART : 0,
    };
    struct k_sigaction old;
    if (sys_sigaction(sig, &act, &old) < 0) return SIG_ERR;
    return (sighandler_t)(uintptr_t)old.handler;
}

int sys_tcsetpgrp(int fd, int pgid) {
    return (int)err(syscall2(SYS_TCSETPGRP, (uint64_t)(int64_t)fd,
                             (uint64_t)(int64_t)pgid));
}

int sys_tcgetpgrp(int fd) {
    return (int)err(syscall1(SYS_TCGETPGRP, (uint64_t)(int64_t)fd));
}

int sys_openpty(int *master_fd, int *slave_fd) {
    struct openpty_msg msg = {0};
    int r = (int)err(syscall1(SYS_OPENPTY, (uint64_t)(uintptr_t)&msg));
    if (r < 0) return r;
    if (master_fd) *master_fd = msg.master_fd;
    if (slave_fd)  *slave_fd  = msg.slave_fd;
    return 0;
}

int sys_tcgetsid(int fd) {
    return (int)err(syscall1(SYS_TCGETSID, (uint64_t)(int64_t)fd));
}

int sys_open_ctty(void) { return (int)err(syscall0(SYS_OPEN_CTTY)); }

int sys_tcgetattr(int fd, struct tty_termios *tio) {
    return (int)err(syscall2(SYS_TCGETATTR, (uint64_t)(int64_t)fd,
                             (uint64_t)(uintptr_t)tio));
}

int sys_tcsetattr(int fd, const struct tty_termios *tio) {
    return (int)err(syscall2(SYS_TCSETATTR, (uint64_t)(int64_t)fd,
                             (uint64_t)(uintptr_t)tio));
}

int sys_tcgetattr2(int fd, struct tty_termios2 *tio) {
    return (int)err(syscall2(SYS_TCGETATTR2, (uint64_t)(int64_t)fd,
                             (uint64_t)(uintptr_t)tio));
}

int sys_tcsetattr2(int fd, const struct tty_termios2 *tio) {
    return (int)err(syscall2(SYS_TCSETATTR2, (uint64_t)(int64_t)fd,
                             (uint64_t)(uintptr_t)tio));
}

// Raw mode, in one call, because every shell here wants exactly this and
// three copies of the same four lines is how they drift. ICANON and ECHO
// off, ISIG left ON: a shell still wants Ctrl-C to interrupt its jobs --
// it is the LINE EDITING it does for itself (kernel/lib/klineedit.c),
// not the signalling.
//
// Returns 0, or -1 with errno ENOTTY when fd is not a terminal -- which
// a caller may legitimately ignore, since a shell reading a pipe has
// nothing to configure.
int sys_set_nonblock(int fd, int on) {
    return (int)err(syscall2(SYS_SET_NONBLOCK, (uint64_t)(int64_t)fd,
                             (uint64_t)(int64_t)on));
}

int sys_dupfd(int fd, int min) {
    return (int)err(syscall2(SYS_DUPFD, (uint64_t)fd, (uint64_t)min));
}

int sys_fd_cloexec(int fd, int op) {
    return (int)err(syscall2(SYS_FD_CLOEXEC, (uint64_t)fd, (uint64_t)(int64_t)op));
}

int sys_chmod(const char *path, unsigned mode) {
    return (int)err(syscall2(SYS_CHMOD, (uint64_t)(uintptr_t)path, (uint64_t)mode));
}

int sys_ftruncate(int fd, unsigned long long size) {
    return (int)err(syscall2(SYS_FTRUNCATE, (uint64_t)(int64_t)fd, (uint64_t)size));
}

int sys_fcntl_lock(int fd, int cmd, struct sys_flock *fl) {
    int64_t r;
    // SETW parks, and is woken with SYS_RETRY to look again -- sys_read()'s
    // contract. A signal ends it with -EINTR, which goes to the caller.
    do {
        r = syscall3(SYS_FCNTL_LOCK, (uint64_t)(int64_t)fd, (uint64_t)(int64_t)cmd,
                     (uint64_t)(uintptr_t)fl);
    } while (r == SYS_RETRY);
    return (int)err(r);
}

int sys_utimens(const char *path, unsigned long long epoch, unsigned nsec) {
    return (int)err(syscall3(SYS_UTIMENS, (uint64_t)(uintptr_t)path, (uint64_t)epoch, (uint64_t)nsec));
}

int sys_futimens(int fd, unsigned long long epoch, unsigned nsec) {
    return (int)err(syscall3(SYS_FUTIMENS, (uint64_t)(int64_t)fd, (uint64_t)epoch, (uint64_t)nsec));
}

int sys_utime(const char *path, unsigned long long epoch) {
    return (int)err(syscall2(SYS_UTIME, (uint64_t)(uintptr_t)path, (uint64_t)epoch));
}

int sys_fchmod(int fd, unsigned mode) {
    return (int)err(syscall2(SYS_FCHMOD, (uint64_t)(int64_t)fd, (uint64_t)mode));
}

int sys_chown(const char *path, unsigned uid, unsigned gid) {
    return (int)err(syscall3(SYS_CHOWN, (uint64_t)(uintptr_t)path, (uint64_t)uid, (uint64_t)gid));
}

int sys_fchown(int fd, unsigned uid, unsigned gid) {
    return (int)err(syscall3(SYS_FCHOWN, (uint64_t)(int64_t)fd, (uint64_t)uid, (uint64_t)gid));
}

unsigned sys_umask(unsigned mask) { return (unsigned)syscall1(SYS_UMASK, (uint64_t)mask); }

int sys_statx(const char *path, struct sys_statx *out) {
    return (int)err(syscall3(SYS_STATX, (uint64_t)(uintptr_t)path, 0, (uint64_t)(uintptr_t)out));
}

int sys_fstatx(int fd, struct sys_statx *out) {
    return (int)err(syscall3(SYS_STATX, 0, (uint64_t)(int64_t)fd, (uint64_t)(uintptr_t)out));
}


int sys_isatty(int fd) {
    struct sys_stat st;
    if (sys_fstat(fd, &st) < 0) return 0;
    return (st.flags & SYS_STAT_TTY) ? 1 : 0;
}

int sys_tcgetwinsz(int fd, struct tty_winsize *ws) {
    return (int)err(syscall2(SYS_TCGETWINSZ, (uint64_t)(int64_t)fd,
                             (uint64_t)(uintptr_t)ws));
}

int sys_tcsetwinsz(int fd, const struct tty_winsize *ws) {
    return (int)err(syscall2(SYS_TCSETWINSZ, (uint64_t)(int64_t)fd,
                             (uint64_t)(uintptr_t)ws));
}

int sys_tty_raw(int fd) {
    struct tty_termios tio;
    if (sys_tcgetattr(fd, &tio) < 0) return -1;
    tio.lflag &= ~(uint32_t)(TTY_ICANON | TTY_ECHO);
    tio.lflag |= TTY_ISIG;
    return sys_tcsetattr(fd, &tio);
}

int sys_sleep_ms(int ms) {
    return (int)err(syscall1(SYS_SLEEP, (uint64_t)(int64_t)ms));
}

int sys_waitpid_nohang(int pid, int *out_code) {
    // NO retry loop, deliberately: SYS_RETRY is the answer here ("still
    // running"), not a signal to ask again. Looping on it is exactly the
    // mistake that turned this call into a block.
    // SYS_RETRY passes through untouched -- err() ignores it, which is
    // what keeps "still running" distinct from a failure here.
    return (int)err(syscall3(SYS_WAITPID, (uint64_t)(int64_t)pid,
                             (uint64_t)(uintptr_t)out_code, SYS_WNOHANG));
}

int sys_console_size(int *cols) {
    // Rows in the low 32 bits, columns in the high 32 -- two small
    // numbers in one return value, so there is no user-memory copy to
    // validate. See SYS_CONSOLE_SIZE in abi/syscall_abi.h.
    uint64_t packed = (uint64_t)sys_call(SYS_CONSOLE_SIZE, 0, 0, 0);
    if (cols) *cols = (int)(packed >> 32);
    return (int)(packed & 0xFFFFFFFFu);
}
