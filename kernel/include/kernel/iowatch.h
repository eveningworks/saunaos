#ifndef KERNEL_IOWATCH_H
#define KERNEL_IOWATCH_H
// THE IO WATCH -- Android StrictMode's disk check, done where it cannot be
// bypassed: a thread that asked (PR_SET_IOWATCH) has every take of a
// mount's lock counted, and the first few logged with the call and its
// path. A compositor marks its frame thread, so "the frame never waits on
// a filesystem" is a number a test holds at zero rather than a list of
// call sites someone reviewed (docs/roadmap/roadmap-details.md, "Bound how long a
// frame can block on I/O").
//
// **A MOUNT'S LOCK, NOT A SYSCALL'S PROMISE GROUP**: an fs_generation poll
// promises rpath and reads one counter, a read() on a held file promises
// stdio and can wait out the disk. The lock is what a call can wait
// behind, cached or not -- a hit in the page cache is still a call that
// would have waited on a busy volume. A page fault that reads a file
// counts too, with no syscall to name.
#include <stdint.h>

struct syscall_desc;

// Any thread watched at all. One global word: an unwatched machine pays
// one compare per syscall, strace_active()'s cost.
extern volatile int g_iowatch_threads;

// PR_SET_IOWATCH for the CALLING thread: PR_IOWATCH_* (abi/syscall_abi.h).
// 0, or -1 for an unknown mode.
int iowatch_set(int mode);

// The scheduler's, when a slot starts: off, nothing counted.
void iowatch_slot_reset(int slot);

// The dispatcher's, both paths (locked and lock-free): which call is in
// flight, so a hit can name it. `d` may be NULL.
void iowatch_call_begin(uint64_t nr, const struct syscall_desc *d, uint64_t a0);
void iowatch_call_end(void);

static inline int iowatch_any(void) { return __builtin_expect(g_iowatch_threads != 0, 0); }

// mount.c's, at every take of a mount's lock (blocking or tried). Safe
// with interrupts off; takes no lock.
void iowatch_note(const char *mount_point);

#endif
