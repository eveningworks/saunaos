// lin16.h -- w16's linear address space (lin16.c): the one arena every byte a
// program reaches through a selector is allocated from, so each selector has
// the 32-bit LINEAR base DPMI and Win386 programs need.
#ifndef W16_LIN16_H
#define W16_LIN16_H

#include <stdint.h>

struct cpu16;

// Reserve the arena (once per process) and point the CPU's linear fields at
// it. 0, or -1 when it cannot be mapped.
int lin16_init(struct cpu16 *c);
// The same for a DOS run: linear `origin` is the arena's first byte, and its first `reserved`
// bytes -- conventional memory, the upper memory area and the HMA -- are the program's, never a block.
int lin16_init_at(struct cpu16 *c, uint32_t origin, uint32_t reserved);

// Zeroed bytes in the arena, aligned to `align` (at least 16); NULL when full.
void *lin16_alloc(uint32_t size, uint32_t align);
// Grown in place when it can be, else moved; new bytes zero. NULL on failure (the old block is kept).
void *lin16_realloc(void *p, uint32_t size);
void lin16_free(void *p);
// Told of every block before it is freed (and so of a realloc that moved), with its size: the
// JIT drops what it translated from those bytes (jit16.c). NULL when nothing listens.
extern void (*lin16_on_release)(void *p, uint32_t size);
// A block's size as allocated (rounded up), 0 for a pointer the arena did not hand out.
uint32_t lin16_size_of(const void *p);
// The arena's highest free `size` bytes (whole pages) starting on an `align` boundary (a power of two,
// a page at least) -- below what an earlier call took -- taken for good, never zeroed, freed or handed
// out: a caller maps something of its own over them (vbe16.c's frame buffer) or puts a device window
// there (voodoo16.c), each at its size's alignment as a PCI BAR is. NULL when there is no room.
void *lin16_take_top(uint32_t size, uint32_t align);
// [off, off + size) (arena offsets, whole pages) taken the same way, at that place: a take made again
// once a snapshot's list replaced the arena's. 0 when taken, or when exactly that range was taken
// already; -1 when any of it is something else's.
int lin16_take_at(uint32_t off, uint32_t size);
uint32_t lin16_free_bytes(void);

// A DOS snapshot's sections (dossnap16.h): the extent list, and the arena's bytes -- what lies below
// its first extent (DOS's megabyte) and each used extent but the one at [skip_off, skip_off + skip_len)
// (video memory, a section of its own). Loaded list first: video memory is placed by it.
struct snap16_w;
struct snap16_r;
void lin16_snap_save_list(struct snap16_w *w);
int lin16_snap_load_list(struct snap16_r *r);
void lin16_snap_save_bytes(struct snap16_w *w, uint32_t skip_off, uint32_t skip_len);
int lin16_snap_load_bytes(struct snap16_r *r);
uint32_t lin16_largest_free(void);

#endif
