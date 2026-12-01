#ifndef KERNEL_PMON_H
#define KERNEL_PMON_H
// THE MONITOR RING -- every process's file, process, settings, network and
// IPC calls, written into one monitor's shm ring (abi/pmon_abi.h,
// docs/design/procmon-design.md). Process Monitor's source: Procmon's
// driver in shape, at the syscall boundary rather than below it.
//
// **WHILE A MONITOR RUNS, NO CALL TAKES THE LOCK-FREE PATH**
// (syscall_try_lockless() declines, as it does under strace): the hooks
// below run in syscall_dispatch() alone, under the kernel lock, so a
// descriptor's name can be read and a note buffer allocated. Disarmed,
// each call pays pmon_any()'s one load.
#include <stdint.h>

struct syscall_desc;
struct syscall_ctx;

extern volatile int g_pmon_armed;

static inline int pmon_any(void) { return __builtin_expect(g_pmon_armed != 0, 0); }

// The dispatcher's, around the handler. `parked`: it slept before returning.
void pmon_call_begin(uint64_t nr, const struct syscall_desc *d, const struct syscall_ctx *c);
void pmon_call_end(uint64_t nr, const struct syscall_ctx *c, int parked);

// resolve_user_path()'s: the absolute path the call in flight named. The
// first is s0, a second (rename's target) s1.
void pmon_note_path(const char *path);
// sys_mmap()'s: an executable mapping of a FILE -- an image load.
void pmon_note_image(int fd, uint64_t length);

// Both exit paths' -- a process's own exit and a kill from outside --
// once per process as its teardown begins: an exit event, and the monitor
// let go if this process held it.
void pmon_process_exit(int tgid, int tid, int code);

// The scheduler's, when a slot starts: nothing in flight, the buffer freed.
void pmon_slot_reset(int slot);

// For the KTESTs: start on an shm object as if `owner` (a pid that is not
// the caller) had asked, write a raw event, stop.
int  pmon_test_start(int shm_idx, int owner, unsigned classes);
void pmon_test_event(uint8_t cls, uint16_t op, int64_t result, const char *s0, const char *s1);
void pmon_test_stop(void);

#endif
