#ifndef KERNEL_FUTEX_H
#define KERNEL_FUTEX_H

#include <stdint.h>

// THE WAKEWORD: one word per process that everything which makes it
// ready bumps, so a process can wait for SEVERAL kinds of thing at once.
//
// The futex beside it waits on ONE word, and a compositor has two
// sources -- its event queue and, once the channel exists, a client's
// messages. There is no poll() here to wait on both, so instead every
// source bumps the SAME word: the kernel when it queues an event, a
// sender when it writes a message. The waiter parks on that word and,
// when it wakes, looks at all of its sources.
//
// This is the self-pipe trick, or eventfd, in futex form -- what an
// event loop without a unified poll turns into. A third source later
// (a signal, a timer) bumps the same word and needs nothing new.

// `pid` has something to look at: bump its wakeword and release anyone
// parked on it. Safe when the process registered none, which is the
// normal case -- only a process that waits this way ever does.
//
// Called from the event-post path, including from interrupt context.
void futex_note_ready(int pid);
// Wake every waiter on the user word at `uaddr` in address space `pml4`,
// SYS_FUTEX_WAKE's from the kernel (a thread's clear_tid at exit).
int futex_wake_addr(uint64_t pml4, uint64_t uaddr);

// Drops the registration for an address space that is going away. The
// word is a user page; a stale physical address here would be a write
// into whatever the allocator handed out next.
void futex_wakeword_release(uint64_t pml4_phys);
// The frame a process's wakeword lives in (0 for none) -- what a fork
// must copy eagerly rather than share, since this file writes to it by
// physical address.
uint64_t futex_wakeword_phys(int pid);

// Watches: a process with a wakeword asks to have it bumped on every
// event of a kind -- a device change (SYS_DEV_WATCH), a settings change
// (SETTING_OP_WATCH). -ENOENT without a wakeword. The subscription ends
// with the wakeword. Callable from any context.
#define FUTEX_WATCH_DEV     0x1
#define FUTEX_WATCH_SETTING 0x2
int futex_watch(int pid, int what, int on);
void futex_note_watchers(int what);

#endif
