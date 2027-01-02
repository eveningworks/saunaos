// The file-descriptor namespace, and the syscalls every kind of
// descriptor shares -- read, write, lseek, fstat, close, dup.
//
// One table for files, sockets and pipe ends, as in real Unix rather
// than a parallel table per kind: SYS_CLOSE and fd_release_all() only
// ever look at `used` and `owner_pml4`, so a new kind costs them
// nothing. Each entry records which process owns it BY CR3, which is
// what stops one process reading, writing or closing another's fds --
// the same isolation trick the legacy heap and window state use.
//
// SYS_WRITE and SYS_READ live here rather than with the filesystem
// because all they do is ROUTE: through the description's ops (struct
// fd_ops, syscalls.h), which the subsystem owning each kind of stream
// defines -- file_fd_ops in kernel/fs/, a pipe's in pipe.c, a socket's
// in kernel/net/, a terminal's in kernel/tty/.
#include "flock.h"   // a close, an exit and an exec reach the process's file locks
#include "shm.h"       // whose a shared object is
#include "syscalls.h"
#include "caltime.h" // cal_epoch_to_rtc()
#include "cred.h"     // a pipe's owner in SYS_STATX
#include "syscall_abi.h"
#include "klog.h"
#include "heap.h"  // bounce buffers come from here, not the stack
#include "vmm.h"
#include "tty.h" // terminals -- fd 0 is one, and so is a pty end
#include "net.h"     // net_sock_peer() -- fd_peer_ip()
#include "string.h"
#include "klimit.h"
#include "lockstat.h"   // SPINLOCK_COUNTED: the fd lock, `fd` in `lockstat`
#include "bkl.h"
#include "percpu.h"      // this_cpu(): the core's own bounce buffer        // a lock-free call's last put takes it (put_lockless())

// A BOUNCE BUFFER FOR ONE TRANSFER, sized to what this call actually
// needs rather than to the maximum.
//
// Every read and write op used to ask for SYS_WRITE_MAX flat. That was
// harmless while the cap was 1 KiB and is not now that it is 64: a
// one-byte console write would reserve 64 KiB, and a 64 KiB allocation
// wants sixteen CONTIGUOUS frames, which a fragmented pool can refuse.
//
// So it asks for `*len` and HALVES down to a 1 KiB floor on failure,
// reporting back how much it got. The caller then moves less -- a SHORT
// transfer, which every caller here already handles, because libsys
// loops a write to completion and a short read is Unix's rule
// everywhere. A fragmented heap therefore costs throughput rather than
// turning a write into -ENOMEM.
//
// A LARGE ONE IS KEPT FOR THE NEXT CALL OF ITS SIZE: one buffer per
// power-of-two class from 64 KiB to SYS_WRITE_MAX, under 2 MiB in all --
// NT's lookaside list, one deep. A buffer past the heap's 64 KiB growth
// unit is a fresh contiguous region from pmm and goes back on kfree(), so
// every 64 KiB read paid for both: ~20 us against a 7 us copy in a KVM
// guest (/tests/syscall_bench) -- and no difference on the ASUS, so the
// cost is the guest's, probably first touches of fresh frames. Taken and returned by atomic exchange, so a
// holder that sleeps in its transfer just leaves the slot empty for the
// next caller's kmalloc(). Not under KASAN, where kfree()'s poison is the
// point.
#define BOUNCE_SMALL   (32 * 1024)   // at or below: the heap's bins are cheap
#define BOUNCE_CLASS0  (64 * 1024)
#define BOUNCE_CLASSES 5
_Static_assert((uint64_t)BOUNCE_CLASS0 << (BOUNCE_CLASSES - 1) == SYS_WRITE_MAX,
               "the largest bounce class is one SYS_WRITE_MAX transfer");
static void *g_bounce_kept[BOUNCE_CLASSES];

// The class a request of `n` bytes is served from, or -1.
static int bounce_class_for(uint64_t n) {
    if (n <= BOUNCE_SMALL || n > SYS_WRITE_MAX) return -1;
    int c = 0;
    while (((uint64_t)BOUNCE_CLASS0 << c) < n) c++;
    return c;
}

// The largest class a buffer of `size` bytes can serve, or -1.
static int bounce_class_of(uint64_t size) {
    if (size < BOUNCE_CLASS0) return -1;
    int c = 0;
    while (c + 1 < BOUNCE_CLASSES && ((uint64_t)BOUNCE_CLASS0 << (c + 1)) <= size) c++;
    return c;
}

void *fd_bounce_alloc(uint64_t *len) {
    uint64_t want = *len ? *len : 1;
    for (;;) {
        int c = bounce_class_for(want);
        void *p = NULL;
#ifndef SAUNAOS_KASAN
        if (c >= 0) p = __atomic_exchange_n(&g_bounce_kept[c], NULL, __ATOMIC_ACQ_REL);
#endif
        if (!p) p = kmalloc(c >= 0 ? (size_t)BOUNCE_CLASS0 << c : (size_t)want);
        // A zero count stays zero: the 1 byte is only so kmalloc is asked
        // for something, and a caller told 1 moved a byte nobody asked for.
        if (p) { if (*len) *len = want; return p; }
        if (want <= 1024) return NULL;
        want /= 2;
    }
}

// ONE PER CORE, LOCK-FREE CALLS ONLY: LOCKLESS_BOUNCE bytes, every
// lock-free call's largest (a file's 64 KiB bound; a pipe moves at most
// its 4 KiB buffer). A request is clamped to it, which a lock-free call
// may be: a pipe read returns what the pipe holds, and a file read over
// the bound declined before asking.
#define LOCKLESS_BOUNCE (64u * 1024u)

void *fd_bounce_get(const struct syscall_ctx *c, uint64_t *len) {
#ifndef SAUNAOS_KASAN
    if (c->lockless) {
        struct cpu *me = this_cpu();
        if (!me->bounce_busy) {
            if (!me->bounce) me->bounce = kmalloc(LOCKLESS_BOUNCE);
            if (me->bounce) {
                me->bounce_busy = 1;
                if (*len > LOCKLESS_BOUNCE) *len = LOCKLESS_BOUNCE;
                return me->bounce;
            }
        }
    }
#endif
    return fd_bounce_alloc(len);
}

void fd_bounce_put(const struct syscall_ctx *c, void *p) {
#ifndef SAUNAOS_KASAN
    if (c->lockless && p && p == this_cpu()->bounce) {
        this_cpu()->bounce_busy = 0;
        return;
    }
#endif
    fd_bounce_free(p);
}

