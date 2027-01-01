// SYS_MMAP / SYS_MUNMAP: file- and zero-backed mappings in their own
// arena (uaddr.h), demand-paged through the same hook as the heap and
// stack. The metadata is struct sched_mm's fixed region array, so it
// lives and dies with the process slot; the frames are ordinary owned
// user pages, so address-space teardown frees them with everything
// else and munmap is the only path that must free them by hand.
//
// docs/decisions.md (kernel) has the two calls this file made that a
// reader will want re-litigated: a file region is remembered by
// absolute path rather than by pinning the fd, and MAP_FIXED refuses
// overlap instead of replacing.

#include "pmon.h"     // pmon_note_image(): an executable file mapping
#include "oom.h"   // oom_note()
#include "syscalls.h"
#include "syscall_abi.h"
#include "errno.h"
#include "mmap.h"
#include "scheduler.h"
#include "vmm.h"
#include "pmm.h"
#include "fs.h"
#include "uaddr.h"
#include "shm.h"
#include "string.h"
#include "kfmt.h"     // klog_printf
#include "klog.h"   // KLOG_ERR -- the level on a failure line
#include "heap.h"   // the region list is allocated now, not embedded
#include "pci.h"          // SYS_DEV_MAP_BAR validates against the enumeration
#include "pci_internal.h" // pci_bar_mem_size -- the probed size, not a guess
#include "pci_driver.h"   // pci_device_driver -- is a ring-0 driver bound?
#include "dev_claim.h"    // dev_claim_check -- and has this process claimed it?
#include "klimit.h"       // the region ceiling, logged once when reached
#include "imgcache.h"     // /bin, /lib and /tests pages, one frame systemwide
#include "kmutex.h"       // the address space's lock
#include "ratelimit.h"    // the "not served" line
#include "shm.h"          // shm_created_bytes -- the data limit counts them
#include "sandbox.h"      // PROMISE_PROT_EXEC, asked by argument
#include "sandbox_abi.h"

_Static_assert(sizeof(((struct sched_mm *)0)->lock_word) >= sizeof(struct kmutex),
               "sched_mm.lock_word holds a struct kmutex");
static struct kmutex *mm_mutex(struct sched_mm *mm) { return (struct kmutex *)(void *)mm->lock_word; }

// One lockdep class for every address space's lock, named at its first
// take: a slot's mm is zeroed in more than one place.
void mm_lock(struct sched_mm *mm) {
    kmutex_name(mm_mutex(mm), "mm");
    kmutex_lock(mm_mutex(mm));
}
void mm_unlock(struct sched_mm *mm) { kmutex_unlock(mm_mutex(mm)); }
void mm_lock_reset(struct sched_mm *mm) { k_memset(mm->lock_word, 0, sizeof mm->lock_word); }

// The region containing `addr`, or NULL. Linear over `region_cap`,
// which is tens: this runs per fault-in and per syscall, not per byte.
static struct mmap_region *region_of(struct sched_mm *mm, uint64_t addr) {
    if (!mm->regions) return 0;
    for (int i = 0; i < mm->region_cap; i++) {
        struct mmap_region *r = &mm->regions[i];
        if (!r->base) continue;
        if (addr >= r->base && addr < r->base + r->npages * 4096ULL) return r;
    }
    return 0;
}

// Doubles the list, or makes the first one. The OLD array is copied and
// freed, so every `struct mmap_region *` a caller is holding across
// this call is dangling afterwards -- free_slot() is the only caller
// for that reason, and it returns the new pointer rather than letting
// anyone keep one.
struct klimit mmap_regions_limit = KLIMIT_FIXED("mm: mmap regions per process", MMAP_MAX_REGIONS);

static int regions_grow(struct sched_mm *mm) {
    int ceiling = (int)klimit_get(&mmap_regions_limit);
    int cap = mm->region_cap ? mm->region_cap * 2 : MMAP_REGIONS_INIT;
    if (cap > ceiling) cap = ceiling;
    if (cap <= mm->region_cap) {                    // already at the ceiling
        klimit_hit(&mmap_regions_limit);
        return 0;
    }
    struct mmap_region *n = kzalloc((uint32_t)cap * sizeof *n);
    if (!n) return 0;
    if (mm->regions) {
        k_memcpy(n, mm->regions, (uint32_t)mm->region_cap * sizeof *n);
        kfree(mm->regions);
    }
    mm->regions = n;
    mm->region_cap = cap;
    return 1;
}

// RETURNS AN INDEX, NEVER A POINTER, and that is the whole point.
// Growing frees the old array, so any `struct mmap_region *` a caller
// held across this call is dangling -- including one it obtained from
// region_of() several statements earlier. A pointer return made that
// mistake easy and silent (it shipped once: munmap's middle split kept
// its head region across the growth and wrote through it). An index
// cannot go stale, so callers re-derive after the call and the hazard
// stops being something anyone has to remember.
// -1 when the list is at MMAP_MAX_REGIONS or the allocation failed.
static int free_slot(struct sched_mm *mm) {
    for (int i = 0; i < mm->region_cap; i++)
        if (!mm->regions[i].base) return i;
    int was = mm->region_cap;
    if (!regions_grow(mm)) return -1;
    return was;   // the first slot the growth just added
}

// The growth is the thing worth a test and free_slot() is where it
// happens, so mm_test.c reaches it by name rather than through 40 real
// mappings, which would need an address space and 40 frames to prove
// the same property.
struct mmap_region *mmap_test_free_slot(struct sched_mm *mm) {
    int i = free_slot(mm);
    return i < 0 ? 0 : &mm->regions[i];
}

// Frees the list. Idempotent, which is what lets both the teardown path
// and a spawn reusing the slot call it without either having to know
// whether the other ran.
void mmap_regions_reset(struct sched_mm *mm) {
    if (!mm) return;
    kfree(mm->regions);
    mm->regions = 0;
    mm->region_cap = 0;
    mm->hidden_pages = 0;   // the pages went with the regions
}

void mmap_release_regions(uint64_t pml4_phys) {
    mmap_regions_reset(scheduler_mm_for_pml4(pml4_phys));
}

// A fork copied the parent's `struct sched_mm` BY VALUE, pointer and
// all, so the child is holding the parent's array. Give it its own or
// report failure -- sharing it would free it twice.
int mmap_clone_regions(struct sched_mm *dst, const struct sched_mm *src) {
    dst->regions = 0;
    dst->region_cap = 0;
    if (!src->regions || src->region_cap <= 0) return 1;
    struct mmap_region *n = kzalloc((uint32_t)src->region_cap * sizeof *n);
    if (!n) return 0;
    k_memcpy(n, src->regions, (uint32_t)src->region_cap * sizeof *n);
    dst->regions = n;
    dst->region_cap = src->region_cap;
    return 1;
}

// Any live region intersecting [base, base + npages*4096)?
static struct mmap_region *overlap_of(struct sched_mm *mm, uint64_t base,
                                      uint64_t npages) {
    uint64_t end = base + npages * 4096ULL;
    if (!mm->regions) return 0;
    for (int i = 0; i < mm->region_cap; i++) {
        struct mmap_region *r = &mm->regions[i];
        if (!r->base) continue;
        uint64_t rend = r->base + r->npages * 4096ULL;
        if (base < rend && r->base < end) return r;
    }
    return 0;
}

// Does [base, +npages) touch the program's interpreter, which is in the
// arena and in no region? arena_pick() starts past it.
static int hits_interp(const struct sched_mm *mm, uint64_t base, uint64_t npages) {
    return base < mm->interp_end && base + npages * 4096ULL > mm->interp_base;
}

