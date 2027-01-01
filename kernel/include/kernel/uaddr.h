#ifndef KERNEL_UADDR_H
#define KERNEL_UADDR_H

#include <stdint.h>

// The ring-3 address-space map: where a process's heap and stack live,
// and the guard region between them.
//
// This exists because the same three constants were written twice --
// scheduler.c's PROC_USTACK_VADDR/_PAGES for a scheduled process and
// elf_run.c's ELF_RUN_STACK_VADDR/_PAGES/_HEAP_VADDR for the legacy
// blocking loader -- with identical values and nothing keeping them
// that way, and a third consumer (idt.c's fault classifier) then needed
// them too. Both loaders build the same layout, so it is stated once.
//
// Internal (kernel/, not api/) on purpose: an app has no business
// knowing where the kernel decided to put its stack.
//
// The map, low to high:
//
//     0x8000000000                     the image: text, rodata, data, bss
//         ...                          (userland/libs/rt/link.ld places it)
//     mm->image_end                    THE PAGE AFTER THE IMAGE ENDS
//         ...                          a random gap, up to UADDR_HEAP_SPREAD_PAGES
//     mm->heap_base
//         ...                          heap, grows UP via SYS_SBRK
//     mm->brk                          sbrk refuses at or past HEAP_LIMIT
//     uaddr_heap_limit(top)
//     uaddr_guard_base(top)            UADDR_GUARD_PAGES unmapped pages
//     uaddr_stack_floor(top)           the stack may never grow past this
//         ...                          stack, grows DOWN on fault
//     mm->stack_bottom                 lowest MAPPED stack page
//         ...
//     mm->stack_vaddr                  TOP page: argv, and RSP at entry
//     UADDR_STACK_HIGHEST 0x807FF00000 the highest `top` may be
//
// **THE BOUNDARIES ARE PER-PROCESS, AND THAT IS THE POINT.** They live
// in `struct sched_mm` (api/scheduler.h), not here: the heap's and the
// stack's depend on the ELF, the call chain and a random draw
// (uaddr_layout_pick() below). What this header fixes is the ENVELOPE
// they move inside. So a bounds check about ONE process takes that
// process's `stack_vaddr`; only the ELF loader's, made before there is
// one, is written against the envelope.
//
// **HEAP PAGES ARE NOT MAPPED BY sbrk, AND STACK PAGES ARE NOT MAPPED
// BY THE LOADER.** Both are RESERVATIONS; the frame arrives on the
// first touch, through vmm's fault-in hook (proc_syscalls.c's
// uheap_fault()). So both spans above are address space, not memory --
// a process may reserve far more than the machine has, and finds out on
// the page it cannot be given rather than at the call that reserved it.
// That is overcommit, and it is the only reason a ~2 GiB heap and an
// 8 MiB stack are affordable at all; see docs/decisions.md.
//
// **The guard region is defined by being UNMAPPED, and that is the
// whole mechanism** -- there is no PTE to set, because a page that was
// never mapped already faults. What the constants buy is the two things
// an unmapped hole cannot do for itself: sbrk is bounded against
// uaddr_heap_limit() so the heap can never grow across the hole and start
// overwriting live stack pages (it could, and did so silently -- no
// fault, no report), and a page fault whose CR2 lands in the region is
// reported as a stack overflow instead of as an anonymous #PF.
//
// Every value here is per-address-space, and each process's address
// space is private, so nothing here can collide between processes. What
// is still at a fixed address in every one: the image, the font and the
// framebuffer grant. mmap has its own arena
// (UADDR_MMAP_BASE below), above every window region.

