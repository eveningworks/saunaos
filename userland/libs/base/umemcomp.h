#ifndef ULIB_UMEMCOMP_H
#define ULIB_UMEMCOMP_H

// Where the memory in use is, as four rows that SUM to it: Apps (every
// process's private bytes, QUERY_PROCMEM), Shared (shm objects, each once), Graphics
// (RAM held for the screen) and Kernel (the rest -- heap, page tables,
// drivers, caches) -- and a fifth, Lent, while a balloon's lent memory
// counts in the total. Windows' "Memory composition"; Task Manager and
// `meminfo` both read it from here.
//
// KERNEL IS THE REMAINDER, so it absorbs whatever the other three miss,
// and is clamped at 0 because the reads behind it are not atomic.
#include <stdint.h>
#include "query_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

struct umem_comp {
    uint64_t in_use;
    uint64_t apps, shared, graphics, kernel;
    // Memory lent to the host that is still COUNTED in the total (a
    // balloon with deflate-on-OOM, query_abi.h): in use, but nobody's
    // here. 0 otherwise -- lent memory is then out of the total.
    uint64_t lent;
};

// From a QUERY_MEMINFO record and the caller's own sum of every
// QUERY_PROCMEM record's private_bytes -- for a caller that already read
// that list, as Task Manager has.
void umem_comp_from(const struct query_meminfo *m, uint64_t apps, struct umem_comp *out);

// Both reads done here. 1 on success, 0 when the kernel answered short.
int umem_comp_read(struct umem_comp *out);

#ifdef __cplusplus
}
#endif

#endif
