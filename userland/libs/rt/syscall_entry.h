#ifndef RT_SYSCALL_ENTRY_H
#define RT_SYSCALL_ENTRY_H

// HOW RING 3 ENTERS THE KERNEL, alone in a header so a build can replace
// it: the Linux build puts linux/include/ first on the include path, whose
// rt/syscall_entry.h calls a function instead (docs/design/linux-port-design.md).
// Nothing else in userland/ differs between the two.
#include <stdint.h>

// SYSCALL with the SysV-ish register convention the kernel's
// dispatcher uses: number in RAX, arguments in RDI/RSI/RDX, result in
// RAX (see kernel/proc/syscall.c). The instruction itself overwrites
// RCX (the return address) and R11 (RFLAGS), hence the clobbers. It is
// the kernel's only syscall entry: `int $0x80` was retired, and a program
// still using it dies with a crash report that says so (idt.c).
//
// "memory" in the clobber list is not decoration: several of these hand
// the kernel a pointer it writes THROUGH (sys_read, sys_listdir,
// sys_wait_event), and without it the compiler is free to keep a stale
// copy of that memory in a register across the call. Getting this wrong
// in one of the twenty hand-copied versions of this stub would have
// produced a bug visible only under optimisation.
static inline int64_t syscall3(uint64_t num, uint64_t a1, uint64_t a2, uint64_t a3) {
    int64_t ret;
    __asm__ volatile (
        "syscall"
        : "=a"(ret)
        : "a"(num), "D"(a1), "S"(a2), "d"(a3)
        : "rcx", "r11", "memory"
    );
    return ret;
}

#endif