// The highest TOP page; the stack grows DOWN.
//
// It has moved twice, and both times the heap below it was the reason.
// It was 0x8000200000 (1 MiB of heap), which stopped being enough at
// Milestone 41 stage 4b -- a ring-3 compositor's back buffer is 3.5 MiB
// at 1280x720 and 8.3 MiB at 1920x1080, so it could not allocate the
// one buffer it exists to own. Then 0x8000F00000 (~14 MiB), which held
// a 1080p back buffer but not that AND the damage-verify scratch copy
// at the same time (8.3 + 8.3 > 14).
//
// It is 0x807FF00000 now. That was one MiB below WIN_CLIENT_BASE, the
// base of a per-window buffer region that no longer exists -- a client
// mmaps its own pixels (abi/win_proto.h) -- so what is above it now is
// free until the font mapping at 0x8090000000. That leaves ~2038 MiB of heap -- more
// than any machine this OS boots on has, which is the point: the limit
// stops being an arbitrary constant somebody has to keep raising and
// becomes physical memory. It is affordable only because neither sbrk
// nor the loader maps what it reserves.
// Where the ring-3 image is linked (userland/libs/rt/link.ld). Everything
// below it is PML4[0], which every process shares with the kernel.
#define UADDR_IMAGE_BASE    0x8000000000ULL

// The kernel's device-window arena: the top 32 GiB of PML4[0], where
// paging_map_device() puts an MMIO range that cannot be identity-mapped
// (QEMU's 64-bit PCI window is at 768 GiB, inside the ring-3 half). It
// is also the ceiling of the identity map, so pmm manages nothing at or
// above it.
#define UADDR_KDEV_BASE     0x7800000000ULL

#define UADDR_STACK_HIGHEST 0x807FF00000ULL

// How far below it a process's own top page may be drawn: 64 Ki pages,
// 256 MiB, all of it taken from the heap's ~2 GiB. Linux has 22 bits
// here to this map's 16; more would need the stack out of this range.
#define UADDR_STACK_SPREAD_PAGES 65536ULL
#define UADDR_STACK_LOWEST \
    (UADDR_STACK_HIGHEST - (UADDR_STACK_SPREAD_PAGES - 1) * 4096)

// How many pages of stack the LOADER maps before the process runs.
//
// It was ONE, and that was a real, hit-in-practice limit: the ring-3
// Notepad page-faulted the moment it opened its file dialog, because
// its draw path plus two 512-byte I/O buffers does not fit in 4 KiB.
// Then it was four, described in this comment as "not a considered
// maximum, just comfortably past the point where an ordinary GUI client
// fails", with a note that it should be REPLACED rather than raised
// again. This is that replacement, so four is now merely the WORKING
// SET a process starts with -- the top page (where argv is laid out and
// where RSP starts) plus three, enough that the common client never
// takes a growth fault at all.
#define UADDR_STACK_INIT_PAGES  4

// How far down the stack is allowed to grow, in pages. 2048 = 8 MiB,
// which is deliberately Linux's default RLIMIT_STACK -- a number chosen
// because it is what every C program on earth has been tested against,
// not because anything here measured it.
//
// This is a RESERVATION of address space and costs nothing until
// touched. What it does cost is heap: uaddr_heap_limit() sits below it,
// so every page reserved here is a page sbrk can never hand out. At
// ~2 GiB of heap against 8 MiB of stack that trade is not close.
#define UADDR_STACK_MAX_PAGES   2048

// The lowest page the loader maps, and the lowest page the stack may
// EVER reach. The first moves down as the stack grows; the second does
// not move at all, and is what every bounds check is written against.
// `top` is a process's mm->stack_vaddr in this and everything below.
static inline uint64_t uaddr_stack_init_bottom(uint64_t top) {
    return top - (uint64_t)(UADDR_STACK_INIT_PAGES - 1) * 4096;
}
static inline uint64_t uaddr_stack_floor(uint64_t top) {
    return top - (uint64_t)(UADDR_STACK_MAX_PAGES - 1) * 4096;
}
// The first address ABOVE the stack.
static inline uint64_t uaddr_stack_end(uint64_t top) { return top + 4096; }

// A FAULT ANYWHERE IN [the floor, stack_bottom) IS GROWTH, however
// far below the bottom it lands -- Linux since 4.20, which dropped x86's
// "more than 64 KiB below RSP" refusal. A frame of any size therefore
// extends the stack instead of leaping a growable region and faulting
// (a 256 KiB struct passed by value did, 2026-11-11). The price is that a
// wild pointer into the reservation is answered with memory; what still
// faults is the guard below the floor.