// First-fit over the arena, from THIS process's base in it. Hops over
// whichever region it collides with; the list is unsorted, so each hop
// restarts the scan -- bounded by the region count, not by the arena.
static uint64_t arena_pick(struct sched_mm *mm, uint64_t npages) {
    uint64_t addr = mm->mmap_base;
    if (addr < UADDR_MMAP_BASE) addr = UADDR_MMAP_BASE;   // one no image was loaded into: a KTEST's
    for (int hops = 0; hops <= mm->region_cap; hops++) {
        if (addr + npages * 4096ULL > UADDR_MMAP_LIMIT) return 0;
        struct mmap_region *hit = overlap_of(mm, addr, npages);
        if (!hit) return addr;
        addr = hit->base + hit->npages * 4096ULL;
    }
    return 0;
}

// The live ANON region of `prot` ending exactly at `addr` (want_end) or
// starting exactly at it, or NULL.
static struct mmap_region *anon_neighbour(struct sched_mm *mm, uint64_t addr,
                                          uint8_t prot, int want_end) {
    for (int i = 0; i < mm->region_cap; i++) {
        struct mmap_region *r = &mm->regions[i];
        if (!r->base || r->kind != MMAP_KIND_ANON || r->prot != prot) continue;
        uint64_t edge = want_end ? r->base + r->npages * 4096ULL : r->base;
        if (edge == addr) return r;
    }
    return 0;
}

// Folds the free range [base, +npages) into the anonymous region(s) of
// the same prot touching it, bridging two into one when it fills the
// gap between them. 1 when it did -- the range is then mapped and no
// slot was taken -- 0 when nothing touches it.
static int anon_merge(struct sched_mm *mm, uint64_t base, uint64_t npages,
                      uint8_t prot) {
    if (!mm->regions) return 0;
    uint64_t end = base + npages * 4096ULL;
    struct mmap_region *left  = anon_neighbour(mm, base, prot, 1);
    struct mmap_region *right = anon_neighbour(mm, end, prot, 0);
    if (left) {
        left->npages += npages;
        if (right) {
            left->npages += right->npages;
            right->base = 0;   // its pages are left's now; the slot is free
        }
        return 1;
    }
    if (right) {
        right->base = base;
        right->npages += npages;
        return 1;
    }
    return 0;
}

// WHOSE mappings: same resolution sys_sbrk uses -- the scheduler's
// notion of who is running, which makes a thread resolve to its
// group's list. No legacy-loader fallback on purpose: the legacy `run`
// path predates fds, and a program old enough to need it has no
// business mmapping.
static struct sched_mm *caller_mm(void) { return scheduler_current_mm(); }

// Linux's is_data_mapping(): private and writable -- and ANY private
// anonymous region, which Linux does not need: its read faults map one
// shared zero page, where mmap_fault_in() gives every touched page a frame
// of its own, so an uncharged PROT_READ region was memory past the limit.
// A read-only file mapping or an shm object is not the process's growth,
// nor a PROT_NONE reservation until mprotect() makes it accessible.
static int is_data(const struct mmap_region *r) {
    if (r->kind == MMAP_KIND_ANON) return r->prot != SYS_PROT_NONE;
    return r->kind == MMAP_KIND_FILE && (r->prot & SYS_PROT_WRITE);
}

int mm_data_allows(struct sched_mm *mm, uint64_t more) {
    if (mm->data_cur == SYS_RLIM_INFINITY) return 1;
    // + the shm objects it made: charged at every caller, so the order of
    // an object and a map cannot decide whether the limit holds.
    uint64_t used = mm->brk - mm->heap_base + shm_created_bytes(scheduler_current_tgid()) +
                    mm->hidden_pages * 4096ULL;
    for (int i = 0; i < mm->region_cap; i++)
        if (mm->regions[i].base && is_data(&mm->regions[i]))
            used += mm->regions[i].npages * 4096ULL;
    if (used <= mm->data_cur && more <= mm->data_cur - used) return 1;
    if (mm->data_refused++ == 0)
        klog_printf(KLOG_WARN "mm: pid %d reached its data limit (%lu KiB in use, "
                    "%lu KiB asked) -- refused, and later refusals are not logged\n",
                    scheduler_current_tgid(), (unsigned long)(used >> 10),
                    (unsigned long)(more >> 10));
    return 0;
}

// The prot SYS_MMAP and SYS_MPROTECT take, or -errno. PROT_NONE, or
// PROT_READ with nothing unknown: a bit this kernel does not implement
// must refuse, not silently grant. **W^X: WRITE WITH EXEC IS -EACCES**
// (OpenBSD's) -- a page is written, or run, never both.
int mmap_prot_check(uint32_t prot) {
    if (prot == SYS_PROT_NONE) return 0;
    if (!(prot & SYS_PROT_READ) ||
        (prot & ~(uint32_t)(SYS_PROT_READ | SYS_PROT_WRITE | SYS_PROT_EXEC)))
        return -EINVAL;
    if ((prot & SYS_PROT_WRITE) && (prot & SYS_PROT_EXEC)) return -EACCES;
    return 0;
}

static int populate_files(struct sched_mm *mm, uint64_t pml4, uint64_t lo, uint64_t hi);

