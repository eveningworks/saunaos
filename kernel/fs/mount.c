// The mount table, and the boot-time policy that fills it.
//
// This was the top half of vfs.c until `/boot` needed to be a second
// filesystem. The split is by concern, the same call `userland/apps/system/toywm/`
// made: vfs.c implements api/fs.h by dispatching a path to a backend,
// and this file decides which backends exist, where they are attached,
// and what is allowed to attach where. Neither half wants to be read
// while working on the other.
//
// See kernel/mount.h for the five rules this enforces and for what
// Linux and Windows do. Everything here is about not destroying data:
// a drive's root comes from a PARTITION, never a whole-disk volume;
// nothing is auto-formatted; and the ESP -- which holds the bootloader
// that started this kernel -- is mounted READ-ONLY unless somebody
// deliberately says otherwise.
#include "mount.h"
#include "block.h"
#include "tfs3.h"
#include "fat32.h"
#include "exfat.h"
#include "ramfs.h"
#include "ata.h"
#include "klog.h"
#include "kfmt.h"
#include "string.h"
#include "multiboot.h"
#include "partition.h"
#include "stick_writers.h"
#include "syscalls.h" // fd_desc[] -- the open-file check in mount_remove()
#include "scheduler.h" // the drain's park and wake
#include "barrier.h"   // cpu_relax()
#include "dirattr.h"  // dirattr_forget_all() at the end of exclusion
#include "heap.h"      // choose_root_disk()'s candidate list
#include "imgcache.h"  // a mount changes what every path under its point names
#include "iowatch.h"   // a watched thread's every take of a mount's lock
#include "loop.h"      // an image's device, detached after its unmount

// driver-none: re-registers a disk a driver already found

// Priority order: first probe() == 1 wins.
//
// Order decides which backend is ASKED first, not which one wins: two
// formats' magics live at different offsets, so a volume is claimed by
// at most one probe. There is no contested volume.
static const struct fs_ops *const g_backends[] = {
    &tfs3_ops,
    &fat32_ops,
    &fat_ops,
    &exfat_ops,
};
#define FS_BACKEND_COUNT ((int)(sizeof(g_backends) / sizeof(g_backends[0])))

// RAMFS IS DELIBERATELY NOT IN THAT TABLE, and it is not an oversight.
// g_backends is the list of ON-DISK backends: things a probe can find
// on a volume, things `fsformat` can write to one. ramfs is neither --
// it is chosen by the policy below when there is no usable volume at
// all, and it is reached through this pointer instead.
//
// Being in the table would be actively dangerous, which is the part
// worth keeping: fs_format_backend() wipes every OTHER backend's
// signatures before formatting with the named one, so `fsformat ramfs`
// would erase TFS3's superblock from a perfectly good disk and THEN
// fail its own persistence check. Out of the table, that command finds
// no such backend and refuses before touching anything.
static const struct fs_ops *const g_ram_backend = &ramfs_ops;

// THE TABLE GROWS AND IS READ WITHOUT A LOCK (mount_resolve()), so it
// is REPLACED, never reallocated: a bigger array of slot pointers is
// published and the old one is never freed, so a reader mid-walk keeps a
// valid array whose slots are the same as the new one's at the same
// indices. Slots never move or free -- a slot outlives its mount (its
// lock may have waiters). The first sixteen are static, for the boot.
struct mount_table {
    int cap;
    struct mount **slot;
};
#define S(i) &g_slots0[i]
static struct mount g_slots0[16];
static struct mount *g_ptrs0[16] = { S(0), S(1), S(2), S(3), S(4), S(5), S(6), S(7),
                                     S(8), S(9), S(10), S(11), S(12), S(13), S(14), S(15) };
#undef S
static struct mount_table g_tab0 = { 16, g_ptrs0 };
static struct mount_table *g_tab = &g_tab0;

static inline int mt_cap(void) { return __atomic_load_n(&g_tab, __ATOMIC_ACQUIRE)->cap; }
static inline struct mount *mt(int i) { return __atomic_load_n(&g_tab, __ATOMIC_ACQUIRE)->slot[i]; }

static int *g_order;   // exclusive_take()'s lock order; defined with it below

// Doubles the table, under g_grow_lock (free_slot()).
static int mt_grow(void) {
    int cap = g_tab->cap * 2;
    struct mount_table *t = kzalloc(sizeof *t);
    struct mount **slots = kzalloc((size_t)cap * sizeof *slots);
    int *order = kzalloc((size_t)cap * sizeof *order);
    if (!t || !slots || !order) { kfree(t); kfree(slots); kfree(order); return 0; }
    for (int i = 0; i < g_tab->cap; i++) slots[i] = g_tab->slot[i];
    for (int i = g_tab->cap; i < cap; i++) {
        slots[i] = kzalloc(sizeof **slots);
        if (!slots[i]) {
            for (int j = g_tab->cap; j < i; j++) kfree(slots[j]);
            kfree(slots); kfree(t);
            return 0;
        }
    }
    t->cap = cap;
    t->slot = slots;
    __atomic_store_n(&g_order, order, __ATOMIC_RELEASE);   // first: see exclusive_take()
    __atomic_store_n(&g_tab, t, __ATOMIC_RELEASE);   // the old table is kept: see above
    return 1;
}

// ---- the table -----------------------------------------------------

int mount_count(void) {
    int n = 0;
    for (int i = 0; i < mt_cap(); i++) if (mt(i)->used) n++;
    return n;
}

uint32_t mount_number(const struct mount *m) {
    for (int i = 0; m && i < mt_cap(); i++) if (mt(i) == m) return (uint32_t)i + 1;
    return 0;
}

const struct mount *mount_at(int index) {
    int n = 0;
    for (int i = 0; i < mt_cap(); i++) {
        if (!mt(i)->used) continue;
        if (n == index) return mt(i);
        n++;
    }
    return NULL;
}

const struct mount *mount_root(void) {
    for (int i = 0; i < mt_cap(); i++) {
        if (mt(i)->used && mt(i)->point_len == 1) return mt(i);
    }
    return NULL;
}

// Does `path` fall under mount point `point`? RULE 1: the prefix must
// end at a COMPONENT BOUNDARY. A bare k_strncmp() would hand
// `/bootloader.cfg` to the mount at `/boot`, which is one filesystem
// serving another's files with nothing to notice it.
static int under(const char *point, int plen, const char *path) {
    if (plen == 1) return 1; // the root claims everything nothing else does
    if (k_strncmp(path, point, (uint32_t)plen) != 0) return 0;
    char next = path[plen];
    return next == '\0' || next == '/';
}

// The longest mount point `path` is under, or NULL.
static const struct mount *resolve_walk(const char *path) {
    const struct mount *best = NULL;
    for (int i = 0; i < mt_cap(); i++) {
        const struct mount *m = mt(i);
        if (!m->used) continue;
        if (!under(m->point, m->point_len, path)) continue;
        // LONGEST prefix, so a mount at /boot/grub would outrank one at
        // /boot -- nesting works without being a special case.
        if (!best || m->point_len > best->point_len) best = m;
    }
    return best;
}

// RULE 2: the backend is handed a root-relative path and never learns
// where it is mounted.
//
// **THE RESULT POINTS INTO `path`** -- stripping a mount point leaves a
// SUFFIX, so there is nothing to copy and no buffer to size. It used to
// copy into the caller's array, which put an FS_PATH_MAX local in every
// fs_*() in vfs.c; at 4096 that was a quarter of a kernel stack per
// call. The borrow is only valid while `path` is.
static const char *sub_of(const struct mount *m, const char *path) {
    const char *rest = (m->point_len == 1) ? path : path + m->point_len;
    return (rest[0] == '\0') ? "/" : rest; // "" means the mount point itself
}

const struct mount *mount_resolve(const char *path, const char **out_sub) {
    if (!path) path = "/";
    const struct mount *best = resolve_walk(path);
    if (best && out_sub) *out_sub = sub_of(best, path);
    return best;
}

// **A SLOT'S WRITER HOLDS THE KERNEL LOCK** -- a syscall, or the kernel
// context -- so two writers never meet. A reader holding no kernel lock -- which is
// what otherwise keeps a writer out mid-walk -- sees an odd count, or a
// count that moved, and declines; record() still publishes `used` last
// for the locked readers, which walk with no lock at all.
static uint32_t g_mt_seq;

static void mt_write_begin(void) {
    __atomic_store_n(&g_mt_seq, g_mt_seq + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);   // the odd count before any slot store
}

static void mt_write_end(void) {
    __atomic_store_n(&g_mt_seq, g_mt_seq + 1, __ATOMIC_RELEASE);
}

void mount_table_write_begin(void) { mt_write_begin(); }
void mount_table_write_end(void)   { mt_write_end(); }

const struct mount *mount_resolve_lockless(const char *path, const char **out_sub,
                                           uint32_t *gen) {
    if (!path) return NULL;
    uint32_t s = __atomic_load_n(&g_mt_seq, __ATOMIC_ACQUIRE);
    if (s & 1) return NULL;
    const struct mount *m = resolve_walk(path);
    uint32_t g = m ? __atomic_load_n(&m->gen, __ATOMIC_RELAXED) : 0;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);   // every read above before the re-read
    if (!m || __atomic_load_n(&g_mt_seq, __ATOMIC_RELAXED) != s) return NULL;
    *gen = g;
    if (out_sub) *out_sub = sub_of(m, path);
    return m;
}

// ---- mounting ------------------------------------------------------

// ---- the locks -------------------------------------------------------

static int depth_of(const struct mount *m) {
    if (!m->used) return FS_PATH_MAX;           // empty slots last
    if (m->point_len == 1) return 0;            // the root
    int d = 0;
    for (int i = 0; i < m->point_len; i++) if (m->point[i] == '/') d++;
    return d;
}

