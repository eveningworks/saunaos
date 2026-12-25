#include "paging.h"
#include "msr.h"
#include "multiboot.h"
#include "pmm.h"
#include "uaddr.h"
#include "string.h"
#include "klog.h"
#include "smp.h"    // smp_memory_types_changed()
#include "tlb.h"    // tlb_flush_kernel(): a kernel-map change reaches every core
#include <stddef.h>

// boot.asm identity-maps the first 4GiB with 2MiB pages: PML4[0] ->
// p3_table, whose first four entries point at four P2 tables laid out as
// one flat array. Everything here walks from p3_table rather than
// indexing that array, because paging_extend_identity_map() fills the
// PDPT's remaining entries with page directories for the RAM above
// 4 GiB -- and every user address space shares PML4[0], so a PDPT entry
// written here is visible to every process without a per-process fixup.
extern uint64_t p3_table[512];

#define PAGE_PRESENT  (1ULL << 0)
#define PAGE_WRITABLE (1ULL << 1)
#define PAGE_USER     (1ULL << 2)
#define PAGE_HUGE     (1ULL << 7)
#define PAGE_NX       (1ULL << 63) // requires EFER.NXE, set once in boot.asm

#define HUGE_SIZE     PAGING_HUGE_SIZE
#define ADDR_MASK     0x000FFFFFFFFFF000ULL
#define GIB_COUNT     512          // PDPT entries: PML4[0] spans 512 GiB, the ring-3 image base

// Section boundaries from kernel/arch/x86_64/linker.ld. Their VALUES are what matters here,
// not their contents -- declared as arrays so the symbol's address is
// the number, which is the standard way to read a linker symbol from C.
extern char __kimage_start[];
extern char __ktext_start[];
extern char __ktext_end[];
extern char __kdata_start[];

// One freshly-split 4KB page table per 2MB slot we've touched. This
// milestone only needs to split a couple of slots (for a small user-test
// region), so a small fixed pool is enough -- this is not a general
// physical-memory allocator.
#define MAX_SPLIT_TABLES 4
static uint64_t split_tables[MAX_SPLIT_TABLES][512] __attribute__((aligned(4096)));
static int split_slot_pde[MAX_SPLIT_TABLES];
static int split_slot_count = 0;

// The same idea for W^X, kept separate on purpose: these tables are
// installed once at boot and never handed to a user page, while the pool
// above hands single pages to ring 3. Sharing one pool would let a
// paging_make_user_page() call land inside a table that is describing
// the kernel's own .text.
//
// The pool bounds how much read-only kernel image can be covered: one
// table per 2MiB, so 4 tables is 8MiB. Everything from __kimage_start to
// __kdata_start (.boot + .text + .rodata + .eh_frame + .ktests) is about
// 620KiB today and lands in a single table.
#define MAX_WX_TABLES 4
static uint64_t wx_tables[MAX_WX_TABLES][512] __attribute__((aligned(4096)));
static int wx_table_count = 0;

// THIS CORE ONLY, for the MTRR/PAT change protocol each core runs for
// itself (smp_memory_types_changed()); every other kernel-map change is
// tlb_flush_kernel(), which reaches the other cores too.
static void flush_tlb_here(void) {
    __asm__ volatile (
        "mov %%cr3, %%rax\n\t"
        "mov %%rax, %%cr3\n\t"
        ::: "rax", "memory"
    );
}

// The page directory covering GiB `g` of the kernel map, or NULL where
// nothing is mapped. The PDPT never holds a 1 GiB leaf here.
static uint64_t *pd_of_gib(int g) {
    if (g < 0 || g >= GIB_COUNT) return 0;
    uint64_t e = p3_table[g];
    if (!(e & PAGE_PRESENT)) return 0;
    return (uint64_t *)(uintptr_t)(e & ADDR_MASK);
}

// The page directory for GiB `g`, allocating an empty one from DMA32
// if there is none. Present + writable + user on the PDPT entry, as
// boot.asm sets its parents: permissions AND down the walk and the
// leaves decide.
static uint64_t *pd_of_gib_create(int g) {
    uint64_t *pd = pd_of_gib(g);
    if (pd) return pd;
    if (g < 0 || g >= GIB_COUNT) return 0;
    // The device arena's first is static: an early fault's report draws on
    // a framebuffer above 4 GiB before there is an allocator.
    static uint64_t kdev_pd[512] __attribute__((aligned(4096)));
    uint64_t phys = g == (int)(UADDR_KDEV_BASE >> 30) ? (uint64_t)(uintptr_t)kdev_pd
                                                      : pmm_alloc_frame(PMM_ZONE_DMA32);
    if (!phys) return 0;
    pd = (uint64_t *)(uintptr_t)phys;
    k_memset(pd, 0, 4096);
    p3_table[g] = phys | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
    return pd;
}

// The PDE for `vaddr`, or NULL if its GiB is unmapped.
static uint64_t *pde_ptr(uint64_t vaddr) {
    uint64_t *pd = pd_of_gib((int)(vaddr >> 30));
    return pd ? &pd[(vaddr >> 21) & 0x1FF] : 0;
}

static uint64_t g_identity_limit = (uint64_t)4 * 1024 * 1024 * 1024;
uint64_t paging_identity_limit(void) { return g_identity_limit; }

// Is every byte of [phys, phys + size) in the identity map? Below the
// limit is not enough above 4 GiB: only usable RAM is mapped there.
static int identity_covers(uint64_t phys, uint64_t size) {
    if (phys + size < phys || phys + size > g_identity_limit) return 0;
    for (uint64_t a = phys & ~(HUGE_SIZE - 1); a < phys + size; a += HUGE_SIZE) {
        uint64_t *pdep = a >> 32 ? pde_ptr(a) : 0;
        if (a >> 32 && (!pdep || !(*pdep & PAGE_PRESENT))) return 0;
    }
    return 1;
}