int sys_mmap(struct syscall_ctx *c) {
    struct sched_mm *mm = caller_mm();
    struct mmap_msg m;
    int64_t ret;
    int held = -1, locked = 0, exec_refused = 0, populate = 0;

    if (!mm) { ret = -EPERM; goto out; }
    if (!vmm_copy_from_user(c->pml4, &m, c->a0, sizeof m)) {
        ret = -EFAULT; goto out;
    }

    // A thread's stack in a process whose executable asked for an
    // executable one is RWX, asked for as RW or as RWX (glibc's
    // allocate_stack() asks RWX there) -- W^X waived because the ELF asked
    // at exec. Never under a sandbox that gave up prot_exec.
    int stack_x = (m.flags & SYS_MAP_STACK) && mm->exec_stack &&
                  (m.flags & SYS_MAP_ANONYMOUS) && !(m.flags & SYS_MAP_SHARED) &&
                  (m.prot & SYS_PROT_WRITE) && sandbox_allows(PROMISE_PROT_EXEC);
    if ((ret = mmap_prot_check(stack_x ? m.prot & ~(uint32_t)SYS_PROT_EXEC : m.prot)) != 0)
        goto out;
    if (stack_x) m.prot |= SYS_PROT_EXEC;
    // Exactly one of PRIVATE/SHARED, and nothing this kernel does not
    // implement. SHARED is meaningful only over an shm object, which
    // the fd check below enforces.
    int shared = (m.flags & SYS_MAP_SHARED) != 0;
    if (shared == ((m.flags & SYS_MAP_PRIVATE) != 0) ||
        (m.flags & ~(SYS_MAP_SHARED | SYS_MAP_PRIVATE | SYS_MAP_FIXED |
                     SYS_MAP_ANONYMOUS | SYS_MAP_NORESERVE | SYS_MAP_STACK))) {
        ret = -EINVAL; goto out;
    }
    if (shared && (m.flags & SYS_MAP_ANONYMOUS)) { ret = -EINVAL; goto out; }
    // PROT_NONE reserves or guards memory the process will make itself;
    // a file or shm page hidden would be one mprotect() cannot reach.
    if (m.prot == SYS_PROT_NONE && !(m.flags & SYS_MAP_ANONYMOUS)) {
        ret = -EINVAL; goto out;
    }
    // Executable memory a program WROTE needs `prot_exec`: anonymous here,
    // a file outside the system image below. Nothing is held yet.
    if ((m.prot & SYS_PROT_EXEC) && (m.flags & SYS_MAP_ANONYMOUS) && sandbox_active() &&
        sandbox_require(PROMISE_PROT_EXEC, "mmap PROT_EXEC", c->regs))
        return 0;
    if (!m.length || (m.offset & 0xFFF)) { ret = -EINVAL; goto out; }
    // NO LONGER THAN THE ARENA, before any arithmetic: a length near 2^64
    // wrapped the page count and the region's end into something small.
    if (m.length > UADDR_MMAP_LIMIT - UADDR_MMAP_BASE) { ret = -ENOMEM; goto out; }

    uint64_t npages = (m.length + 4095) / 4096;
    int charged = !shared && m.prot != SYS_PROT_NONE &&
                  ((m.flags & SYS_MAP_ANONYMOUS) || (m.prot & SYS_PROT_WRITE));
    // HELD from here to the end: the descriptor (a close in another
    // thread must not free the object this maps, Linux's fdget()) and the
    // address space's lock (the list, the limit and the slot are one step).
    mm_lock(mm);
    locked = 1;
    if (charged && !mm_data_allows(mm, npages * 4096ULL)) {
        ret = -ENOMEM; goto out;
    }

    struct open_file *f = 0;
    int shm_idx = -1;
    if (shared) {
        f = fd_get_held(c->pml4, m.fd, &held);
        if (!f || f->ops != &shm_fd_ops) { ret = -EBADF; goto out; }
        shm_idx = f->shm.idx;
        // The object's size is fixed at creation, so a mapping running
        // past its end -- from `offset`, a page into it as for a file --
        // would have pages nothing can fault in.
        uint64_t have = shm_npages(shm_idx), first = m.offset / 4096;
        if (first >= have || npages > have - first) { ret = -EINVAL; goto out; }
        f = 0; // not a file mapping; nothing below should treat it as one
    } else if (!(m.flags & SYS_MAP_ANONYMOUS)) {
        f = fd_get_held(c->pml4, m.fd, &held);
        // "Open the wrong way" is EBADF here (errno.h's own words): a
        // mapping is a read of the file, so a write-only fd cannot
        // back one. A read-write one can, as on Linux for MAP_PRIVATE.
        if (!f || f->ops != &file_fd_ops || !fd_mode_reads(f->file.mode)) {
            ret = -EBADF; goto out;
        }
        // A file's code without the promise only from the system image:
        // the dynamic loader maps /lib under SPAWN_SANDBOX before main()
        // runs, and a sandbox with wpath could otherwise write a file
        // and map it executable -- W^X through the filesystem.
        if ((m.prot & SYS_PROT_EXEC) && !imgcache_code_path_ok(f->file.name) &&
            !sandbox_allows(PROMISE_PROT_EXEC)) {
            exec_refused = 1; goto out;
        }
    }

    uint64_t base;
    if (m.flags & SYS_MAP_FIXED) {
        base = m.addr;
        if ((base & 0xFFF) || !uaddr_is_mmap_range(base) ||
            base + npages * 4096ULL > UADDR_MMAP_LIMIT) {
            ret = -EINVAL; goto out;
        }
        if (overlap_of(mm, base, npages) || hits_interp(mm, base, npages)) { ret = -EEXIST; goto out; }
    } else {
        // The hint is honoured only as FIXED would be, minus the
        // demand: usable means aligned, in-arena and free, and
        // anything else falls back to the allocator's pick.
        base = 0;
        if (m.addr && !(m.addr & 0xFFF) && uaddr_is_mmap_range(m.addr) &&
            m.addr + npages * 4096ULL <= UADDR_MMAP_LIMIT &&
            !overlap_of(mm, m.addr, npages) && !hits_interp(mm, m.addr, npages))
            base = m.addr;
        if (!base) base = arena_pick(mm, npages);
        if (!base) { ret = -ENOMEM; goto out; }
    }

    // An anonymous mapping that touches an anonymous region of the same
    // prot EXTENDS it rather than taking a slot -- Linux's vma_merge().
    // A program growing its heap by mmap (cc1plus's GC) otherwise spends
    // a slot per call and meets the ceiling at a few GiB.
    if (!f && shm_idx < 0 && anon_merge(mm, base, npages, (uint8_t)m.prot)) {
        ret = (int64_t)base;
        goto out;
    }

    int r_slot = free_slot(mm);
    if (r_slot < 0) { ret = -ENOMEM; goto out; }
    struct mmap_region *r = &mm->regions[r_slot];

    r->npages   = npages;
    r->prot     = (uint8_t)m.prot;
    r->file_off = 0;
    r->kind     = MMAP_KIND_ANON;
    r->shm_idx  = -1;
    r->path[0]  = '\0';
    if (shm_idx >= 0) {
        // The reference is taken BEFORE the slot goes live, so a failure
        // here leaves nothing half-registered.
        if (shm_map_add(c->pml4, shm_idx, base, npages) != 0) {
            ret = -ENOMEM; goto out;
        }
        r->kind     = MMAP_KIND_SHM;
        r->shm_idx  = shm_idx;
        r->file_off = m.offset;   // the object's page `base` shows
    } else if (f) {
        // The region REMEMBERS this path to fault pages in from later,
        // so a truncated one would read a different file. fs.h's
        // FS_PATH_STORED_MAX is the bound a per-region copy gets.
        if (k_strlcpy(r->path, f->file.name, sizeof r->path) >= sizeof r->path) {
            ret = -ENAMETOOLONG; goto out;
        }
        r->kind     = MMAP_KIND_FILE;
        r->file_off = m.offset;
    }
    r->base = base; // last: a non-zero base is what makes the slot live

    ret = (int64_t)base;
    populate = r->kind == MMAP_KIND_FILE && mm->mlock_future;
    if (pmon_any() && r->kind == MMAP_KIND_FILE && (m.prot & SYS_PROT_EXEC))
        pmon_note_image(m.fd, m.length);   // an image load, for the monitor ring
out:
    if (locked) mm_unlock(mm);
    // MCL_FUTURE: read it in now, with the lock let go (a fault takes it).
    if (populate) populate_files(mm, c->pml4, base, base + npages * 4096);
    fd_put(held);
    // Ended only once nothing is held (sandbox.h: the handler returns at
    // once, and the trapframe is the next process's).
    if (exec_refused) {
        sandbox_violation("mmap PROT_EXEC", PROMISE_PROT_EXEC, c->regs);
        return 0;
    }
    c->regs[14] = (uint64_t)ret;
    return 0;
}

