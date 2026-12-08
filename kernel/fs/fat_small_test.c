// Tests for FAT12 and FAT16 through fat32.c's driver (fat_ops).
//
// Each volume is BUILT HERE, byte by byte as DOS's FORMAT laid it out --
// this kernel does not format FAT12/16 -- on a RAM device of its own, as
// fat32_test.c does. A 1.44 MB floppy's geometry is the FAT12 case, and a
// file of 400 one-sector clusters crosses cluster 341, whose byte and a
// half straddles the FAT's first two sectors. What a broken driver would
// still pass is a short file in the root; so every chain is ALSO decoded
// here from the image's own bytes, independently of the driver, and the
// two FAT copies compared.
#include "ktest.h"
#include "fat32.h"
#include "fs.h"
#include "block.h"
#include "heap.h"
#include "string.h"
#include "kfmt.h"   // k_snprintf
#include "mount.h"  // mount_scratch_begin/end

#define MAX_SECTORS 4400u   // the FAT16 volume's; the floppy uses 2880 of them

static uint8_t *g_img;
static uint32_t g_sectors;

static uint64_t sm_count(const struct block_device *self) { (void)self; return g_sectors; }

static int sm_read(const struct block_device *self, uint64_t lba, int count, void *buf) { (void)self;
    if (!g_img || count <= 0 || lba + (uint64_t)count > g_sectors) return 0;
    k_memcpy(buf, g_img + lba * 512, (uint32_t)count * 512);
    return 1;
}

static int sm_write(const struct block_device *self, uint64_t lba, int count, const void *buf) { (void)self;
    if (!g_img || count <= 0 || lba + (uint64_t)count > g_sectors) return 0;
    k_memcpy(g_img + lba * 512, buf, (uint32_t)count * 512);
    return 1;
}

static int sm_xfer(const struct block_device *self) { (void)self; return 8; }

static const struct block_device SM_DEV = {
    .name = "fatsmall",
    .sector_count = sm_count,
    .read_sectors = sm_read,
    .write_sectors = sm_write,
    .max_sectors_per_xfer = sm_xfer,
};

struct geo {
    uint32_t sectors, spc, root_entries, fatsz;
    uint8_t media;
    int sign;   // the 0xAA55 signature
    int jump;   // an EBh boot jump
};

static const struct geo FLOPPY = { 2880, 1, 224, 9, 0xF0, 1, 1 };    // 1.44 MB: 2847 clusters, FAT12
static const struct geo SMALL16 = { 4400, 1, 512, 17, 0xF8, 1, 1 };  // 4333 clusters, FAT16

static uint32_t root_at(const struct geo *g) { return 1 + 2 * g->fatsz; }
static uint32_t data_at(const struct geo *g) { return root_at(g) + g->root_entries * 32 / 512; }

