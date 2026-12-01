#ifndef BASE_UPMON_H
#define BASE_UPMON_H
// The monitor ring from ring 3: start it, read its events, and name them
// the way a person reads them -- "Stat", "NAME NOT FOUND", "offset 0,
// 412 B" -- for Process Monitor and `/bin/pmon`. The kernel records raw
// numbers (abi/pmon_abi.h); every name is decided here, once.
#include <stddef.h>
#include <stdint.h>
#include "pmon_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

struct upmon {
    struct pmon_ring_hdr *h;
    size_t bytes;            // the whole object, header page included
    uint64_t pending;        // the record upmon_next() handed out, consumed at the next call
    char ring[32];
};

// Creates a ring of about `kib` KiB (at least two pages) and starts the
// monitor on it for `classes` ((1 << PMON_CLASS_*), PMON_CLASS_ALL). 0, or
// -1 with errno: EBUSY (another monitor runs), EPERM (not an
// administrator), ENOMEM.
int  upmon_start(struct upmon *m, size_t kib, unsigned classes);
int  upmon_classes(struct upmon *m, unsigned classes);
void upmon_stop(struct upmon *m);

// The next event, or NULL when caught up. The record stays valid until the
// next call, which hands its bytes back to the kernel.
const struct pmon_rec *upmon_next(struct upmon *m);
uint64_t upmon_dropped(const struct upmon *m);

// A record's strings (not terminated; `*len` bytes).
const char *upmon_str(const struct pmon_rec *r, int which, size_t *len);

// Names. Each writes a terminated string into `out` and returns it.
const char *upmon_class_name(int cls);   // "File", "Process", ...
const char *upmon_op_name(const struct pmon_rec *r, char *out, size_t cap);
const char *upmon_result(const struct pmon_rec *r, char *out, size_t cap);   // "SUCCESS", "NAME NOT FOUND"
const char *upmon_path(const struct pmon_rec *r, char *out, size_t cap);     // s0, "s0 -> s1" for a rename
const char *upmon_detail(const struct pmon_rec *r, char *out, size_t cap);   // "offset 0, 412 B"
int upmon_failed(const struct pmon_rec *r);   // a result shown as a failure

// A class name back to its number (case-insensitive: "file", "net"), 0 if none.
int upmon_class_lookup(const char *name);

// WHO A PID WAS, kept after it exits -- a monitor names the process of
// every event, and many of them are gone before anyone looks. Learned from
// the ring (a spawn names its child before the child's first call, a fork's
// child is its parent's copy, an exec is the same pid running a new
// program; an exit says it ended) and, for a process that was running
// before the capture, from SYS_PROC_INFO the first time it is asked.
//
// EACH OF THOSE MAKES A NEW ENTRY, a SLOT that never changes: a viewer
// keeps an event's slot from when it arrived (upmon_procs_slot()), so an
// exec or a cycled pid never renames what that pid did before. A pid
// answers with its newest slot.
struct upmon_proc {
    int pid, ppid;             // ppid -1: not known
    int uid;                   // -1: not known
    char *name;                // never NULL: "?" until known; OWNED by the table
    char *program;             // the path it was spawned from, or "" when not seen; OWNED
    uint64_t started_ns;       // the spawn's time (pmon_rec.time_ns); 0 when not seen
    int exited;                // 1 once its exit went by
    int64_t status;            // the exit's status
};
struct upmon_procs {
    struct upmon_proc *p;      // OWNED, grown; a slot is an index here
    size_t n, cap;
    int *map;                  // OWNED: pid -> its newest slot, open addressing
    size_t map_cap;
};
// Learns from one event: a successful spawn, fork or exec, an exit. Anything
// else is ignored. Call it BEFORE taking the event's slot.
void upmon_procs_learn(struct upmon_procs *t, const struct pmon_rec *r);
// `pid`'s newest slot, made (and asked of the kernel) on first sight; -1
// only when memory is out.
int upmon_procs_slot(struct upmon_procs *t, int pid);
// A slot's entry, NULL out of range. Valid until the next call that learns
// or makes a slot (the table grows); the strings stay until upmon_procs_free().
const struct upmon_proc *upmon_procs_at(const struct upmon_procs *t, int slot);
// `pid`'s newest entry; NULL only when memory is out.
const struct upmon_proc *upmon_procs_get(struct upmon_procs *t, int pid);
// Its name, "?" when unknown or memory is out.
const char *upmon_procs_name(struct upmon_procs *t, int pid);
void upmon_procs_free(struct upmon_procs *t);

#ifdef __cplusplus
}
#endif

#endif
