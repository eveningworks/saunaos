#ifndef SCHED_DEBUG_H
#define SCHED_DEBUG_H

// The scheduler, as the kernel DEBUGGER sees it: read with the machine
// stopped, so no lock is taken and nothing is changed. kernel/debug/
// shows each process as a GDB thread (thread id = pid) and each core's
// kernel context as one more, SCHED_DEBUG_KERNEL_TID + the core's index
// (the boot core's kernel context, an AP's idle loop).

#include <stdint.h>
#include "context_switch.h"
#include "proc_info.h"   // PROC_NAME_MAX
#include "scheduler.h"   // SCHED_PID_MAX -- the kernel thread's tid

#define SCHED_DEBUG_KERNEL_TID SCHED_PID_MAX   // no pid can be it, and not 0 (GDB's "any")
#define SCHED_DEBUG_IS_KERNEL(tid) ((tid) >= SCHED_DEBUG_KERNEL_TID)

struct sched_debug_thread {
    int tid;
    int running;                         // on a core when the machine stopped
    int core;                            // ...which one, or -1
    int state;                           // enum sched_state, or -1 for the kernel context
    int stopped;                         // job-control stopped
    char name[PROC_NAME_MAX];
    const struct kernel_context *kctx;   // where it is parked; NULL while running,
                                         // or before the kernel context was ever left
    uint64_t pml4;                       // its address space's page-table root
};

// The Nth live thread (N from 0), or 0 past the end: each online core's
// kernel context first, then the processes. Zombies are skipped: their
// saved context describes nothing that will run again.
int sched_debug_thread(int n, struct sched_debug_thread *out);
// The same, by thread id.
int sched_debug_find(int tid, struct sched_debug_thread *out);

// scheduler.c's own: the kernel context's parking place.
const struct kernel_context *scheduler_kernel_kctx(void);

// Every core's queue and every slot that is READY or RUNNING, to the log:
// for a test whose process has stopped getting the CPU. No locks, so a
// line may be of a moment later than the one above it.
void sched_debug_dump(void);

#endif
