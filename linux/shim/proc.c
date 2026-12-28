// Threads, processes, signals and the futex.
#include "shim.h"
#include "signal_abi.h"
#include "proc_info.h"

#define CLONE_VM 0x100
#define CLONE_FS 0x200
#define CLONE_FILES 0x400
#define CLONE_SIGHAND 0x800
#define CLONE_THREAD 0x10000
#define CLONE_SYSVSEM 0x40000
#define CLONE_SETTLS 0x80000
#define CLONE_PARENT_SETTID 0x100000
#define CLONE_CHILD_CLEARTID 0x200000

#define FUTEX_WAIT_BITSET 9
#define FUTEX_WAKE 1
#define FUTEX_ALL 0xFFFFFFFFu
#define MONOTONIC 1

// --- the futex ---------------------------------------------------------------------
//
// NEVER the PRIVATE kind: SaunaOS names a word by its frame, so any word may
// be one another process waits on.

struct lx_ts { int64_t sec, nsec; };
struct lx_sigaction { uint64_t handler, flags, restorer, mask; };

LX_CALL(futex_wait) {
    if (a1 & 3) return -EINVAL;
    int ms = (int)a3;
    if (ms <= 0) return lx6(__NR_futex, (long)a1, FUTEX_WAIT_BITSET, (long)(uint32_t)a2, 0, 0, FUTEX_ALL);
    struct lx_ts t;    // an absolute deadline, as the BITSET form takes
    lx2(__NR_clock_gettime, MONOTONIC, &t);
    t.sec += ms / 1000;
    t.nsec += (ms % 1000) * 1000000l;
    if (t.nsec >= 1000000000l) { t.nsec -= 1000000000l; t.sec++; }
    return lx6(__NR_futex, (long)a1, FUTEX_WAIT_BITSET, (long)(uint32_t)a2, (long)&t, 0, FUTEX_ALL);
}

LX_CALL(futex_wake) {
    (void)a3;
    int n = (int)a2;
    return lx3(__NR_futex, a1, FUTEX_WAKE, n > 0 ? n : 0x7FFFFFFF);
}

// Every source this names on SaunaOS (input, the network, a child's exit)
// is the kernel's own event queue, which a program has none of here: what
// bumps the word on Linux is the other side of a channel, itself.
LX_CALL(wakeword) { (void)a1; (void)a2; (void)a3; return 0; }

// --- threads --------------------------------------------------------------------------
//
// A thread's record says when it has ended: Linux clears one word per thread
// as its very last act on the address space, and wakes it. That word is
// `tid` here until the thread names one of its own (SYS_SET_TID_ADDRESS, by
// which pthread.c frees a detached thread's stack), and then `clear`
// points a joiner at the new one.
struct lx_thread {
    struct lx_thread *next;
    volatile int tid;            // Linux's CLEARTID word at first
    volatile int *volatile clear;
    int id, code, detached;
};

static struct lx_thread *g_threads, *g_spare;
static volatile int g_threads_lock;

static struct lx_thread *record_new(void) {   // locked
    if (!g_spare) {
        long p = lx6(__NR_mmap, 0, 4096, 3, 0x22, -1, 0);
        if (p < 0 && p > -4096) return 0;
        struct lx_thread *t = (struct lx_thread *)p;
        for (size_t i = 0; i < 4096 / sizeof *t; i++) { t[i].next = g_spare; g_spare = &t[i]; }
    }
    struct lx_thread *t = g_spare;
    g_spare = t->next;
    lx_zero(t, sizeof *t);
    return t;
}

static int ended(struct lx_thread *t) { return *__atomic_load_n(&t->clear, __ATOMIC_ACQUIRE) == 0; }

static struct lx_thread **find_link(int id) {   // locked
    struct lx_thread **pp = &g_threads;
    while (*pp && (*pp)->id != id) pp = &(*pp)->next;
    return pp;
}

static void record_drop(struct lx_thread **pp) {   // locked
    struct lx_thread *t = *pp;
    *pp = t->next;
    t->next = g_spare;
    g_spare = t;
}

// A detached thread's record is nobody's to read once `clear` may point into
// memory pthread.c has freed, so it is dropped as the thread leaves.

