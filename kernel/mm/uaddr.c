// Where one process's heap, stack and mappings go: ring 3's ASLR
// (kernel/uaddr.h has the map these move inside).
//
// What still does not move: the program itself, linked at a fixed address
// (docs/roadmap/details/phase-2.md).
#include "uaddr.h"
#include "kapi.h"
#include "multiboot.h"

void uaddr_layout_from(struct uaddr_layout *out, uint64_t stack_rnd,
                       uint64_t mmap_rnd, uint64_t heap_rnd) {
    out->stack_vaddr = UADDR_STACK_HIGHEST - (stack_rnd % UADDR_STACK_SPREAD_PAGES) * 4096;
    out->mmap_base   = UADDR_MMAP_BASE + (mmap_rnd % UADDR_MMAP_SPREAD_PAGES) * 4096;
    out->heap_gap    = (heap_rnd % UADDR_HEAP_SPREAD_PAGES) * 4096;
    out->bss_lo = out->bss_hi = 0;
    out->interp_base = out->interp_end = 0;
}

void uaddr_layout_pick(struct uaddr_layout *out) {
    const char *cmdline = multiboot_cmdline();
    if (cmdline && k_strstr(cmdline, "norandmaps"))
        uaddr_layout_from(out, 0, 0, 0);
    else
        uaddr_layout_from(out, krandom_u64(), krandom_u64(), krandom_u64());
}

uint64_t uaddr_heap_base(const struct uaddr_layout *l, uint64_t image_end) {
    uint64_t base = image_end > UADDR_HEAP_MIN_BASE ? image_end : UADDR_HEAP_MIN_BASE;
    uint64_t room = uaddr_heap_limit(l->stack_vaddr);
    return base < room && l->heap_gap < room - base ? base + l->heap_gap : base;
}