// SYS_DEV_MAP_BAR -- a device's register file, mapped into a process.
//
// Stage 1 of docs/design/umdf-design.md. It lives here rather than in a driver
// file because what it really is, is an mmap whose backing is a BAR:
// the arena pick, the region slot and the teardown are all this file's,
// and only the validation is new.
//
// **THE VALIDATION IS THE WHOLE SAFETY OF IT** -- see the contract in
// abi/syscall_abi.h. Three refusals, each for its own reason:
//
//   - an unknown device index, or a BAR with no memory behind it, is
//     EINVAL: there is nothing to map and a zero-size grant would be a
//     mapping of whatever follows it.
//   - an I/O BAR is ENOTSUP. Port I/O is a fourth primitive with its
//     own permission model, and pretending otherwise would hand back a
//     mapping of physical page 0 for an address that is not memory.
//   - a device a ring-0 driver is BOUND to is EBUSY. That is
//     vfio-pci's unbind-first rule, and the reason is not tidiness:
//     two drivers writing one register file is two doorbells racing
//     over one device, and the ring-0 one is holding an IRQ handler.
//   - a device THIS address space has not CLAIMED is refused: -EACCES
//     when nobody holds it, -EBUSY when somebody else does
//     (kernel/dev_claim.h). Two processes mapping one unbound device's
//     registers is the same two-doorbells problem as two drivers.
// SPLIT OUT SO A KTEST CAN DRIVE THE EXACT PATH ring 3 drives, the same
// reason setting_dispatch() is its own function: a KTEST runs on the
// kernel context, whose address space can hold a claim but which the
// syscall below refuses at its first line, so every refusal underneath
// would go untested. Returns 0 and fills `phys`/`npages`, or a
// negative errno.
int dev_bar_check(int index, int which, uint64_t pml4,
                  uint64_t *phys, uint64_t *npages) {
    if (index < 0 || index >= pci_device_count() || which < 0 || which >= 6)
        return -EINVAL;
    const struct pci_device *d = pci_device_at(index);
    if (!d) return -EINVAL;

    if (pci_bar_is_io(d->bar[which])) return -ENOTSUP;

    uint64_t base = pci_bar_addr(d->bar[which]);
    uint64_t size = pci_bar_mem_size(d, which);
    if (!base || !size) return -EINVAL;

    // BOUND MEANS TAKEN, and it is checked before anything is reserved
    // so a refusal leaves the address space untouched.
    if (pci_device_driver(d)) return -EBUSY;

    // A BAR is naturally aligned and power-of-two sized, so an unaligned
    // one would be a sub-page register file sharing its page with a
    // neighbour -- the one case where a grant hands over registers it
    // was not asked for. Refused rather than rounded down.
    if (base & 0xFFF) return -ENOTSUP;

    // LAST, so the refusals above are device facts a caller can learn
    // without holding anything. SYS_DEV_CLAIM is the door.
    if (!pml4) return -EPERM;
    int claim = dev_claim_check(index, pml4);
    if (claim != 0) return claim;

    if (phys) *phys = base;
    if (npages) *npages = (size + 4095) / 4096;
    return 0;
}

int sys_dev_map_bar(struct syscall_ctx *c) {
    struct sched_mm *mm = caller_mm();
    int64_t ret;
    int locked = 0;

    if (!mm) { ret = -EPERM; goto out; }

    int index = (int)(int64_t)c->a0;
    int which = (int)(int64_t)c->a1;
    uint64_t phys = 0, npages = 0;
    ret = dev_bar_check(index, which, c->pml4, &phys, &npages);
    if (ret != 0) goto out;

    mm_lock(mm);
    locked = 1;
    uint64_t base = arena_pick(mm, npages);
    if (!base) { ret = -ENOMEM; goto out; }
    int r_slot = free_slot(mm);
    if (r_slot < 0) { ret = -ENOMEM; goto out; }

    for (uint64_t i = 0; i < npages; i++) {
        // BORROWED, so neither munmap nor process teardown ever hands a
        // device's registers to the frame allocator; UC, because a
        // register file may not be write-combined (kernel/vmm.h).
        if (!vmm_map_user_borrowed(c->pml4, base + i * 4096,
                                   phys + i * 4096, 1, 1, VMM_MT_UC)) {
            // Unwind what took, or the next caller's arena pick walks
            // over a half-mapped range this file has no record of.
            for (uint64_t k = 0; k < i; k++)
                vmm_unmap_user_page(c->pml4, base + k * 4096);
            ret = -ENOMEM; goto out;
        }
    }

    struct mmap_region *r = &mm->regions[r_slot];
    r->npages   = npages;
    r->prot     = SYS_PROT_READ | SYS_PROT_WRITE;
    r->file_off = 0;
    r->kind     = MMAP_KIND_MMIO;
    r->shm_idx  = -1;
    r->path[0]  = '\0';
    r->base     = base; // last: a non-zero base is what makes the slot live

    klog_printf("dev: pci %d bar %d -> %llx (%llu page(s)) at %llx for pid %d\n",
                index, which, (unsigned long long)phys,
                (unsigned long long)npages, (unsigned long long)base,
                scheduler_current_pid());
    ret = (int64_t)base;
out:
    if (locked) mm_unlock(mm);
    c->regs[14] = (uint64_t)ret;
    return 0;
}

// SYS_DEV_DMA_ALLOC -- abi/syscall_abi.h. The frames come from the
// CLAIM (dev_claim_dma_take, which also raises bus mastering); this
// side is the mapping, and it is the same borrowed-UC shape as the BAR
// grant for the same reason: neither munmap nor process teardown may
// hand these frames back, because only the claim knows the device has
// been stopped first.
//
// UNCACHEABLE, not write-back. The kernel's own rings get away with WB
// plus a barrier because ring 0 can issue one; a ring-3 driver writing
// a descriptor and then a doorbell has no such instruction available to
// it, so the mapping has to make the store order the program order.
// PICK AN ADDRESS FOR A DMA GRANT, and check a region slot is free
// before anything is allocated. Split from the mapping below because
// the PCI path needs the address BEFORE the frames exist -- the claim
// records where its buffer is mapped.
// 0 when the address space has no room.
uint64_t mmap_dma_reserve(uint64_t npages) {
    struct sched_mm *mm = caller_mm();
    if (!mm) return 0;
    mm_lock(mm);
    uint64_t base = free_slot(mm) < 0 ? 0 : arena_pick(mm, npages);
    mm_unlock(mm);
    return base;
}

// MAP A DMA GRANT and record it, so teardown unmaps it.
//
// `writable` 0 gives a READ-ONLY grant, which is what the sound ring's
// is: a driver must READ the samples to convert them for its device,
// and must not be able to scribble on the mixer's output.
//
// UC because it is a buffer a device reads, and NX because it is data:
// every other path in this file derives NX from prot, and a W+X page
// of RAM that `pmap` reports as rw is a hole. BORROWED, so no mapping
// teardown hands the frames to the allocator -- whoever allocated them
// frees them.
//
// Shared by the PCI and USB grants. It was the PCI one's tail, and a
// second copy for USB is what this exists to avoid.
// 1 on success; on failure nothing is left mapped.
int mmap_map_dma(uint64_t pml4, uint64_t base, uint64_t phys, uint64_t npages,
                 int writable, enum vmm_memtype mt) {
    struct sched_mm *mm = caller_mm();
    if (!mm) return 0;
    mm_lock(mm);
    // The reservation held no lock: a sibling's mmap may have taken the range.
    int r_slot = overlap_of(mm, base, npages) ? -1 : free_slot(mm);
    if (r_slot < 0) { mm_unlock(mm); return 0; }

    for (uint64_t i = 0; i < npages; i++) {
        if (!vmm_map_user_borrowed(pml4, base + i * 4096,
                                   phys + i * 4096, writable, 0, mt)) {
            for (uint64_t k = 0; k < i; k++)
                vmm_unmap_user_page(pml4, base + k * 4096);
            mm_unlock(mm);
            return 0;
        }
    }

    struct mmap_region *r = &mm->regions[r_slot];
    r->npages   = npages;
    r->prot     = SYS_PROT_READ | (writable ? SYS_PROT_WRITE : 0);
    r->file_off = 0;
    r->kind     = MMAP_KIND_DMA;
    r->shm_idx  = -1;
    r->path[0]  = '\0';
    r->base     = base;
    mm_unlock(mm);
    return 1;
}

