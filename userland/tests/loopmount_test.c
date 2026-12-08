// A FAT12 floppy image mounted through the kernel's loop device
// (kernel/fs/loop.c) and FAT driver (fat_ops): built here as DOS's FORMAT
// laid it out, mounted, written, unmounted -- and the FILE then read by
// base/ufatimg.h, a second FAT reader that shares no code with the
// kernel's. The kernel's own KTESTs (kernel/fs/fat_small_test.c) drive the
// driver on a RAM device; this is the path a program takes.
//
// WHAT A BROKEN VERSION WOULD STILL PASS: a mount that reads back what it
// wrote from its own memory passes every check made while mounted, so
// the bytes are judged only after the unmount, from the file. A file of
// 300 KiB crosses FAT12's first sector boundary (cluster 341).
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include "rt/sys.h"
#include "mount_abi.h"
#include "query_abi.h"
#include "base/ufatimg.h"
#include "base/utest.h"

#define IMG "/tmp/loopmount_test.img"
#define PT "/tmp/loopmount_test"
#define IMG_BYTES (2880u * 512u)
#define BIG (300u * 1024u)

static void w16le(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static int make_floppy(void) {
    uint8_t *img = calloc(1, IMG_BYTES);
    if (!img) return 0;
    img[0] = 0xEB; img[1] = 0x3C; img[2] = 0x90;
    memcpy(img + 3, "MSDOS5.0", 8);
    w16le(img + 11, 512);
    img[13] = 1;
    w16le(img + 14, 1);
    img[16] = 2;
    w16le(img + 17, 224);
    w16le(img + 19, 2880);
    img[21] = 0xF0;
    w16le(img + 22, 9);
    img[38] = 0x29;
    memcpy(img + 43, "LOOPTEST   FAT12   ", 19);
    img[510] = 0x55; img[511] = 0xAA;
    for (int f = 0; f < 2; f++) {
        uint8_t *fat = img + (1 + f * 9) * 512;
        fat[0] = 0xF0; fat[1] = 0xFF; fat[2] = 0xFF;
    }
    int fd = open(IMG, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int ok = fd >= 0 && write(fd, img, IMG_BYTES) == (ssize_t)IMG_BYTES;
    if (fd >= 0) close(fd);
    free(img);
    return ok;
}

static int mount_it(int rdonly) {
    struct mount_request req;
    memset(&req, 0, sizeof req);
    req.point = PT;
    if (rdonly) req.flags |= SYS_MNT_RDONLY;
    return sys_mount_image(&req, IMG);
}

static uint8_t pat(uint32_t i) { return (uint8_t)(i * 13u + (i >> 10)); }

static int write_file(const char *path, const void *buf, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return 0;
    int ok = write(fd, buf, n) == (ssize_t)n;
    return close(fd) == 0 && ok;
}

// The mount's line in the kernel's table: its backend and read-only flag.
static int listed(char *fs, size_t cap, int *ro) {
    struct query_fsinfo q;
    for (int i = 0; sys_query_record(QUERY_FSINFO, i, &q, sizeof q) > 0; i++) {
        if (!(q.flags & QUERY_FS_MOUNTED) || strcmp(q.point, PT)) continue;
        snprintf(fs, cap, "%s", q.name);
        *ro = (q.flags & QUERY_FS_RDONLY) != 0;
        return (q.flags & QUERY_FS_IMAGE) != 0;
    }
    return 0;
}

struct sink { uint8_t *buf; size_t n, cap; };

static int sink(void *ctx, const uint8_t *data, size_t n) {
    struct sink *s = ctx;
    if (s->n + n > s->cap) return 1;
    memcpy(s->buf + s->n, data, n);
    s->n += n;
    return 0;
}

int main(void) {
    utest_begin("loopmount_test", "a FAT12 floppy image through the loop device", 0);
    unlink(IMG);
    rmdir(PT);
    utest_check(make_floppy(), "the floppy image is written");
    utest_check(ufatimg_is_image(IMG) == 1, "ufatimg_is_image() knows it");
    utest_check(mkdir(PT, 0755) == 0, "the mount point is made");
    utest_check(mount_it(0) == 0, "it mounts");
    char fs[32] = "";
    int ro = -1;
    utest_check(listed(fs, sizeof fs, &ro) && !strcmp(fs, "fat") && ro == 0, "listed as a writable fat image");
    utest_check(mount_it(0) < 0 && errno == EBUSY, "a second mount of the image is refused (EBUSY)");

    uint8_t *big = malloc(BIG), *back = malloc(BIG);
    if (!big || !back) return utest_end();
    for (uint32_t i = 0; i < BIG; i++) big[i] = pat(i);
    utest_check(write_file(PT "/BIG.BIN", big, BIG), "a 300 KiB file is written");
    utest_check(mkdir(PT "/Saved Games", 0755) == 0, "a folder with a long name is made");
    utest_check(write_file(PT "/Saved Games/SLOT1.SAV", "level 3", 7), "a file in it is written");
    utest_check(sys_umount(PT) == 0, "it unmounts");

    // The FILE, read by ufatimg -- not the kernel's driver.
    int fd = open(IMG, O_RDONLY);
    uint8_t *img = malloc(IMG_BYTES);
    size_t have = 0;
    for (ssize_t r = 1; fd >= 0 && img && have < IMG_BYTES && r > 0; have += r > 0 ? (size_t)r : 0)
        r = read(fd, img + have, IMG_BYTES - have);   // a read may come back short
    int got = have == IMG_BYTES;
    if (fd >= 0) close(fd);
    utest_check(got, "the image file is read back");
    struct ufatimg v;
    struct ufatimg_ent e, dir;
    int opened = got && ufatimg_open(&v, img, IMG_BYTES) == 0;
    utest_check(opened && !v.fat16, "ufatimg opens it as FAT12");
    struct sink s = { back, 0, BIG };
    utest_check(opened && ufatimg_find(&v, 0, "BIG.BIN", &e) == 0 && e.size == BIG &&
                ufatimg_read(&v, &e, sink, &s) == 0 && s.n == BIG && !memcmp(back, big, BIG),
                "BIG.BIN in the file holds every byte written");
    char sav[8] = "";
    struct sink s2 = { (uint8_t *)sav, 0, sizeof sav };
    utest_check(opened && ufatimg_find(&v, 0, "SAVED_~1", &dir) == 0 && (dir.attr & UFATIMG_DIR) &&
                ufatimg_find(&v, dir.cluster, "SLOT1.SAV", &e) == 0 && ufatimg_read(&v, &e, sink, &s2) == 0 &&
                s2.n == 7 && !memcmp(sav, "level 3", 7),
                "the folder's file is in the file, under the folder's short name");

    // Read-only: the same files, and a write refused.
    utest_check(mount_it(1) == 0, "it mounts read-only");
    utest_check(listed(fs, sizeof fs, &ro) && ro == 1, "listed read-only");
    int wfd = open(PT "/NEW.TXT", O_WRONLY | O_CREAT, 0644);
    utest_check(wfd < 0, "a create on the read-only mount is refused");
    if (wfd >= 0) close(wfd);
    utest_check(sys_umount(PT) == 0, "it unmounts again");

    free(img);
    free(big);
    free(back);
    rmdir(PT);
    unlink(IMG);
    return utest_end();
}