// EVERY MOUNT'S LOCK IS ONE LOCKDEP CLASS, "mount", TAKEN AS ITS DEPTH'S
// SUBCLASS: the order is parent before child, so `/` then `/boot` is an
// edge mount/0 -> mount/1 and the reverse an inversion (lockdep.h). A
// re-take after a dropped stretch (mount_wait(), mount_io_end()) is the
// same subclass. Named here rather than when a slot is made: the first
// sixteen are static, the rest come from mt_grow().
static struct kmutex *slot_lock(struct mount *m) {
    kmutex_name(&m->lock, "mount");
    return &m->lock;
}

// EVERY EXCLUSIVE TAKE ENDS HERE: a nowait reader that got in while the
// lock was free is still reading (mount_read_trylock()). It runs with
// interrupts off and never sleeps, so the wait is the length of one read,
// and none can start now -- the lock is held.
static void drain_readers(struct mount *m) {
    while (__atomic_load_n(&m->readers, __ATOMIC_ACQUIRE)) cpu_relax();
}

static void lock_slot(struct mount *m) {
    iowatch_note(m->point);
    kmutex_lock_nested(slot_lock(m), LOCKDEP_ENABLED ? depth_of(m) : 0);
    drain_readers(m);
}

// The lock is mutable state in an otherwise read-mostly table; callers
// hold `const struct mount *` from mount_resolve().
void mount_lock(const struct mount *m)   { lock_slot((struct mount *)m); }
void mount_unlock(const struct mount *m) { kmutex_unlock(&((struct mount *)m)->lock); }
int mount_trylock(const struct mount *m) {
    // Counted when TAKEN: a lock-free call that fails it declines and
    // comes back through lock_slot(), which counts it then.
    int got = kmutex_trylock_nested(slot_lock((struct mount *)m), LOCKDEP_ENABLED ? depth_of(m) : 0);
    if (got) {
        iowatch_note(m->point);
        drain_readers((struct mount *)m);
    }
    return got;
}

// The count moves under the lock's own wait_lock, which is what makes
// "free" and "a reader in" one step: a take sets the depth under that
// lock, so a reader counted before it is drained, and one after it sees
// the lock held.
int mount_read_trylock(const struct mount *m) {
    struct mount *mm = (struct mount *)m;
    uint64_t f;
    __asm__ volatile ("pushfq; popq %0" : "=r"(f));
    if (f & (1u << 9)) {   // interrupts on: refused, and said once (mount.h)
        static int said;
        if (!said) {
            said = 1;
            klog_printf(KLOG_ERR "mount: a shared take of %s with interrupts on, refused -- "
                        "a reader switched out would hang a taker\n", m->point);
        }
        return 0;
    }
    if (!kmutex_unheld_begin(&mm->lock, &f)) return 0;
    __atomic_add_fetch(&mm->readers, 1, __ATOMIC_ACQ_REL);
    kmutex_unheld_end(&mm->lock, f);
    return 1;   // not iowatch_note()d: a read that declines is noted once, at lock_slot()
}

void mount_read_unlock(const struct mount *m) {
    __atomic_sub_fetch(&((struct mount *)m)->readers, 1, __ATOMIC_RELEASE);
}

// EVERY SLOT, used or not, so the set released is the set taken even if
// the table changes in between -- which is what a mount under exclusion
// does. Ordered parent before child (see mount.h); a nested call takes
// each again, which the recursion makes free.
//
// g_excl FIRST, so the order is computed from a table no other exclusive
// holder is changing -- the table only changes under exclusion.
static struct kmutex g_excl;
static void drain(struct mount *m);

static void exclusive_take(void);
static void exclusive_release(void);

// AND NO PER-OBJECT LOCK HELD: an op that took an inode lock and dropped
// the volume lock for its I/O is still mid-call, waiting to retake it --
// so holding every mount lock would leave it stuck and us facing its
// inode. Take, check, and if anything is held let go and wait for it.
// Rare (partition writes, the legacy `run`, mount changes), so the retry
// costs nothing that matters.
//
// Counts OTHER callers' locks (the backend's locks_held() says so): a
// nested exclusion inside an op holding its own would otherwise wait on
// itself forever. And a nested call skips the wait altogether -- the
// outer one already did it.
static char g_excl_wait;   // an address to park on; mount_locks_released() wakes it

void mount_locks_released(void) { scheduler_wake(&g_excl_wait, 0); }

void fs_exclusive_begin(void) {
    // A walk during the stretch asks the backend, and so waits it out.
    dirattr_forget_all();
    int me = scheduler_current_pid();
    int nested = kmutex_held(&g_excl) && kmutex_owner(&g_excl) == me;
    kmutex_lock(&g_excl);
    for (;;) {
        scheduler_wait_arm(&g_excl_wait);
        exclusive_take();
        int held = 0;
        for (int i = 0; !nested && i < mt_cap(); i++) {
            struct mount *m = mt(i);
            if (m->used && m->fs->locks_held && m->fs->locks_held(m->state)) held = 1;
        }
        if (!held) { scheduler_wait_disarm(); return; }
        exclusive_release();
        // A release happens under a mount lock we no longer hold, i.e.
        // after the arm above, so it cannot be missed.
        if (!scheduler_block_kernel(&g_excl_wait, SCHED_WAIT_LOCK)) {
            scheduler_wait_disarm();
            cpu_relax();
        }
    }
}

// Parent before child, by DEPTH: every slot at depth 0, then 1, ... An
// unused slot counts as depth 0. A pass per level rather than a sorted
// copy, so taking every lock allocates nothing and cannot fail.
// The lock order, parent before child, sorted into a buffer at least as
// long as the table. mt_grow() publishes a longer one BEFORE the longer
// table and keeps the old, so a take that sees a capacity always has room
// -- and taking every lock never allocates, so it cannot half-fail.
static int g_order0[16];
static int *g_order = g_order0;

static void exclusive_take(void) {
    int cap = mt_cap();
    int *order = __atomic_load_n(&g_order, __ATOMIC_ACQUIRE);
    for (int i = 0; i < cap; i++) order[i] = i;
    for (int i = 1; i < cap; i++) {
        int v = order[i], j = i;
        while (j > 0 && depth_of(mt(order[j - 1])) > depth_of(mt(v))) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = v;
    }
    // Many of one class at once, serialised by g_excl (lockdep.h).
    for (int i = 0; i < cap; i++) {
        kmutex_lock_nest_lock(slot_lock(mt(order[i])), &g_excl);
        drain_readers(mt(order[i]));
    }
    // AND NOTHING AT THE DISK: a call that dropped its lock for device
    // I/O is still in the driver (mount_io_begin()).
    for (int i = 0; i < mt_cap(); i++) if (mt(i)->used) drain(mt(i));
}

// Exactly the locks exclusive_take() took: a table grown in between has
// slots this context never locked -- unused ones, so nothing missed them.
static void exclusive_release(void) {
    int me = scheduler_current_pid();
    for (int i = mt_cap() - 1; i >= 0; i--) {
        struct kmutex *l = &mt(i)->lock;
        if (kmutex_held(l) && kmutex_owner(l) == me) kmutex_unlock(l);
    }
}

// ---- device I/O without the lock ----------------------------------------

static int can_drop(struct mount *m);

static struct mount *mount_of_state(void *st) {
    if (!st) return NULL;
    for (int i = 0; i < mt_cap(); i++)
        if (mt(i)->used && mt(i)->state == st) return mt(i);
    return NULL;   // a scratch state (probe, format, a test): no mount to drop
}

// Wait until `m` has no open gap. The caller holds m's lock, so no new
// gap can open; the ones in flight need only the device to finish.
static void drain(struct mount *m) {
    for (;;) {
        scheduler_wait_arm(&m->io_gaps);
        if (!__atomic_load_n(&m->io_gaps, __ATOMIC_ACQUIRE)) {
            scheduler_wait_disarm();
            return;
        }
        if (!scheduler_block_kernel(&m->io_gaps, SCHED_WAIT_LOCK)) {
            scheduler_wait_disarm();
            cpu_relax();   // no slot to park in: spin, preemptible
        }
    }
}

void mount_io_drain(void *st) {
    struct mount *m = mount_of_state(st);
    if (m) drain(m);
}

int mount_io_begin(void *st, struct mount_io *g) {
    struct mount *m = mount_of_state(st);
    g->m = NULL;
    if (!m) return 0;
    // EXACTLY ONCE, and ours: a nested hold would not really release it,
    // and an exclusive holder has promised the disk is quiet.
    if (!can_drop(m)) return 0;
    g->m = m;
    g->gen = m->gen;
    __atomic_add_fetch(&m->io_gaps, 1, __ATOMIC_ACQ_REL);
    kmutex_unlock(&m->lock);
    return 1;
}

// Can this caller drop m's lock at all? Held exactly once, by it, and
// not under exclusion -- mount_io_begin()'s test.
static int can_drop(struct mount *m) {
    int me = scheduler_current_pid();
    if (m->lock.depth != 1 || !m->lock.owned || m->lock.owner != me || m->lock.handed)
        return 0;
    return !(kmutex_held(&g_excl) && kmutex_owner(&g_excl) == me);
}

int mount_wait(void *st, const void *chan) {
    struct mount *m = mount_of_state(st);
    if (!m || !can_drop(m)) return 0;
    uint32_t gen = m->gen;
    // ARMED BEFORE THE UNLOCK: the release that ends this wait happens
    // under the lock, i.e. after this point, so it cannot be missed.
    scheduler_wait_arm(chan);
    kmutex_unlock(&m->lock);
    if (!scheduler_block_kernel(chan, SCHED_WAIT_LOCK)) {
        scheduler_wait_disarm();
        cpu_relax();          // no slot to park in: retry, preemptibly
    }
    lock_slot(m);
    return (m->used && m->gen == gen) ? 1 : -1;
}

// mount_wait() with a deadline, for a backend waiting on something that
// may never answer (userfs: a daemon, and behind it a network).
int mount_wait_until(void *st, const void *chan, uint64_t wake_at_ns) {
    struct mount *m = mount_of_state(st);
    if (!m || !can_drop(m)) return 0;
    uint32_t gen = m->gen;
    scheduler_wait_arm(chan);
    kmutex_unlock(&m->lock);
    if (!scheduler_block_kernel_until(chan, SCHED_WAIT_LOCK, wake_at_ns)) {
        scheduler_wait_disarm();
        cpu_relax();
    }
    lock_slot(m);
    return (m->used && m->gen == gen) ? 1 : -1;
}