int sys_dev_dma_alloc(struct syscall_ctx *c) {
    struct sched_mm *mm = caller_mm();
    int64_t ret;

    if (!mm) { ret = -EPERM; goto out; }

    int index = (int)(int64_t)c->a0;
    uint64_t len = c->a1;
    if (!len || len > DEV_DMA_MAX_BYTES) { ret = -EINVAL; goto out; }
    uint64_t npages = (len + 4095) / 4096;

    // The claim first and read-only, so a caller that does not hold the
    // device learns it without the arena being consulted.
    ret = dev_claim_check(index, c->pml4);
    if (ret != 0) goto out;

    uint64_t base = mmap_dma_reserve(npages);
    if (!base) { ret = -ENOMEM; goto out; }

    uint64_t phys = 0;
    ret = dev_claim_dma_take(index, c->pml4, npages, base, &phys);
    if (ret != 0) goto out;

    // FROM HERE A FAILURE MUST GIVE THE FRAMES BACK. They are the
    // claim's, not this address space's, so nothing else would: the
    // caller would be left holding a device with bus mastering on, a
    // buffer it cannot see, and -EBUSY on every retry.
    if (!mmap_map_dma(c->pml4, base, phys, npages, 1, VMM_MT_UC)) {
        dev_claim_dma_drop(index, c->pml4);
        ret = -ENOMEM; goto out;
    }

    if (!vmm_copy_to_user(c->pml4, c->a2, &phys, sizeof phys)) {
        mmap_drop_dma_region(base, npages);
        dev_claim_dma_drop(index, c->pml4);
        ret = -EFAULT; goto out;
    }

    klog_printf("dev: pci %d dma %llu page(s) phys %llx at %llx for pid %d\n",
                index, (unsigned long long)npages, (unsigned long long)phys,
                (unsigned long long)base, scheduler_current_pid());
    ret = (int64_t)base;
out:
    c->regs[14] = (uint64_t)ret;
    return 0;
}

// A CLAIMED DEVICE'S DMA REGION, UNMAPPED AND FORGOTTEN -- called from
// dev_claim_drop() BEFORE the frames are freed.
//
// The mapping is borrowed, so neither munmap nor teardown disposes of
// these frames: the claim does. That leaves one window this closes --
// an explicit SYS_DEV_RELEASE hands the frames back to the allocator
// while the caller still holds a live writable PTE for every one of
// them, so the next owner shares its memory with a process that can
// still write it. `meminfo audit` calls that a DANGLING mapping and it
// is the one thing that audit treats as a bug.
//
// Returns quietly when the caller has no such region: a KTEST claims
// from the kernel context and has no `sched_mm` at all.
void mmap_drop_dma_region(uint64_t base, uint64_t npages) {
    struct sched_mm *mm = caller_mm();
    if (!mm || !base) return;
    mm_lock(mm);
    struct mmap_region *r = region_of(mm, base);
    if (r && r->kind == MMAP_KIND_DMA && r->base == base) {
        for (uint64_t i = 0; i < npages; i++)
            vmm_unmap_user_page(vmm_current_pml4(), base + i * 4096);
        r->base = 0;   // first and last: a zero base is what frees the slot
    }
    mm_unlock(mm);
}

int sys_munmap(struct syscall_ctx *c) {
    struct sched_mm *mm = caller_mm();
    uint64_t addr = c->a0, len = c->a1;
    int64_t ret = 0;
    int locked = 0;

    if (!mm) { ret = -EPERM; goto out; }
    // HELD ACROSS THE RELEASE: a sibling's fault in a page released here
    // must find no region, not map the page again (mmap_fault_in()).
    mm_lock(mm);
    locked = 1;
    if (!len || (addr & 0xFFF) || !uaddr_is_mmap_range(addr)) {
        ret = -EINVAL; goto out;
    }

    // A length that wraps the end past 2^64 is no range at all.
    if (len > UADDR_MMAP_LIMIT - addr) { ret = -EINVAL; goto out; }
    // UP TO WHOLE PAGES, as SYS_MMAP takes a length: `sizeof` mapped
    // something, so it must unmap it. Refused, it leaked quietly -- every
    // GUI program ran out of mappings (MMAP_MAX_REGIONS) in a long session.
    len = (len + 4095) & ~4095ULL;
    uint64_t end = addr + len;

    // EVERY BYTE MAPPED, across as many ADJACENT regions as it takes --
    // mprotect() splits one mapping into several, and a JIT unmapping its
    // whole arena must not have to know where. POSIX also allows holes;
    // a refusal can be widened where a silent partial unmap cannot be
    // recalled. A SHARED region goes whole or not at all: trimming one
    // would split the object's frames between two entries, and the
    // mapping table keys on a base address.
    for (uint64_t p = addr; p < end; ) {
        struct mmap_region *q = region_of(mm, p);
        if (!q) { ret = -EINVAL; goto out; }
        uint64_t qend = q->base + q->npages * 4096ULL;
        if (q->kind == MMAP_KIND_SHM && (p != q->base || end < qend)) {
            ret = -EINVAL; goto out;
        }
        p = qend;
    }

    // A middle cut -- one region, both ends inside it -- needs a slot for
    // the tail BEFORE anything is unmapped, so a full table refuses with
    // every page still mapped rather than half-applying.
    struct mmap_region *r = region_of(mm, addr);
    uint64_t rend = r->base + r->npages * 4096ULL;
    struct mmap_region *tail = 0;
    if (addr > r->base && end < rend) {
        // **free_slot() CAN MOVE THE LIST.** It grows by allocating a
        // new array and freeing the old one, so `r` -- a pointer INTO
        // the old one -- is dangling the moment it returns. Remember
        // which SLOT r was and re-derive it afterwards; every line
        // below writes through r, so getting this wrong is a
        // use-after-free on the kernel heap that only appears once a
        // process has enough mappings to trigger a growth.
        int r_idx = (int)(r - mm->regions);
        int t_slot = free_slot(mm);
        if (t_slot < 0) { ret = -ENOMEM; goto out; }
        r    = &mm->regions[r_idx];   // both re-derived: the array may have moved
        tail = &mm->regions[t_slot];
    }

    // Piece by piece: only the first can be a back trim or the middle,
    // only the last a front trim, everything between goes whole.
    for (uint64_t p = addr; p < end; ) {
        r = region_of(mm, p);
        rend = r->base + r->npages * 4096ULL;
        uint64_t pe = end < rend ? end : rend;
        uint64_t npages = (pe - p) / 4096;
        for (uint64_t v = p; v < pe; ) {           // untouched pages: nothing there
            uint64_t n = vmm_user_skip_absent(c->pml4, v);
            if (n != v) { v = n; continue; }
            if (vmm_page_hidden(c->pml4, v) && mm->hidden_pages) mm->hidden_pages--;
            vmm_release_user_page(c->pml4, v);
            v += 4096;
        }
        if (r->kind == MMAP_KIND_SHM) shm_unmap_range(c->pml4, p, npages);

        if (p == r->base && pe == rend) {
            r->base = 0;
        } else if (p == r->base) {             // front trim
            r->base = pe;
            r->npages -= npages;
            r->file_off += pe - p;
        } else if (pe == rend) {               // back trim
            r->npages -= npages;
        } else {                               // middle: r keeps the head
            tail->npages   = (rend - pe) / 4096;
            tail->prot     = r->prot;
            tail->kind     = r->kind;
            tail->file_off = r->file_off + (pe - r->base);
            tail->shm_idx  = r->shm_idx;
            k_strlcpy(tail->path, r->path, sizeof tail->path);
            tail->base     = pe;
            r->npages      = (p - r->base) / 4096;
        }
        p = pe;
    }

out:
    if (locked) mm_unlock(mm);
    c->regs[14] = (uint64_t)ret;
    return 0;
}