// How many unmapped pages sit below the stack's floor: 1 MiB, Linux's
// `stack_guard_gap` (256 pages, the Stack Clash fix, CVE-2017-1000364).
// A single frame larger than this can still leap the guard into the heap
// below it -- the hole real kernels close with -fstack-clash-protection,
// which probes each page of a big frame in order. Address space in the
// guard is free and nothing else is allowed in it.
#define UADDR_GUARD_PAGES   256

static inline uint64_t uaddr_guard_base(uint64_t top) {
    return uaddr_stack_floor(top) - (uint64_t)UADDR_GUARD_PAGES * 4096;
}

// Not stated here, but part of the same map: the windowing regions a
// GUI client gets -- its own window buffers, the shared font, the
// compositor's view of other windows, and WIN_FB_VADDR (the registered
// compositor's framebuffer grant). They live in abi/win_proto.h,
// because a CLIENT needs those numbers and this header is
// kernel-internal. All of them sit well above the addresses below.

// THE LOWEST ADDRESS A HEAP MAY START AT. Not where any heap actually
// starts -- that is `mm->heap_base`, a random gap past the loaded
// image's end -- but the floor a corrupt or hostile ELF cannot push it below,
// and the address the legacy loader still uses when it has no image end
// to derive one from.
//
// It was UADDR_HEAP_BASE, a fixed 1 MiB above the image base, and that
// made it a CEILING ON THE IMAGE: userland/libs/rt/link.ld carried an ASSERT
// refusing any binary whose sections reached it, because segments are
// mapped before the stack and heap and a greedy one would be silently
// replaced by them. Deriving the base from the image's actual end
// deletes the ceiling instead of moving it, which is what Linux does
// (fs/binfmt_elf.c's set_brk() sets mm->start_brk from the end of the
// data segment; ASLR adds a random gap on top).
#define UADDR_HEAP_MIN_BASE 0x8000100000ULL

// That gap: under 32 MiB, Linux's arch_randomize_brk().
#define UADDR_HEAP_SPREAD_PAGES 8192ULL

// The first address SYS_SBRK must never map. Derived from the guard,
// not written down as its own number, so widening the guard or the
// stack's reservation moves the heap's ceiling with it instead of
// quietly opening a gap.
static inline uint64_t uaddr_heap_limit(uint64_t top) { return uaddr_guard_base(top); }

// --- the mmap arena ---------------------------------------------------
//
// Where SYS_MMAP places mappings: its own range, ABOVE everything else
// a process has -- the image/heap/stack below 0x8080000000, the font
// mapping and the framebuffer grant (abi/win_proto.h) up through
// WIN_FB_VADDR at 0x8500000000.
// A separate range rather than holes in the existing map because every
// region below is either per-process-movable (heap_base, stack_bottom)
// or DERIVED, and carving between them is how the compositor's back
// buffer got landed on twice: the region it collided with had a base
// that looked isolated and a span of gigabytes, so the END is what the
// next thing has to clear. Both window regions are gone now (the
// per-client buffers and the compositor's view of them), which is what
// makes the map above short again.
//
// 64 TiB of address space (UADDR_MMAP_LIMIT). A reservation like the heap
// and stack: pages arrive on touch, so the size costs nothing and bounds
// only how much a process may MAP, not what the machine must have.
// The PCM stream's shared ring: a control page and SND_RING_BYTES of
// samples, mapped BORROWED into whichever process holds the stream
// open. The VALUE lives in abi/sound_abi.h (the app computes with it,
// like WIN_FB_VADDR); this alias keeps the address-space map readable
// in one file. Sits in the gap between the framebuffer grant and the
// mmap arena.
#define UADDR_SND_BASE   SND_MAP_VADDR

// 64 TiB, PML4[1] up to PML4[128]: an engine reserves address space it
// may never touch (V8's sandbox, a GC heap), and an untouched range costs
// no page table. The canonical lower half's last 64 TiB stay free.
#define UADDR_MMAP_BASE  0x9000000000ULL
#define UADDR_MMAP_LIMIT 0x400000000000ULL

