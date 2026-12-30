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

int munmap(void *addr, size_t length) {
    return sys_munmap(addr, length);
}

int mprotect(void *addr, size_t length, int prot) {
    return sys_mprotect(addr, length, prot);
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