// --- SYS_MPROTECT ------------------------------------------------------

// Makes `va` a region boundary: the ANON region containing it strictly
// inside is cut in two there, Linux's split_vma(). 0, or -ENOMEM with no
// slot -- and then nothing changed.
static int split_at(struct sched_mm *mm, uint64_t va) {
    struct mmap_region *r = region_of(mm, va);
    if (!r || r->base == va) return 0;
    int r_idx = (int)(r - mm->regions);
    int t_slot = free_slot(mm);              // CAN MOVE THE LIST: re-derive r
    if (t_slot < 0) return -ENOMEM;
    r = &mm->regions[r_idx];
    struct mmap_region *t = &mm->regions[t_slot];
    uint64_t rend = r->base + r->npages * 4096ULL;
    t->npages  = (rend - va) / 4096;
    t->prot    = r->prot;
    t->kind    = r->kind;
    t->file_off = 0;
    t->shm_idx = -1;
    t->path[0] = '\0';
    t->base    = va;                         // last: a non-zero base makes it live
    r->npages  = (va - r->base) / 4096;
    return 0;
}

// Folds the ANON region holding `va` with every same-prot ANON region
// that runs on from it, and with the one that ends where it starts -- so
// a JIT flipping pages back and forth holds as many regions as it has
// runs of one protection, not one per flip.
static void coalesce_at(struct sched_mm *mm, uint64_t va) {
    struct mmap_region *r = region_of(mm, va);
    if (!r || r->kind != MMAP_KIND_ANON) return;
    struct mmap_region *n;
    while ((n = anon_neighbour(mm, r->base + r->npages * 4096ULL, r->prot, 0))) {
        r->npages += n->npages;
        n->base = 0;
    }
    struct mmap_region *left = anon_neighbour(mm, r->base, r->prot, 1);
    if (left) {
        left->npages += r->npages;
        r->base = 0;
    }
}

// Whether mmap_protect() would refuse [addr, +len) with `prot`, changing nothing: 0 or -errno.
// EVERY BYTE MAPPED, AND ALL OF IT ANONYMOUS: a file page may be the image cache's one frame for
// every process, and an shm or device page somebody else's -- only memory the process made
// itself changes protection.
// The hidden pages in [p, end) -- already charged, so not charged again.
static uint64_t hidden_in(uint64_t pml4, uint64_t p, uint64_t end) {
    uint64_t n = 0;
    while (p < end) {
        uint64_t next = vmm_user_skip_absent(pml4, p);
        if (next != p) { p = next; continue; }
        n += vmm_page_hidden(pml4, p) != 0;
        p += 4096;
    }
    return n;
}

int mmap_protect_check(struct sched_mm *mm, uint64_t pml4, uint64_t addr, uint64_t len,
                       uint32_t prot) {
    int rc = mmap_prot_check(prot);
    if (rc) return rc;
    if (!len || (addr & 0xFFF) || !uaddr_is_mmap_range(addr)) return -EINVAL;
    if (len > UADDR_MMAP_LIMIT - addr) return -ENOMEM;
    uint64_t end = addr + ((len + 4095) & ~0xFFFULL);
    if (end > UADDR_MMAP_LIMIT || !mm->regions) return -ENOMEM;
    uint64_t unhidden = 0; // bytes of PROT_NONE this makes accessible
    for (uint64_t p = addr; p < end; ) {
        struct mmap_region *r = region_of(mm, p);
        if (!r) return -ENOMEM;
        if (r->kind != MMAP_KIND_ANON) return -EACCES;
        uint64_t rend = r->base + r->npages * 4096ULL;
        if (r->prot == SYS_PROT_NONE && prot != SYS_PROT_NONE) {
            uint64_t e = rend < end ? rend : end;
            unhidden += (e - p) - hidden_in(pml4, p, e) * 4096ULL;
        }
        p = rend;
    }
    // Charged here, where it becomes the process's memory (is_data()).
    if (unhidden && !mm_data_allows(mm, unhidden)) return -ENOMEM;
    return 0;
}

int mmap_protect(struct sched_mm *mm, uint64_t pml4, uint64_t addr, uint64_t len,
                 uint32_t prot) {
    int rc = mmap_protect_check(mm, pml4, addr, len, prot);
    if (rc) return rc;
    uint64_t end = addr + ((len + 4095) & ~0xFFFULL);

    // Two cuts, then the pages; a failed cut leaves only a split of one
    // prot, which the coalesce below folds back.
    rc = split_at(mm, addr);
    if (!rc) rc = split_at(mm, end);
    if (!rc) {
        for (int i = 0; i < mm->region_cap; i++) {
            struct mmap_region *r = &mm->regions[i];
            if (r->base >= addr && r->base < end) r->prot = (uint8_t)prot;
        }
        // Set before the leaves: a page faulted in from here on gets the
        // new prot from its region, an already-present one below.
        for (uint64_t p = addr; p < end; ) {
            uint64_t n = vmm_user_skip_absent(pml4, p);
            if (n != p) { p = n; continue; }
            if (prot == SYS_PROT_NONE) {
                mm->hidden_pages += (uint64_t)vmm_hide_user_page(pml4, p);
            } else {
                int was_hidden = vmm_page_hidden(pml4, p);
                vmm_protect_user_page(pml4, p, (prot & SYS_PROT_WRITE) != 0,
                                      (prot & SYS_PROT_EXEC) != 0);
                if (was_hidden && mm->hidden_pages) mm->hidden_pages--;
            }
            p += 4096;
        }
    }
    coalesce_at(mm, addr);
    return rc;
}

void mmap_drop_exec_stack(struct sched_mm *mm, uint64_t pml4) {
    if (!mm || !mm->exec_stack) return;
    mm_lock(mm);
    mm->exec_stack = 0;     // first: a page grow_stack() adds from here is NX
    for (uint64_t p = mm->stack_bottom; p <= mm->stack_vaddr; p += 4096)
        vmm_protect_user_page(pml4, p, 1, 0);
    const uint8_t rwx = SYS_PROT_READ | SYS_PROT_WRITE | SYS_PROT_EXEC;
    for (int i = 0; i < mm->region_cap; i++) {
        struct mmap_region *r = &mm->regions[i];
        if (!r->base || r->prot != rwx) continue;
        r->prot = SYS_PROT_READ | SYS_PROT_WRITE;
        uint64_t end = r->base + r->npages * 4096ULL;
        for (uint64_t p = r->base; p < end; ) {
            uint64_t n = vmm_user_skip_absent(pml4, p);
            if (n != p) { p = n; continue; }
            vmm_protect_user_page(pml4, p, 1, 0);
            p += 4096;
        }
    }
    mm_unlock(mm);
}