__attribute__((naked)) static long thread_clone(long flags, void *stack, volatile int *ptid,
                                                volatile int *ctid, void *tls) {
    (void)flags; (void)stack; (void)ptid; (void)ctid; (void)tls;
    // The child starts on its own stack, on which the entry and its argument
    // wait; it calls the entry as a function, 16-aligned, and never returns.
    __asm__ (
        "mov %rcx, %r10\n\t"
        "mov $56, %eax\n\t"          // __NR_clone
        "syscall\n\t"
        "test %eax, %eax\n\t"
        "jz 1f\n\t"
        "ret\n"
        "1:\n\t"
        "xor %ebp, %ebp\n\t"
        "pop %rax\n\t"
        "pop %rdi\n\t"
        "call *%rax\n\t"
        "xor %edi, %edi\n\t"
        "mov $60, %eax\n\t"          // __NR_exit
        "syscall\n\t"
        "ud2");
}

LX_CALL(thread_create) {
    (void)a2; (void)a3;
    const struct thread_create_msg *m = (const struct thread_create_msg *)a1;
    uint64_t *sp = (uint64_t *)(uintptr_t)(m->stack_top & ~15ull);
    *--sp = m->arg;
    *--sp = m->entry;
    lx_lock(&g_threads_lock);
    for (struct lx_thread **pp = &g_threads; *pp; )      // detached, and gone without a word of its own
        if ((*pp)->detached && (*pp)->clear == &(*pp)->tid && ended(*pp)) record_drop(pp);
        else pp = &(*pp)->next;
    struct lx_thread *t = record_new();
    if (!t) { lx_unlock(&g_threads_lock); return -EAGAIN; }
    t->clear = &t->tid;
    t->tid = -1;                 // "running" until Linux writes the id
    t->detached = m->detached;
    long id = thread_clone(CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD | CLONE_SYSVSEM |
                           CLONE_SETTLS | CLONE_PARENT_SETTID | CLONE_CHILD_CLEARTID,
                           sp, &t->tid, &t->tid, (void *)(uintptr_t)m->tls);
    if (id < 0) {
        t->next = g_spare;
        g_spare = t;
    } else {                     // still locked: the thread cannot look for itself first
        t->id = (int)id;
        t->next = g_threads;
        g_threads = t;
    }
    lx_unlock(&g_threads_lock);
    return id;
}

LX_CALL(gettid) { (void)a1; (void)a2; (void)a3; return lx0(__NR_gettid); }

LX_CALL(set_tid_address) {
    (void)a2; (void)a3;
    volatile int *word = (volatile int *)a1;
    int id = (int)lx0(__NR_gettid);
    lx_lock(&g_threads_lock);
    struct lx_thread *t = *find_link(id);
    if (t && word) {
        __atomic_store_n(&t->clear, word, __ATOMIC_RELEASE);
        lx1(__NR_set_tid_address, word);
        // A joiner on the old word looks again. CHANGED as well as woken: one
        // that has read it and not yet parked would sleep on it for ever.
        __atomic_store_n(&t->tid, 0, __ATOMIC_RELEASE);
        lx3(__NR_futex, &t->tid, FUTEX_WAKE, 0x7FFFFFFF);
    } else if (!t) lx1(__NR_set_tid_address, word);
    lx_unlock(&g_threads_lock);
    return id;
}

LX_CALL(thread_exit) {
    (void)a2; (void)a3;
    int id = (int)lx0(__NR_gettid);
    if (id == (int)lx0(__NR_getpid)) lx1(__NR_exit_group, a1);   // the initial thread ends the process
    lx_lock(&g_threads_lock);
    struct lx_thread **pp = find_link(id);
    if (*pp) {
        (*pp)->code = (int)a1;
        // A record in use as the CLEARTID word must outlive this thread: it
        // stays listed, and the next create sweeps it.
        if ((*pp)->detached && (*pp)->clear != &(*pp)->tid) record_drop(pp);
    }
    lx_unlock(&g_threads_lock);
    lx1(__NR_exit, 0);
    return 0;
}

LX_CALL(thread_join) {
    (void)a2; (void)a3;
    int id = (int)a1;
    if (id == (int)lx0(__NR_gettid)) return -ESRCH;
    for (;;) {
        lx_lock(&g_threads_lock);
        struct lx_thread **pp = find_link(id), *t = *pp;
        if (!t || t->detached) { lx_unlock(&g_threads_lock); return -ESRCH; }
        if (ended(t)) {
            int code = t->code;
            record_drop(pp);
            lx_unlock(&g_threads_lock);
            return code;
        }
        volatile int *w = t->clear;
        int seen = *w;
        lx_unlock(&g_threads_lock);
        if (seen) lx_wait_word(w, seen);
    }
}