int mount_can_wait(void *st) {
    struct mount *m = mount_of_state(st);
    return m && can_drop(m);
}

void mount_op_restart(void *st) {
    struct mount *m = mount_of_state(st);
    if (m) m->restart = 1;
}

int mount_op_depth(void *st) {
    struct mount *m = mount_of_state(st);
    return m ? m->lock.depth : 0;
}

int mount_drop_begin(void *st, struct mount_drop *g) {
    struct mount *m = mount_of_state(st);
    g->m = NULL;
    if (!m) return 0;
    if (!can_drop(m)) return -1;
    g->m = m;
    g->gen = m->gen;
    kmutex_unlock(&m->lock);
    return 1;
}

int mount_drop_end(struct mount_drop *g) {
    struct mount *m = g->m;
    lock_slot(m);
    return m->used && m->gen == g->gen;
}

int mount_io_end(struct mount_io *g) {
    struct mount *m = g->m;
    if (__atomic_sub_fetch(&m->io_gaps, 1, __ATOMIC_ACQ_REL) == 0)
        scheduler_wake(&m->io_gaps, 0);
    lock_slot(m);
    return m->used && m->gen == g->gen;
}

void fs_exclusive_end(void) {
    // What an exclusive holder did -- fsck, a replay, a resize -- went
    // round fs_chmod() and friends, so no folder's cached mode is trusted.
    dirattr_forget_all();
    exclusive_release();
    kmutex_unlock(&g_excl);
}

// Moves at every mount and unmount, so fs_generation_of() moves for every
// path: what a path names may have changed with no write to it.
static uint32_t g_epoch;

uint32_t mount_epoch(void) { return g_epoch; }

// Empty a slot. NOT a memset: the lock may have callers queued on it,
// and `gen` is how they find out the mount they resolved has gone.
static void slot_clear(struct mount *m) {
    int was = m->used;
    if (was) g_epoch++;
    stick_forget_mount(m);
    struct kmutex lock = m->lock;
    uint32_t gen = m->gen + 1;
    mt_write_begin();
    k_memset(m, 0, sizeof *m);
    m->lock = lock;
    m->gen = gen;
    mt_write_end();
    // AFTER the slot is gone: a fill stamped with the new epoch could
    // still have resolved the old mount and cached its root.
    if (was) dirattr_forget_all();
}

int fs_lock_held_at(const char *path) {
    const struct mount *m = mount_resolve(path, 0);
    return m ? kmutex_held(&m->lock) : 0;
}

int fs_lock_owner_at(const char *path) {
    const struct mount *m = mount_resolve(path, 0);
    return m ? kmutex_owner(&m->lock) : 0;
}

// ---- per-mount backend state ---------------------------------------

// **A SCRATCH OPERATION HOLDS THE FILESYSTEM LOCK**, like any backend
// call: its state is private, but a backend's per-call scratch buffers
// (and tfs3's journal staging) are module-level until stage 2 of
// docs/design/fslock-design.md. Recursive, so a probe run from inside an
// FS_OP nests.
int mount_scratch_begin(const struct fs_ops *fs, struct fs_scratch *sc) {
    sc->fs = fs;
    sc->st = NULL;
    sc->excl = 0;
    if (!fs->state_alloc) return 1;   // a backend with no state needs none
    void *st = fs->state_alloc();
    if (!st) return 0;
    fs_exclusive_begin();             // released by mount_scratch_end()
    sc->st = st;
    sc->excl = 1;
    return 1;
}

// NO LOCK: every backend's working state has been its own since
// docs/design/fslock-design.md's stage 2a, so a job on a scratch state touches
// nothing a mount uses. Holding every mount's lock for one froze every
// filesystem call on the machine, the desktop's included, for the twelve
// minutes a tfs3 shrink took on a USB stick (2026-10-30).
int mount_scratch_own(const struct fs_ops *fs, struct fs_scratch *sc) {
    sc->fs = fs;
    sc->st = NULL;
    sc->excl = 0;
    if (!fs->state_alloc) return 1;
    sc->st = fs->state_alloc();
    return sc->st != NULL;
}

void mount_scratch_end(struct fs_scratch *sc) {
    if (!sc->st) return;   // a backend with no state: no lock was taken
    sc->fs->state_free(sc->st);
    sc->st = NULL;
    if (sc->excl) fs_exclusive_end();
    sc->excl = 0;
}

// Is a backend already mounted somewhere, and how many times? A
// backend whose state is module-level statics may be mounted once
// (fs_ops.max_mounts) -- and the failure of ignoring that is silent
// rather than loud, which is why it is checked here and not discovered:
// a second mount would re-point the one set of statics and leave the
// FIRST mount reading the second one's volume.
static int mounts_of(const struct fs_ops *fs) {
    int n = 0;
    for (int i = 0; i < mt_cap(); i++) {
        if (mt(i)->used && mt(i)->fs == fs) n++;
    }
    return n;
}

static struct kmutex g_grow_lock;   // one grower at a time, or two tables get published

static struct mount *free_slot(void) {
    for (int i = 0; i < mt_cap(); i++) if (!mt(i)->used) return mt(i);
    int first_new = mt_cap();
    kmutex_lock(&g_grow_lock);
    int ok = mt_cap() > first_new || mt_grow();
    kmutex_unlock(&g_grow_lock);
    return ok ? mt(first_new) : NULL;
}

static struct mount *find_point(const char *point) {
    for (int i = 0; i < mt_cap(); i++) {
        if (mt(i)->used && k_strcmp(mt(i)->point, point) == 0) return mt(i);
    }
    return NULL;
}

// The display.c caps_are_honest() analogue: a capability and its
// optional function pointer are one fact stated twice, and a backend
// whose two statements disagree is refused.
static int caps_are_honest(const struct fs_ops *fs) {
    if (!fs->name || !fs->probe || !fs->wipe || !fs->format || !fs->init) return 0;
    if (fs->max_mounts < 1) return 0;
    // Optional ops: the bit and the pointer must agree, both ways -- a
    // NULL op behind a declared cap would crash a caller that trusted
    // fs_has(); a real op behind an undeclared cap is a feature callers
    // can never find. display.c's rule, verbatim.
    if (((fs->caps & FS_CAP_HARDLINKS) != 0) != (fs->link != 0)) return 0;
    if (((fs->caps & FS_CAP_REPLACE) != 0) != (fs->rename_replace != 0)) return 0;
    if (((fs->caps & FS_CAP_RESIZE) != 0) != (fs->resize != 0)) return 0;
    if (((fs->caps & FS_CAP_MODE) != 0) != (fs->chmod != 0)) return 0;
    if (((fs->caps & FS_CAP_OWNER) != 0) != (fs->chown != 0)) return 0;
    // alloc and free are one fact stated twice.
    int st_ops = (fs->state_alloc != 0) + (fs->state_free != 0);
    if (st_ops == 1) return 0;
    // And a backend cannot promise a second mount without them: its
    // volume would be one set of statics read by two mounts, which is
    // the silent corruption max_mounts exists to refuse.
    if (fs->max_mounts > 1 && st_ops != 2) return 0;
    return 1;
}

// Fills a slot and announces it. `r` is what init() returned. `used`
// goes LAST: mount_resolve() reads the table without a lock and skips a
// slot that is not used, so it never matches a half-copied point.
static void record(struct mount *slot, const struct fs_ops *fs,
                   const struct block_device *dev, const char *point,
                   unsigned flags, int r) {
    // BEFORE THE TABLE IS WRITTEN: this may wait for the disk, and a writer
    // that sleeps lets another in (mt_write_begin()).
    //
    // The mounting process owns a mount -- the kernel context (root) for
    // every boot-time one; automountd and smbfsd hand theirs on to the
    // seat's account with a chown of the point. THE SYSTEM'S OWN `/` has its
    // owner and mode on the disk (vfs.c's root_kept()).
    struct fs_new_attrs a;
    fs_new_attrs(0755, 1, 0, &a);
    uint16_t root_mode = 0755;
    if (fs->came_up_readonly && fs->came_up_readonly(slot->state)) flags |= MNT_RDONLY;
    struct fs_stat_info root;
    k_memset(&root, 0, sizeof root);
    if (dev && !k_strcmp(point, "/") && (fs->caps & FS_CAP_MODE) && (fs->caps & FS_CAP_OWNER) &&
        fs->stat(slot->state, "/", &root)) {
        root_mode = root.mode & 07777;
        a.uid = root.uid;
        a.gid = root.gid;
    }
    if (fs->op_end) fs->op_end(slot->state);   // what stat() took; nobody else has it yet

    mt_write_begin();
    k_strlcpy(slot->point, point, sizeof slot->point);
    slot->point_len = (int)k_strlen(slot->point);
    slot->fs = fs;
    slot->dev = dev;
    slot->flags = flags;
    slot->uid = a.uid;
    slot->gid = a.gid;
    slot->root_mode = root_mode;
    // Persistence is the DEVICE's answer as well as the backend's:
    // TFS3 mounts a RAM image exactly as it mounts a disk and cannot
    // tell them apart, so asking it alone would report a live session
    // as persistent -- which `df`, `fsck` and the About window would
    // then repeat to the user. A backend that says 0 (ramfs) is not
    // persistent whatever the device says.
    slot->persistent = (r == 1) && dev && dev->persistent;
    __atomic_store_n(&slot->used, 1, __ATOMIC_RELEASE);
    mt_write_end();
    g_epoch++;
    klog_printf("fs: %s mounted at %s on %s%s%s\n", fs->name, slot->point,
                dev ? dev->name : "(no device)",
                (flags & MNT_RDONLY) ? ", read-only" : "",
                slot->persistent ? "" : " (not persistent -- files vanish on reboot)");
}