void fd_bounce_free(void *p) {
    if (!p) return;
#ifndef SAUNAOS_KASAN
    int c = bounce_class_of(kmalloc_size(p));
    void *empty = NULL;
    if (c >= 0 && __atomic_compare_exchange_n(&g_bounce_kept[c], &empty, p, 0,
                                              __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return;
#endif
    kfree(p);
}

// The table itself. Its TYPES are in syscalls.h, because SYS_OPEN
// (kernel/fs/fs_syscalls.c) and SYS_SPAWN (proc_syscalls.c) index it
// too; the storage is here, with the code that owns it.

// **TWO LOCKS, TAKEN IN THIS ORDER.** The FD LOCK (`fd` in `lockstat`)
// covers the description pool -- a claim, every `refs`/`ops` change -- and
// `g_spaces`' slots. Each descriptor table's own `lock` covers that table:
// its arrays, `next_fd` and `pml4` (Linux's files_struct file_lock, per
// process as there). Both were the preemption guard, which since stage 7
// excludes only this core: the kernel lock did the rest, and SYS_LSEEK's
// lock-free path (fd_seek_lockless()) runs without that -- taking only its
// table's lock, since one global lock serialised every core's seeks.
// Readers that hold the kernel lock still read without either: nothing
// they read is freed under them. A holder may allocate (the heap's lock
// nests inside) but never sleeps, so a description's release() and
// flock_close() run after the unlock.
SPINLOCK_COUNTED(g_fd_lock, "fd");
static void fd_lock(void)   { spin_lock(&g_fd_lock); }
static void fd_unlock(void) { spin_unlock(&g_fd_lock); }

// DESCRIPTIONS ARE ALLOCATED ONE AT A TIME, and this is a table of
// pointers to them -- so a description never moves and a caller may
// hold `struct open_file *` across an unrelated allocation. The table
// of POINTERS grows; the things it points at do not. (fd_get() hands
// out such a pointer, and sys_accept() holds one while allocating the
// accepted socket's description, so this is load-bearing rather than
// tidiness.)
static struct open_file **g_desc;
static int g_desc_cap;
static int g_desc_hint;   // no free description below this; a hint, rechecked

// THE CEILINGS, from RAM (klimit.h). A description costs its struct --
// FS_PATH_MAX of name included -- plus its pointer; a sixteenth of RAM
// may go to them. A descriptor table may hold an eighth of that: one
// process can take a share of the system's open files, not all of them.
struct klimit fd_desc_limit = KLIMIT("fd: open-file descriptions", 16,
                                     sizeof(struct open_file) + sizeof(void *), 1024, 1u << 20);
struct klimit fd_proc_limit = KLIMIT("fd: descriptors per process", 16 * 8,
                                     sizeof(struct open_file) + sizeof(void *), 256, 1u << 20);
int fd_desc_ceiling(void) { return (int)klimit_get(&fd_desc_limit); }
int fd_proc_ceiling(void) { return (int)klimit_get(&fd_proc_limit); }

struct open_file *fd_desc_at(int i) {
    int cap = __atomic_load_n(&g_desc_cap, __ATOMIC_ACQUIRE);
    if (i < 0 || i >= cap) return NULL;
    return __atomic_load_n(&g_desc, __ATOMIC_ACQUIRE)[i];
}
int fd_desc_count(void) { return __atomic_load_n(&g_desc_cap, __ATOMIC_ACQUIRE); }

// Grows the pointer table by doubling. The descriptions themselves are
// untouched, so nothing a caller holds is invalidated. THE OLD TABLE IS
// NEVER FREED -- kslots.h's rule: a reader preempted between loading
// the array and indexing it still holds it, and every table ever
// retired sums to less than the live one. Table first, capacity last.
static int desc_table_grow(void) {
    int ceiling = fd_desc_ceiling();
    int cap = g_desc_cap ? g_desc_cap * 2 : 32;
    if (cap > ceiling) cap = ceiling;
    if (cap <= g_desc_cap) return 0;
    struct open_file **n = kzalloc((uint32_t)cap * sizeof *n);
    if (!n) return 0;
    if (g_desc) k_memcpy(n, g_desc, (uint32_t)g_desc_cap * sizeof *n);
    __atomic_store_n(&g_desc, n, __ATOMIC_RELEASE);
    __atomic_store_n(&g_desc_cap, cap, __ATOMIC_RELEASE);
    return 1;
}

// One descriptor table per ADDRESS SPACE, allocated when that space
// first wants an fd, and GROWN BY DOUBLING from FD_TABLE_FIRST up to
// fd_proc_ceiling() -- Linux's expand_files(). `d` and `cloexec` are one
// allocation; a grown pair is published before `cap`, and the old pair
// goes on `retired` rather than to kfree() (a thread of the same
// process may be reading it), freed when the space is released.
struct fd_retired { struct fd_retired *next; void *mem; };
struct fd_space {
    uint64_t pml4;      // 0 = free slot
    int      cap;       // descriptors behind `d`
    int      next_fd;   // no free descriptor below this (Linux's next_fd)
    int     *d;         // d[fd] = index into a description, or -1
    // **PER DESCRIPTOR, NOT PER DESCRIPTION.** open_file::nonblock is on
    // the description and is shared by every dup; close-on-exec is the
    // opposite and has to be, because a dup made precisely to survive an
    // exec must not inherit the flag from the handle it was copied from.
    // Same split as Linux's. AND IT BELONGS TO THE NUMBER WHILE IT IS
    // OPEN: closing, reusing or dup'ing onto a number clears it, or the
    // next file given that number inherits a stranger's mark.
    uint8_t *cloexec;
    struct fd_retired *retired;
    // Every write of the fields above, after the fd lock when both are
    // held. **A DESCRIPTOR HOLDS A REFERENCE THAT ONLY A WRITE UNDER THIS
    // LOCK DROPS** (the unref follows the unlock), so its holder may use
    // the description a slot names without a reference of its own.
    struct spinlock lock;
};
static void space_lock(struct fd_space *sp)   { spin_lock(&sp->lock); }
static void space_unlock(struct fd_space *sp) { spin_unlock(&sp->lock); }
// Grown by doubling, as g_desc is, up to the process limit plus the
// kernel's own few: one table per live address space. A `struct fd_space`
// is never freed either: a released one is reused (`pml4` 0).
static struct fd_space **g_spaces;
static int g_spaces_cap;

// Under the fd lock. THE OLD ARRAY IS NEVER FREED, as g_desc's is not: a
// kernel-lock reader walking space_find() without the fd lock may hold it.
static int spaces_grow(void) {
    int ceiling = scheduler_max_procs() + 4;
    int cap = g_spaces_cap ? g_spaces_cap * 2 : 32;
    if (cap > ceiling) cap = ceiling;
    if (cap <= g_spaces_cap) return 0;
    struct fd_space **n = kzalloc((uint32_t)cap * sizeof *n);
    if (!n) return 0;
    if (g_spaces) k_memcpy(n, g_spaces, (uint32_t)g_spaces_cap * sizeof *n);
    __atomic_store_n(&g_spaces, n, __ATOMIC_RELEASE);
    __atomic_store_n(&g_spaces_cap, cap, __ATOMIC_RELEASE);
    return 1;
}

// Makes room for descriptor `fd` in `sp`: 1, or 0 at the ceiling (logged
// once) or out of memory. EVERY WRITER OF A TABLE HOLDS ITS LOCK, so two
// threads of one process cannot both grow it or both take one free number
// (kmalloc is allowed under it -- the heap's lock nests inside).
static int space_reserve(struct fd_space *sp, int fd) {
    if (fd < sp->cap) return 1;
    int ceiling = fd_proc_ceiling();
    if (fd >= ceiling) { klimit_hit(&fd_proc_limit); return 0; }
    int cap = sp->cap ? sp->cap : FD_TABLE_FIRST;
    while (cap <= fd) cap *= 2;
    if (cap > ceiling) cap = ceiling;
    struct fd_retired *old = sp->d ? kmalloc(sizeof *old) : NULL;
    int *d = kmalloc((uint32_t)cap * (sizeof(int) + 1));
    if (!d || (sp->d && !old)) { kfree(d); kfree(old); return 0; }
    uint8_t *cx = (uint8_t *)(d + cap);
    for (int i = 0; i < cap; i++) d[i] = -1;
    k_memset(cx, 0, (uint32_t)cap);
    if (sp->d) {
        k_memcpy(d, sp->d, (uint32_t)sp->cap * sizeof(int));
        k_memcpy(cx, sp->cloexec, (uint32_t)sp->cap);
        old->mem = sp->d;
        old->next = sp->retired;
        sp->retired = old;
    }
    __atomic_store_n(&sp->d, d, __ATOMIC_RELEASE);
    __atomic_store_n(&sp->cloexec, cx, __ATOMIC_RELEASE);
    __atomic_store_n(&sp->cap, cap, __ATOMIC_RELEASE);
    return 1;
}

// The description index at `fd`, or -1 -- safe against a concurrent grow.
static int slot_di(const struct fd_space *sp, int fd) {
    int cap = __atomic_load_n(&sp->cap, __ATOMIC_ACQUIRE);
    if (fd < 0 || fd >= cap) return -1;
    return __atomic_load_n(&sp->d, __ATOMIC_ACQUIRE)[fd];
}

// Points `fd` (in range) at `di`. A number's close-on-exec mark goes
// with whatever it named before.
static void slot_set(struct fd_space *sp, int fd, int di) {
    sp->d[fd] = di;
    sp->cloexec[fd] = 0;
}

static void slot_clear(struct fd_space *sp, int fd) {
    sp->d[fd] = -1;
    sp->cloexec[fd] = 0;
    if (fd < sp->next_fd) sp->next_fd = fd;
}

// The lowest free descriptor at or above `min`, with room reserved for
// it; -1 at the ceiling or out of memory. The table's lock held.
static int lowest_free(struct fd_space *sp, int min) {
    int fd = min > sp->next_fd ? min : sp->next_fd;
    while (fd < sp->cap && sp->d[fd] >= 0) fd++;
    if (!space_reserve(sp, fd)) return -1;
    if (min <= sp->next_fd) sp->next_fd = fd + 1;
    return fd;
}

// Frees a released space's grown arrays, keeping the struct for reuse.
static void space_drop_arrays(struct fd_space *sp) {
    while (sp->retired) {
        struct fd_retired *r = sp->retired;
        sp->retired = r->next;
        kfree(r->mem);
        kfree(r);
    }
    kfree(sp->d);
    sp->d = NULL;
    sp->cloexec = NULL;
    sp->cap = 0;
    sp->next_fd = 0;
}

// While its last reference is being torn down a description is neither
// live nor free: release() still reads it and may sleep.
#define FD_DESC_CLOSING (-1)

static int desc_live(int di) {
    struct open_file *f = fd_desc_at(di);
    return f && f->refs > 0;
}

// A reference for one more descriptor on a live description. Fd lock held.
static int desc_ref_locked(int di, int n) {
    int ok = desc_live(di);
    if (ok) fd_desc_at(di)->refs += n;
    return ok;
}

static int desc_ref(int di, int n) {
    fd_lock();
    int ok = desc_ref_locked(di, n);
    fd_unlock();
    return ok;
}

// Under the fd lock: fd_desc_alloc() below says why.
static int desc_claim(const struct fd_ops *ops) {
    // From the hint, then once more from 0 before growing: the hint is
    // only a hint, and growing past a free slot would reach the ceiling
    // with descriptions to spare.
    int from = g_desc_hint;
    for (int i = from; ; i++) {
        if (i >= g_desc_cap) {
            if (from) { from = 0; i = -1; continue; }
            if (!desc_table_grow()) {
                if (g_desc_cap >= fd_desc_ceiling()) klimit_hit(&fd_desc_limit);
                return -1;
            }
        }
        if (!g_desc[i]) {
            g_desc[i] = kzalloc(sizeof **g_desc);
            if (!g_desc[i]) return -1;
        }
        if (g_desc[i]->refs) continue;

        // A FRESH DESCRIPTION CARRIES NOTHING FROM THE LAST ONE. These
        // slots are a pool, and every field left set is inherited by
        // whatever reuses the slot -- which for `nonblock` meant a
        // program that had set it on a socket handed the flag to the
        // next program's socket, so a blocking receive returned 0 at
        // once and every reply looked lost. It reproduced as `host`
        // failing only AFTER something unrelated had run, which is the
        // worst shape a bug can have.
        k_memset(g_desc[i], 0, sizeof *g_desc[i]);

        g_desc[i]->refs = 1;
        g_desc[i]->ops = ops;
        g_desc_hint = i + 1;
        return i;
    }
}

// FINDING A FREE DESCRIPTION AND TAKING IT IS ONE STEP. A thread can be
// preempted inside a syscall (unless syscall_irq=off), and a second open landing
// between the refs test and the store took the same slot: two
// descriptors on one description, each open's path and mode overwriting
// the other's (tests/fdrace_test). The heap's lock nests inside the fd lock.
int fd_desc_alloc(const struct fd_ops *ops, int aux_idx) {
    fd_lock();
    int i = desc_claim(ops);
    fd_unlock();
    if (i >= 0 && ops->open) ops->open(g_desc[i], aux_idx);
    return i;
}

// The one place that decides a stream is really gone. Everything that
// closes an fd -- SYS_CLOSE, dup2 over an open descriptor, a process
// dying -- lands here, so a pipe end cannot be closed twice or leaked
// depending on which path got there.
//
// THE SLOT IS NOT FREE UNTIL THE TEARDOWN HAS FINISHED: release() reads
// the description and may sleep, so one already at refs 0 would be
// claimed and cleared under it, and the `ops = NULL` below would then
// land in the new owner's description.
void fd_desc_unref(int di) {
    struct open_file *f = fd_desc_at(di);
    if (!f) return;
    fd_lock();
    int last = f->refs > 0 && --f->refs == 0;   // else somebody still names it
    if (last) f->refs = FD_DESC_CLOSING;
    fd_unlock();
    if (!last) return;

    // The kind's own teardown: a pipe end closed, a socket's port given
    // back, a pty end's far side told. Each owner's comment says why.
    if (f->ops->release) f->ops->release(f);

    fd_lock();
    f->ops = NULL;
    f->refs = 0;
    if (di < g_desc_hint) g_desc_hint = di;
    fd_unlock();
}

static struct tty *g_kernel_tty;
void fd_set_kernel_tty(struct tty *t) { g_kernel_tty = t; }
struct tty *fd_kernel_tty(void) { return g_kernel_tty; }

// Capacity first, then the array: spaces_grow() publishes them the other way.
static struct fd_space *space_find(uint64_t pml4) {
    int cap = __atomic_load_n(&g_spaces_cap, __ATOMIC_ACQUIRE);
    struct fd_space **sp = __atomic_load_n(&g_spaces, __ATOMIC_ACQUIRE);
    for (int i = 0; i < cap; i++)
        if (sp[i] && sp[i]->pml4 == pml4) return sp[i];
    return NULL;
}

int fd_space_open(uint64_t pml4) {
    if (!pml4) return -1;
    if (space_find(pml4)) return 0; // idempotent

    // The three a process starts with: ALL THREE ON THE CONSOLE, one
    // description named three times -- what login(1) hands a shell on a
    // tty. A table built here belongs to a program the kernel started
    // in the foreground (the shell's `run`), so its errors belong on the
    // terminal it was run from. A DETACHED start is given the kernel log
    // as stderr by its spawner instead (scheduler_spawn_env()), and that
    // is where a service's stderr comes from: init's (docs/decisions.md,
    // "stderr is the terminal's, and the kernel log only without one").
    // Made first: fd_desc_alloc() takes the fd lock itself.
    int con = g_kernel_tty ? fd_desc_alloc(&tty_fd_ops, tty_index(g_kernel_tty))
                           : fd_desc_alloc(&console_fd_ops, -1);
    if (con < 0) return -1;

    // Allocated on demand: only a live address space pays for its
    // table, and the slot array is bounded by the process table rather
    // than by a number somebody picked.
    const char *why = NULL;
    fd_lock();
    if (space_find(pml4)) {   // another thread of it, since the test above
        fd_unlock();
        fd_desc_unref(con);
        return 0;
    }
    struct fd_space *sp = NULL;
    int slot = -1;
    for (int i = 0; i < g_spaces_cap; i++) {
        if (g_spaces[i] && !g_spaces[i]->pml4) { sp = g_spaces[i]; slot = i; break; }
        if (!g_spaces[i] && slot < 0) slot = i;
    }
    if (!sp && slot < 0) {
        int at = g_spaces_cap;
        if (spaces_grow()) slot = at;
    }
    if (!sp) {
        if (slot < 0) {
            why = "fd: no free descriptor table -- too many address spaces\n";
        } else if (!(sp = kzalloc(sizeof *sp))) {
            why = "fd: out of memory for a descriptor table\n";
        } else {
            spin_lock_name(&sp->lock, "fd table");
            __atomic_store_n(&g_spaces[slot], sp, __ATOMIC_RELEASE);
        }
    }
    if (!why) {
        space_lock(sp);
        // A reused table's arrays went with its dead process (fd_release_all()).
        if (!space_reserve(sp, FD_STDERR)) {
            why = "fd: out of memory for a descriptor table\n";
        } else {
            desc_ref_locked(con, 2); // one reference per descriptor
            slot_set(sp, FD_STDIN, con);
            slot_set(sp, FD_STDOUT, con);
            slot_set(sp, FD_STDERR, con);
            sp->next_fd = FD_STDERR + 1;
            __atomic_store_n(&sp->pml4, pml4, __ATOMIC_RELEASE);   // found from here on
        }
        space_unlock(sp);
    }
    fd_unlock();
    if (why) {
        fd_desc_unref(con);
        klog_write(why);
        return -1;
    }
    return 0;
}

// Every lookup goes through here, so a process that has not touched an
// fd yet still gets its standard three rather than an empty table --
// which matters because nothing calls fd_space_open() at spawn for the
// legacy loader.
static struct fd_space *space_get(uint64_t pml4) {
    struct fd_space *sp = space_find(pml4);
    if (sp) return sp;
    if (fd_space_open(pml4) < 0) return NULL;
    return space_find(pml4);
}

int fd_install(uint64_t pml4, int di) {
    struct fd_space *sp = space_get(pml4);
    if (!sp || di < 0) return -1;
    space_lock(sp);
    int fd = lowest_free(sp, 0);
    if (fd >= 0) slot_set(sp, fd, di);
    space_unlock(sp);
    return fd;
}

int fd_desc_index(uint64_t pml4, int fd) {
    struct fd_space *sp = space_get(pml4);
    if (!sp) return -1;
    int di = slot_di(sp, fd);
    if (di < 0 || !desc_live(di)) return -1;
    return di;
}

struct open_file *fd_get(uint64_t pml4, int fd) {
    int di = fd_desc_index(pml4, fd);
    return fd_desc_at(di);
}

// The lookup and the reference are one step, under both locks: a close
// between them would free the description we are about to hold.
struct open_file *fd_get_held(uint64_t pml4, int fd, int *di) {
    *di = -1;
    struct fd_space *sp = space_get(pml4);
    if (!sp) return NULL;
    fd_lock();
    space_lock(sp);
    int i = slot_di(sp, fd);
    if (i >= 0 && desc_ref_locked(i, 1)) { *di = i; scheduler_fd_hold(1); }
    space_unlock(sp);
    fd_unlock();
    return *di >= 0 ? fd_desc_at(*di) : NULL;
}

void fd_put(int di) {
    if (di < 0) return;
    scheduler_fd_hold(-1);
    fd_desc_unref(di);
}

// fd_get_held() for a lock-free SYS_READ/SYS_WRITE: only a description
// whose kind is FD_OPS_MPSAFE is held; anything else, or a bad fd, is NULL
// and the call declines to the locked path (which logs the bad fd).
static struct open_file *get_held_mpsafe(uint64_t pml4, int fd, int *di) {
    *di = -1;
    struct fd_space *sp = space_find(pml4);
    if (!sp) return NULL;
    // THE KIND FIRST, UNDER THE TABLE'S LOCK ALONE: a console or file call
    // declines without the pool lock every core shares (and its locked
    // path takes it again). The fd lock comes before the table's, so the
    // kind is checked again under both.
    space_lock(sp);
    int p = sp->pml4 == pml4 ? slot_di(sp, fd) : -1;
    int mp = p >= 0 && desc_live(p) && (fd_desc_at(p)->ops->flags & FD_OPS_MPSAFE);
    space_unlock(sp);
    if (!mp) return NULL;
    fd_lock();
    space_lock(sp);
    int i = sp->pml4 == pml4 ? slot_di(sp, fd) : -1;
    struct open_file *f = i >= 0 && desc_live(i) ? fd_desc_at(i) : NULL;
    if (f && (f->ops->flags & FD_OPS_MPSAFE) && desc_ref_locked(i, 1)) {
        *di = i;
        scheduler_fd_hold(1);
    }
    space_unlock(sp);
    fd_unlock();
    return *di >= 0 ? f : NULL;
}

// **THE LAST REFERENCE IS PUT UNDER THE KERNEL LOCK**: its release() closes
// a pipe end or settles a file, and neither is written to run without it
// -- so a sibling's close during the call hands this one the teardown,
// and it takes the lock for that alone (Linux defers such an fput, its
// delayed_fput()). Any other put is a decrement.
static void put_lockless(int di, const uint64_t *regs) {
    struct open_file *f = fd_desc_at(di);
    fd_lock();
    int more = f->refs > 1;
    if (more) f->refs--;
    fd_unlock();
    if (more) { scheduler_fd_hold(-1); return; }
    bkl_enter(regs);
    fd_put(di);
    bkl_exit(regs);
}

// SYS_READ or SYS_WRITE with no kernel lock: an MPSAFE kind's op, or a
// decline. `len` is clamped and nonzero, as the locked path's.
static int rw_lockless(struct syscall_ctx *c, int write) {
    uint64_t len = c->a2;
    if (len == 0) return SYSCALL_DECLINE;
    if (len > SYS_WRITE_MAX) len = SYS_WRITE_MAX;
    int di;
    struct open_file *f = get_held_mpsafe(c->pml4, (int)c->a0, &di);
    if (!f) return SYSCALL_DECLINE;
    int (*op)(struct syscall_ctx *, struct open_file *, uint64_t, uint64_t) =
        write ? f->ops->write : f->ops->read;
    int r = op ? op(c, f, c->a1, len) : SYSCALL_DECLINE;
    put_lockless(di, c->regs);
    return r;
}

// THE PEER THIS PROCESS IS TALKING TO, or 0 if it holds no connected
// socket at all. How the kernel knows a session arrived over the network
// without being told: telnetd is handed its connection by inetd and then
// makes a session for the shell it spawns, so asking the PARENT answers
// it (kernel/include/kernel/remote_log.h).
//
// **EVERY DESCRIPTOR, NOT fd 0.** The obvious version asked fd 0 and
// found a PTY: telnetd dup2s the pty onto 0/1/2 around the spawn so the
// child inherits them, and its socket is on a descriptor it kept. The
// question worth asking is not "what is this process reading" but "is
// it serving a connection".
uint32_t fd_peer_ip(uint64_t pml4) {
    struct fd_space *sp = space_find(pml4);
    int cap = sp ? __atomic_load_n(&sp->cap, __ATOMIC_ACQUIRE) : 0;
    for (int fd = 0; fd < cap; fd++) {
        struct open_file *f = fd_get(pml4, fd);
        if (!f || f->ops != &socket_fd_ops) continue;
        uint32_t ip = 0;
        uint16_t port = 0;
        net_sock_peer(f->socket.idx, &ip, &port);
        if (ip) return ip;
    }
    return 0;
}

int fd_close(uint64_t pml4, int fd) {
    struct fd_space *sp = space_get(pml4);
    if (!sp) return -1;
    space_lock(sp);
    int di = slot_di(sp, fd);
    if (di >= 0) slot_clear(sp, fd);
    space_unlock(sp);
    if (di < 0) return -1;
    // POSIX: closing ANY descriptor on a file drops the process's locks
    // on it (flock.h) -- before the unref, while the description is live.
    flock_close(pml4, fd_desc_at(di));
    fd_desc_unref(di);   // outside the lock: a release may sleep
    return 0;
}

// dup to the lowest free descriptor AT OR ABOVE `min`. What fcntl's
// F_DUPFD asks for and what neither fd_dup() (lowest free, no floor)
// nor fd_dup2() (an exact number) can express -- see
// abi/syscall_abi.h's SYS_DUPFD.
//
// **THE COPY DOES NOT INHERIT close-on-exec**, which is the whole point
// of the call in a shell: the copy exists precisely to survive the exec
// the original must not. POSIX says F_DUPFD clears FD_CLOEXEC on the
// new descriptor, and this is why.
int fd_dup_from(uint64_t pml4, int oldfd, int min) {
    struct fd_space *sp = space_get(pml4);
    if (!sp) return -EBADF;
    int di = fd_desc_index(pml4, oldfd);
    if (di < 0) return -EBADF;
    // A floor past the ceiling is a bad argument, not a table that
    // filled: refused without the ceiling's log line.
    if (min >= fd_proc_ceiling()) return -EMFILE;
    fd_lock();
    space_lock(sp);
    // Still the description `oldfd` names: one closed since the lookup
    // may already be another file's, claimed again with refs above 0.
    if (slot_di(sp, oldfd) != di) {
        space_unlock(sp);
        fd_unlock();
        return -EBADF;
    }
    int fd = lowest_free(sp, min);
    if (fd >= 0) {
        desc_ref_locked(di, 1);
        slot_set(sp, fd, di);
    }
    space_unlock(sp);
    fd_unlock();
    return fd >= 0 ? fd : -EMFILE;
}

// Points descriptor `fd` at `di`, taking a reference; whatever it named
// before is unref'd (outside the lock -- a release may sleep). -1 when
// `fd` is past this process's ceiling (a bad number, not logged: POSIX's
// EBADF for dup2), the table cannot grow, or `from` (when not -1) no
// longer names `di` -- closed since the caller looked, perhaps reused.
static int put_at(struct fd_space *sp, int fd, int di, int from) {
    if (fd < 0 || fd >= fd_proc_ceiling()) return -1;
    fd_lock();
    space_lock(sp);
    int was = -1, ok = (from < 0 || slot_di(sp, from) == di) && space_reserve(sp, fd);
    if (ok) was = sp->d[fd];
    if (ok && was != di) {
        ok = desc_ref_locked(di, 1);   // 0: closed since the lookup
        if (ok) slot_set(sp, fd, di);   // POSIX: the copy survives an exec
    } else {
        was = -1;   // the same description already: nothing to unref
    }
    space_unlock(sp);
    fd_unlock();
    if (!ok) return -1;
    if (was >= 0) {   // dup2 over an open descriptor closes it, locks and all
        flock_close(sp->pml4, fd_desc_at(was));
        fd_desc_unref(was);
    }
    return fd;
}

int fd_dup2(uint64_t pml4, int oldfd, int newfd) {
    struct fd_space *sp = space_get(pml4);
    if (!sp) return -1;
    int di = fd_desc_index(pml4, oldfd);
    if (di < 0) return -1;
    // POSIX: dup2(fd, fd) is a no-op and specifically does NOT close.
    // Getting that wrong destroys the stream it was asked to preserve.
    if (oldfd == newfd) return newfd;
    return put_at(sp, newfd, di, oldfd);
}

int fd_set_desc(uint64_t pml4, int fd, int di) {
    struct fd_space *sp = space_get(pml4);
    if (!sp) return -1;
    if (!desc_live(di)) return -1;
    return put_at(sp, fd, di, -1);
}

void fd_inherit(uint64_t child, uint64_t parent) {
    if (!child) return;
    struct fd_space *ps = parent ? space_find(parent) : NULL;
    if (fd_space_open(child) < 0) return;
    if (!ps) return; // kernel-spawned: the standard three are right

    struct fd_space *cs = space_find(child);
    if (!cs) return;

    // ONLY THE STANDARD THREE, and this is the whole design rather than
    // a simplification.
    //
    // Unix hands a child everything not marked close-on-exec, and gets
    // away with it because the shell runs code IN the child (between
    // fork and exec) to close the pipe ends it must not keep. There is
    // no fork here and no CLOEXEC, so "inherit the whole table" means
    // every spawn silently hands the child every pipe end the parent
    // happens to hold -- and a pipeline can then NEVER see EOF, because
    // the reading stage is itself a writer of the pipe it is reading.
    // Observed exactly that way: two processes blocked forever, one
    // waiting for data and holding the write end that would have ended
    // it.
    //
    // 0/1/2 is also precisely what posix_spawn() and Windows'
    // STARTUPINFO pass by default, for the same reason: they are the
    // streams a child is *meant* to be given, and everything else is
    // the parent's private business.
    // The child's table is FD_TABLE_FIRST from fd_space_open(), and
    // nothing else runs in it yet -- so its slots are written without the
    // fd lock: only its own threads ever look them up.
    for (int i = 0; i <= FD_STDERR; i++) {
        if (cs->d[i] >= 0) { fd_desc_unref(cs->d[i]); slot_clear(cs, i); }
        int di = slot_di(ps, i);
        if (di < 0 || !desc_ref(di, 1)) continue;
        slot_set(cs, i, di);
    }
}

void fd_clone(uint64_t child, uint64_t parent) {
    if (!child) return;
    struct fd_space *ps = parent ? space_find(parent) : NULL;
    if (fd_space_open(child) < 0) return;
    struct fd_space *cs = space_find(child);
    if (!cs || !ps) return;
    for (int i = 0; i < cs->cap; i++)
        if (cs->d[i] >= 0) { fd_desc_unref(cs->d[i]); slot_clear(cs, i); }
    // The parent's whole table, at its size: the child is not running
    // yet, and the parent is the caller, so neither table moves under us
    // (and the child's is written without the fd lock, as fd_inherit's).
    // **A SIBLING THREAD OF THE PARENT CAN still close or dup** meanwhile,
    // as it could under the kernel lock with interrupts on in syscalls.
    if (!space_reserve(cs, ps->cap - 1)) return;
    for (int i = 0; i < ps->cap; i++) {
        int di = ps->d[i];
        if (di < 0 || !desc_ref(di, 1)) continue;
        slot_set(cs, i, di);
        cs->cloexec[i] = ps->cloexec[i];   // fork copies the marks; the exec reads them
    }
    cs->next_fd = 0;   // a hint only: the lowest free is searched from here
}

// Query or change a descriptor's close-on-exec flag. `op` is -1 to
// query, 0 to clear, 1 to set. Returns the flag as it was BEFORE the
// call, or -EBADF.
int fd_cloexec(uint64_t pml4, int fd, int op) {
    struct fd_space *sp = space_find(pml4);
    if (!sp) return -EBADF;
    space_lock(sp);   // a grow copies the marks: a write beside it would be lost
    int was = -EBADF;
    if (slot_di(sp, fd) >= 0) {
        was = sp->cloexec[fd] ? 1 : 0;
        if (op == 0 || op == 1) sp->cloexec[fd] = (uint8_t)op;
    }
    space_unlock(sp);
    return was;
}

// Close every descriptor marked close-on-exec. Called from fd_rekey(),
// which is the one place an exec carries descriptors into a new image.
void fd_close_on_exec(uint64_t pml4) {
    struct fd_space *sp = space_find(pml4);
    if (!sp) return;
    for (int fd = 0; fd < sp->cap; fd++) {
        if (!sp->cloexec[fd] || sp->d[fd] < 0) continue;
        fd_close(pml4, fd);
    }
}

void fd_rekey(uint64_t old_pml4, uint64_t new_pml4) {
    struct fd_space *sp = space_find(old_pml4);
    if (!sp || !new_pml4) return;
    // The console claim follows the process, not the tables.
    tty_fd_rekey(old_pml4, new_pml4);
    flock_rekey(old_pml4, new_pml4);   // POSIX: an exec keeps the locks
    space_lock(sp);
    __atomic_store_n(&sp->pml4, new_pml4, __ATOMIC_RELEASE);
    space_unlock(sp);
    // **THIS IS WHERE close-on-exec BITES**, and it is the only place an
    // exec carries descriptors into the new image -- so a flag honoured
    // anywhere else would be honoured at the wrong time. After the
    // rekey, so the close acts on the space the new image will see.
    fd_close_on_exec(new_pml4);
}

// The TERMINAL an fd names, or NULL. ONE place knows that fd 0 on the
// console means tty0, so the four terminal syscalls do not each have to
// -- and so a future virtual terminal changes one function.
struct tty *fd_tty(uint64_t pml4, int fd) {
    struct open_file *f = fd_get(pml4, fd);
    if (!f || !f->ops->tty) return NULL;
    return f->ops->tty(f);
}

// An MPSAFE row: a pipe is written without the kernel lock (rw_lockless()).
int sys_write(struct syscall_ctx *c) {
    if (c->lockless) return rw_lockless(c, 1);
    // ABI: RDI = fd (was the buffer pointer before SYS_OPEN/SYS_READ
    // existed -- see the "ABI NOTE" on SYS_WRITE in syscall_abi.h),
    // RSI = buffer pointer, RDX = length.
    int fd = (int)c->a0;
    uint64_t buf_ptr = c->a1;
    uint64_t len = c->a2;
    if (len > SYS_WRITE_MAX) len = SYS_WRITE_MAX;

    // The buffer is validated by each op's vmm_copy_from_user(), never
    // read through directly: a process could otherwise hand the kernel a
    // kernel-only address (still *present*, since PML4 entry 0 is shared
    // with every process -- see vmm.h) and have it read on its behalf.
    uint64_t pml4 = c->pml4;

    // ROUTED THROUGH THE DESCRIPTION'S OPS, not on the fd number. That is
    // the whole point of the two-level table: after `dup2(pipe_w, 1)`
    // fd 1 IS a pipe, and nothing here needs to know that a
    // redirection happened. The `if (fd == 1)` this replaced could not
    // express that, which is why redirection used to be a field on the
    // process instead.
    // HELD for the call: the op may wait, and a close meanwhile must not
    // hand the description to another file (fd_get_held()).
    int di;
    struct open_file *f = fd_get_held(pml4, fd, &di);
    if (!f) {
        klog_write(KLOG_ERR "syscall: write() rejected -- bad fd\n");
        c->regs[14] = (uint64_t)(int64_t)-EBADF;
        return 0;
    }

    if (!f->ops->write) {
        // A pipe's READ end, or a shm object, which is only ever mapped.
        // Rejected like any other bad fd rather than silently treated as
        // something it is not.
        klog_write(KLOG_ERR "syscall: write() rejected -- wrong kind of fd\n");
        c->regs[14] = (uint64_t)(int64_t)-EBADF;
        fd_put(di);
        return 0;
    }
    // A ZERO COUNT MOVES NOTHING, and is answered before any op sees it
    // -- POSIX's write(fd, buf, 0) on a file it may write.
    if (len == 0) { c->regs[14] = 0; fd_put(di); return 0; }
    // 1 when the op PARKED the caller -- its result is then the wake's.
    int parked = f->ops->write(c, f, buf_ptr, len);
    fd_put(di);
    return parked;
}

int sys_read(struct syscall_ctx *c) {
    if (c->lockless) return rw_lockless(c, 0);
    int fd = (int)c->a0;
    uint64_t buf_ptr = c->a1;
    uint64_t len = c->a2;
    if (len > SYS_WRITE_MAX) len = SYS_WRITE_MAX;

    uint64_t pml4 = c->pml4;

    // Routed through the description's ops, exactly as SYS_WRITE is, so
    // `dup2(pipe_r, 0)` makes fd 0 a pipe with nothing here changed.
    // Held for the call, as SYS_WRITE's is (tests/readref_test).
    int di;
    struct open_file *f = fd_get_held(pml4, fd, &di);
    if (!f) {
        klog_write(KLOG_ERR "syscall: read() rejected -- bad fd\n");
        c->regs[14] = (uint64_t)(int64_t)-EBADF;
        return 0;
    }
    if (!vmm_validate_user_range(pml4, buf_ptr, len)) {
        klog_write(KLOG_ERR "syscall: read() rejected -- invalid buffer pointer\n");
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
        fd_put(di);
        return 0;
    }

    if (!f->ops->read) {
        // A pipe WRITE end, a log, or a shm object -- none has a reader.
        klog_write(KLOG_ERR "syscall: read() rejected -- wrong kind of fd\n");
        c->regs[14] = (uint64_t)(int64_t)-EBADF;
        fd_put(di);
        return 0;
    }
    // ...and a zero-byte read returns 0 at once, rather than popping a
    // byte from a pipe or parking on an empty one.
    if (len == 0) { c->regs[14] = 0; fd_put(di); return 0; }
    int parked = f->ops->read(c, f, buf_ptr, len);
    fd_put(di);
    return parked;
}

// --- position and identity -------------------------------------------
//
// The two calls a buffered stdio cannot be written without: where am I
// in this stream, and what KIND of stream is it. Both live here rather
// than with the filesystem because both answer questions about a
// DESCRIPTION, not about a path -- the same reason SYS_READ and
// SYS_WRITE are in this file.

// THE TABLE'S LOCK ALONE is held from the lookup to the move: the
// descriptor's own reference keeps the description while it is held
// (struct fd_space), so no close, dup2 or reuse lands between them --
// and no seek waits on another process's. The table is found without a
// lock (none is ever freed) and its owner checked again under it.
int fd_seek_lockless(uint64_t pml4, int fd, int64_t off, uint64_t whence, int64_t *out) {
    struct fd_space *sp = space_find(pml4);
    if (!sp) return 0;
    int done = 0;
    space_lock(sp);
    int di = sp->pml4 == pml4 ? slot_di(sp, fd) : -1;
    struct open_file *f = di >= 0 && desc_live(di) ? fd_desc_at(di) : NULL;
    if (f && !f->ops->seek) {
        *out = -ESPIPE;
        done = 1;
    } else if (f && f->ops == &file_fd_ops) {
        done = file_seek_nosleep(f, off, whence, out);
    }
    space_unlock(sp);
    return done;
}

// An MPSAFE row: the lock-free path answers what fd_seek_lockless() can.
int sys_lseek(struct syscall_ctx *c) {
    if (c->lockless) {
        int64_t r;
        if (!fd_seek_lockless(c->pml4, (int)c->a0, (int64_t)c->a1, c->a2, &r))
            return SYSCALL_DECLINE;
        c->regs[14] = (uint64_t)r;
        return 0;
    }
    // Held: a seek may sleep on the position lock or the filesystem, and a
    // close from another thread must not free the description under it.
    int di;
    struct open_file *f = fd_get_held(c->pml4, (int)c->a0, &di);
    if (!f) {
        klog_write(KLOG_ERR "syscall: lseek() rejected -- bad fd\n");
        c->regs[14] = (uint64_t)(int64_t)-EBADF;
        return 0;
    }
    // ESPIPE, not EINVAL, and the name is a historical accident worth
    // keeping: POSIX spells "this stream has no position" this way for
    // a pipe, a socket and a terminal alike, and a libc's fseek() turns
    // exactly this code into the errno a program expects.
    if (!f->ops->seek) {
        fd_put(di);
        c->regs[14] = (uint64_t)(int64_t)-ESPIPE;
        return 0;
    }
    // The new position, or a negative errno -- file_fd_seek() says which.
    c->regs[14] = (uint64_t)f->ops->seek(f, (int64_t)c->a1, c->a2);
    fd_put(di);
    return 0;
}

static int sys_fstat_held(struct syscall_ctx *c, struct open_file *f);

int sys_fstat(struct syscall_ctx *c) {
    int di;
    struct open_file *f = fd_get_held(c->pml4, (int)c->a0, &di);   // its stat op reads the disk
    int parked = sys_fstat_held(c, f);
    fd_put(di);
    return parked;
}

// The record SYS_FSTAT answers for a description.
// What the description may do: a file as it was opened, anything else
// by which ops its kind has.
static int desc_reads(const struct open_file *f) {
    return f->ops == &file_fd_ops ? fd_mode_reads(f->file.mode) : f->ops->read != 0;
}
static int desc_writes(const struct open_file *f) {
    return f->ops == &file_fd_ops ? fd_mode_writes(f->file.mode) : f->ops->write != 0;
}

int fd_desc_share(uint64_t pml4, int fd, enum fd_mode mode) {
    int di;
    struct open_file *f = fd_get_held(pml4, fd, &di);
    int rc = -ENXIO;
    if (f && ((fd_mode_reads(mode) && !desc_reads(f)) || (fd_mode_writes(mode) && !desc_writes(f))))
        rc = -EACCES;
    else if (f && desc_ref(di, 1))
        rc = di;
    fd_put(di);
    return rc;
}

static void fstat_record(struct open_file *f, struct sys_stat *out) {
    k_memset(out, 0, sizeof *out);
    // Reported for EVERY kind, before the switch: non-blocking is a
    // property of the description whatever it names, and fcntl(F_GETFL)
    // has no other way to read it back.
    if (f->nonblock) out->flags |= SYS_STAT_NONBLOCK;
    if (f->ops->seek) out->flags |= SYS_STAT_SEEKABLE;
    if (desc_reads(f)) out->flags |= SYS_STAT_READS;
    if (desc_writes(f)) out->flags |= SYS_STAT_WRITES;
    // What isatty() will read. A pty end is as much a terminal as the
    // console is -- that is the entire claim of the tty layer, and a flag
    // that said otherwise would make a program behave differently in a
    // window than on the console.
    if (f->ops->tty) out->flags |= SYS_STAT_TTY;
    if (f->ops->tty || (f->ops->flags & FD_OPS_CHARDEV)) out->flags |= SYS_STAT_CHR;
    if (f->ops->flags & FD_OPS_LOG) out->flags |= SYS_STAT_LOG;
    // A pipe end or a socket has no stat op: no size, no position, no
    // timestamps. Zero is the honest answer rather than a lossy one.
    if (f->ops->stat) f->ops->stat(f, out);
}

static int sys_fstat_held(struct syscall_ctx *c, struct open_file *f) {
    if (!f) {
        klog_write(KLOG_ERR "syscall: fstat() rejected -- bad fd\n");
        c->regs[14] = (uint64_t)(int64_t)-EBADF;
        return 0;
    }
    struct sys_stat out;
    fstat_record(f, &out);
    if (!vmm_copy_to_user(c->pml4, c->a1, &out, sizeof out)) {
        klog_write(KLOG_ERR "syscall: fstat() rejected -- invalid output pointer\n");
        c->regs[14] = (uint64_t)(int64_t)-EFAULT;
        return 0;
    }
    c->regs[14] = 0;
    return 0;
}

int fstat_fill(uint64_t pml4, int fd, struct sys_stat *out, uint32_t *uid, uint32_t *gid, uint32_t *dev) {
    int di;
    struct open_file *f = fd_get_held(pml4, fd, &di);
    if (!f) { fd_put(di); return -EBADF; }
    fstat_record(f, out);
    // A file's owner, mode, dates, inode and links are its path's, as
    // stat() reports them (the file op's record has its size alone: a 0644
    // file read as 0, and every date as 1970, through a descriptor);
    // anything else -- a pipe,
    // a socket, a terminal -- is the caller's own, as Linux's pipefs inode is.
    struct fs_stat_info st;
    *dev = 0;
    if (f->ops == &file_fd_ops && fs_attrs(f->file.name, &st)) {
        *dev = fs_path_dev(f->file.name);
        *uid = st.uid;
        *gid = st.gid;
        out->mode = st.mode;
        out->ino = st.ino;
        out->nlink = st.nlink;
        if (st.created)  cal_epoch_to_rtc(st.created, &out->created);
        if (st.modified) cal_epoch_to_rtc(st.modified, &out->modified);
        out->modified_ns = st.modified_ns;
    } else {
        struct cred *cr = cred_current();
        *uid = cred_euid(cr);
        *gid = cred_egid(cr);
        // A shared-memory object's is its CREATOR's, as Linux's shm_open()
        // file's is: how a client knows whose server it has found
        // (base/uchan.c), in a sandbox that may ask nothing else.
        if (f->ops == &shm_fd_ops) *uid = shm_creator_uid(f->shm.idx);
    }
    fd_put(di);
    return 0;
}

int sys_close(struct syscall_ctx *c) {
    // Kind-agnostic, and refcount-aware: fd_close() drops the
    // DESCRIPTOR, and the description behind it is torn down only when
    // the last descriptor naming it goes. That is what makes the
    // shell's save/restore dance safe --
    //
    //     saved = dup(1); dup2(f, 1); spawn(...); dup2(saved, 1); close(saved);
    //
    // -- because closing `saved` must not close the stream it named.
    // Closing the LAST writer of a pipe is still what turns a blocked
    // reader's wait into EOF; that now happens inside fd_desc_unref().
    c->regs[14] = fd_close(c->pml4, (int)c->a0) < 0 ? (uint64_t)(int64_t)-EBADF : 0;
    return 0;
}

int sys_dup(struct syscall_ctx *c) {
    // Lowest free descriptor naming the same description, as POSIX.
    uint64_t pml4 = c->pml4;
    int di = fd_desc_index(pml4, (int)c->a0);
    if (di < 0 || !desc_ref(di, 1)) { c->regs[14] = (uint64_t)(int64_t)-EBADF; return 0; }
    int fd = fd_install(pml4, di);
    if (fd < 0) {
        fd_desc_unref(di); // undo: the table was full
        c->regs[14] = (uint64_t)(int64_t)-EMFILE;
    } else {
        c->regs[14] = (uint64_t)fd;
    }
    return 0;
}

int sys_dup2(struct syscall_ctx *c) {
    // fd_dup2() reports -1 for both "oldfd is not open" and "newfd is out
    // of range", which are the same answer to the caller: EBADF names a
    // descriptor that cannot be used, whichever of the two it was.
    int r = fd_dup2(c->pml4, (int)c->a0, (int)c->a1);
    c->regs[14] = r < 0 ? (uint64_t)(int64_t)-EBADF : (uint64_t)r;
    return 0;
}

// Everything this process left open. Not part of its address space
// (fs.c and pipe.c are separate kernel resources, nothing about them is
// mapped into the process), so vmm_destroy_address_space() would not
// reclaim any of it.
void fd_release_all(uint64_t pml4_phys) {
    // The console claim is not an fd, but it is the same kind of thing: a
    // kernel resource keyed by address space that nothing else would
    // reclaim -- see tty_fd_process_gone().
    tty_fd_process_gone(pml4_phys);
    flock_release_owner(pml4_phys);   // every file lock, in one walk
    // Every descriptor this space holds, dropped through the same
    // refcounted path SYS_CLOSE uses. A pipe end must be RELEASED, not
    // just forgotten: a process that dies holding the last write end is
    // exactly how a reader learns there is no more output coming, and
    // dropping the reference silently would leave that reader blocked
    // forever on a dead writer. Sharing the unref path is also what
    // makes an INHERITED fd safe -- the parent's copy survives its
    // child dying.
    //
    // UNPUBLISHED FIRST, under the table's lock, so nothing finds the
    // table while its arrays go; the unrefs come after, outside it -- a
    // release may sleep.
    struct fd_space *sp = space_find(pml4_phys);
    if (!sp) return;
    struct fd_space gone = { 0 };   // its arrays, now this function's alone
    space_lock(sp);
    gone.d = sp->d;
    gone.cloexec = sp->cloexec;
    gone.retired = sp->retired;
    gone.cap = sp->cap;
    sp->d = NULL;
    sp->cloexec = NULL;
    sp->retired = NULL;
    sp->cap = 0;
    sp->next_fd = 0;
    __atomic_store_n(&sp->pml4, 0, __ATOMIC_RELEASE);   // reusable from here
    space_unlock(sp);
    for (int i = 0; i < gone.cap; i++)
        if (gone.d[i] >= 0) fd_desc_unref(gone.d[i]);
    space_drop_arrays(&gone);
}


// SYS_DUPFD -- dup to the lowest free descriptor AT OR ABOVE a floor.
// See abi/syscall_abi.h for why SYS_DUP and SYS_DUP2 cannot express it.
int sys_dupfd(struct syscall_ctx *c) {
    int fd = (int)(int32_t)c->a0;
    int min = (int)(int32_t)c->a1;
    if (min < 0) min = 0;
    c->regs[14] = (uint64_t)(int64_t)fd_dup_from(c->pml4, fd, min);
    return 0;
}

// SYS_FD_CLOEXEC -- query (-1), clear (0) or set (1). Returns the flag
// as it was before the call.
int sys_fd_cloexec(struct syscall_ctx *c) {
    int fd = (int)(int32_t)c->a0;
    int op = (int)(int32_t)c->a1;
    c->regs[14] = (uint64_t)(int64_t)fd_cloexec(c->pml4, fd, op);
    return 0;
}