LX_CALL(thread_detach) {
    (void)a2; (void)a3;
    lx_lock(&g_threads_lock);
    struct lx_thread **pp = find_link((int)a1), *t = *pp;
    int rc = !t || t->detached ? -ESRCH : 0;
    if (rc == 0) {
        t->detached = 1;
        if (ended(t)) record_drop(pp);
    }
    lx_unlock(&g_threads_lock);
    return rc;
}

LX_CALL(set_tls) {
    (void)a2; (void)a3;
    return lx2(__NR_arch_prctl, 0x1002 /* ARCH_SET_FS */, a1);
}

// --- this process -----------------------------------------------------------------------

LX_CALL(exit)   { (void)a2; (void)a3; for (;;) lx1(__NR_exit_group, a1); }
LX_CALL(getpid) { (void)a1; (void)a2; (void)a3; return lx0(__NR_getpid); }
LX_CALL(yield)  { (void)a1; (void)a2; (void)a3; return lx0(__NR_sched_yield); }

LX_CALL(fork) {
    (void)a1; (void)a2; (void)a3;
    long pid = lx6(__NR_clone, LX_SIGCHLD, 0, 0, 0, 0, 0);
    if (pid == 0) {              // one thread, whose siblings' records mean nothing here
        g_threads = 0;
        g_threads_lock = 0;
    }
    return pid;
}

LX_CALL(setpgid) { (void)a3; return lx2(__NR_setpgid, a1, a2); }
LX_CALL(getpgid) { (void)a2; (void)a3; return lx1(__NR_getpgid, a1); }
LX_CALL(setsid)  { (void)a1; (void)a2; (void)a3; return lx0(__NR_setsid); }
LX_CALL(getsid)  { (void)a2; (void)a3; return lx1(__NR_getsid, a1); }

// --- starting another -------------------------------------------------------------------

// argv and envp out of the message's blobs, then execve(). Runs in the
// child (or the caller, for SYS_EXEC), whose memory is its own copy, so the
// pointers' mapping is never given back: the exec drops it, or the exit.
int64_t lx_exec_msg(const void *msg) {
    const struct spawn_msg *m = msg;
    char path[LX_PATH_MAX], line[SPAWN_ARGSTR_MAX];
    int argc = 0, envc = 0, rc = lx_path(m->path, path);
    if (rc < 0) return rc;
    // Room for both vectors: an argument or a variable is a byte at least.
    size_t most = 4 + (m->flags & SPAWN_ARGV ? m->args_len : sizeof line);
    size_t argn = most;
    for (const char *e = m->env; e && *e; e += lx_len(e) + 1) most++;
    long mem = lx6(__NR_mmap, 0, (long)(most * sizeof(char *)), 3, 0x22, -1, 0);
    if (mem < 0 && mem > -4096) return mem;
    const char **argv = (const char **)mem, **envp = argv + argn - 1;
    if (m->flags & SPAWN_ARGV) {
        for (uint32_t at = 0; at < m->args_len; at += (uint32_t)lx_len(m->args + at) + 1) {
            argv[argc++] = m->args + at;
        }
    } else {
        argv[argc++] = m->path;
        size_t n = m->args ? lx_len(m->args) : 0;
        if (n >= sizeof line) return -E2BIG;
        if (n) lx_copy(line, m->args, n);
        line[n] = '\0';
        for (char *p = line; *p; ) {
            while (*p == ' ' || *p == '\t') *p++ = '\0';
            if (!*p) break;
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
        }
    }
    argv[argc] = 0;
    for (const char *e = m->env; e && *e; e += lx_len(e) + 1) envp[envc++] = e;
    envp[envc] = 0;
    return lx3(__NR_execve, path, argv, envp);
}

static int to_fd(int fd) {     // where a message's stdout or stderr goes; the logs are stderr here
    return fd == SPAWN_FD_LOG || fd == SPAWN_FD_KMSG ? 2 : fd;
}