// One usable region from the memory map: map every 2 MiB slot that lies
// wholly inside it and above 4 GiB, allocating a page directory per GiB
// from DMA32 as needed. Slots are whole on purpose -- pmm manages the
// high zone at the same granule, so a managed high frame is always a
// mapped one, and a partial slot's other half (which may be nothing at
// all) is never given a cached mapping.
static uint64_t g_extended_slots;
static void extend_region_cb(const struct multiboot_mmap_region *r) {
    if (r->type != 1) return;
    uint64_t four_gib = (uint64_t)4 * 1024 * 1024 * 1024;
    uint64_t start = r->base < four_gib ? four_gib : r->base;
    start = (start + HUGE_SIZE - 1) & ~(HUGE_SIZE - 1);
    uint64_t end = (r->base + r->length) & ~(HUGE_SIZE - 1);
    if (end > UADDR_KDEV_BASE) end = UADDR_KDEV_BASE;
    for (uint64_t a = start; a < end; a += HUGE_SIZE) {
        uint64_t *pd = pd_of_gib_create((int)(a >> 30));
        if (!pd) return; // out of low frames: stop here, the rest stays unmapped
        // Supervisor, writable, NX: the same blanket paging_enforce_wx()
        // lays over RAM below 4 GiB -- and this runs after it, so the
        // bit is set here rather than by that pass.
        pd[(a >> 21) & 0x1FF] = a | PAGE_PRESENT | PAGE_WRITABLE | PAGE_HUGE | PAGE_NX;
        g_extended_slots++;
        if (a + HUGE_SIZE > g_identity_limit) g_identity_limit = a + HUGE_SIZE;
    }
}

uint64_t paging_extend_identity_map(void) {
    g_extended_slots = 0;
    multiboot_mmap_foreach(extend_region_cb);
    tlb_flush_kernel();
    return g_extended_slots * HUGE_SIZE;
}

// NOTE: the pages this hands out are writable AND executable, which is
// what its one intended caller (the legacy ring-3 test path) needs -- it
// pokes code into a scratch region and jumps to it. It has no callers
// left today, and paging_wx_violations() below will correctly report
// every page it creates, because they genuinely are W^X holes. If it
// ever gains a caller again, that caller owes the region an explicit
// permission split the way elf.c gives one to a real process.
int paging_make_user_page(uint64_t vaddr) {
    uint64_t pde_index = vaddr >> 21; // slot number across the whole kernel map
    uint64_t *pdep = pde_ptr(vaddr);
    if (!pdep) return 0;

    uint64_t pte_index = (vaddr >> 12) & 0x1FF;
    uint64_t page_base = vaddr & ~0xFFFULL;
    uint64_t region_base_2mb = vaddr & ~0x1FFFFFULL;

    uint64_t *pt = 0;
    for (int i = 0; i < split_slot_count; i++) {
        if (split_slot_pde[i] == (int)pde_index) { pt = split_tables[i]; break; }
    }

    if (!pt) {
        if (split_slot_count >= MAX_SPLIT_TABLES) return 0;
        pt = split_tables[split_slot_count];
        split_slot_pde[split_slot_count] = (int)pde_index;
        split_slot_count++;

        // Populate all 512 entries to match exactly what the huge page
        // was already providing (identity-mapped, supervisor-only), so
        // nothing else sharing this 2MB region changes behavior.
        for (int i = 0; i < 512; i++) {
            uint64_t phys = region_base_2mb + (uint64_t)i * 4096;
            pt[i] = phys | PAGE_PRESENT | PAGE_WRITABLE;
        }

        // The PDE itself also needs the USER bit -- x86-64 paging ANDs
        // permissions down the hierarchy, so without it here, no 4KB
        // page under this table could ever be user-accessible regardless
        // of its own PTE flags.
        *pdep = (uint64_t)(uintptr_t)pt | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
    }

    pt[pte_index] = page_base | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;

    tlb_flush_kernel();
    return 1;
}

// The permissions one 4KiB page of the identity map should end up with.
// Three bands, decided purely by where the address falls relative to the
// linker symbols:
//
//   [__ktext_start, __ktext_end)     .text            -- read-only, executable
//   [__kimage_start, __kdata_start)  .boot/.rodata/
//                                    .eh_frame/.ktests -- read-only, NX
//   everything else                  low 1MiB, .data,
//                                    .bss, all RAM,
//                                    the framebuffer,
//                                    MMIO              -- writable, NX
//
// Note the low 1MiB deliberately stays WRITABLE: 0xB8000 is the VGA text
// buffer boot.asm's error path writes to. The one code there is smp.c's
// AP trampoline, made executable for the bring-up alone.
static uint64_t wx_page_flags(uint64_t addr) {
    if (addr >= (uintptr_t)__ktext_start && addr < (uintptr_t)__ktext_end) {
        return PAGE_PRESENT;
    }
    if (addr >= (uintptr_t)__kimage_start && addr < (uintptr_t)__kdata_start) {
        return PAGE_PRESENT | PAGE_NX;
    }
    return PAGE_PRESENT | PAGE_WRITABLE | PAGE_NX;
}

int paging_enforce_wx(void) {
    // Which 2MiB slots contain something that must NOT be writable. Only
    // those get split down to 4KiB; every other slot in the 4GiB map is
    // pure data and only needs its NX bit set, which leaves it a huge
    // page and costs no memory and no extra TLB pressure.
    uint64_t split_lo = (uintptr_t)__kimage_start & ~(HUGE_SIZE - 1);
    uint64_t split_hi = ((uintptr_t)__kdata_start + HUGE_SIZE - 1) & ~(HUGE_SIZE - 1);

    // Only the boot map exists at this point (this runs before pmm, so
    // before the extension); walking the PDPT still covers it correctly.
    for (int g = 0; g < GIB_COUNT; g++) {
      uint64_t *pd = pd_of_gib(g);
      if (!pd) continue;
      for (int i = 0; i < 512; i++) {
        uint64_t base = ((uint64_t)g << 30) + (uint64_t)i * HUGE_SIZE;

        if (base < split_lo || base >= split_hi) {
            pd[i] |= PAGE_NX;
            continue;
        }

        if (wx_table_count >= MAX_WX_TABLES) return 0;
        uint64_t *pt = wx_tables[wx_table_count++];
        for (int i = 0; i < 512; i++) {
            uint64_t addr = base + (uint64_t)i * 4096;
            pt[i] = addr | wx_page_flags(addr);
        }

        // The PDE is not a leaf any more, so it carries no NX and stays
        // writable: permissions are ANDed down the walk, and it is the
        // PTEs above that decide. Supervisor-only -- no USER bit; this
        // region is the kernel's own image.
        pd[i] = (uint64_t)(uintptr_t)pt | PAGE_PRESENT | PAGE_WRITABLE;
      }
    }

    // CR0.WP is what makes the read-only half of this mean anything.
    // With WP clear -- the state the CPU comes out of reset in, and what
    // GRUB hands us -- a supervisor write IGNORES the read-write bit
    // entirely, so ring 0 could still scribble over .text through a
    // mapping that reads as read-only in every page table. NX needs no
    // such switch (EFER.NXE, set in boot.asm, covers it), which is
    // exactly why this one is easy to miss: half the protection would
    // work, and the half that didn't would still LOOK right in a dump of
    // the tables.
    uint64_t cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 |= (1ULL << 16); // WP
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0) : "memory");

    tlb_flush_kernel();
    return 1;
}