int sys_mprotect(struct syscall_ctx *c) {
    struct sched_mm *mm = caller_mm();
    uint32_t prot = (uint32_t)c->a2;
    int64_t ret;
    if (!mm) { ret = -EPERM; goto out; }
    mm_lock(mm);
    // A call that would fail answers its errno, so a program can probe; one that would succeed
    // with EXEC -- anonymous memory, always -- needs the promise, and is ended with nothing held.
    ret = mmap_protect_check(mm, c->pml4, c->a0, c->a1, prot);
    if (!ret && (prot & SYS_PROT_EXEC) && !sandbox_allows(PROMISE_PROT_EXEC)) {
        mm_unlock(mm);
        sandbox_violation("mprotect PROT_EXEC", PROMISE_PROT_EXEC, c->regs);
        return 0;
    }
    if (!ret) ret = mmap_protect(mm, c->pml4, c->a0, c->a1, prot);
    mm_unlock(mm);
out:
    c->regs[14] = (uint64_t)ret;
    return 0;
}

int mmap_is_guard_below(uint64_t va, uint64_t lo) {
    struct sched_mm *mm = caller_mm();
    // From a fault: never wait for the lock (mmap_fault_in()'s reason).
    if (!mm || !kmutex_trylock(mm_mutex(mm))) return 0;
    const struct mmap_region *r = region_of(mm, va);
    int hit = r && r->kind == MMAP_KIND_ANON && r->prot == SYS_PROT_NONE &&
              r->base + r->npages * 4096ULL == lo;
    mm_unlock(mm);
    return hit;
}

int mmap_inherits_at(void *mm, uint64_t va) {
    // The image below the heap, and the interpreter: the only borrowed
    // leaves elf.c makes are image-cache frames (kernel/mm/imgcache.c), immutable and never
    // freed, so the child may map them exactly as the parent does.
    struct sched_mm *m = (struct sched_mm *)mm;
    if (va >= UADDR_IMAGE_BASE && va < m->image_end) return 1;
    if (va >= m->interp_base && va < m->interp_end) return 1;
    struct mmap_region *r = region_of(m, va);
    return r && (r->kind == MMAP_KIND_SHM || r->kind == MMAP_KIND_FILE);
}

int mmap_inherit_shm(uint64_t child_pml4, const struct sched_mm *mm) {
    if (!mm->regions) return 0;
    for (int i = 0; i < mm->region_cap; i++) {
        const struct mmap_region *r = &mm->regions[i];
        if (!r->base || r->kind != MMAP_KIND_SHM) continue;
        if (shm_map_add(child_pml4, r->shm_idx, r->base, r->npages) < 0) {
            shm_process_gone(child_pml4); // drops what this loop took
            return -ENOMEM;
        }
    }
    return 0;
}

// A file page, read into `frame` -- zero-padded past EOF. 0 when the
// read came back short of what the file holds there: fs_read_range()
// answers 0 for an error, and taking that as zeros once cached a page of
// zeros for a whole boot -- libc's symbol hash among them, and no
// dynamic program started again. Short reads are legal, so it loops.
#define FILL_FAILS_LOGGED 8
static int file_fill(const char *path, uint64_t off, uint64_t frame) {
    static uint32_t logged;
    uint8_t *dst = (uint8_t *)(uintptr_t)frame;
    k_memset(dst, 0, 4096);
    uint64_t size = fs_size(path);
    uint32_t want = off >= size ? 0 : (size - off < 4096 ? (uint32_t)(size - off) : 4096);
    uint32_t got = 0;
    for (int tries = 0; got < want && tries < 3; ) {
        uint32_t n = fs_read_range(path, off + got, dst + got, want - got);
        if (n == 0) tries++;
        got += n;
    }
    if (got == want) return 1;
    if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < FILL_FAILS_LOGGED)
        klog_printf(KLOG_ERR "mm: %s page %#lx read %u of %u bytes -- not mapped, the fault "
                    "stays fatal\n", path, off, got, want);
    return 0;
}

// The system image's half of a file fault (kernel/mm/imgcache.c). A
// READ-ONLY page answers the frame to map BORROWED -- `frame` itself once
// the cache has adopted it, or one cached first by another process; 0
// means the cache could not take it and `frame` holds a private copy (a
// fallback, counted). A WRITABLE page is always 0: `frame` gets a copy,
// from the cache when it has one, and the cache gets one when it has not.
// FILL_FAILED: the read failed, and nothing was cached.
#define FILL_FAILED ((uint64_t)-1)
static uint64_t file_fill_cached(const struct mmap_region *r, uint64_t off, uint64_t frame) {
    int ro = !(r->prot & SYS_PROT_WRITE);
    if (!ro && imgcache_copy(r->path, off, (void *)(uintptr_t)frame)) return 0;
    uint64_t epoch = imgcache_epoch();   // before the read, which can sleep
    if (!file_fill(r->path, off, frame)) return FILL_FAILED;
    if (ro) {
        uint64_t got = imgcache_adopt(r->path, off, frame, 1, epoch);
        if (!got) imgcache_fallback(r->path, off, "the cache could not take it "
                                    "(no memory, or the file changed)");
        return got;
    }
    uint64_t c = pmm_alloc_user_frame();
    if (c) {
        k_memcpy((void *)(uintptr_t)c, (void *)(uintptr_t)frame, 4096);
        if (imgcache_adopt(r->path, off, c, 0, epoch) != c) pmm_free_frame(c);
    }
    return 0;
}

// The same region, still there, after the lock was dropped for a read.
static int same_region(const struct mmap_region *now, const struct mmap_region *was) {
    return now && now->base == was->base && now->npages == was->npages &&
           now->kind == was->kind && now->file_off == was->file_off &&
           now->prot == was->prot && !k_strcmp(now->path, was->path);
}

// The "not served" line, shared with uheap_fault()'s own (mmap.h).
void mm_fault_unserved(uint64_t page, const char *why) {
    // PER PROCESS, in the shape that costs nothing: a line from a pid other
    // than the last one's goes at once, so a program probing pointers
    // spends only its own second -- another's crash still says why.
    static struct ratelimit rl;
    static int rl_pid;
    int pid = scheduler_current_pid();
    if (pid != rl_pid) { ratelimit_reset(&rl); rl_pid = pid; }
    unsigned held = 0;
    if (!ratelimit_ok(&rl, &held)) return;
    if (held)
        klog_printf(KLOG_WARN "mm: pid %d's fault at %#lx not served: %s (%u more since the last)\n",
                    scheduler_current_pid(), (unsigned long)page, why, held);
    else
        klog_printf(KLOG_WARN "mm: pid %d's fault at %#lx not served: %s\n",
                    scheduler_current_pid(), (unsigned long)page, why);
}