// The checks every new mount's point must pass, whatever answers it.
static int point_ok(const char *point, const char **why) {
    if (!point || point[0] != '/') { *why = "mount point must be an absolute path"; return 0; }
    int plen = (int)k_strlen(point);
    if (plen >= FS_PATH_MAX) { *why = "mount point too long"; return 0; }
    if (plen > 1 && point[plen - 1] == '/') { *why = "mount point must not end in '/'"; return 0; }

    if (find_point(point)) { *why = "something is already mounted there"; return 0; }
    // A mounted image's file hidden by a new mount would be read through
    // whatever answers there instead -- perhaps through itself.
    if (mount_backing_under(point, 0, 0)) {
        *why = "a mounted disc image's file is under it";
        return 0;
    }

    // RULE 3: the point must exist and be a directory on whatever
    // currently answers for it. Linux's rule -- mounting onto nothing
    // would create a path that exists only while mounted, which no
    // `ls` of the parent could show.
    if (plen > 1) {
        if (!mount_root()) { *why = "nothing is mounted to mount onto"; return 0; }
        if (!fs_is_dir(point)) { *why = "mount point does not exist, or is not a directory"; return 0; }
    }
    return 1;
}

// The file a mount reads its volume from: refused inside its own point,
// or when it is already some mount's image. Fills its mount and inode.
struct backing_id {
    const struct mount *bm;
    uint64_t ino;
};

static int backing_ok(const char *point, const char *backing, struct backing_id *id, const char **why) {
    id->bm = 0;
    id->ino = 0;
    if (!backing) return 1;
    if (k_strlen(backing) >= FS_PATH_STORED_MAX) { *why = "the image's path is too long"; return 0; }
    // Its own file hidden under it would be read THROUGH it, forever.
    if (under(point, (int)k_strlen(point), backing)) {
        *why = "the image is inside the folder it would be mounted on";
        return 0;
    }
    // ONE IMAGE, ONE DRIVE: a second mount of it is refused (base/udrive.h
    // answers where the first one is).
    struct fs_stat_info bst;
    id->bm = mount_resolve(backing, 0);
    int have_ino = fs_stat(backing, &bst);
    if (have_ino) id->ino = bst.ino;
    for (int i = 0; i < mt_cap(); i++) {
        struct mount *o = mt(i);
        if (o->used && o->backing[0] && (!k_strcmp(o->backing, backing) ||
                                         (have_ino && o->backing_mount == id->bm && o->backing_ino == bst.ino))) {
            *why = "that disc image is already mounted";
            return 0;
        }
    }
    return 1;
}

static int add_volume(const struct block_device *dev, const char *fstype, const char *point, unsigned flags,
                      uint64_t size_bytes, const char *backing, const char **why);

int mount_add(const struct block_device *dev, const char *fstype,
              const char *point, unsigned flags, uint64_t size_bytes,
              const char **why) {
    static const char *dummy;
    if (!why) why = &dummy;
    *why = "";
    return add_volume(dev, fstype, point, flags, size_bytes, 0, why);
}

int mount_add_image(const struct block_device *dev, const char *point, unsigned flags,
                    const char *backing, const char **why) {
    static const char *dummy;
    if (!why) why = &dummy;
    *why = "";
    return add_volume(dev, 0, point, flags, 0, backing, why);
}

static int add_volume(const struct block_device *dev, const char *fstype, const char *point, unsigned flags,
                      uint64_t size_bytes, const char *backing, const char **why) {
    if (!point_ok(point, why)) return 0;
    struct backing_id bid;
    if (!backing_ok(point, backing, &bid, why)) return 0;

    if (dev) {
        if (blk_device_is_gone(dev)) { *why = "that disk has been removed"; return 0; }
        if (fs_volume_busy(dev)) { *why = "that volume is being formatted or resized"; return 0; }
        for (int i = 0; i < mt_cap(); i++) {
            if (mt(i)->used && mt(i)->dev == dev) {
                *why = "that volume is already mounted";
                return 0;
            }
        }
    }

    struct mount *slot = free_slot();
    if (!slot) { *why = "out of memory for the mount table"; return 0; }

    // A named type is asked directly; an unnamed one is probed, which
    // is what `mount 2 /boot` does. ramfs is reachable BY NAME only --
    // it claims nothing, so a probe would never find it, and that is
    // what makes `mount ramfs /mnt` a scratch filesystem rather than a
    // thing that happens to a disk.
    const struct fs_ops *chosen = NULL;
    const struct fs_ops *at_limit = NULL;   // skipped for its mount limit
    if (fstype && fstype[0]) {
        if (k_strcmp(fstype, g_ram_backend->name) == 0) {
            chosen = g_ram_backend;
            dev = NULL; // it has no volume, whatever was named
        } else {
            for (int i = 0; i < FS_BACKEND_COUNT; i++) {
                if (k_strcmp(g_backends[i]->name, fstype) == 0) { chosen = g_backends[i]; break; }
            }
            if (!chosen) { *why = "no such filesystem type"; return 0; }
            if (!dev) { *why = "that filesystem needs a volume"; return 0; }
            struct fs_scratch sc;
            if (!mount_scratch_begin(chosen, &sc)) { *why = "out of memory"; return 0; }
            int claimed = chosen->probe(sc.st, dev);
            mount_scratch_end(&sc);
            if (claimed != 1) { *why = "no such filesystem on that volume"; return 0; }
        }
    } else {
        if (!dev) { *why = "no volume, and no filesystem type named"; return 0; }
        for (int i = 0; i < FS_BACKEND_COUNT; i++) {
            const struct fs_ops *fs = g_backends[i];
            if (!fs->volume_relative || !caps_are_honest(fs)) continue;
            // A BACKEND AT ITS MOUNT LIMIT IS NOT ASKED. It could not be
            // mounted anyway, and probing it is what turned a
            // side-effect in one probe into a silently empty root.
            if (mounts_of(fs) >= fs->max_mounts) { at_limit = fs; continue; }
            struct fs_scratch sc;
            if (!mount_scratch_begin(fs, &sc)) continue;
            int claimed = fs->probe(sc.st, dev);
            mount_scratch_end(&sc);
            if (claimed == 1) { chosen = fs; break; }
        }
        // A BACKEND SKIPPED FOR ITS LIMIT IS A DIFFERENT ANSWER FROM
        // "nothing recognises this". Saying the first when the second
        // was true sent a session hunting a bad format for a volume that
        // was perfectly good -- the backend was simply already mounted.
        // We cannot know it WOULD have claimed the volume without
        // probing it, which is exactly what the skip exists to avoid, so
        // the message says both halves rather than guessing.
        if (!chosen && at_limit) {
            *why = "nothing else recognises it, and the filesystem that might "
                   "is already mounted (one at a time)";
            return 0;
        }
        if (!chosen) { *why = "nothing recognises the filesystem on that volume"; return 0; }
    }

    if (!caps_are_honest(chosen)) { *why = "that backend's capabilities are inconsistent"; return 0; }
    if (mounts_of(chosen) >= chosen->max_mounts) {
        *why = "that filesystem can only be mounted once at a time";
        return 0;
    }

    void *state = NULL;
    if (chosen->state_alloc) {
        state = chosen->state_alloc();
        if (!state) { *why = "out of memory"; return 0; }
    }

    // A backend call -- see mount_scratch_begin() -- and the recording
    // with it: a format or resize claims a volume under this same
    // exclusion (vfs.c, claim_volume()), so the claim either comes first
    // and is refused here, or sees this mount in the table.
    fs_exclusive_begin();
    int busy = dev && fs_volume_busy(dev);
    int r = busy ? -1 : chosen->init(state, dev, size_bytes);
    if (r >= 0) {
        slot->state = state;
        k_strlcpy(slot->backing, backing ? backing : "", sizeof slot->backing);
        slot->backing_mount = bid.bm;
        slot->backing_ino = bid.ino;
        record(slot, chosen, dev, point, flags, r);
        if (dev) blk_get(dev);   // a device not in the table (a test's) is simply not counted
    }
    fs_exclusive_end();
    if (r < 0) {
        if (state) chosen->state_free(state);
        *why = busy ? "that volume is being formatted or resized" : "the filesystem would not mount";
        return 0;
    }
    imgcache_forget(point);
    return 1;
}

// A backend that is NOT in g_backends and has no volume, mounted with a
// state its caller built (userfs: the daemon's queue). Nothing probes
// for it and nothing names it by type -- only the code that owns it can
// mount it. On failure the caller still owns `state`.
int mount_add_nodev(const struct fs_ops *fs, void *state, const char *point,
                    unsigned flags, const char *backing, const char **why) {
    static const char *dummy;
    if (!why) why = &dummy;
    *why = "";
    if (!point_ok(point, why)) return 0;
    struct backing_id bid;
    if (!backing_ok(point, backing, &bid, why)) return 0;
    struct mount *slot = free_slot();
    if (!slot) { *why = "out of memory for the mount table"; return 0; }
    if (mounts_of(fs) >= fs->max_mounts) { *why = "too many of that kind mounted"; return 0; }
    fs_exclusive_begin();
    slot->state = state;
    k_strlcpy(slot->backing, backing ? backing : "", sizeof slot->backing);
    slot->backing_mount = bid.bm;
    slot->backing_ino = bid.ino;
    record(slot, fs, NULL, point, flags, 0);
    fs_exclusive_end();
    imgcache_forget(point);
    return 1;
}

int mount_backing_under(const char *path, char *point, int cap) {
    int plen = (int)k_strlen(path);
    while (plen > 1 && path[plen - 1] == '/') plen--;
    int any = 0;
    for (int i = 0; i < mt_cap(); i++) {
        struct mount *m = mt(i);
        if (!m->used || !m->backing[0]) continue;
        any = 1;
        if (under(path, plen, m->backing)) {
            if (point && cap > 0) k_strlcpy(point, m->point, (size_t)cap);
            return 1;
        }
    }
    if (!any) return 0;
    // BY IDENTITY TOO: FAT32, exFAT and ISO names ignore case, so another
    // spelling of the image's own name reaches the same file.
    struct fs_stat_info st;
    const struct mount *pm = mount_resolve(path, 0);
    if (!pm || !fs_stat(path, &st) || st.is_dir) return 0;
    for (int i = 0; i < mt_cap(); i++) {
        struct mount *m = mt(i);
        if (m->used && m->backing[0] && m->backing_mount == pm && m->backing_ino == st.ino) {
            if (point && cap > 0) k_strlcpy(point, m->point, (size_t)cap);
            return 1;
        }
    }
    return 0;
}