// --- guard pages (kernel stacks) -------------------------------------
//
// One 4KiB page of the identity map made NOT PRESENT, so a touch faults
// instead of scribbling on whatever the neighbour happens to be. Its one
// caller is the per-process kernel stack array (scheduler.c), which
// leaves a guard page below each stack -- Linux's CONFIG_VMAP_STACK in
// miniature, and the same reasoning uaddr.h already gives for the ring-3
// stack: an overflow that faults is a diagnosable bug, one that silently
// overwrites the next slot is a mystery in some unrelated process.
//
// The kernel stacks live in .bss, which paging_enforce_wx() leaves as
// 2MiB huge pages, so the slot has to be split first. The split
// populates every sibling entry from wx_page_flags(), i.e. with exactly
// the permissions the huge page was already providing -- nothing else
// sharing the 2MiB changes behaviour.
//
// Its own pool, not the user-page or W^X one: those hand out pages to
// ring 3 and describe .text respectively, and a guard page has no
// business landing inside either table.
#define MAX_GUARD_TABLES 4
static uint64_t guard_tables[MAX_GUARD_TABLES][512] __attribute__((aligned(4096)));
static int guard_table_pde[MAX_GUARD_TABLES];
static int guard_table_count = 0;

int paging_unmap_kernel_page(uint64_t vaddr) {
    uint64_t pde_index = vaddr >> 21;
    uint64_t *pdep = pde_ptr(vaddr);
    if (!pdep) return 0;
    uint64_t pte_index = (vaddr >> 12) & 0x1FF;

    uint64_t pde = *pdep;
    uint64_t *pt;

    if (pde & PAGE_HUGE) {
        // Not split yet. Reuse a table if this slot already has one --
        // 64 guard pages fall in very few 2MiB slots, which is why the
        // pool can be this small.
        pt = 0;
        for (int i = 0; i < guard_table_count; i++) {
            if (guard_table_pde[i] == (int)pde_index) { pt = guard_tables[i]; break; }
        }
        int fresh = !pt;   // a REUSED pool table keeps the guards it already holds
        if (!pt && guard_table_count < MAX_GUARD_TABLES) {
            pt = guard_tables[guard_table_count];
            guard_table_pde[guard_table_count] = (int)pde_index;
            guard_table_count++;
        } else if (!pt) {
            // PAST THE BOOT POOL: a chunk of kernel stacks allocated after
            // boot (scheduler.c, slot_grow()). paging_enforce_wx() -- the
            // only thing that re-merges a split PDE, and the reason the
            // pool remembers its tables -- has run by then, so a table
            // from the frame allocator is never looked for again.
            uint64_t f = pmm_alloc_frame(PMM_ZONE_DMA32);
            if (!f) return 0;
            pt = (uint64_t *)(uintptr_t)f;
        }
        if (fresh) {
            uint64_t base = (uint64_t)pde_index * HUGE_SIZE;
            for (int i = 0; i < 512; i++) {
                uint64_t addr = base + (uint64_t)i * 4096;
                pt[i] = addr | wx_page_flags(addr);
            }
        }
        *pdep = (uint64_t)(uintptr_t)pt | PAGE_PRESENT | PAGE_WRITABLE;
    } else {
        if (!(pde & PAGE_PRESENT)) return 0;
        pt = (uint64_t *)(uintptr_t)(pde & ADDR_MASK);
    }

    pt[pte_index] = 0; // not present -- the whole point
    tlb_flush_kernel();
    return 1;
}

uint64_t paging_kernel_leaf(uint64_t vaddr) {
    uint64_t *pdep = pde_ptr(vaddr);
    if (!pdep) return 0;

    uint64_t pde = *pdep;
    if (!(pde & PAGE_PRESENT)) return 0;
    if (pde & PAGE_HUGE) return pde;

    uint64_t *pt = (uint64_t *)(uintptr_t)(pde & ADDR_MASK);
    return pt[(vaddr >> 12) & 0x1FF];
}

int paging_kernel_leaf_is_huge(uint64_t vaddr) {
    uint64_t *pdep = pde_ptr(vaddr);
    if (!pdep || !(*pdep & PAGE_PRESENT)) return -1;
    return (*pdep & PAGE_HUGE) ? 1 : 0;
}

int paging_wx_violations(void) {
    int bad = 0;
    for (int g = 0; g < GIB_COUNT; g++) {
      uint64_t *pd = pd_of_gib(g);
      if (!pd) continue;
      for (int i = 0; i < 512; i++) {
        uint64_t e = pd[i];
        if (!(e & PAGE_PRESENT)) continue;

        if (e & PAGE_HUGE) {
            if ((e & PAGE_WRITABLE) && !(e & PAGE_NX)) bad++;
            continue;
        }

        // A non-leaf PDE grants nothing by itself -- walk its PTEs. But
        // NX on the PDE would forbid execution beneath it regardless, so
        // a table under an NX parent can't produce a violation.
        if (e & PAGE_NX) continue;
        uint64_t *pt = (uint64_t *)(uintptr_t)(e & ADDR_MASK);
        for (int k = 0; k < 512; k++) {
            uint64_t p = pt[k];
            if (!(p & PAGE_PRESENT)) continue;
            if ((p & PAGE_WRITABLE) && !(p & PAGE_NX)) bad++;
        }
      }
    }
    return bad;
}

