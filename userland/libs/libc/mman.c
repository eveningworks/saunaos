// mmap()/munmap() -- thin over rt/sys.c's stubs, which already speak
// POSIX's argument shape and MAP_FAILED. See <sys/mman.h> for what
// this mmap deliberately does not do.
#include <sys/mman.h>
#include "rt/sys.h"
#include <errno.h>
#include "syscall_abi.h"   // SYS_MLOCKALL

void *mmap(void *addr, size_t length, int prot, int flags,
           int fd, long offset) {
    return sys_mmap(addr, length, prot, flags, fd, (uint64_t)offset);
}

// A length need not be a whole number of pages (POSIX; Linux rounds it up
// in the kernel). SYS_MUNMAP and SYS_MPROTECT refuse a partial page, so
// it is rounded up here, where a port's call arrives -- yescrypt frees
// its 16 MiB plus a few bytes this way. The address must still be
// page-aligned.
static size_t whole_pages(size_t n) {
    return n > SIZE_MAX - 4095 ? n : (n + 4095) & ~(size_t)4095;
}

int munmap(void *addr, size_t length) {
    return sys_munmap(addr, whole_pages(length));
}

int mprotect(void *addr, size_t length, int prot) {
    return sys_mprotect(addr, whole_pages(length), prot);
}

// THROUGH sys_call(), as prctl.c says why: a program built before
// sys_mlockall existed has no such runtime symbol for this libc to find.
int mlockall(int flags) {
    int64_t r = sys_call(SYS_MLOCKALL, (uint64_t)(uint32_t)flags, 0, 0);
    if (r < 0 && r >= -4094) {   // abi/errno.h's ERRNO_MAX: an error
        errno = (int)-r;
        return -1;
    }
    return 0;
}

// Nothing to unlock: nothing is evicted. MCL_FUTURE stays on until exec,
// which costs only reads ahead a caller has stopped asking for.
int munlockall(void) { return 0; }
