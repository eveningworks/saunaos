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
// The arena's last `size` bytes (whole pages), taken for good -- never zeroed, freed or handed out:
// a caller maps something of its own over them (vbe16.c's frame buffer). NULL when they are in use.
void *lin16_take_top(uint32_t size);
uint32_t lin16_free_bytes(void);
uint32_t lin16_largest_free(void);

#endif
