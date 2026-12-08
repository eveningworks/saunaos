// devfs -- kernel/devfs.h has the contract. One directory, the device
// table's present rows as its files, nothing to write: the VFS refuses
// every change on a read-only mount before it reaches a backend, and the
// refusals below only fill the slots it requires.
#include "devfs.h"
#include "devnodes.h"
#include "fs_ops.h"
#include "mount.h"
#include "ktime.h"
#include "klog.h"
#include "kfmt.h"
#include "string.h"

static uint64_t g_mounted;   // the epoch every device reports as its times

static int is_root(const char *p) { return p[0] == '/' && !p[1]; }

// The present device `p` ("/null") names, or NULL.
static const struct devnode *node(const char *p) {
    if (p[0] != '/') return 0;
    const struct devnode *d;
    for (int i = 0; (d = devnode_at(i)); i++)
        if (!k_strcmp(p + 1, d->name)) return devnode_present(d) ? d : 0;
    return 0;
}

static int dv_exists(void *st, const char *p) { (void)st; return is_root(p) || node(p); }
static int dv_is_dir(void *st, const char *p) { (void)st; return is_root(p); }

static void dv_list(void *st, const char *dir, fs_list_cb cb, void *ctx) {
    (void)st;
    if (!is_root(dir)) return;
    const struct devnode *d;
    for (int i = 0; (d = devnode_at(i)); i++)
        if (devnode_present(d)) cb(ctx, d->name, 0, 0);
}

static int dv_stat(void *st, const char *p, struct fs_stat_info *out) {
    (void)st;
    const struct devnode *d = node(p);
    if (d) {
        devnode_stat(d, out);
    } else if (is_root(p)) {
        k_memset(out, 0, sizeof *out);
        out->ino = 1;
        out->mode = 0755;
        out->nlink = 1;
        out->is_dir = 1;
    } else {
        return 0;
    }
    out->created = out->modified = g_mounted;
    return 1;
}

static uint64_t dv_size(void *st, const char *p) { (void)st; (void)p; return 0; }

static int dv_disk_usage(void *st, uint64_t *used, uint64_t *total) {
    (void)st;
    if (used) *used = 0;
    if (total) *total = 0;
    return 1;
}

static int refuse_dev(void *st, const struct block_device *dev) { (void)st; (void)dev; return -1; }
static int refuse_init(void *st, const struct block_device *dev, uint64_t size) { (void)st; (void)dev; (void)size; return -1; }
static int refuse_path(void *st, const char *p) { (void)st; (void)p; return 0; }
static int refuse_write(void *st, const char *p, const char *d, int a) { (void)st; (void)p; (void)d; (void)a; return 0; }
static uint32_t no_read(void *st, const char *p, uint64_t o, void *b, uint32_t l) { (void)st; (void)p; (void)o; (void)b; (void)l; return 0; }
static int refuse_write_range(void *st, const char *p, uint64_t o, const void *b, uint32_t l) { (void)st; (void)p; (void)o; (void)b; (void)l; return 0; }
static void *refuse_write_begin(void *st, const char *p, uint64_t o, const void *b, uint32_t l) { (void)st; (void)p; (void)o; (void)b; (void)l; return 0; }
static int refuse_write_step(void *st, void *h) { (void)st; (void)h; return FS_STEP_FAILED; }
static void *no_read_begin(void *st, const char *p, uint64_t o, void *b, uint32_t l) { (void)st; (void)p; (void)o; (void)b; (void)l; return 0; }
static int no_read_step(void *st, void *h, uint32_t *total) { (void)st; (void)h; if (total) *total = 0; return FS_STEP_FAILED; }
static int refuse_rename(void *st, const char *a, const char *b) { (void)st; (void)a; (void)b; return 0; }
static int refuse_truncate(void *st, const char *p, uint64_t s) { (void)st; (void)p; (void)s; return 0; }

static const struct fs_ops devfs_ops = {
    .name = "devfs",
    .caps = FS_CAP_DEVICES,
    .attrs_local = 1,   // nothing changes a device's mode or owner
    .max_mounts = 1,
    .probe = refuse_dev,
    .wipe = refuse_dev,
    .format = refuse_dev,
    .init = refuse_init,
    .touch = refuse_path,
    .create_excl = refuse_path,
    .write = refuse_write,
    .mkdir = refuse_path,
    .del = refuse_path,
    .size = dv_size,
    .read_range = no_read,
    .write_range = refuse_write_range,
    .write_range_begin = refuse_write_begin,
    .write_range_step = refuse_write_step,
    .read_range_begin = no_read_begin,
    .read_range_step = no_read_step,
    .rename = refuse_rename,
    .truncate = refuse_truncate,
    .is_dir = dv_is_dir,
    .exists = dv_exists,
    .list = dv_list,
    .stat = dv_stat,
    .disk_usage = dv_disk_usage,
};

void devfs_mount(void) {
    const char *why;
    g_mounted = ktime_now_sec();
    if (!mount_add_nodev(&devfs_ops, 0, "/dev", MNT_RDONLY, 0, &why))
        klog_printf(KLOG_WARN "devfs: not mounted at /dev (%s) -- devices still open, but ls /dev is empty\n", why);
}