// ---------------------------------------------------------------------
// SMEP / SMAP
// ---------------------------------------------------------------------
//
// Two CR4 bits that make the CPU itself refuse what the page tables only
// describe. SMEP (bit 20): ring 0 cannot EXECUTE a page marked
// user-accessible, which kills the return-to-userspace family of exploits
// outright -- a corrupted kernel return address pointing into a ring-3
// buffer faults instead of running it. SMAP (bit 21): ring 0 cannot READ
// or WRITE a user page either, unless EFLAGS.AC is set.
//
// **This kernel never sets AC.** Kernel code reaches user memory only
// through vmm.h's copy helpers, which walk to the frame and go through
// the kernel's own identity map (U=0) -- a supervisor access to a
// supervisor page, which SMAP does not police. So SMAP here has no
// relaxation window at all, and STAC/CLAC appear nowhere. Read vmm.h
// before adding any other way to touch a ring-3 pointer.
//
// **The trap, and it is a live one:** paging_make_user_page() adds the
// USER bit to the KERNEL's own identity mapping of a page. Any page it
// touches becomes SMAP-protected against the kernel's ordinary access to
// it, at the address the kernel normally uses. Nothing calls it today
// outside this file; a future caller must copy through vmm.h's helpers
// or expect a fault in code that looks entirely innocent.
//
// Both are silently absent on QEMU's default `qemu64` CPU model, so the
// hardware path only runs under `--cpu max` (or a real machine) -- the
// same trap the RDRAND work paid for. Absence is not a failure: an
// unsupported bit is left clear and reported as such, because setting a
// reserved CR4 bit is a #GP, not a no-op.

#define CR4_SMEP_BIT (1ULL << 20)
#define CR4_SMAP_BIT (1ULL << 21)

static uint64_t read_cr4_local(void) {
    uint64_t v;
    __asm__ volatile ("mov %%cr4, %0" : "=r"(v));
    return v;
}

int paging_enable_smep_smap(void) {
    // CPUID.07H:0:EBX bit 7 = SMEP, bit 20 = SMAP. Read directly rather
    // than through cpu_info_get(), which builds a large struct and is
    // not necessarily initialised this early in kernel_main().
    uint32_t ebx = 0;
    uint32_t eax = 0, ecx = 0, edx = 0;
    __asm__ volatile ("cpuid"
                       : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                       : "a"(7), "c"(0));

    int have_smep = (ebx >> 7) & 1u;
    int have_smap = (ebx >> 20) & 1u;

    uint64_t cr4 = read_cr4_local();
    if (have_smep) cr4 |= CR4_SMEP_BIT;
    if (have_smap) cr4 |= CR4_SMAP_BIT;
    if (have_smep || have_smap) {
        __asm__ volatile ("mov %0, %%cr4" :: "r"(cr4) : "memory");
    }

    return (have_smep ? PAGING_SMEP_ON : 0) | (have_smap ? PAGING_SMAP_ON : 0);
}

int paging_smep_smap_state(void) {
    uint64_t cr4 = read_cr4_local();
    return ((cr4 & CR4_SMEP_BIT) ? PAGING_SMEP_ON : 0) |
            ((cr4 & CR4_SMAP_BIT) ? PAGING_SMAP_ON : 0);
}

// --- write-combining the framebuffer ---
//
// The problem this solves is worth stating plainly, because it is
// invisible in every test this repo can run: GRUB's linear framebuffer
// is UNCACHED MMIO on real hardware, so each store to it is a bus
// transaction the CPU waits on. gfx_present() pushes millions of them
// per frame, which is seconds per full repaint on a real machine and
// entirely unnoticeable under QEMU, where the "framebuffer" is ordinary
// cached host RAM. Write-combining lets the CPU gather those stores in
// a fill buffer and burst them out, which is the whole fix.
//
// Preferred mechanism is PAT, for one reason worth keeping: it is
// PER-PAGE, so it needs no power-of-two sizing, no natural alignment and
// no free range register -- all three of which an MTRR demands and a
// framebuffer does not always offer.

#define MSR_IA32_PAT       0x277u
#define MSR_IA32_MTRRCAP   0xFEu
#define MSR_IA32_MTRR_DEF  0x2FFu
#define MSR_IA32_MTRR_BASE 0x200u   // base/mask pairs run 0x200,0x201,0x202,...

#define PAT_TYPE_WC   0x01ULL
#define MTRR_TYPE_WC  0x01ULL

#define PAGE_PWT      (1ULL << 3)
#define PAGE_PCD      (1ULL << 4)
// Bit 12 is PAT on a 2MiB page. On a 4KiB page bit 12 is part of the
// PHYSICAL ADDRESS and PAT is bit 7 instead -- setting the wrong one
// does not fault, it silently repoints the mapping somewhere else. Every
// write below checks PAGE_HUGE before choosing.
#define PAGE_PAT_HUGE (1ULL << 12)
#define PAGE_PAT_4K   (1ULL << 7)