// Is any process holding an open file under this mount? `struct
// open_file` already records a FD_FILE's absolute path, so this needs
// no new bookkeeping -- and bookkeeping that exists only to answer one
// question is the kind that drifts out of step with what it counts.
static int has_open_files(const struct mount *m) {
    for (int i = 0; i < fd_desc_count(); i++) {
        const struct open_file *f = fd_desc_at(i);
        if (!f) continue;
        if (f->refs <= 0 || f->ops != &file_fd_ops) continue;
        if (under(m->point, m->point_len, f->file.name)) return 1;
    }
    return 0;
}

static int remove_locked(const char *point, const char **why);

int mount_remove(const char *point, const char **why) {
    static const char *dummy;
    if (!why) why = &dummy;
    *why = "";

    if (!point) { *why = "no mount point given"; return 0; }
    // HELD FOR THE WHOLE REMOVAL, so no backend call is mid-flight on
    // this mount while it is torn down; one that resolved it earlier
    // finds it gone once it gets the lock (vfs.c's FS_OP).
    fs_exclusive_begin();
    const struct mount *was = find_point(point);
    const struct block_device *dev = was ? was->dev : 0;
    int ok = remove_locked(point, why);
    fs_exclusive_end();
    if (ok) imgcache_forget(point);
    // A loop device's last writes reach its file on `/` or another
    // mount, whose lock the exclusion held: only now.
    if (ok && dev && loop_is(dev)) loop_detach(dev);
    return ok;
}

static int remove_locked(const char *point, const char **why) {
    struct mount *m = find_point(point);
    if (!m) { *why = "nothing is mounted there"; return 0; }
    if (m->point_len == 1) { *why = "the root filesystem cannot be unmounted"; return 0; }

    // Something mounted UNDER this one holds it in place, exactly as a
    // process's open file does. Unmount the deeper one first.
    for (int i = 0; i < mt_cap(); i++) {
        if (!mt(i)->used || mt(i) == m) continue;
        if (under(m->point, m->point_len, mt(i)->point)) {
            *why = "another filesystem is mounted underneath it";
            return 0;
        }
    }

    if (has_open_files(m)) { *why = "a file on it is still open"; return 0; }
    for (int i = 0; i < mt_cap(); i++) {
        if (mt(i)->used && mt(i) != m && mt(i)->backing[0] &&
            under(m->point, m->point_len, mt(i)->backing)) {
            *why = "a disc image on it is mounted";
            return 0;
        }
    }

    // COMMIT, THEN FLUSH, before forgetting the mount -- Linux's
    // sync_filesystem() ahead of kill_sb. The backend's sync lands what
    // it still has staged while its state exists; flushing first and
    // committing in state_free() left a failed last commit unreported.
    // Like Linux, a failure is logged and the unmount goes ahead: after
    // this the volume has no owner to report it to. A gone disk has
    // nothing left to write to.
    const struct block_device *dev = m->dev;
    int gone = (m->flags & MNT_GONE) != 0;
    if (!gone && m->state && m->fs->sync && !m->fs->sync(m->state))
        klog_printf(KLOG_ERR "fs: %s: its last changes could not be committed before the unmount\n", m->point);
    if (dev && !gone && !blkdev_flush(dev))
        klog_printf(KLOG_ERR "fs: %s: the flush before the unmount FAILED -- the last writes may be lost\n", m->point);
    if (m->fs->umount && !gone) m->fs->umount(m->state, dev);
    // AFTER umount(), which is the last thing that may write: state_free
    // drops the caches this mount is holding, and a sync into a freed
    // state is the one ordering that does not survive being got wrong.
    if (m->state) m->fs->state_free(m->state);

    klog_printf("fs: %s unmounted from %s%s\n", m->fs->name, m->point,
                gone ? " (its disk had been removed)" : "");
    slot_clear(m);
    if (dev) blk_put(dev);   // last: a gone disk may be released here
    return 1;
}

// blk_add_disk()'s hook: a disk plugged in after boot gets its
// partitions named, as name_all_partitions() did for the boot's disks.
static void device_added(const struct block_device *disk) {
    int n = mount_rescan_disk(disk);
    if (n) klog_printf("fs: %s has %d partition(s)\n", blk_device_name(disk), n);
}

// blk_device_gone()'s hook: every mount on `dev` is left with a volume
// that answers nothing. Read-only stops a write reaching a backend that
// would then half-update its caches; GONE tells unmount not to write.
static void device_gone(const struct block_device *dev) {
    for (int i = 0; i < mt_cap(); i++) {
        struct mount *m = mt(i);
        if (!m->used || m->dev != dev) continue;
        mt_write_begin();
        m->flags |= MNT_RDONLY | MNT_GONE;
        mt_write_end();
        g_epoch++;
        klog_printf(KLOG_WARN "mount: the disk under %s was removed -- read-only until unmounted\n",
                    m->point);
    }
}

// ---- boot policy ---------------------------------------------------

// A LIVE IMAGE: a filesystem the bootloader handed over as a module,
// mounted from RAM through the same backend a disk uses. See
// docs/design/live-cd-design.md for why it is a filesystem image rather than
// an archive -- one format, one mount path, no unpack step.
//
// WHEN it is used, and the rule is deliberately conservative: only when
// there is no disk, or when the command line asks for it. A real disk
// present and unasked-for is mounted exactly as before. A live session
// that quietly displaced somebody's installed system would be the worst
// thing this feature could do.
//
// WHO ASKS THE "IS THERE A DISK" QUESTION IS THE CALLER'S JOB, and that
// is the fix: this used to ask `ata_present()` itself, which is the
// LEGACY IDE probe. On a machine whose only disk is AHCI or virtio it
// answered "no disk" and a live boot displaced the real one anyway;
// on a machine presenting both, the opposite. The predicate that was
// meant is blk_root_present(), and it cannot be read here -- it is only true
// after the disk drivers have run, which a FORCED live session must
// happen before. So the caller asks, in that order.
// THE IMAGE ON THE MEDIA IS GZIPPED AND THE KERNEL NEVER SEES THAT.
// GRUB's gzio decompresses any file it reads whose CONTENT starts with
// the gzip magic -- measured, and by content rather than by name: an
// image called `live.img` with no extension at all still arrives here
// inflated. So the ISO holds ~25 MiB where this holds ~86 MiB, and there
// is nothing for this function to unpack.
//
// That is also the better arrangement for MEMORY. GRUB decompresses into
// the buffer it was going to allocate anyway, so the peak is one copy; a
// kernel-side unpack would hold the compressed module and the inflated
// image at once. An in-kernel decompressor was written for this and
// deleted unrun (see docs/decisions/build.md).
static int try_live_module(int forced) {
    struct multiboot_module_info mod;
    if (!multiboot_get_module(0, &mod) || !mod.found) return 0;
    if (mod.end <= mod.start) return 0;

    if (!blk_ram_register(mod.start, mod.end - mod.start)) return 0;
    klog_printf("fs: live image at 0x%x, %u KiB%s\n", (unsigned)mod.start,
                 (unsigned)((mod.end - mod.start) / 1024),
                 forced ? " (forced by `live` on the command line)" : "");
    return 1;
}

// The boot disk's partition table, read once and kept. try_partitions()
// needs it, and so does mount_partition_device() when `/bin/mount`
// names a partition by number long after boot.
//
// STATIC, not a stack local: struct partition_table is ~1.5 KB against
// a 1 KB kernel frame budget -- the same call partition_query.c makes,
// for the same reason.
static struct partition_table g_tbl;
static int g_tbl_valid;

static int read_table(void) {
    if (g_tbl_valid) return g_tbl.kind != PART_TABLE_NONE;
    if (!partition_read_table(&g_tbl)) return 0;
    g_tbl_valid = 1;
    return g_tbl.kind != PART_TABLE_NONE;
}

static int entry_window_of(const struct partition_table *tbl,
                           const struct partition_entry *pe,
                           uint64_t *base, uint64_t *count);

// One entry's window on the disk, in sectors. 0 if the entry cannot be
// used (an unusable GPT range, or a protective MBR slot).
static int entry_window(const struct partition_entry *pe, uint64_t *base, uint64_t *count) {
    return entry_window_of(&g_tbl, pe, base, count);
}

// The same, against a table the caller supplies -- name_all_partitions()
// walks a disk that is not the active one and must not read g_tbl, which
// caches the ROOT disk's table.
static int entry_window_of(const struct partition_table *tbl,
                           const struct partition_entry *pe,
                           uint64_t *base, uint64_t *count) {
    if (tbl->kind == PART_TABLE_GPT) {
        // GPT's range is INCLUSIVE at both ends, so the count is
        // end - start + 1. Getting that off by one costs the last
        // sector of every volume, which a filesystem notices only when
        // it is nearly full.
        if (pe->gpt_lba_end < pe->gpt_lba_start) return 0;
        *base = pe->gpt_lba_start;
        *count = pe->gpt_lba_end - pe->gpt_lba_start + 1;
        return 1;
    }
    if (pe->mbr_type == 0xEE) return 0; // protective entry, never a filesystem
    *base = pe->mbr_lba_start;
    *count = pe->mbr_num_sectors;
    return *count != 0;
}

const struct block_device *mount_partition_device(int number) {
    const struct block_device *disk = blk_root_disk();
    if (!disk || !read_table()) return NULL;
    // By SLOT, which is what the number names (partition.h).
    for (int i = 0; i < g_tbl.entry_count; i++) {
        uint64_t base, count;
        if (g_tbl.entries[i].slot != number) continue;
        if (!entry_window(&g_tbl.entries[i], &base, &count)) return NULL;
        return blk_part_create(disk, base, count, number);
    }
    return NULL;
}

