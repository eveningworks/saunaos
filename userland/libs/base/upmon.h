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

#ifdef __cplusplus
}
#endif

#endif