static uint32_t cpuid_edx1(void) {
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
    __asm__ volatile ("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                              : "a"(1), "c"(0));
    return edx;
}

// Physical address width, for building an MTRR mask. CPUID leaf
// 0x80000008 is the architectural answer; 36 bits is the pre-leaf
// default and is what the fallback assumes.
static uint32_t phys_addr_bits(void) {
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
    __asm__ volatile ("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                              : "a"(0x80000000u), "c"(0));
    if (eax < 0x80000008u) return 36;
    __asm__ volatile ("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                              : "a"(0x80000008u), "c"(0));
    uint32_t bits = eax & 0xFFu;
    return (bits >= 32 && bits <= 52) ? bits : 36;
}

static int nopat_requested(void) {
    const char *cmdline = multiboot_cmdline();
    return cmdline && k_strstr(cmdline, "nopat") ? 1 : 0;
}

// Points PAT slot 4 at write-combining, leaving slots 0-3 at their
// architectural defaults so every mapping that does not opt in keeps
// exactly the meaning it had. Slot 4 is selected by PAT=1, PCD=0, PWT=0,
// which is why the PDE writes below set one bit and clear two.
static void pat_install_wc_slot(void) {
    uint64_t pat = rdmsr(MSR_IA32_PAT);
    pat &= ~(0xFFULL << 32);            // slot 4 lives in byte 4
    pat |= (PAT_TYPE_WC << 32);
    wrmsr(MSR_IA32_PAT, pat);
}

// Tables for 2 MiB pages a write-combined range only PARTLY covers.
// THE TRAP: retyping the whole huge page makes every other frame in it
// write-combined too -- reads from it then run at bus speed, and the
// frames beside a scanout buffer are handed to gfx's back buffer and to
// processes (a console scroll measured 37 ms a line on the laptop
// before this split). A range that covers a huge page whole keeps it
// huge; only the partial ends are split, the way Linux's set_memory_wc
// splits a large page.
#define MAX_WC_TABLES 8
static uint64_t wc_tables[MAX_WC_TABLES][512] __attribute__((aligned(4096)));
static int wc_table_pde[MAX_WC_TABLES];
static int wc_table_count = 0;

// The 4 KiB table for the 2 MiB slot holding `addr`, splitting the huge
// page on first use with each leaf keeping what the huge page gave it
// (W^X permissions, and its cache type). NULL when the pool is spent.
static uint64_t *wc_split(uint64_t *pdep, uint64_t addr) {
    uint64_t pde = *pdep;
    if (!(pde & PAGE_HUGE)) return (uint64_t *)(uintptr_t)(pde & ADDR_MASK);
    int pde_index = (int)(addr >> 21);
    for (int i = 0; i < wc_table_count; i++)
        if (wc_table_pde[i] == pde_index) return wc_tables[i];
    if (wc_table_count >= MAX_WC_TABLES) return 0;
    uint64_t *pt = wc_tables[wc_table_count];
    wc_table_pde[wc_table_count] = pde_index;
    wc_table_count++;
    uint64_t base = (uint64_t)pde_index * HUGE_SIZE;
    uint64_t type = (pde & PAGE_PAT_HUGE) ? PAGE_PAT_4K : (pde & (PAGE_PCD | PAGE_PWT));
    for (int i = 0; i < 512; i++) {
        uint64_t a = base + (uint64_t)i * 4096;
        pt[i] = a | wx_page_flags(a) | type;
    }
    *pdep = (uint64_t)(uintptr_t)pt | PAGE_PRESENT | PAGE_WRITABLE;
    return pt;
}

// Sets (wc) or clears the write-combining type over [phys, phys+size),
// at 4 KiB granularity: a huge page the range covers whole is retyped as
// one, a partial one is split first.
static int pat_retype(uint64_t phys, uint64_t size, int wc) {
    uint64_t first = phys / HUGE_SIZE;
    uint64_t last  = (phys + size - 1) / HUGE_SIZE;
    int ok = 1;

    for (uint64_t pde = first; pde <= last; pde++) {
        uint64_t *ep = pde_ptr(pde * HUGE_SIZE);
        if (!ep) continue;
        uint64_t e = *ep;
        if (!(e & PAGE_PRESENT)) continue;
        uint64_t slot = pde * HUGE_SIZE;
        int whole = phys <= slot && phys + size >= slot + HUGE_SIZE;

        if ((e & PAGE_HUGE) && whole) {
            e &= ~(PAGE_PCD | PAGE_PWT | PAGE_PAT_HUGE);
            if (wc) e |= PAGE_PAT_HUGE;
            *ep = e;
            continue;
        }
        uint64_t *pt = wc_split(ep, slot);
        if (!pt) { ok = 0; continue; }
        for (int i = 0; i < 512; i++) {
            uint64_t a = slot + (uint64_t)i * 4096;
            if (a + 4096 <= phys || a >= phys + size) continue;
            if (!(pt[i] & PAGE_PRESENT)) continue;
            pt[i] &= ~(PAGE_PCD | PAGE_PWT | PAGE_PAT_4K);
            if (wc) pt[i] |= PAGE_PAT_4K;
        }
    }

    // Nothing of an uncached region is in cache to write back -- but the
    // old translations are, and a stale TLB entry keeps the old type.
    __asm__ volatile ("wbinvd" ::: "memory");
    tlb_flush_kernel();
    return ok;
}

static int pat_apply(uint64_t phys, uint64_t size) {
    pat_install_wc_slot();
    if (!pat_retype(phys, size, 1)) {
        klog_write("paging: write-combining split pool exhausted -- range left partly cached\n");
    }
    return PAGING_WC_PAT;
}

// --- module text (kernel/core/module.c) --------------------------------
//
// The identity map's RAM is NX, so a loaded module's code needs its
// pages flipped to executable -- and read-only, or it would be the one
// W+X range in the kernel map. Its own pool, like the guard pages': the
// split is permanent (a module's frames go back to the allocator as
// writable NX pages under the same 4 KiB table).
#define MAX_MOD_TABLES 8
static uint64_t mod_tables[MAX_MOD_TABLES][512] __attribute__((aligned(4096)));
static int mod_table_pde[MAX_MOD_TABLES];
static int mod_table_count = 0;

static uint64_t *mod_split(uint64_t *pdep, uint64_t addr) {
    uint64_t pde = *pdep;
    if (!(pde & PAGE_HUGE)) return (uint64_t *)(uintptr_t)(pde & ADDR_MASK);
    int pde_index = (int)(addr >> 21);
    for (int i = 0; i < mod_table_count; i++)
        if (mod_table_pde[i] == pde_index) return mod_tables[i];
    if (mod_table_count >= MAX_MOD_TABLES) return 0;
    uint64_t *pt = mod_tables[mod_table_count];
    mod_table_pde[mod_table_count] = pde_index;
    mod_table_count++;
    uint64_t base = (uint64_t)pde_index * HUGE_SIZE;
    uint64_t type = (pde & PAGE_PAT_HUGE) ? PAGE_PAT_4K : (pde & (PAGE_PCD | PAGE_PWT));
    for (int i = 0; i < 512; i++) {
        uint64_t a = base + (uint64_t)i * 4096;
        pt[i] = a | wx_page_flags(a) | type;
    }
    *pdep = (uint64_t)(uintptr_t)pt | PAGE_PRESENT | PAGE_WRITABLE;
    return pt;
}

int paging_set_kernel_exec(uint64_t phys, uint64_t size, int exec) {
    if (size == 0 || (phys & 0xFFF) || (size & 0xFFF)) return 0;
    if (phys + size < phys || phys + size > g_identity_limit) return 0;
    for (uint64_t a = phys; a < phys + size; a += 4096) {
        uint64_t *pdep = pde_ptr(a);
        if (!pdep || !(*pdep & PAGE_PRESENT)) return 0;
        uint64_t *pt = mod_split(pdep, a);
        if (!pt) return 0;
        uint64_t *e = &pt[(a >> 12) & 0x1FF];
        if (exec) *e = (*e & ~(PAGE_NX | PAGE_WRITABLE));
        else      *e = (*e | PAGE_NX | PAGE_WRITABLE);
    }
    tlb_flush_kernel();
    return 1;
}

int paging_clear_write_combining(uint64_t phys, uint64_t size) {
    if (size == 0 || phys + size > g_identity_limit) return 0;
    uint32_t edx = cpuid_edx1();
    if (!((edx >> 16) & 1u) || nopat_requested()) return 0;
    return pat_retype(phys, size, 0);
}

// A variable-range MTRR describes a power-of-two block at a naturally
// aligned base -- neither of which a framebuffer is obliged to be. So
// cover the range greedily: at each step take the largest block that
// both fits the remaining length and matches the current base's
// alignment. Refuses rather than covering PART of the framebuffer,
// since a half-write-combined framebuffer is a performance bug that
// looks exactly like the one being fixed.
#define MTRR_MAX_USED 8

static int mtrr_apply(uint64_t phys, uint64_t size) {
    uint64_t cap = rdmsr(MSR_IA32_MTRRCAP);
    uint32_t vcnt = (uint32_t)(cap & 0xFFu);
    if (vcnt == 0) return PAGING_WC_NONE;
    if (vcnt > MTRR_MAX_USED) vcnt = MTRR_MAX_USED;

    // Plan the decomposition before touching any register, so a refusal
    // costs nothing and leaves the MTRRs exactly as the firmware left
    // them.
    uint64_t base[MTRR_MAX_USED], len[MTRR_MAX_USED];
    uint32_t n = 0;
    uint64_t p = phys, remaining = size;
    while (remaining > 0) {
        if (n >= vcnt) return PAGING_WC_NONE;   // needs more ranges than exist
        uint64_t block = 0x1000ULL;
        // Grow while the block stays aligned to its own size and fits.
        while (block * 2 <= remaining && (p % (block * 2)) == 0) block *= 2;
        if (p % block) return PAGING_WC_NONE;   // not even 4KiB aligned
        base[n] = p;
        len[n] = block;
        n++;
        p += block;
        remaining -= block;
    }

    uint64_t mask_hi = ((1ULL << phys_addr_bits()) - 1) & ~0xFFFULL;

    // SDM 11.11.8's memory-type change protocol. Skipping any of it
    // risks the CPU servicing a fetch under the old type mid-change; it
    // costs microseconds, once, at boot.
    unsigned long flags;
    __asm__ volatile ("pushfq; popq %0; cli" : "=r"(flags) :: "memory");

    uint64_t cr0, cr4;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));

    // Global pages would survive the TLB flush below and keep the old
    // memory type with them.
    uint64_t cr4_nopge = cr4 & ~(1ULL << 7);
    if (cr4 != cr4_nopge) __asm__ volatile ("mov %0, %%cr4" :: "r"(cr4_nopge) : "memory");

    // CD=1, NW=0 -- no-fill cache mode.
    __asm__ volatile ("mov %0, %%cr0" :: "r"((cr0 | (1ULL << 30)) & ~(1ULL << 29)) : "memory");
    __asm__ volatile ("wbinvd" ::: "memory");
    flush_tlb_here();

    uint64_t def = rdmsr(MSR_IA32_MTRR_DEF);
    wrmsr(MSR_IA32_MTRR_DEF, def & ~(1ULL << 11));   // E = 0

    for (uint32_t i = 0; i < n; i++) {
        wrmsr(MSR_IA32_MTRR_BASE + 2 * i, base[i] | MTRR_TYPE_WC);
        wrmsr(MSR_IA32_MTRR_BASE + 2 * i + 1,
                        ((~(len[i] - 1)) & mask_hi) | (1ULL << 11)); // V = 1
    }

    wrmsr(MSR_IA32_MTRR_DEF, def | (1ULL << 11));    // E = 1

    __asm__ volatile ("wbinvd" ::: "memory");
    flush_tlb_here();
    __asm__ volatile ("mov %0, %%cr0" :: "r"(cr0) : "memory");
    if (cr4 != cr4_nopge) __asm__ volatile ("mov %0, %%cr4" :: "r"(cr4) : "memory");

    __asm__ volatile ("pushq %0; popfq" :: "r"(flags) : "memory", "cc");
    return PAGING_WC_MTRR;
}

// ---- the same memory types on every core ------------------------------
//
// PAT and the MTRRs are per core, and the SDM (11.11.8, 11.12.4) wants
// them identical everywhere: two cores that disagree about a page's type
// are undefined behaviour. So the BSP's values -- the firmware's, plus
// what paging_set_write_combining() has done -- are copied, as Linux's
// mtrr_ap_init() copies its saved set. The variable count is CPUID's
// 8-bit MTRRCAP.VCNT, a bound the hardware sets.
//
// A type changed after bring-up is re-snapshotted and replayed on every
// AP through the call IPI (paging_set_write_combining()). **ONE CORE AT
// A TIME, NOT Linux's stop_machine() rendezvous**: the cores disagree
// until the last one has replayed, harmless only while the APs touch no
// memory -- stage 5 must make it a rendezvous (docs/design/smp-design.md).
#define MSR_IA32_MTRR_FIX_64K   0x250u
#define MSR_IA32_MTRR_FIX_16K   0x258u   // and 0x259
#define MSR_IA32_MTRR_FIX_4K    0x268u   // through 0x26F
#define CPUID_EDX_MTRR          (1u << 12)
#define CPUID_EDX_PAT           (1u << 16)

static struct {
    int taken, has_pat, has_mtrr, has_fixed;
    uint32_t vcnt;
    uint64_t pat, def;
    uint64_t var[2 * 255];
    uint64_t fixed[11];
} g_types;

static uint32_t fixed_msr(int i) {
    if (i == 0) return MSR_IA32_MTRR_FIX_64K;
    if (i <= 2) return MSR_IA32_MTRR_FIX_16K + (uint32_t)(i - 1);
    return MSR_IA32_MTRR_FIX_4K + (uint32_t)(i - 3);
}

// Stores v and notes whether it moved; compared in place, as a copy of
// the set is 4 KiB.
static void snap(uint64_t *slot, uint64_t v, int *changed) {
    if (*slot != v) { *slot = v; *changed = 1; }
}

int paging_memory_types_snapshot(void) {
    int changed = !g_types.taken;
    uint32_t edx = cpuid_edx1();
    g_types.has_pat = (edx & CPUID_EDX_PAT) != 0;
    g_types.has_mtrr = (edx & CPUID_EDX_MTRR) != 0;
    if (g_types.has_pat) snap(&g_types.pat, rdmsr(MSR_IA32_PAT), &changed);
    if (g_types.has_mtrr) {
        uint64_t cap = rdmsr(MSR_IA32_MTRRCAP);
        g_types.vcnt = (uint32_t)(cap & 0xFFu);
        g_types.has_fixed = (cap & (1u << 8)) != 0;
        snap(&g_types.def, rdmsr(MSR_IA32_MTRR_DEF), &changed);
        for (uint32_t i = 0; i < 2 * g_types.vcnt; i++)
            snap(&g_types.var[i], rdmsr(MSR_IA32_MTRR_BASE + i), &changed);
        if (g_types.has_fixed)
            for (int i = 0; i < 11; i++) snap(&g_types.fixed[i], rdmsr(fixed_msr(i)), &changed);
    }
    g_types.taken = 1;
    return changed;
}

void paging_memory_types_apply(void) {
    if (!g_types.taken) return;
    if (g_types.has_mtrr) {
        // SDM 11.11.8's change protocol, as mtrr_apply() above. Interrupts
        // are already off: this runs on an AP at bring-up, or in its call
        // IPI (smp_memory_types_changed()).
        uint64_t cr0, cr4;
        __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
        __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
        uint64_t cr4_nopge = cr4 & ~(1ULL << 7);
        if (cr4 != cr4_nopge) __asm__ volatile ("mov %0, %%cr4" :: "r"(cr4_nopge) : "memory");
        __asm__ volatile ("mov %0, %%cr0" :: "r"((cr0 | (1ULL << 30)) & ~(1ULL << 29)) : "memory");
        __asm__ volatile ("wbinvd" ::: "memory");
        flush_tlb_here();
        wrmsr(MSR_IA32_MTRR_DEF, g_types.def & ~(1ULL << 11));
        for (uint32_t i = 0; i < 2 * g_types.vcnt; i++)
            wrmsr(MSR_IA32_MTRR_BASE + i, g_types.var[i]);
        if (g_types.has_fixed)
            for (int i = 0; i < 11; i++) wrmsr(fixed_msr(i), g_types.fixed[i]);
        if (g_types.has_pat) wrmsr(MSR_IA32_PAT, g_types.pat);
        wrmsr(MSR_IA32_MTRR_DEF, g_types.def);
        __asm__ volatile ("wbinvd" ::: "memory");
        flush_tlb_here();
        __asm__ volatile ("mov %0, %%cr0" :: "r"(cr0) : "memory");
        if (cr4 != cr4_nopge) __asm__ volatile ("mov %0, %%cr4" :: "r"(cr4) : "memory");
    } else if (g_types.has_pat) {
        wrmsr(MSR_IA32_PAT, g_types.pat);
        __asm__ volatile ("wbinvd" ::: "memory");
        flush_tlb_here();
    }
}

void paging_memory_types_now(uint64_t *pat, uint64_t *mtrr_def) {
    uint32_t edx = cpuid_edx1();
    *pat = (edx & CPUID_EDX_PAT) ? rdmsr(MSR_IA32_PAT) : 0;
    *mtrr_def = (edx & CPUID_EDX_MTRR) ? rdmsr(MSR_IA32_MTRR_DEF) : 0;
}

uint64_t paging_memory_types_pat(void) { return g_types.pat; }
uint64_t paging_memory_types_mtrr_def(void) { return g_types.def; }

int paging_set_write_combining(uint64_t phys, uint64_t size) {
    if (size == 0) return PAGING_WC_NONE;

    uint32_t edx = cpuid_edx1();
    int have_pat  = (edx >> 16) & 1u;
    int have_mtrr = (edx >> 12) & 1u;

    int r = PAGING_WC_NONE;
    if (!identity_covers(phys, size)) {
        // Mapped here, by its first caller, already of the right type.
        if (paging_map_framebuffer(phys, size) && have_pat && !nopat_requested()) r = PAGING_WC_PAT;
    } else if (have_pat && !nopat_requested()) r = pat_apply(phys, size);
    else if (have_mtrr) r = mtrr_apply(phys, size);
    // The registers just changed are per core: the others take the same
    // values, or they see the framebuffer with a conflicting memory type.
    // Only when one did: a retype of page tables alone (a later mode set
    // on a PAT machine) changes no register, and the replay is a cache
    // disable and two wbinvds on every core.
    if (r != PAGING_WC_NONE && smp_cpu_count() > 1 && paging_memory_types_snapshot())
        smp_memory_types_changed();
    return r;
}

const char *paging_wc_name(int result) {
    switch (result) {
        case PAGING_WC_PAT:  return "PAT";
        case PAGING_WC_MTRR: return "MTRR";
        default:             return "none (uncached)";
    }
}

// ioremap, in miniature. A window below 4 GiB is already identity-
// mapped and is returned as is -- write-back, which
// docs/decisions/drivers.md records as the standing wrong-but-working
// type; retyping it is a separate change. A window above 4 GiB gets
// 2 MiB slots in the UADDR_KDEV_BASE arena, uncached (PCD|PWT is UC
// under the default PAT), supervisor, NX -- it cannot be identity-
// mapped, because QEMU's 64-bit PCI window sits at 768 GiB, inside the
// ring-3 half. The arena is in PML4[0], so every process sees it.
//
// Nothing is ever unmapped: a driver keeps its window for the life of
// the boot. A single-slot window already mapped is handed back the
// same virtual slot; a multi-slot one always gets fresh consecutive
// slots, since mapping MMIO twice costs nothing and contiguity is what
// the caller needs.
#define DEV_SLOT_MAX 128
static uint64_t dev_slot_phys[DEV_SLOT_MAX];
static uint64_t dev_slot_virt[DEV_SLOT_MAX];
static int dev_slot_count = 0;
static uint64_t dev_next = UADDR_KDEV_BASE;

static uint64_t dev_slot_map(uint64_t phys_slot) {
    if (dev_next + HUGE_SIZE > UADDR_IMAGE_BASE || dev_slot_count >= DEV_SLOT_MAX) return 0;
    uint64_t *pd = pd_of_gib_create((int)(dev_next >> 30));
    if (!pd) return 0;
    uint64_t virt = dev_next;
    pd[(virt >> 21) & 0x1FF] = phys_slot | PAGE_PRESENT | PAGE_WRITABLE | PAGE_HUGE | PAGE_NX
                             | PAGE_PCD | PAGE_PWT;
    dev_slot_phys[dev_slot_count] = phys_slot;
    dev_slot_virt[dev_slot_count] = virt;
    dev_slot_count++;
    dev_next += HUGE_SIZE;
    return virt;
}

// The first 1 MiB again, WRITE-BACK like the identity map's own leaves
// (a second, uncached view of the same RAM is a memory-type alias the
// SDM leaves undefined), through a 4 KiB table: the kernel image starts
// at 1 MiB, and a writable alias of it would undo paging_enforce_wx().
// Taken from the device arena once, at boot (kernel.c), before the other
// cores can be mapping devices.
#define LOW_ALIAS_SIZE 0x100000ull
static uint64_t g_low_alias;
static uint64_t g_low_alias_pt[512] __attribute__((aligned(4096)));

volatile void *paging_low_alias(uint64_t phys, uint64_t size) {
    if (size == 0 || phys + size < phys || phys + size > LOW_ALIAS_SIZE) return 0;
    if (!g_low_alias) {
        if (dev_next + HUGE_SIZE > UADDR_IMAGE_BASE) return 0;
        uint64_t *pd = pd_of_gib_create((int)(dev_next >> 30));
        if (!pd) return 0;
        for (uint64_t i = 0; i < 512; i++)
            g_low_alias_pt[i] = i * 4096 < LOW_ALIAS_SIZE
                ? (i * 4096) | PAGE_PRESENT | PAGE_WRITABLE | PAGE_NX : 0;
        pd[(dev_next >> 21) & 0x1FF] = (uint64_t)(uintptr_t)g_low_alias_pt | PAGE_PRESENT | PAGE_WRITABLE;
        g_low_alias = dev_next;
        dev_next += HUGE_SIZE;
        tlb_flush_kernel();
    }
    return (volatile void *)(uintptr_t)(g_low_alias + phys);
}

volatile void *paging_map_device(uint64_t phys, uint64_t size) {
    if (size == 0) return 0;
    uint64_t four_gib = (uint64_t)4 * 1024 * 1024 * 1024;
    if (phys + size <= four_gib) return (volatile void *)(uintptr_t)phys;
    if (phys < four_gib) return 0; // straddles the boundary: no device does this

    uint64_t first = phys & ~(HUGE_SIZE - 1);
    uint64_t last = (phys + size - 1) & ~(HUGE_SIZE - 1);
    uint64_t virt0 = 0;
    if (first == last) {
        for (int i = 0; i < dev_slot_count; i++) {
            if (dev_slot_phys[i] == first) { virt0 = dev_slot_virt[i]; break; }
        }
    }
    if (!virt0) {
        for (uint64_t a = first; a <= last; a += HUGE_SIZE) {
            uint64_t v = dev_slot_map(a);
            if (!v) return 0;
            if (!virt0) virt0 = v;
        }
        tlb_flush_kernel();
    }
    return (volatile void *)(uintptr_t)(virt0 + (phys - first));
}

// A framebuffer the identity map does not reach (UEFI may put a video
// card's memory above 4 GiB), in the device arena and write-combined.
// Its own slots, never paging_map_device()'s shared one: two views of a
// page with different memory types are undefined. Remembered, because
// every mode change and frame hold asks again and the arena never frees.
#define FB_WINDOW_MAX 4 // three scanouts to flip between, and the firmware's own
static struct { uint64_t phys, size, virt; } fb_windows[FB_WINDOW_MAX];
static int fb_window_count;

volatile void *paging_map_framebuffer(uint64_t phys, uint64_t size) {
    if (size == 0 || phys + size < phys) return 0;
    if (identity_covers(phys, size)) return (volatile void *)(uintptr_t)phys;
    if (phys >> 32 == 0) return 0; // straddles 4 GiB: no device does this

    for (int i = 0; i < fb_window_count; i++)
        if (phys >= fb_windows[i].phys && phys + size <= fb_windows[i].phys + fb_windows[i].size)
            return (volatile void *)(uintptr_t)(fb_windows[i].virt + (phys - fb_windows[i].phys));
    if (fb_window_count >= FB_WINDOW_MAX) return 0;

    int wc = ((cpuid_edx1() >> 16) & 1u) && !nopat_requested();
    if (wc) pat_install_wc_slot();
    uint64_t first = phys & ~(HUGE_SIZE - 1), virt0 = 0;
    for (uint64_t a = first; a < phys + size; a += HUGE_SIZE) {
        uint64_t v = dev_slot_map(a);
        if (!v) return 0;
        if (!virt0) virt0 = v;
        if (wc) {
            uint64_t *pdep = pde_ptr(v);
            *pdep = (*pdep & ~(PAGE_PCD | PAGE_PWT)) | PAGE_PAT_HUGE;
        }
    }
    tlb_flush_kernel();
    fb_windows[fb_window_count].phys = first;
    fb_windows[fb_window_count].size = ((phys + size - first) + HUGE_SIZE - 1) & ~(HUGE_SIZE - 1);
    fb_windows[fb_window_count].virt = virt0;
    fb_window_count++;
    return (volatile void *)(uintptr_t)(virt0 + (phys - first));
}