static void child(const struct spawn_msg *m, int report) {
    int want[3] = { m->stdin_fd, to_fd(m->stdout_fd), m->flags & SPAWN_STDERR ? to_fd(m->stderr_fd) : -1 };
    int64_t rc = 0;
    // Copies above the standard three first, so placing one cannot close
    // another that has yet to be placed.
    for (int i = 0; i < 3 && rc >= 0; i++)
        if (want[i] >= 0) rc = want[i] = (int)lx3(__NR_fcntl, want[i], 1030 /* F_DUPFD_CLOEXEC */, 10);
    for (int i = 0; i < 3 && rc >= 0; i++)
        if (want[i] >= 0) rc = lx2(__NR_dup2, want[i], i);
    if (rc >= 0 && (m->flags & SPAWN_SETSID)) rc = lx0(__NR_setsid);
    else if (rc >= 0 && m->pgid) rc = lx2(__NR_setpgid, 0, m->pgid == PGID_NEW ? 0 : m->pgid);
    if (rc >= 0) {
        // Only 0, 1 and 2 cross a spawn: the rest close as the program starts.
        lx3(__NR_close_range, 3, ~0u, 4 /* CLOSE_RANGE_CLOEXEC */);
        for (int s = 1; (m->flags & SPAWN_SIGDEFAULT) && s <= SIGNAL_MAX; s++) {
            struct lx_sigaction dfl = { 0 };     // an exec keeps what is IGNORED
            if (m->sigdefault & (1u << s)) lx4(__NR_rt_sigaction, s, &dfl, 0, 8);
        }
        uint64_t none = 0;       // a thread's blocked signals are not the child's
        lx4(__NR_rt_sigprocmask, 2, &none, 0, 8);
        rc = lx_exec_msg(m);
    }
    int err = (int)rc;
    lx3(__NR_write, report, &err, sizeof err);
    lx1(__NR_exit_group, 127);
}

// A descriptor the child could read (or write), or none named.
static int faces(int fd, int writing) {
    if (fd < 0) return 1;
    long fl = lx3(__NR_fcntl, fd, 3 /* F_GETFL */, 0);
    return fl >= 0 && ((fl & LX_O_RDWR) || !(fl & LX_O_WRONLY) == !writing);
}

LX_CALL(spawn) {
    (void)a2; (void)a3;
    const struct spawn_msg *m = (const struct spawn_msg *)a1;
    // Refused rather than dropped, as SaunaOS refuses a flag it does not know:
    // a trace, a stopped start and another user are the kernel's own.
    if (m->flags & ~(uint32_t)SPAWN_FLAGS_ALL) return -EINVAL;
    if (m->flags & (SPAWN_TRACE | SPAWN_TRACE_RING | SPAWN_TRACE_FOLLOW | SPAWN_STOPPED | SPAWN_ELEVATED | SPAWN_FOREGROUND))
        return -ENOTSUP;
    // SPAWN_SANDBOX is taken and not held, exactly as pledge() is (misc.c).
    if ((m->flags & SPAWN_CREDS) && m->uid != (uint32_t)lx0(__NR_getuid)) return -EPERM;
    if (!faces(m->stdin_fd, 0) || !faces(m->stdout_fd, 1) ||
        ((m->flags & SPAWN_STDERR) && !faces(m->stderr_fd, 1))) return -EBADF;
    int err = 0, p[2];
    long rc = lx2(__NR_pipe2, p, LX_O_CLOEXEC);
    if (rc < 0) return rc;
    long pid = lx6(__NR_clone, LX_SIGCHLD, 0, 0, 0, 0, 0);
    if (pid == 0) {
        if (m->flags & SPAWN_DETACH) {        // nobody's child: its parent leaves at once
            int inner = (int)lx6(__NR_clone, LX_SIGCHLD, 0, 0, 0, 0, 0);
            if (inner) {
                lx3(__NR_write, p[1], &inner, sizeof inner);   // its pid, or why there is none
                lx1(__NR_exit_group, 0);
            }
        }
        child(m, p[1]);
    }
    lx1(__NR_close, p[1]);
    if (pid > 0) {               // the pipe ends when the program starts, or says why it did not
        long n;
        int said, first = (int)pid;
        while ((n = lx3(__NR_read, p[0], &said, sizeof said)) == (long)sizeof said || n == -EINTR)
            if (n > 0) { if (said < 0) err = said; else first = said; }
        if (err || (m->flags & SPAWN_DETACH)) lx4(__NR_wait4, pid, 0, 0, 0);
        pid = first;
    }
    lx1(__NR_close, p[0]);
    return pid < 0 ? pid : err ? err : pid;
}

