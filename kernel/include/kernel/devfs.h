#ifndef KERNEL_DEVFS_H
#define KERNEL_DEVFS_H

// devfs (kernel/fs/devfs.c): the device table (kernel/devnodes.h) as a
// read-only directory at /dev, FreeBSD's devfs in the small -- a listing
// and a stat for every device present, no nodes on any disk, no mknod.
// Opening a device does not come through here: sys_open() asks the
// table before the filesystem, so a device opens even with nothing
// mounted at /dev.

// Mounts it over /dev; logs and does nothing when it cannot (no /dev on
// a read-only root). Called after every mount of the root.
void devfs_mount(void);

#endif