// Tries to mount a root out of one of the disk's PARTITIONS.
// Returns:
//    1  mounted -- that partition is now the active block device
//    0  there IS a table, but no partition held a filesystem
//   -1  no partition table at all
//
// The caller needs 0 and -1 apart, and they now mean two different
// things to a user: 0 is "your partitions are empty, format one", -1
// is "this drive has no table and SaunaOS will not mount it". Both end
// in ramfs; only one of them is somebody's mistake.
//
// Order is the table's own order, not "biggest" or "first bootable" --
// there is nothing here that would make a cleverer policy more correct,
// and a table's order is the one thing a person writing it controls.
// Gives every partition of every DISK a device (and therefore a name),
// so `mount ahci0p1 /mnt` can reach a drive that carries no root.
//
// Reads each disk's own table through partition_read_table_of() rather
// than the active-device reader, and creates a window per usable entry.
// Nothing is mounted and nothing becomes active: this is naming, which
// is a separate question from what the root is -- the same split the
// device table exists for.
//
// A disk with no table, or one whose entries are unusable, simply
// contributes nothing. That is not an error: a blank drive is a
// perfectly ordinary thing to have plugged in.
// Is anything mounted from this device? A window a mount still points at
// must not be released -- the mount would be left holding a slot
// somebody else can reuse.
static int device_is_mounted(const struct block_device *dev) {
    for (int i = 0; i < mt_cap(); i++)
        if (mt(i)->used && mt(i)->dev == dev) return 1;
    return 0;
}

// Drop this disk's existing windows, so the scan below NAMES the new
// ones instead of appending them beside the old.
//
// WITHOUT THIS A RE-READ IS ADDITIVE AND THE OLD NAME WINS.
// blk_part_create() reuses a slot only when the base AND the size match,
// so a partition that CHANGED SIZE gets a second slot with the same name
// -- and blk_device_by_name() answers with the first, which is the stale
// one. `install` onto a disk that already had a table then formatted the
// OLD window: a 119 GB partition with a 441 MB filesystem in it, on a
// machine that booted perfectly and used 0.4% of its disk. Linux's
// BLKRRPART deletes and re-adds partition devices for the same reason.
static void forget_windows_of(const struct block_device *disk) {
    // Downward, because releasing compacts the table under us.
    for (int i = blk_device_count() - 1; i >= 0; i--) {
        const struct blk_entry *e = blk_device_at(i);
        if (!e || e->parent != disk || e->dev == disk) continue;
        if (device_is_mounted(e->dev)) continue;
        blk_part_release(e->dev);
    }
}

void mount_force_readonly(const struct block_device *dev, const char *why) {
    if (!dev) return;
    for (int i = 0; i < mt_cap(); i++) {
        struct mount *m = mt(i);
        if (!m->used || m->dev != dev || (m->flags & MNT_RDONLY)) continue;
        m->flags |= MNT_RDONLY;
        klog_printf("mount: %s is now read-only -- %s\n", m->point,
                    why ? why : "the filesystem reported an error");
    }
}

static int rescan_locked(const struct block_device *disk);

// ONE RESCAN AT A TIME: a stick's hotplug (device_added()) and a mkpart's
// rescan of another disk would otherwise share `tbl` below, and windows
// would be cut at one disk's offsets on the other.
int mount_rescan_disk(const struct block_device *disk) {
    static struct kmutex lock;
    kmutex_lock(&lock);
    int n = rescan_locked(disk);
    kmutex_unlock(&lock);
    return n;
}

static int rescan_locked(const struct block_device *disk) {
    if (!disk) return 0;
    // STATIC, not a stack local: struct partition_table is ~1.5 KB
    // against a 1 KB kernel frame budget, the same call g_tbl and
    // partition_query.c both make. Separate from g_tbl, which caches
    // the ROOT's table.
    static struct partition_table tbl;
    if (!partition_read_table_of(disk, &tbl)) return 0;
    // Forgotten even when nothing is left to name: a table whose last
    // partition was just deleted must not keep that partition's window.
    forget_windows_of(disk);
    if (tbl.kind == PART_TABLE_NONE || tbl.entry_count == 0) return 0;

    int named = 0;
    for (int n = 0; n < tbl.entry_count; n++) {
        uint64_t base, count;
        if (!entry_window_of(&tbl, &tbl.entries[n], &base, &count)) continue;
        if (blk_part_create(disk, base, count, tbl.entries[n].slot)) named++;
    }
    return named;
}

static void name_all_partitions(void) {
    // Snapshot the count: creating windows APPENDS to the table, and a
    // loop over a growing table would walk into the partitions it just
    // made and try to sub-partition them.
    int disks = blk_device_count();
    for (int i = 0; i < disks; i++) {
        const struct blk_entry *e = blk_device_at(i);
        if (!e || e->dev != e->parent) continue;   // a partition, not a disk
        mount_rescan_disk(e->dev);
    }
}

// `root=` -- which device carries the root, by the name block.h's table
// gave it (`ahci0`, `virtio0`, `ata0p2`). Empty when unset.
//
// A PARTITION CANNOT BE NAMED UNTIL IT EXISTS, and partitions are only
// registered once try_partitions() walks a table. So this is split: the
// DISK half is applied at boot, before the scan, and decides which disk
// gets scanned; the PARTITION half is remembered here and consulted
// inside the scan. Naming a partition therefore also names its disk,
// which is what a reader would expect from `root=ahci0p2`.
static char g_root_disk[BLK_NAME_MAX];
static int  g_root_part;   // 1-based partition number, 0 = any

// `<key><value>` off the boot line, e.g. `root=ahci0p2`. Same
// substring-plus-boundary matching every boot word here uses, and for
// the reason target.c gives: without the boundary check a longer word
// ending in `root=` would silently match. 0 for absent or empty.
static int cmdline_value(const char *cmdline, const char *key, char *out, uint32_t out_size) {
    if (!cmdline) return 0;
    uint32_t klen = (uint32_t)k_strlen(key);
    for (const char *p = cmdline; (p = k_strstr(p, key)) != 0; p += klen) {
        if (p != cmdline && p[-1] != ' ') continue;
        const char *v = p + klen;
        uint32_t n = 0;
        while (v[n] && v[n] != ' ' && n + 1 < out_size) n++;
        if (n == 0) return 0;
        k_memcpy(out, v, n);
        out[n] = '\0';
        return 1;
    }
    return 0;
}

// Splits `ahci0p2` into the disk `ahci0` and the partition 2. A name
// with no `p<digits>` tail is a whole disk and leaves g_root_part 0.
//
// The scan is from the END: a driver stem can contain a `p` of its own
// one day, and the partition suffix is always the last one followed by
// nothing but digits.
static void split_root(const char *name) {
    k_strlcpy(g_root_disk, name, sizeof g_root_disk);
    g_root_part = 0;

    int len = (int)k_strlen(g_root_disk);
    for (int i = len - 1; i > 0; i--) {
        if (g_root_disk[i] != 'p') continue;
        int all_digits = (i + 1 < len);
        for (int j = i + 1; j < len && all_digits; j++)
            if (g_root_disk[j] < '0' || g_root_disk[j] > '9') all_digits = 0;
        if (!all_digits) break;
        int v = 0;
        for (int j = i + 1; j < len; j++) v = v * 10 + (g_root_disk[j] - '0');
        if (v > 0) { g_root_part = v; g_root_disk[i] = '\0'; }
        break;
    }
}

// Is `<key>` on the boot line with NOTHING after it? cmdline_value()
// answers 0 for that and for an absent key alike.
static int cmdline_has_empty(const char *cmdline, const char *key) {
    if (!cmdline) return 0;
    uint32_t klen = (uint32_t)k_strlen(key);
    for (const char *p = cmdline; (p = k_strstr(p, key)) != 0; p += klen)
        if ((p == cmdline || p[-1] == ' ') && (p[klen] == 0 || p[klen] == ' ')) return 1;
    return 0;
}

// A `root=` that names nothing is REPORTED AND IGNORED, never fatal.
// Every /etc reader here treats a typo that way, and the argument is
// stronger on the boot line: a machine that refuses to boot because of
// one mistyped word gives its owner nothing to fix it with. What it
// must not do is fail SILENTLY, so the table is printed. Returns 1 when
// a `root=` was applied.
static int root_override(const char *cmdline) {
    char want[BLK_NAME_MAX];
    if (!cmdline_value(cmdline, "root=", want, sizeof want)) return 0;

    split_root(want);
    const struct blk_entry *e = blk_device_by_name(g_root_disk);
    if (e && blk_set_root(e->dev)) {
        if (g_root_part)
            klog_printf("fs: root=%s -- disk %s, partition %d\n",
                        want, g_root_disk, g_root_part);
        else
            klog_printf("fs: root=%s -- using %s\n", want, g_root_disk);
        return 1;
    }

    klog_printf("fs: root=%s names no device this boot found; choosing as if it were absent\n",
                want);
    for (int i = 0; i < blk_device_count(); i++) {
        const struct blk_entry *d = blk_device_at(i);
        klog_printf("fs:   have %s (%llu sectors)\n", d->name,
                    (unsigned long long)d->dev->sector_count(d->dev));
    }
    g_root_disk[0] = '\0';
    g_root_part = 0;
    return 0;
}