LX_CALL(exec) { (void)a2; (void)a3; return lx_exec_msg((const void *)a1); }

LX_CALL(waitpid) {
    int st = 0, *out = (int *)a2;
    int opt = (a3 & SYS_WNOHANG ? 1 : 0) | (a3 & SYS_WUNTRACED ? 2 : 0);
    long pid = lx4(__NR_wait4, (int)a1, &st, opt, 0);
    if (pid == 0) return SYS_RETRY;       // still running
    if (pid < 0) return pid;
    int sig = st & 0x7F;
    int code = (st & 0xFF) == 0x7F ? SIGNAL_STOP_BASE + ((st >> 8) & 0xFF)
             : sig ? SIGNAL_EXIT_BASE + sig : (st >> 8) & 0xFF;
    if (out) *out = code;
    // An exit takes the program's shared names with it, and who watches the
    // counter for that (base/uchan.h's server) is told here: at the reap, the
    // first moment the pid is really gone.
    if (!SIGNAL_IS_STOP(code)) lx_shm_moved();
    return pid;
}

LX_CALL(kill) {
    (void)a3;
    int pid = (int)a1;
    return pid == -1 ? -EINVAL : lx2(__NR_kill, pid, (int)a2);   // -1 is everybody on Linux
}

// --- signals ------------------------------------------------------------------------------

#define LX_SA_RESTORER 0x04000000ull
#define LX_SA_RESTART  0x10000000ull

// The program's own restorer makes SaunaOS's SYS_SIGRETURN; the frame here
// is Linux's, so it goes back through Linux's.
__attribute__((naked)) static void restore(void) {
    __asm__ ("mov $15, %eax\n\tsyscall\n\tud2");   // __NR_rt_sigreturn
}

// SaunaOS's bit for signal n is 1 << n; Linux's is 1 << (n - 1).
static uint64_t to_host(uint64_t m) { return (m & 0xFFFFFFFEull) >> 1; }
static uint64_t from_host(uint64_t m) { return (m & 0x7FFFFFFFull) << 1; }

LX_CALL(sigaction) {
    const struct k_sigaction *act = (const struct k_sigaction *)a2;
    struct k_sigaction *old = (struct k_sigaction *)a3;
    if (!SIGNAL_VALID((int)a1)) return -EINVAL;
    if (act && SIGNAL_UNIGNORABLE((int)a1)) return -EPERM;
    if (act && SIG_IS_HANDLER(act->handler) && !act->restorer) return -EINVAL;
    if (act && (act->flags & ~(uint32_t)SA_RESTART)) return -EINVAL;
    struct lx_sigaction n = { 0 }, o = { 0 };
    if (act) {
        n.handler = act->handler;
        n.flags = LX_SA_RESTORER | (act->flags & SA_RESTART ? LX_SA_RESTART : 0);
        n.restorer = (uint64_t)(uintptr_t)restore;
        n.mask = to_host(act->mask);
    }
    long rc = lx4(__NR_rt_sigaction, a1, act ? &n : 0, &o, 8);
    if (rc == 0 && old) {
        lx_zero(old, sizeof *old);
        old->handler = o.handler;
        old->flags = o.flags & LX_SA_RESTART ? SA_RESTART : 0;
        old->mask = (uint32_t)from_host(o.mask);
        old->restorer = SIG_IS_HANDLER(o.handler) ? o.restorer : 0;
    }
    return rc;
}

LX_CALL(sigprocmask) {
    const uint64_t *set = (const uint64_t *)a2;
    uint64_t *old = (uint64_t *)a3, n = set ? to_host(*set) : 0, o = 0;
    long rc = lx4(__NR_rt_sigprocmask, a1, set ? &n : 0, &o, 8);   // SIG_BLOCK.. are Linux's numbers
    if (rc == 0 && old) *old = from_host(o);
    return rc;
}

LX_CALL(sigsuspend) {
    (void)a2; (void)a3;
    uint64_t n = to_host(*(const uint64_t *)a1);
    return lx2(__NR_rt_sigsuspend, &n, 8);
}
