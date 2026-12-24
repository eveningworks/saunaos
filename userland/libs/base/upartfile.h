#ifndef ULIB_UPARTFILE_H
#define ULIB_UPARTFILE_H

// A FILE BEING UNPACKED, base/utar.c's and base/uzip.c's: whole under its
// name in the end, or not there. One that REPLACES a file is written
// beside it as "<name>.part" -- or .part2, .part3: never over a file that
// is there, which may be anyone's download -- and renamed over it, so a
// failure leaves the old one. A new one is written under its own name, two disk transactions
// fewer, and a failure removes it. With its mode less the umask, and its
// date.

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Opens a new file beside `path` under a name nobody has, to be written
// and renamed over it: its descriptor and *name (heap), or -1 with errno.
int upartfile_scratch(const char *path, char **name);

struct upartfile {
    int fd;                  // write here
    char *path;              // where it is being written: heap
    const char *final;       // the caller's, alive until done or dropped
    int64_t mtime;
    int renames;
};

// 0, or -1 with errno. `mode` 0 is 0644. `careful`: beside it even when
// nothing is there, for a caller whose reader may come before it is whole.
int upartfile_open(struct upartfile *f, const char *path, unsigned mode, int64_t mtime, int careful);
// In place under its name: 0; or -1 with errno, and nothing left of it.
// `sync`: on the disk first.
int upartfile_done(struct upartfile *f, int sync);
// Gives up. Safe after either, and on a zeroed one never opened.
void upartfile_drop(struct upartfile *f);

#ifdef __cplusplus
}
#endif

#endif
