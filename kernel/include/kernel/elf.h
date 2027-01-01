#ifndef ELF_H
#define ELF_H

#include <stdint.h>
#include "uaddr.h" // ELF_IMAGE_END is the guard base

// Loads a static, non-PIE ELF64 executable already present in physical
// memory (e.g. a Multiboot2 module -- see multiboot_get_module()) into
// the given process address space, using vmm_map_user_page() (see
// vmm.h) for each PT_LOAD segment.
//
// Deliberately minimal: only PT_LOAD program headers are handled -- no
// relocations, no dynamic linking, no section or symbol-table parsing.
// That's enough for a statically-linked, fixed-address executable (like
// userland/hello.c, built exactly that way), but not for anything more
// sophisticated.
//
// `elf_size` is the length of the buffer at `elf_phys_addr`, and it is
// REQUIRED -- every bound in the file is checked against it. Without it
// the loader had no way to know where the file ended, so a segment's
// p_offset + p_filesz was unbounded and the copy ran off the end of the
// buffer, out of identity-mapped physical memory, into a page it then
// mapped into userland. Both callers had the size from fs_read() and
// discarded it.
//
// What is refused, all of it decided before anything is mapped:
//   - a buffer shorter than the header, or a header table outside it
//   - e_phentsize that is not sizeof(elf64_phdr), or e_phnum of 0 or
//     more than ELF_MAX_PHNUM
//   - a segment whose file range leaves the buffer, or whose memory
//     range leaves the image region (below the heap -- otherwise it
//     lands under the stack the runner maps afterwards)
//   - p_filesz > p_memsz, and any address computation that overflows
//   - PT_INTERP: a dynamic executable, which nothing here can run.
//     Silently ignoring it produced a process that jumped to an entry
//     point expecting an interpreter that never ran.
//
// Returns 0 on success and sets *out_entry to the ELF's entry point (a
// virtual address, ready to iretq/jmp to). Otherwise a NEGATIVE errno,
// and the two mean different things to the person who ran it:
// -ENOEXEC for a file that is not a loadable executable, -ENOMEM for no
// frame to put a page in (exec reports it, rather than ENOENT).
//
// **On failure the caller must destroy the address space**, with
// vmm_destroy_address_space(). A rejected FILE maps nothing (validation
// completes before the first mapping), but an out-of-memory failure
// partway through the mapping loop leaves earlier segments mapped, and
// this function does not unwind them -- destroying the address space
// frees every leaf page it owns, which is both simpler and what the
// callers already have to do for the stack and heap they map next.
// `out_image_end` receives the page-aligned address just past the
// highest PT_LOAD segment -- where the caller must start this process's
// heap (`struct sched_mm.heap_base`). May be NULL for a caller that
// arms no heap. Deriving it here rather than fixing it in the map is
// what removed the ceiling on how big a ring-3 image may be; see
// elf.c's ELF_IMAGE_END and kernel/uaddr.h.
// What a DYNAMIC executable declares, reported rather than acted on --
// the kernel's whole part in dynamic linking is loading the named
// interpreter as a second image and entering it (Linux's split; the
// rest is /lib/ld-toy.so's job in ring 3). `interp[0] == 0` means the
// file was static. phoff/phnum are what the interpreter needs to find
// PT_DYNAMIC, passed on the stack as auxv (abi/auxv.h).
struct elf_dyn_info {
    char     interp[64]; // PT_INTERP's path. NOT FS_PATH_MAX-sized (it
                          // said so while both were 64): this holds
                          // "/lib/ld-toy.so" and nothing else, since
                          // the loader resolves DT_NEEDED against one
                          // directory with no search path.
    uint64_t phoff;
    uint16_t phnum;
    // PT_GNU_STACK asked for PF_X: the program builds code on its stack
    // (a GCC nested function's stack trampoline). A missing header means
    // NOT executable here, where Linux on x86-64 still says executable.
    uint8_t  exec_stack;
    // ZEROED DATA THAT IS NOT LOADED: [bss_lo, bss_hi), the whole pages of
    // .bss past the file's bytes, left unmapped for the fault path to fill
    // on first touch (uheap_fault()). Equal when there are none. THE CALLER
    // MUST ARM IT, in the process's sched_mm, or the program dies on its
    // first static array; with a NULL out_dyn every page is mapped here.
    uint64_t bss_lo, bss_hi;
};

// `out_dyn` may be NULL, and that is a POLICY, not a shortcut: a NULL
// keeps the old behaviour -- a PT_INTERP file is REFUSED -- which is
// what the legacy `run` loader must do (it cannot load a second image;
// it passes one to hear PT_GNU_STACK, and refuses PT_INTERP itself)
// and what the interpreter load itself passes (an interpreter with an
// interpreter is refused by construction, not by a depth counter).
//
// `src` names the FILE the buffer was read from, for the image cache
// (kernel/include/kernel/imgcache.h): a read-only segment of a file under
// the system image is mapped from it, borrowed, instead of into fresh
// frames. `epoch` is imgcache_epoch() read BEFORE the file was, so a
// rewrite in between keeps the old bytes out of the cache. NULL loads
// everything private (the KTEST fixtures, which have no file).
struct elf_source {
    const char *path;
    uint64_t    epoch;
};
int elf_load(uint64_t elf_phys_addr, uint64_t elf_size, uint64_t pml4_phys,
             uint64_t *out_entry, uint64_t *out_image_end,
             struct elf_dyn_info *out_dyn, const struct elf_source *src);

// THE SAME LOAD, READING THE FILE AS IT GOES rather than out of one
// buffer holding all of it -- what spawn and exec use. A buffer is one
// CONTIGUOUS kmalloc the size of the file (cc1's is 40 MB), which a
// fragmented machine refuses with most of its memory free; this reads
// the headers, then each page's bytes straight into its frame, and
// needs no run of frames longer than the reader's own window. Linux
// maps the file instead (binfmt_elf); copying in pages is this
// loader's shape, kept.
//
// `read` copies `len` bytes at file offset `off` into `buf` and returns
// how many it copied -- fewer only at the end of the file or on an
// error, and the load is then -EIO. `size` is the file's length, which
// every bound is checked against.
struct elf_reader {
    uint32_t (*read)(void *ctx, uint64_t off, void *buf, uint32_t len);
    void *ctx;
    uint64_t size;
};
//
// `base` 0 loads an ET_EXEC where it is linked, in the image window below.
// Any other loads an ET_DYN linked at 0 THERE, page-aligned, in at most
// ELF_INTERP_MAX bytes: the program's interpreter. No relocation is
// applied, so such a file must need none (userland/libs/ldso/link.ld).
int elf_load_from(const struct elf_reader *r, uint64_t pml4_phys,
                  uint64_t *out_entry, uint64_t *out_image_end,
                  struct elf_dyn_info *out_dyn, const struct elf_source *src,
                  uint64_t base);
#define ELF_INTERP_MAX (16ULL << 20)

// The window a ring-3 image may occupy. The END is the lowest guard base
// uaddr.h can draw, so no image can grow into any stack's reservation.
#define ELF_IMAGE_BASE 0x8000000000ULL
#define ELF_IMAGE_END  uaddr_guard_base(UADDR_STACK_LOWEST)

#endif
