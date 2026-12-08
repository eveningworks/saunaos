#ifndef KERNEL_FSDEPS_H
#define KERNEL_FSDEPS_H

// EVERY PATH THIS BOOT NAMED, each once -- the observed inputs the GUI
// suite's cache keys a test on (tools/lib/fsdeps_cache.py), BuildXL's
// and tup's shape. Off unless the kernel command line has `fsdeps=1`;
// then every path a syscall resolves (found or not: a missing file is
// an input too), and every program and interpreter the kernel loads
// itself, is added from boot on, and `/dev/fsdeps` reads the list back.
//
// The list is what a cache may TRUST, so anything that could not be
// recorded -- no memory, a path with a newline in it -- adds the line
// `!incomplete`, and the reader refuses the whole list.

#include "devnodes.h"
#include "spinlock.h"

// One list. All-zero is empty; the boot's is fsdeps.c's own, and a KTEST
// makes its own to drive the set without `fsdeps=1`.
struct fsdeps {
    struct spinlock lock;
    char *text;             // "path\n" lines, in the order first seen
    uint64_t len, text_cap;
    uint32_t *set;          // offset + 1 into text; 0 = empty slot
    uint32_t set_cap;       // a power of two
    uint32_t count;         // paths in the set
    int incomplete;         // "!incomplete" is in the text
};
void fsdeps_set_note(struct fsdeps *d, const char *path);
// Up to `want` bytes of the text from `pos` into `out`: how many.
uint64_t fsdeps_set_copy(struct fsdeps *d, uint64_t pos, char *out, uint64_t want);
void fsdeps_set_free(struct fsdeps *d);

// Adds `path` (absolute, NUL-terminated). A no-op when off. Any context a
// path is resolved in; it allocates only with its own lock dropped.
void fsdeps_note(const char *path);

// Whether `fsdeps=1` was given: /dev/fsdeps exists only then.
int fsdeps_on(void);

// /dev/fsdeps: one path a line, in the order first seen; read from the
// description's own position. Opened by devnodes.c's table.
int fsdeps_open(const struct devnode *d, uint64_t pml4, enum fd_mode mode);

#endif