// ---- which disk is the root, when `root=` does not say -------------
//
// NOT REGISTRATION ORDER. blk_register() is last-writer-wins, and that
// made the root whichever controller probed last -- so a blank disk on
// a faster controller took it and the machine booted into ramfs with
// its real system disk sitting right there. Two rules instead, in the
// order a real system asks them:
//
//   1. `bootpart=<PARTUUID>`, which grub.cfg passes for the partition
//      GRUB loaded the kernel from (`probe --part-uuid`): the disk
//      carrying it IS the boot disk, and it is the root disk whatever
//      its partitions hold. systemd's LoaderDevicePartUUID, NT's BCD
//      device -- the loader says where it came from.
//   2. Otherwise BY CONTENT, disks in driver precedence: the first that
//      looks BOOTABLE (a BIOS-boot/ESP partition, or an active MBR
//      slot), else the first with any partition table, else the first.
//      A blank disk never outranks one with a table on it.
//
// AUTHORITATIVE, NOT A SEARCH: rule 1 does not move on to another disk
// when the boot disk's partitions hold nothing -- `fsformat` formats the
// root disk's partition, and handing it a different disk than the one
// the machine booted from is how the wrong one gets erased.

// Best first. A driver not named here ranks after all of them.
static const char *const ROOT_PRECEDENCE[] = { "virtio-blk", "nvme", "ahci", "ata" };
#define ROOT_RANKS ((int)(sizeof ROOT_PRECEDENCE / sizeof ROOT_PRECEDENCE[0]))

static int precedence_of(const struct block_device *dev) {
    for (int i = 0; i < ROOT_RANKS; i++)
        if (dev->driver && k_strcmp(dev->driver, ROOT_PRECEDENCE[i]) == 0) return i;
    return ROOT_RANKS;
}

// Every persistent DISK -- not a partition, not a live image -- best
// first, in table order within a driver.
static int root_candidates(const struct block_device **out, int max) {
    int n = 0;
    for (int rank = 0; rank <= ROOT_RANKS; rank++)
        for (int i = 0; i < blk_device_count() && n < max; i++) {
            const struct blk_entry *e = blk_device_at(i);
            if (e->dev != e->parent || !e->dev->persistent) continue;
            if (precedence_of(e->dev) == rank) out[n++] = e->dev;
        }
    return n;
}

enum { DISK_BLANK, DISK_TABLE, DISK_BOOTABLE };
static const char *const DISK_KIND_NAME[] = {
    "no partition table", "a partition table", "a boot partition"
};

// STATIC, not a stack local: a partition table is ~1.5 KB against a
// 1 KB kernel frame budget (mount_rescan_disk() says the same).
static struct partition_table g_probe_tbl;

static int disk_kind(const struct block_device *disk) {
    if (!partition_read_table_of(disk, &g_probe_tbl) || g_probe_tbl.kind == PART_TABLE_NONE)
        return DISK_BLANK;
    for (int i = 0; i < g_probe_tbl.entry_count; i++) {
        const struct partition_entry *pe = &g_probe_tbl.entries[i];
        if (partition_is_firmware(pe, g_probe_tbl.kind)) return DISK_BOOTABLE;
        if (g_probe_tbl.kind == PART_TABLE_MBR && pe->mbr_active) return DISK_BOOTABLE;
    }
    return DISK_TABLE;
}

// Does `disk`'s table carry a partition whose PARTUUID is `want`?
// Case-blind: GRUB prints lowercase, a person may not.
static int disk_has_partuuid(const struct block_device *disk, const char *want) {
    if (!partition_read_table_of(disk, &g_probe_tbl)) return 0;
    char id[40];
    for (int i = 0; i < g_probe_tbl.entry_count; i++)
        if (partition_partuuid(&g_probe_tbl, i, id, sizeof id) && k_strcasecmp(id, want) == 0)
            return 1;
    return 0;
}

static void choose_root_among(const struct block_device **cand, int n, const char *cmdline);

static void choose_root_disk(const char *cmdline) {
    int cap = blk_device_count();
    if (cap == 0) return;
    const struct block_device **cand = kmalloc((size_t)cap * sizeof *cand);
    if (!cand) return;
    int n = root_candidates(cand, cap);
    if (n) choose_root_among(cand, n, cmdline);   // none: the live image, or ramfs
    kfree(cand);
}

static void choose_root_among(const struct block_device **cand, int n, const char *cmdline) {

    // GRUB ANSWERS `none` FOR A DEVICE WITH NO PARTITION (the CD), and an
    // empty word means it could not ask at all (a core image without
    // `probe`). Either way the loader named no partition.
    char want[40];
    int named = cmdline_value(cmdline, "bootpart=", want, sizeof want);
    if (named && k_strcmp(want, "none") != 0) {
        for (int i = 0; i < n; i++) {
            if (!disk_has_partuuid(cand[i], want)) continue;
            blk_set_root(cand[i]);
            g_tbl_valid = 0;
            klog_printf("fs: bootpart=%s is on %s -- the boot disk is the root disk\n",
                        want, blk_device_name(cand[i]));
            return;
        }
        klog_printf("fs: bootpart=%s is on no disk this kernel drives -- choosing by content\n",
                    want);
    } else if (named || cmdline_has_empty(cmdline, "bootpart=")) {
        klog_write("fs: bootpart= names no partition -- the loader booted from a device "
                   "without one, or could not ask; choosing by content\n");
    }

    // A REMOVABLE DISK IS NEVER CHOSEN BY CONTENT: a stick that happens to
    // be bootable would otherwise take the root from the internal disk.
    // The loader naming it (bootpart= above, root=) is how a stick boots.
    int best = -1, best_kind = -1;
    for (int i = 0; i < n; i++) {
        if (cand[i]->removable) continue;
        int kind = disk_kind(cand[i]);
        if (kind > best_kind) { best = i; best_kind = kind; }
    }
    if (best < 0) {
        klog_write("fs: only removable disks, and the loader named none -- not choosing one\n");
        return;
    }
    blk_set_root(cand[best]);
    g_tbl_valid = 0;
    // Said only when it differs from what precedence alone would pick,
    // which is the case a person needs explained.
    if (best != 0)
        klog_printf("fs: %s has %s, so the root disk is %s (%s) instead\n",
                    blk_device_name(cand[0]), DISK_KIND_NAME[disk_kind(cand[0])],
                    blk_device_name(cand[best]), DISK_KIND_NAME[best_kind]);
}

static int try_partitions(void) {
    const struct block_device *disk = blk_root_disk();
    if (!disk) return -1;
    if (!read_table()) return -1;
    if (g_tbl.entry_count == 0) return 0; // an empty table is still a table

    klog_printf("fs: %s partition table, %d entries\n",
                g_tbl.kind == PART_TABLE_GPT ? "GPT" : "MBR", g_tbl.entry_count);

    // Remembered so the "nothing mounted" path below can re-register
    // the first partition that is ours -- see there.
    uint32_t first_base = 0, first_count = 0;
    int first_ok = 0, first_index = 1;

    for (int i = 0; i < g_tbl.entry_count; i++) {
        const struct partition_entry *pe = &g_tbl.entries[i];
        uint64_t base, count;

        // THE FIRMWARE'S PARTITIONS ARE NOT THE ROOT. A BIOS boot
        // partition holds GRUB's core.img with no filesystem in it, and
        // the ESP holds /boot/kernel.bin -- this OS's own disk has both
        // in front of the filesystem. Skipping them here does two
        // things: neither becomes the ROOT, and neither can become the
        // "leave partition 1 active" fallback below, which would point
        // `fsformat` at the bootloader.
        //
        // The ESP is not ignored any more, though -- mount_boot_auto()
        // comes back for it and mounts it at /boot, read-only. That is
        // a different question from "what is the root", which is why it
        // is a different pass.
        if (partition_is_firmware(pe, g_tbl.kind)) {
            klog_printf("fs: partition %d is the firmware's (bootloader/ESP) -- not the root\n", pe->slot);
            continue;
        }

        // `root=<disk>p<n>` names ONE partition. Others are still
        // registered by the pass above -- they stay mountable by hand --
        // but only the named one is offered to a backend as the root.
        if (g_root_part && g_root_part != pe->slot) continue;

        if (!entry_window(pe, &base, &count)) continue;
        if (!blk_part_register(disk, base, count, pe->slot)) continue;
        if (!first_ok) {
            first_base = base; first_count = count; first_index = pe->slot; first_ok = 1;
        }

        const struct block_device *dev = blk_root();
        for (int b = 0; b < FS_BACKEND_COUNT; b++) {
            const struct fs_ops *fs = g_backends[b];
            // A backend that addresses the disk absolutely would bypass
            // the partition window entirely and probe the DISK's LBA 0
            // -- claiming a partition it never looked at. See fs_ops.h.
            if (!fs->volume_relative) continue;
            if (!caps_are_honest(fs)) continue;
            if (mounts_of(fs) >= fs->max_mounts) continue;
            struct fs_scratch sc;
            if (!mount_scratch_begin(fs, &sc)) continue;
            int claimed = fs->probe(sc.st, dev);
            mount_scratch_end(&sc);
            if (claimed == 1) {
                klog_printf("fs: mounting %s from partition %d (LBA %llu, %llu sectors)\n",
                            fs->name, pe->slot, (unsigned long long)base, (unsigned long long)count);
                const char *why;
                if (mount_add(dev, fs->name, "/", 0, 0, &why)) return 1;
                klog_printf("fs: partition %d would not mount: %s\n", pe->slot, why);
            }
        }
    }

    // Nothing claimed anything -- every partition is empty, which is
    // what a freshly `mkpart`ed disk looks like.
    //
    // LEAVE THE FIRST PARTITION ACTIVE rather than restoring the whole
    // disk -- the first one that is OURS, since a firmware partition
    // never reaches this loop. `fsformat` formats whatever the active
    // block device is, so this is what makes "mkpart, reboot, fsformat"
    // put a filesystem INSIDE a partition instead of flat across the
    // table and every partition it describes. Restoring the disk here
    // was the obvious thing and it is the wrong thing: it would make
    // the one command you reach for next quietly undo the one you just
    // ran.
    //
    // If partition 1 will not register (a table describing a window off
    // the end of the disk), fall back to the whole disk -- that is a
    // broken table, and refusing to have any active device at all would
    // be a worse answer than the one this OS has always given.
    if (first_ok) {
        klog_printf("fs: no partition holds a filesystem -- leaving partition %d "
                    "active (LBA %u, %u sectors) for `fsformat`\n",
                    first_index, first_base, first_count);
        blk_part_register(disk, first_base, first_count, first_index);
    } else {
        blk_register(disk);
    }
    return 0;
}

