#ifndef KERNEL_DEVNODES_H
#define KERNEL_DEVNODES_H

// THE DEVICE TABLE (kernel/core/devnodes.c): every name under /dev, what
// stat() says about it, and how it opens. sys_open() asks it before the
// filesystem, and devfs (kernel/fs/devfs.c) lists it -- so a device is
// ONE ROW, and a name that opens is always a name `ls /dev` shows.

#include <stdint.h>
#include "syscalls.h"   // enum fd_mode

struct fs_stat_info;

// Opens past a sandbox's unveil list: it reveals nothing and reaches
// nothing the process did not already hold (/dev/null, /dev/tty,
// /dev/stdin). OpenBSD's pledge_namei() lets the first two past.
#define DEVNODE_UNVEILED 0x1

struct devnode {
    const char *name;        // under /dev
    uint16_t mode;           // permission bits; every device is root's
    unsigned flags;          // DEVNODE_*
    int (*present)(void);    // NULL: always there
    // A DESCRIPTION for an open in `mode` (its index, holding one
    // reference), or -errno. `pml4` is the opener's.
    int (*open)(const struct devnode *d, uint64_t pml4, enum fd_mode mode);
    const struct fd_ops *ops;   // the kind a plain device opens as
    int arg;                    // a VT's number, a standard stream's fd
    // The description was made but no descriptor could hold it: called
    // before it is released (the watchdog's, which would keep counting).
    void (*unopened)(void);
};

// The device `path` (absolute, resolved) names, if it is there now.
const struct devnode *devnode_find(const char *path);
// The i-th row whether or not it is present, NULL past the end.
const struct devnode *devnode_at(int i);
int devnode_present(const struct devnode *d);

// What stat() reports for it: a character device, root's, `d->mode`,
// inode `i + 2` (devfs's root is 1). Times are the caller's to fill.
void devnode_stat(const struct devnode *d, struct fs_stat_info *out);

// Opens `d` for the current process: a descriptor, or -errno. The
// caller has asked the sandbox and the permission bits already.
int devnode_open(const struct devnode *d, uint64_t pml4, enum fd_mode mode);

#endif
