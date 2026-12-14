// fs_boot_env_set() -- see api/fs.h. The kernel's one writer of GRUB's
// environment block, for the kernel shell's `rescue reboot previous`;
// ring 3 writes it through base/ubootmenu.c. Both build the block with
// kernel/lib/grubenv.c.
#include "fs.h"
#include "mount.h"
#include "grubenv.h"
#include "heap.h"
#include "string.h"
#include "klog.h"
#include "kfmt.h"

#define BOOT_ENV "/boot/grub/grubenv"

static const struct mount *boot_mount(void) {
    for (int i = 0; ; i++) {
        const struct mount *m = mount_at(i);
        if (!m) return 0;
        if (m->used && !k_strcmp(m->point, "/boot")) return m;
    }
}

// /BOOT IS READ-ONLY BY DEFAULT (mount.c's mount_boot_auto()): remounted
// read-write for the one write and put back, as base/ubootmenu.c's
// uboot_writable() does from ring 3 -- Linux's shape for an ESP mounted
// `ro` until something needs it.
static int boot_remount(const struct block_device *dev, unsigned flags, const char **why) {
    if (!mount_remove("/boot", why)) return 0;
    if (mount_add(dev, 0, "/boot", flags, 0, why)) return 1;
    mount_add(dev, 0, "/boot", MNT_RDONLY, 0, 0);   // put back what was there
    return 0;
}

int fs_boot_env_set(const char *name, const char *value, const char **why) {
    static const char *dummy;
    if (!why) why = &dummy;
    const struct mount *m = boot_mount();
    if (!m || !m->dev) { *why = "/boot is not mounted"; return 0; }
    const struct block_device *dev = m->dev;
    int was_ro = (m->flags & MNT_RDONLY) != 0;

    char *old = kmalloc(GRUBENV_SIZE + 1), *blk = kmalloc(GRUBENV_SIZE + 1);
    int ok = 0;
    if (!old || !blk) { *why = "out of memory"; goto out; }
    // ROOM FOR ITS NUL, or the exact-size block is refused as too big --
    // and an empty read here would write back a block without toy_mode.
    // A block that is there but did not read whole is REFUSED, never
    // replaced: a fresh one would drop every other variable.
    int exists = fs_exists(BOOT_ENV);
    uint32_t n = exists ? fs_read_into(BOOT_ENV, old, GRUBENV_SIZE + 1) : 0;
    old[n] = 0;
    if (exists && n != GRUBENV_SIZE) { *why = "grubenv could not be read whole"; goto out; }
    if (grubenv_set(blk, exists ? old : 0, name, value) < 0) { *why = "the value does not fit GRUB's block"; goto out; }
    blk[GRUBENV_SIZE] = 0;   // fs_write() takes a string; the block holds no NUL
    if (was_ro && !boot_remount(dev, 0, why)) goto out;
    ok = fs_write(BOOT_ENV, blk, 0) && fs_sync_path(BOOT_ENV);
    if (!ok) *why = "grubenv could not be written";
    const char *back = "";
    if (was_ro && !boot_remount(dev, MNT_RDONLY, &back))
        klog_printf(KLOG_ERR "bootenv: /boot not put back read-only (%s)\n", back);
out:
    kfree(old);
    kfree(blk);
    return ok;
}
