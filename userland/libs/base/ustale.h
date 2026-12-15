#ifndef ULIB_USTALE_H
#define ULIB_USTALE_H

#include <stdint.h>
#include "proc_info.h"   // PROC_NAME_MAX
#include "query_abi.h"   // QUERY_PROCPATH_MAX

#ifdef __cplusplus
extern "C" {
#endif

// WHICH RUNNING PROGRAMS RUN A FILE THAT HAS SINCE BEEN REPLACED -- an
// update renamed a new copy over it while it ran, so it is still the old
// version until it restarts. needrestart's question, asked the way it
// asks: the kernel recorded the program file's inode when it was loaded
// (proc_info's exe_ino), and a path that now names another inode, or
// nothing, has been replaced. A library is never in it: one an update
// replaces waits for a restart of everything (docs/design/update-design.md).
//
// Process LEADERS only -- a thread is its process's -- and never a kernel
// thread, a zombie, or a program on a file system without inodes it can
// compare (exe_ino 0).

struct ustale {
    int pid, ppid, pgid;
    uint32_t uid;
    char name[PROC_NAME_MAX];
    char path[QUERY_PROCPATH_MAX];   // the program's path, as it was started
};

// The stale programs into *list, grown to fit (*cap is its size; both 0
// to start, the caller frees *list). Their count, or -1 out of memory.
int ustale_list(struct ustale **list, int *cap);

// Whether `pid`'s program has been replaced since it started: 1 yes, 0 no
// or no such process.
int ustale_pid(int pid);

#ifdef __cplusplus
}
#endif

#endif
