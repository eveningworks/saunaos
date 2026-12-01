#ifndef DIRATTR_H
#define DIRATTR_H

#include <stdint.h>
#include "fs.h"   // struct fs_stat_info

// THE DIRECTORY-ATTRIBUTE CACHE: a folder's owner, group and mode by
// path, read with no lock, so a permission check's walk up a path
// (kernel/fs/fsperm.c) takes no mount's lock for a folder it has seen --
// Linux's RCU path walk over the dentry cache, scaled down to the one
// question a walk asks. Directories only: a file's attributes are always
// asked of its backend.
//
// **AN ENTRY IS GOOD ONLY WHILE THREE COUNTERS ARE WHERE ITS FILL READ
// THEM, BEFORE IT ASKED THE BACKEND**: the global one (dirattr_forget_all:
// chmod, chown, rename, the end of exclusion), its path's bucket
// (dirattr_forget: a delete) and the mount epoch (a mount or unmount).
// Read before the ask, so a change that lands while the fill waits on
// the disk leaves the entry stale on arrival. A NEW WAY TO CHANGE A
// FOLDER'S MODE, OWNER OR PATH MUST CALL ONE OF THE TWO, after it lands.
//
// KEYED BY THE WHOLE PATH, never by its hash alone: FNV is not collision
// resistant, and a folder named to collide with `/home/alice` would
// answer its permission check.

struct dirattr_stamp {
    uint32_t gen, epoch;
    uint64_t bucket;
};

// The counters `path` is good against, read before asking the backend.
void dirattr_stamp(const char *path, struct dirattr_stamp *s);

// 1 and the owner half of *out (mode, uid, gid, is_dir; the rest 0) for
// a folder cached at `path`, else 0. Takes no lock and never sleeps.
int dirattr_get(const char *path, struct fs_stat_info *out);

// Caches folder `st` at `path` as of `s`. Not a folder, a path too long
// to keep inline, or a slot being written by someone else: nothing.
void dirattr_put(const char *path, const struct fs_stat_info *st, const struct dirattr_stamp *s);

// Every entry stale / `path`'s entry stale (its bucket's, so a few
// others' too). Call AFTER the change has landed.
void dirattr_forget_all(void);
void dirattr_forget(const char *path);

struct dirattr_counts { uint64_t hits, misses, fills, too_long; };
void dirattr_counts(struct dirattr_counts *out);

// fs_attrs() (api/fs.h) for a permission check: a cached folder from the
// cache, anything else from the backend under its mount's lock, filling
// the cache when it answers a folder on a backend whose attributes only
// this kernel changes (fs_ops.attrs_local). A HIT FILLS ONLY THE OWNER
// HALF -- mode, uid, gid, is_dir -- so it is no stat(). In vfs.c.
int fs_perm_attrs(const char *path, struct fs_stat_info *out);

#endif
