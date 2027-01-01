#ifndef POWER_CUT_TEST_H
#define POWER_CUT_TEST_H

// The power cut after every write of one operation, for a backend that has
// no journal: fat32_test.c and exfat_test.c drive the same cases. What a
// case holds a volume to: a name that is there is on the file's own
// clusters, whole, and stays so once another file has been written.
#include <stdint.h>
#include "fs_ops.h"

struct cut_rig {
    const struct fs_ops *ops;
    void *(*st)(void);                 // the state fresh() mounted
    const struct block_device *dev;
    int (*fresh)(void);                // a new volume, mounted on `dev`
    int (*fill)(int layout);           // folders /one and /two, and names before the ones under test
    int *cut;                          // writes `dev` still takes, the rest lost in silence; -1: no cut
    int *refuse;                       // the write that fails, from 1; 0: none
    uint32_t bytes;                    // a test file's size, over a cluster
    int layouts;                       // fill()'s, 0 up to this
    int stick_too;                     // the backend writes a removable disk in another order
};

// `one_write`: both names are in one directory sector, so no cut may show both.
struct cut_move { const char *from, *to; int dir, one_write; };

// Version `v` of a file written to `path`; and whether `path` holds it: all
// of it (1), there is no such name (0), or it is something else (-1).
int cut_put(const struct cut_rig *rig, const char *path, int v);
int cut_state(const struct cut_rig *rig, const char *path, int v);

// One operation under test: `setup` on a filled volume, then `act` cut after
// 0, 1, 2... writes until it ends first. `whole` looks at what the disk holds
// after the cut (`over`: the operation ended first) and may go on using it.
struct cut_case {
    const char *what;
    int (*setup)(const struct cut_rig *rig, const struct cut_move *m);
    int (*act)(const struct cut_rig *rig, const struct cut_move *m);
    int (*whole)(const struct cut_rig *rig, const struct cut_move *m, int over);
};
int cut_everywhere(const struct cut_rig *rig, const struct cut_case *c, const struct cut_move *m);

// Every one here answers how many cuts left something that is not whole, a set-up that
// failed counted as one.
int cut_renames(const struct cut_rig *rig, const struct cut_move *m, int n);
int cut_replaces(const struct cut_rig *rig, const struct cut_move *m, int n);
int cut_mkdir(const struct cut_rig *rig);
int cut_frees(const struct cut_rig *rig);    // delete, truncate, overwrite
int cut_burst(const struct cut_rig *rig);    // files written one after another, nothing synced between
int cut_deletes(const struct cut_rig *rig);  // files and a folder deleted one after another, the same
int cut_full(const struct cut_rig *rig);     // on a full volume, a file written into what a delete freed
// A burst with each write in turn refused once: what was reported written is
// there after the next sync, whole, and nothing shares its clusters.
int refuse_burst(const struct cut_rig *rig);
// One write REFUSED instead; `*failed` counts the renames that said so.
int refuse_renames(const struct cut_rig *rig, int *failed);

#endif