// Mounts the in-memory root, and says why it came to that. The one
// place ramfs is chosen, so "when do we end up in RAM" is answerable by
// reading one function rather than four call sites.
static void mount_ramfs_root(const char *why_log) {
    klog_write(why_log);
    const char *why;
    // The honesty check runs inside mount_add() -- ramfs is never
    // probed, so skipping it would leave the one backend that can
    // always be reached as the one nothing validates.
    if (!mount_add(NULL, g_ram_backend->name, "/", 0, 0, &why)) {
        klog_printf("fs: ramfs did not mount either (%s) -- NO FILESYSTEM this boot\n", why);
    }
}

// Picks what to mount as the ROOT, and it is a TABLE of situations
// rather than a fallthrough -- see docs/design/rootfs-design.md:
//
//   a live module, and (`live` asked for, or no disk)  -> TFS3 in RAM
//   a drive with a table, a partition somebody claims  -> that backend
//   a drive with a table, nothing claimable            -> ramfs
//   a drive with NO table                              -> REFUSED, ramfs
//   no drive at all                                    -> ramfs
//
// A DRIVE'S ROOT IS A PARTITION OR IT IS NOTHING. A whole-disk volume
// ("superfloppy") is a legal shape that no installed system has had in
// twenty years: Windows will not boot one at all, and no Linux
// installer produces one. Supporting it meant a second probe path
// through the code that decides what to mount -- untested, and on the
// one decision where being wrong in the permissive direction destroys
// data (see docs/decisions/storage.md's entry on removing a backend).
// One rule, one path, and an image that predates it is TOLD so.
//
// AND NOTHING IS AUTO-FORMATTED. The old blank-disk policy wrote a
// fresh filesystem over any readable disk nobody claimed. With a
// whole-disk volume refused there is nowhere left for it to write: a
// partition's contents are the partition's business, and `mkpart` then
// `fsformat` is how a drive gets a filesystem. The lesson that flag
// carried -- an unrecognised disk is not an invitation -- is now true
// by construction rather than by a branch remembering it.
static void probe_and_mount_root(void) {
    // The live image gets first refusal ONLY IF ASKED FOR. Registering a
    // block device is what makes the probe below read from RAM instead
    // of a disk -- the backends are unchanged and never learn which it
    // is. See try_live_module() for why the two halves of the rule are
    // asked at different points.
    const char *cmdline = multiboot_cmdline();
    int forced = cmdline && k_strstr(cmdline, "live") ? 1 : 0;

    // EVERY DRIVER RUNS, WHATEVER THE OTHERS FOUND. This was
    // `if (!blk_virtio_init() && !blk_ahci_init()) blk_ata_init();`, and
    // the short circuit meant a machine with a virtio disk never ran the
    // AHCI driver at all -- its SATA disk did not exist, for `parttable`
    // or `mount` or anything else. Enumeration is READ-ONLY (identify,
    // read the table), so running all three costs nothing but the probe
    // and is what makes every disk reachable. See block.h's device
    // table for the split this is half of.
    //
    // ORDER NO LONGER CHOOSES THE ROOT -- choose_root_disk() does, and
    // its ROOT_PRECEDENCE breaks ties the way this order used to:
    // virtio is the faster and better-tested path (block_virtio.c has
    // the numbers), NVMe is what a laptop of this decade boots from,
    // AHCI is what a SATA machine presents, legacy IDE is the fallback
    // and still the only disk on some hardware. `novirtio`, `nonvme` and
    // `noahci` step down a rung each, which keeps the lower paths
    // reachable and tested.
    blk_ata_init();
    blk_ahci_init();
    blk_nvme_init();
    blk_virtio_init();

    // The live image: asked for, or nothing else to mount. It registers
    // LAST, so it takes the root from any disk above -- which is the
    // rule, and now the disks stay in the table and stay reachable, so a
    // live session can see and mount the machine's own drives. That is
    // most of what a live CD is for, and it could not before.
    if (forced || !blk_root_present()) try_live_module(forced);

    // `root=` names a disk from the table -- Linux's `root=`, NT's BCD
    // `osdevice` -- and otherwise the boot disk or the contents decide,
    // not whichever driver happened to probe last. A live image asked
    // for keeps the root it just took.
    if (!root_override(cmdline) && !forced) choose_root_disk(cmdline);

    // Every disk's partitions get a name, not just the root's. A device
    // with no name cannot be mounted, so without this pass the second
    // drive is enumerated and still unusable -- visible in the table and
    // impossible to reach, which is the worse half of not enumerating it
    // at all. Creating a window does NOT mount or activate it.
    name_all_partitions();

    if (!blk_root_present()) {
        mount_ramfs_root("fs: no disk -- mounting ramfs (nothing here survives a reboot)\n");
        return;
    }

    // A LIVE IMAGE GOES THROUGH THE PARTITION SCAN TOO, and it is not an
    // exception worth carving out: `make live-iso` seeds it with
    // `seed_disk.py --layout rest`, so the module the bootloader hands
    // over carries a table with one partition exactly like a drive
    // does. Special-casing it here -- probing the whole RAM volume
    // directly -- made every live boot fall through to ramfs with no
    // /bin, because the backend's superblock is inside the partition
    // and not at the volume's LBA 0.
    int part_result = try_partitions();
    if (part_result == 1) return;   // mounted from a partition -- the normal case

    if (part_result == 0) {
        // A table, but no partition held a filesystem: empty partitions
        // waiting for `fsformat`, not free space to claim.
        mount_ramfs_root("fs: no partition holds a filesystem -- mounting ramfs "
                         "(`fsformat` claims the active partition)\n");
        return;
    }

    // No table at all: a blank drive, a whole-disk volume from before
    // this rule, or something foreign. Name the fix, because the
    // migration is destructive and nobody should have to guess it.
    klog_write("fs: this disk has NO PARTITION TABLE -- SaunaOS mounts a root only from a\n");
    klog_write("fs: partition. Nothing has been written to it. On the host: "
               "`make clean-disk && make iso`;\n");
    klog_write("fs: on the machine: `mkpart --gpt <sizes> confirm`, reboot, "
               "`fsformat tfs3 confirm`.\n");
    mount_ramfs_root("fs: mounting ramfs meanwhile (nothing here survives a reboot)\n");
}

void mount_boot_root(void) {
    blk_set_hooks(device_added, device_gone);
    probe_and_mount_root();
}

// THE ESP MOUNTS AT /boot, READ-ONLY.
//
// Read-only is the default and not a placeholder: this partition holds
// the bootloader and the kernel image that started the machine, and a
// FAT driver's first outing is not where that should be writable by
// accident. `mount -w 2 /boot` after `umount /boot` is the deliberate
// way in, which is exactly Linux's shape -- an ESP in /etc/fstab is
// conventionally `ro` or not mounted at all until something needs it.
void mount_boot_auto(void) {
    const struct block_device *disk = blk_root_disk();
    if (!disk || !read_table()) return;
    if (!mount_root()) return;

    for (int i = 0; i < g_tbl.entry_count; i++) {
        const struct partition_entry *pe = &g_tbl.entries[i];
        if (!partition_is_esp(pe, g_tbl.kind)) continue;

        uint64_t base, count;
        if (!entry_window(pe, &base, &count)) continue;
        const struct block_device *dev = blk_part_create(disk, base, count, pe->slot);
        if (!dev) continue;

        const char *why;
        if (mount_add(dev, NULL, "/boot", MNT_RDONLY, 0, &why)) return;
        // Not an error worth alarming about: a machine whose ESP holds
        // a FAT this kernel cannot read still boots perfectly, and the
        // only thing lost is being able to look at /boot.
        klog_printf("fs: /boot not mounted (%s)\n", why);
        return;
    }
}

int mount_reprobe_root(const struct fs_ops *expect) {
    // Drop everything: a reformat invalidates the root, and anything
    // mounted under it was reached through a path the root owns.
    fs_exclusive_begin();
    for (int i = 0; i < mt_cap(); i++) {
        const struct block_device *dev = mt(i)->used ? mt(i)->dev : 0;
        slot_clear(mt(i));
        if (dev) blk_put(dev);   // mount_add()'s hold, or the device is never released
    }
    fs_exclusive_end();
    g_tbl_valid = 0;
    probe_and_mount_root();
    imgcache_forget("/");
    const struct mount *root = mount_root();
    return root && root->fs == expect && root->persistent;
}

const struct fs_ops *mount_backend_named(const char *name) {
    if (!name) return NULL;
    for (int i = 0; i < FS_BACKEND_COUNT; i++) {
        if (k_strcmp(g_backends[i]->name, name) == 0) return g_backends[i];
    }
    return NULL;
}

const struct fs_ops *mount_probe_volume(const struct block_device *dev) {
    if (!dev) return NULL;
    for (int i = 0; i < FS_BACKEND_COUNT; i++) {
        const struct fs_ops *fs = g_backends[i];
        if (!fs->volume_relative || !caps_are_honest(fs) || mounts_of(fs) >= fs->max_mounts) continue;
        struct fs_scratch sc;
        if (!mount_scratch_begin(fs, &sc)) continue;
        int claimed = fs->probe(sc.st, dev);
        mount_scratch_end(&sc);
        if (claimed == 1) return fs;
    }
    return NULL;
}

int mount_wipe_others(const struct fs_ops *target, const struct block_device *dev) {
    for (int i = 0; i < FS_BACKEND_COUNT; i++) {
        if (g_backends[i] == target) continue;
        // On a SCRATCH state: wipe() repoints a backend at `dev`, and
        // this runs it against every backend but the target -- which is
        // how a mounted TFS3 root twice ended up reading a FAT32 disk
        // being formatted, taking /bin with it.
        struct fs_scratch sc;
        if (!mount_scratch_begin(g_backends[i], &sc)) continue;
        g_backends[i]->wipe(sc.st, dev);
        mount_scratch_end(&sc);
    }
    return 1;
}