// Under the address space's lock. A FILE page's read drops it (the lock
// order, mmap.h): `r` is copied first and checked again afterwards.
// `*why` says why a 0 answer was given, for the one log line a fault
// that becomes a crash leaves (mmap_fault_in()) -- set on every path
// that answers 0, so no reason is left over from an earlier one.
static int fault_locked(struct sched_mm *mm, uint64_t pml4_phys, uint64_t page,
                        const char **why) {
    *why = "no region";
    struct mmap_region *r = region_of(mm, page);
    if (!r) return 0; // a wild pointer that happens to land in the arena
    *why = "PROT_NONE";
    if (r->prot == SYS_PROT_NONE) return 0; // a guard or a reservation: SIGSEGV
    *why = "the map was refused";
    // A hidden leaf in an accessible region is restored, never mapped
    // over: the fresh map below would call it occupied and the access
    // would fault again forever. mmap_protect() restores every leaf it
    // covers, so this is the backstop, not the path.
    if (vmm_page_hidden(pml4_phys, page)) {
        if (mm->hidden_pages) mm->hidden_pages--;
        return vmm_protect_user_page(pml4_phys, page, (r->prot & SYS_PROT_WRITE) != 0,
                                     (r->prot & SYS_PROT_EXEC) != 0);
    }

    if (r->kind == MMAP_KIND_SHM) {
        // BORROWED: the frames belong to the object, not to this address
        // space, so teardown must walk past them. Writable regardless of
        // PROT_WRITE would be wrong; the prot is honoured like any other.
        uint64_t f = shm_frame(r->shm_idx, (r->file_off + (page - r->base)) / 4096);
        if (!f) { *why = "the shared object has no page there"; return 0; }
        return vmm_map_user_fresh(pml4_phys, page, f,
                                  (r->prot & SYS_PROT_WRITE) != 0, 0, 1) != 0;
    }

    struct mmap_region was;        // the FILE path reads with the lock dropped
    k_memcpy(&was, r, sizeof was); // (a struct copy is a memcpy the kernel lacks)
    uint64_t frame = 0;
    if (r->kind == MMAP_KIND_FILE) {
        // THE RE-ENTRANCY GUARD. This read may run from the copy
        // helpers' fault-in, and if THAT ever fires while an FS_OP
        // holds the preemption guard, the read below would re-enter
        // the backend's module-level scratch state -- recursion the
        // guard itself cannot see (vfs.c). No such path exists today:
        // backends touch only kernel buffers, and syscalls fault user
        // ranges in before FS_OP. This refusal is what keeps that an
        // invariant rather than an accident.
        if (scheduler_preempt_depth() > 0) {
            klog_printf(KLOG_ERR "mm: refused file-backed fault-in of %#lx inside an "
                        "FS_OP -- see mmap_fault_in()\n", page);
            *why = "a file page cannot be read inside an FS_OP";
            return 0;
        }
        uint64_t off = was.file_off + (page - was.base);
        int ro = !(was.prot & SYS_PROT_WRITE);
        int cacheable = imgcache_path_ok(was.path);
        uint64_t shared = cacheable && ro ? imgcache_lookup(was.path, off) : 0;
        if (!shared) {
            frame = pmm_alloc_user_frame();
            if (!frame) {
                oom_note();
                *why = "out of memory";
                return 0;
            }
            mm_unlock(mm);
            // A file that has vanished since mmap() kills the toucher
            // loudly, where a short read past EOF is legitimately zeros.
            int ok = fs_exists(was.path);
            if (!ok)
                klog_printf("mm: mmap backing file %s is gone -- fault at %#lx "
                            "stays fatal\n", was.path, page);
            else if (cacheable) shared = file_fill_cached(&was, off, frame);
            else if (!file_fill(was.path, off, frame)) shared = FILL_FAILED;
            mm_lock(mm);
            *why = !ok ? "the file is gone" : "the file read failed";
            if (!ok || shared == FILL_FAILED) { pmm_free_frame(frame); return 0; }
            *why = "the region changed during the read";
            if (shared && shared != frame) pmm_free_frame(frame);   // the cache had one
            // Unmapped or changed while the file was read: fatal, as a
            // fault in no region is. A frame the cache adopted is its own.
            if (!same_region(region_of(mm, page), &was)) {
                if (!shared) pmm_free_frame(frame);
                return 0;
            }
        }
        if (shared) {
            // Shared: every process maps the SAME frame, read-only.
            *why = "the map was refused";
            return vmm_map_user_fresh(pml4_phys, page, shared, 0,
                                      (was.prot & SYS_PROT_EXEC) != 0, 1) != 0;
        }
    } else {
        frame = pmm_alloc_user_frame();
        if (!frame) {
            oom_note();
            *why = "out of memory";
            return 0;
        }
        k_memset((void *)(uintptr_t)frame, 0, 4096);
    }
    *why = "the map was refused";

    // Only where still absent -- a second thread's fault-in of this page
    // may have mapped it while the file was read.
    int mapped = vmm_map_user_fresh(pml4_phys, page, frame,
                                    (was.prot & SYS_PROT_WRITE) != 0,
                                    (was.prot & SYS_PROT_EXEC) != 0, 0);
    if (mapped != 1) pmm_free_frame(frame);
    return mapped != 0;
}

int mmap_fault_try(struct sched_mm *mm, uint64_t pml4_phys, uint64_t vaddr, const char **why_out) {
    uint64_t page = vaddr & ~0xFFFULL;
    // A FAULT WITH THE GUARD RAISED CANNOT WAIT for the lock (kmutex.h): it
    // tries, and a held lock fails the access as an unmapped page would.
    const char *why = "its address space was locked and the guard is raised";
    int rc = 0;
    if (scheduler_preempt_depth() > 0 && !kmutex_trylock(mm_mutex(mm))) {
        // fall through to the line below
    } else {
        if (scheduler_preempt_depth() == 0) mm_lock(mm);
        rc = fault_locked(mm, pml4_phys, page, &why);
        mm_unlock(mm);
    }
    *why_out = rc ? 0 : why;
    return rc;
}

int mmap_fault_in(struct sched_mm *mm, uint64_t pml4_phys, uint64_t vaddr) {
    const char *why;
    int rc = mmap_fault_try(mm, pml4_phys, vaddr, &why);
    // ONE LINE A SECOND AT MOST, for a fault the kernel could not serve:
    // the report says where, this says why. Rate-limited because the copy
    // helpers' EFAULT probes and a program's own caught SIGSEGVs land here
    // too, and a probing program would otherwise flush the klog ring.
    if (!rc) mm_fault_unserved(vaddr & ~0xFFFULL, why);
    return rc;
}

// ---- SYS_MLOCKALL (abi/syscall_abi.h) ---------------------------------
//
// Every absent page of every FILE region in [lo, hi), faulted in as a
// touch would be. The regions are read one at a time under the lock and
// paged with it let go: mmap_fault_try() takes it, and drops it again for
// the file read. A region unmapped meanwhile just faults nothing.
static int populate_files(struct sched_mm *mm, uint64_t pml4, uint64_t lo, uint64_t hi) {
    int ok = 1;
    for (int i = 0;; i++) {
        mm_lock(mm);
        int more = i < mm->region_cap;
        struct mmap_region r;   // no `= {0}`: a struct this big is a memset call
        k_memset(&r, 0, sizeof r);
        if (more && mm->regions) k_memcpy(&r, &mm->regions[i], sizeof r);
        mm_unlock(mm);
        if (!more) break;
        if (!r.base || r.kind != MMAP_KIND_FILE || r.prot == SYS_PROT_NONE) continue;
        uint64_t a = r.base > lo ? r.base : lo, end = r.base + r.npages * 4096;
        if (end > hi) end = hi;
        for (; a < end; a += 4096) {
            if (vmm_user_page_prot(pml4, a) >= 0) continue;   // already in
            const char *why;
            if (mmap_fault_try(mm, pml4, a, &why)) continue;
            // Only memory fails the call; a region unmapped or changed
            // under the read, or a file gone, is skipped.
            if (why && !k_strcmp(why, "out of memory")) ok = 0;
            break;
        }
    }
    return ok;
}

int sys_mlockall(struct syscall_ctx *c) {
    struct sched_mm *mm = caller_mm();
    uint64_t f = c->a0;
    int64_t rc = 0;
    if (!mm) rc = -EPERM;
    else if (!f || (f & ~(uint64_t)(MCL_CURRENT | MCL_FUTURE))) rc = -EINVAL;
    else {
        if (f & MCL_FUTURE) mm->mlock_future = 1;
        if ((f & MCL_CURRENT) && !populate_files(mm, c->pml4, 0, ~0ULL)) rc = -ENOMEM;
    }
    c->regs[14] = (uint64_t)rc;
    return 0;
}