// Where a process's own mappings START in it (mm->mmap_base): this many
// pages are drawn from, 28 bits and 1 TiB, Linux's mmap_rnd_bits. The
// shared libraries are mappings, so this is what moves them. An address
// below a process's base is still in the arena: MAP_FIXED and a hint may
// use it.
#define UADDR_MMAP_SPREAD_PAGES (1ULL << 28)

// --- where one process's image, heap, stack and mappings go ----------
//
// Drawn once per IMAGE (spawn and exec; a fork keeps its parent's), by
// sched_fork.c's image builder. `norandmaps` on the kernel command line
// gives every process the same fixed map, which is also what the legacy
// elf_run.c loader always has. kernel/mm/uaddr.c.
struct uaddr_layout {
    uint64_t stack_vaddr;   // the TOP stack page
    uint64_t mmap_base;
    uint64_t heap_gap;      // bytes between the image's end and the heap
    // Not drawn: the image's own, from elf_load() (elf.h). Empty until then.
    uint64_t bss_lo, bss_hi;
    // A dynamic program's /lib/ld-toy.so, both 0 without one: loaded at the
    // mmap base drawn, which then moves past it, so the libraries follow
    // it and the two share their page tables.
    uint64_t interp_base, interp_end;
};
void uaddr_layout_pick(struct uaddr_layout *out);

// The same from given random numbers, any 64-bit values. All zero is the
// fixed map.
void uaddr_layout_from(struct uaddr_layout *out, uint64_t stack_rnd,
                       uint64_t mmap_rnd, uint64_t heap_rnd);

// The heap's base for an image ending at `image_end`: past the gap, or
// with no gap when an image that big leaves no room for one.
uint64_t uaddr_heap_base(const struct uaddr_layout *l, uint64_t image_end);

// THE CLOCK PAGE (abi/clock_abi.h): one read-only page, the same frame in
// every process, behind a PML4 slot every address space SHARES as it
// shares entry 0 -- so it costs no page table per process and is never
// forked, freed or audited with the rest (vmm.c). NT's KUSER_SHARED_DATA
// is a fixed address too. The first page of PML4[255], above the mmap
// arena and clear of the lower half's last page, which a SYSRET may not
// return into. SYS_CLOCK_PAGE hands it to ring 3; nothing hard-codes it.
#define UADDR_CLOCK_PAGE 0x00007F8000000000ULL

// An address ring 3 may run at, or point FS or a stack at: the canonical
// LOWER half. The kernel loads such values into RIP, RSP and FS_BASE, and
// a non-canonical one faults IN RING 0 -- on the iretq, or the wrmsr --
// where the fault belongs to no process. Linux's TASK_SIZE_MAX check.
#define UADDR_USER_END 0x0000800000000000ULL
static inline int uaddr_is_user(uint64_t addr) { return addr < UADDR_USER_END; }

// Is this address inside the mmap arena -- mapped or not? The envelope
// check the fault path asks before consulting the region list.
static inline int uaddr_is_mmap_range(uint64_t addr) {
    return addr >= UADDR_MMAP_BASE && addr < UADDR_MMAP_LIMIT;
}

// True if a faulting address lies in the guard region -- i.e. this
// fault is a stack overflow rather than a wild pointer. Takes the raw
// CR2 value; the caller has already established the fault came from
// ring 3.
//
// NOTE what this does NOT catch any more, and why that is not a loss: a
// fault between the floor and the current bottom is now GROWTH, handled
// before any classifier sees it, and one that is refused (too deep a
// leap, or no frame to be had) is reported by uheap_fault()'s own path.
// This answers only for the region past the point where growth stops.
static inline int uaddr_is_stack_guard(uint64_t top, uint64_t addr) {
    return addr >= uaddr_guard_base(top) && addr < uaddr_stack_floor(top);
}

// Is this address inside the stack's reservation -- mapped or not?
// The envelope a growth attempt must land in before anything else about
// it is considered.
static inline int uaddr_is_stack_range(uint64_t top, uint64_t addr) {
    return addr >= uaddr_stack_floor(top) && addr < uaddr_stack_end(top);
}

#endif
