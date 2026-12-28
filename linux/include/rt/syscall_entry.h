#ifndef RT_SYSCALL_ENTRY_H
#define RT_SYSCALL_ENTRY_H

// SaunaOS's syscalls on Linux: the instruction userland/libs/rt/syscall_entry.h
// holds, replaced by a call into the shim (linux/shim/table.c), which answers
// as SaunaOS's kernel does -- a value, or -errno.
#include <stdint.h>

int64_t lx_dispatch(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3);

static inline int64_t syscall3(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3) {
    return lx_dispatch(num, a1, a2, a3);
}

#endif