static void wr16le(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint32_t rd16le(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }

// The image as FORMAT left it: a boot sector, two FATs whose first two
// entries carry the media byte, an empty root, data.
static int build(const struct geo *g, int bits) {
    if (!g_img) g_img = kmalloc(MAX_SECTORS * 512u);
    if (!g_img) return 0;
    g_sectors = g->sectors;
    k_memset(g_img, 0, MAX_SECTORS * 512u);
    uint8_t *b = g_img;
    if (g->jump) { b[0] = 0xEB; b[1] = 0x3C; b[2] = 0x90; }
    k_memcpy(b + 3, "MSDOS5.0", 8);
    wr16le(b + 11, 512);
    b[13] = (uint8_t)g->spc;
    wr16le(b + 14, 1);
    b[16] = 2;
    wr16le(b + 17, g->root_entries);
    wr16le(b + 19, g->sectors);
    b[21] = g->media;
    wr16le(b + 22, g->fatsz);
    wr16le(b + 24, 18);
    wr16le(b + 26, 2);
    b[38] = 0x29;
    k_memcpy(b + 43, "NO NAME    ", 11);
    k_memcpy(b + 54, bits == 12 ? "FAT12   " : "FAT16   ", 8);
    if (g->sign) { b[510] = 0x55; b[511] = 0xAA; }
    for (int f = 0; f < 2; f++) {
        uint8_t *fat = g_img + (1 + f * g->fatsz) * 512;
        fat[0] = g->media; fat[1] = 0xFF; fat[2] = 0xFF;
        if (bits == 16) fat[3] = 0xFF;
    }
    return 1;
}

// The image's own FAT entry, read here without the driver.
static uint32_t raw_fat(const struct geo *g, int bits, uint32_t c) {
    const uint8_t *fat = g_img + 512;
    (void)g;
    if (bits == 16) return rd16le(fat + c * 2);
    uint32_t v = rd16le(fat + c + c / 2);
    return (c & 1) ? v >> 4 : v & 0xFFF;
}

// The root entry named `name11` (11 bytes, space padded), or NULL.
static const uint8_t *raw_root(const struct geo *g, const char *name11) {
    const uint8_t *r = g_img + root_at(g) * 512;
    for (uint32_t i = 0; i < g->root_entries; i++)
        if (!k_memcmp(r + i * 32, name11, 11)) return r + i * 32;
    return 0;
}

// The chain from `first`, counted through the image's FAT: its length, or
// 0 if it leaves the volume, loops or never ends.
static uint32_t raw_chain(const struct geo *g, int bits, uint32_t first) {
    uint32_t clusters = (g->sectors - data_at(g)) / g->spc, eoc = bits == 12 ? 0xFF8 : 0xFFF8;
    uint32_t n = 0, c = first;
    while (c >= 2 && c < clusters + 2) {
        if (++n > clusters) return 0;
        c = raw_fat(g, bits, c);
        if (c >= eoc) return n;
    }
    return 0;
}

static int fats_equal(const struct geo *g) {
    return !k_memcmp(g_img + 512, g_img + (1 + g->fatsz) * 512, g->fatsz * 512);
}

static uint8_t pat(uint32_t i) { return (uint8_t)((i * 7u) ^ (i >> 9)); }

static struct fs_scratch g_sc;
static int g_have;
#define ST g_sc.st

static int mount_it(void) {
    if (!mount_scratch_begin(&fat_ops, &g_sc)) return 0;
    g_have = 1;
    return fat_ops.init(ST, &SM_DEV, 0) == 1;
}

static void unmount_it(void) {
    if (!g_have) return;
    fat_ops.umount(ST, &SM_DEV);
    mount_scratch_end(&g_sc);
    g_have = 0;
}

static int count_cb_n;
static void count_cb(void *ctx, const char *name, uint32_t size, int is_dir) {
    (void)ctx; (void)name; (void)size; (void)is_dir;
    count_cb_n++;
}

// A 400-cluster file written, read back, its chain decoded from the image
// and the FATs mirrored; then remounted and read again.
static void big_file(struct ktest_ctx *ctx, const struct geo *g, int bits) {
    const uint32_t len = 400u * 512u;
    uint8_t *buf = kmalloc(len);
    if (!buf) { unmount_it(); KTEST_SKIP("no 200 KiB buffer"); }
    for (uint32_t i = 0; i < len; i++) buf[i] = pat(i);
    KTEST_ASSERT(fat_ops.write_range(ST, "/BIG.BIN", 0, buf, len));
    k_memset(buf, 0, len);
    KTEST_ASSERT_EQ(fat_ops.read_range(ST, "/BIG.BIN", 0, buf, len), len);
    int same = 1;
    for (uint32_t i = 0; i < len && same; i++) same = buf[i] == pat(i);
    KTEST_ASSERT(same);
    unmount_it();
    const uint8_t *e = raw_root(g, "BIG     BIN");
    KTEST_ASSERT(e != 0);
    KTEST_ASSERT_EQ(rd16le(e + 28) | (rd16le(e + 30) << 16), len);
    KTEST_ASSERT_EQ(raw_chain(g, bits, rd16le(e + 26)), 400u);
    KTEST_ASSERT(fats_equal(g));
    KTEST_ASSERT(mount_it());
    k_memset(buf, 0, len);
    KTEST_ASSERT_EQ(fat_ops.read_range(ST, "/BIG.BIN", 0, buf, len), len);
    for (uint32_t i = 0; i < len && same; i++) same = buf[i] == pat(i);
    kfree(buf);
    KTEST_ASSERT(same);
}

KTEST("fat", "a 1.44 MB FAT12 floppy: probed as FAT12 only, a 400-cluster file across the FAT's sectors") {
    if (!build(&FLOPPY, 12)) KTEST_SKIP("no 2.2 MiB image");
    KTEST_ASSERT(mount_scratch_begin(&fat32_ops, &g_sc));
    int fat32_claims = fat32_ops.probe(g_sc.st, &SM_DEV);
    mount_scratch_end(&g_sc);
    KTEST_ASSERT_EQ(fat32_claims, 0);
    KTEST_ASSERT(mount_it());
    count_cb_n = 0;
    fat_ops.list(ST, "/", count_cb, 0);
    KTEST_ASSERT_EQ(count_cb_n, 0);
    big_file(ctx, &FLOPPY, 12);
    unmount_it();
}

KTEST("fat", "a FAT16 volume: the same file, the chain read from the image") {
    if (!build(&SMALL16, 16)) KTEST_SKIP("no 2.2 MiB image");
    KTEST_ASSERT(mount_it());
    big_file(ctx, &SMALL16, 16);
    unmount_it();
}

KTEST("fat", "FAT12: a long name and a folder in the fixed root, its .. is cluster 0, delete frees") {
    if (!build(&FLOPPY, 12)) KTEST_SKIP("no 2.2 MiB image");
    KTEST_ASSERT(mount_it());
    uint64_t used0 = 0, total = 0, used1 = 0, used2 = 0;
    KTEST_ASSERT(fat_ops.disk_usage(ST, &used0, &total));
    KTEST_ASSERT(fat_ops.mkdir(ST, "/Saved Games"));
    KTEST_ASSERT(fat_ops.write(ST, "/Saved Games/slot one.sav", "level 3", 0));
    char back[16] = { 0 };
    KTEST_ASSERT_EQ(fat_ops.read_range(ST, "/Saved Games/slot one.sav", 0, back, 7), 7u);
    KTEST_ASSERT_EQ(k_strcmp(back, "level 3"), 0);
    count_cb_n = 0;
    fat_ops.list(ST, "/", count_cb, 0);
    KTEST_ASSERT_EQ(count_cb_n, 1);
    KTEST_ASSERT(fat_ops.disk_usage(ST, &used1, 0));
    KTEST_ASSERT(used1 == used0 + 1024);   // the folder's cluster and the file's
    fat_ops.sync(ST);
    const uint8_t *e = raw_root(&FLOPPY, "SAVED_~1   ");
    KTEST_ASSERT(e != 0);
    const uint8_t *dir = g_img + (data_at(&FLOPPY) + rd16le(e + 26) - 2) * 512;
    KTEST_ASSERT(dir[32] == '.' && dir[33] == '.');
    KTEST_ASSERT_EQ(rd16le(dir + 32 + 26), 0u);
    KTEST_ASSERT(fat_ops.del(ST, "/Saved Games/slot one.sav"));
    KTEST_ASSERT(fat_ops.del(ST, "/Saved Games"));
    KTEST_ASSERT(fat_ops.disk_usage(ST, &used2, 0));
    KTEST_ASSERT(used2 == used0);
    struct fs_check_result res;
    KTEST_ASSERT_EQ(fat_ops.check(ST, 0, &res, 0), 1);
    KTEST_ASSERT_EQ(res.double_allocated + res.out_of_range, 0u);
    unmount_it();
}

KTEST("fat", "FAT12 ignores an entry's high cluster word (OS/2's EA handle) and keeps it") {
    if (!build(&FLOPPY, 12)) KTEST_SKIP("no 2.2 MiB image");
    KTEST_ASSERT(mount_it());
    KTEST_ASSERT(fat_ops.write(ST, "/EA.TXT", "kept", 0));
    unmount_it();
    uint8_t *e = (uint8_t *)raw_root(&FLOPPY, "EA      TXT");
    KTEST_ASSERT(e != 0);
    e[20] = 0x01;                                     // what OS/2 or DR-DOS leaves there
    KTEST_ASSERT(mount_it());
    char back[8] = { 0 };
    KTEST_ASSERT_EQ(fat_ops.read_range(ST, "/EA.TXT", 0, back, 4), 4u);
    KTEST_ASSERT_EQ(k_strcmp(back, "kept"), 0);
    KTEST_ASSERT(fat_ops.write(ST, "/EA.TXT", "again", 1));   // an append patches the entry
    unmount_it();
    KTEST_ASSERT_EQ(e[20], 0x01);
}

KTEST("fat", "FAT12's root holds 224 entries and cannot grow: the 225th create is refused") {
    if (!build(&FLOPPY, 12)) KTEST_SKIP("no 2.2 MiB image");
    KTEST_ASSERT(mount_it());
    char name[16];
    int made = 0;
    for (int i = 0; i < 230; i++) {
        k_snprintf(name, sizeof name, "/F%d.TXT", i);
        if (!fat_ops.touch(ST, name)) break;
        made++;
    }
    KTEST_ASSERT_EQ(made, 224);
    count_cb_n = 0;
    fat_ops.list(ST, "/", count_cb, 0);
    KTEST_ASSERT_EQ(count_cb_n, 224);
    KTEST_ASSERT(fat_ops.exists(ST, "/F223.TXT"));
    unmount_it();
}

KTEST("fat", "a floppy with no signature mounts by its jump and media byte; with neither it is refused") {
    struct geo g = FLOPPY;
    g.sign = 0;
    if (!build(&g, 12)) KTEST_SKIP("no 2.2 MiB image");
    KTEST_ASSERT(mount_it());
    unmount_it();
    g.jump = 0;
    build(&g, 12);
    KTEST_ASSERT(mount_scratch_begin(&fat_ops, &g_sc));
    int claimed = fat_ops.probe(g_sc.st, &SM_DEV);
    mount_scratch_end(&g_sc);
    KTEST_ASSERT_EQ(claimed, 0);
}
