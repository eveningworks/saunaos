// A disk image FILE as a block device -- Linux's loop driver, buffered:
// what lets a FAT floppy image (.img/.ima) mount through the ordinary FAT
// driver. kernel/fs/loop.c's top comment has the shape and why.
#ifndef LOOP_H
#define LOOP_H

#include <stddef.h>
#include "block.h"

// Mounts the image at `path` -- a file the caller may read -- at `point`
// with whichever on-disk backend claims it, read-only when `rdonly`. 1 on
// success; 0 with *why saying what refused it.
int loop_mount_image(const char *path, const char *point, int rdonly, const char **why);

// Is `dev` one of this file's devices?
int loop_is(const struct block_device *dev);

// What `dev` (NULL: every loop device) still holds copied to its file NOW, not by loopd's next pass --
// fs_sync()'s and fsync's. 1 when it all landed; `*wrote` (optional) counts the chunks. Holding NO
// filesystem lock, as loop_detach().
int loop_sync(const struct block_device *dev, int *wrote);
// The file `dev` is read from, copied into `out` (the device may go the moment the list's lock is let
// go): 1, or 0 when it is no loop device now.
int loop_file(const struct block_device *dev, char *out, size_t cap);

// After its mount is gone: the last writes copied to the file, then the
// device freed. Call holding NO filesystem lock -- it writes the file.
void loop_detach(const struct block_device *dev);

#endif
