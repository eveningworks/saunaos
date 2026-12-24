// base/uzip.h in ring 3: one member of a .zip out to a file, and into memory.
//
// THE ARCHIVE IS PYTHON'S zipfile, not ours (generated once and pasted
// below), so a reader agreeing with its own writer proves nothing here:
// one stored member, one deflated, and an archive comment so the end
// record is not simply the last 22 bytes. Then the refusals: a byte of
// deflated data flipped must fail the CRC and leave no file, and a
// member that is not there is -ENOENT.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "base/uzip.h"
#include "base/utest.h"

static const unsigned char ZIP[] = {
    0x50, 0x4b, 0x03, 0x04, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x60, 0x44, 0x5d, 0x22, 0x7f,
    0xb6, 0xd5, 0x10, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x68, 0x65,
    0x6c, 0x6c, 0x6f, 0x2e, 0x74, 0x78, 0x74, 0x48, 0x65, 0x6c, 0x6c, 0x6f, 0x2c, 0x20, 0x53, 0x61,
    0x75, 0x6e, 0x61, 0x4f, 0x53, 0x21, 0x0a, 0x50, 0x4b, 0x03, 0x04, 0x14, 0x00, 0x00, 0x00, 0x08,
    0x00, 0x00, 0x60, 0x44, 0x5d, 0xdc, 0x7b, 0xeb, 0xfe, 0x4b, 0x00, 0x00, 0x00, 0x10, 0x07, 0x00,
    0x00, 0x0d, 0x00, 0x00, 0x00, 0x64, 0x69, 0x72, 0x2f, 0x6c, 0x6f, 0x72, 0x65, 0x6d, 0x2e, 0x74,
    0x78, 0x74, 0x0b, 0xc9, 0x48, 0x55, 0x28, 0x2c, 0xcd, 0x4c, 0xce, 0x56, 0x48, 0x2a, 0xca, 0x2f,
    0xcf, 0x53, 0x48, 0xcb, 0xaf, 0x50, 0xc8, 0x2a, 0xcd, 0x2d, 0x28, 0x56, 0xc8, 0x2f, 0x4b, 0x2d,
    0x52, 0x28, 0xc9, 0x48, 0x55, 0xc8, 0x49, 0xac, 0xaa, 0x54, 0x48, 0xc9, 0x4f, 0xd7, 0x53, 0x08,
    0x19, 0x55, 0x3c, 0x1a, 0x1a, 0xa3, 0x69, 0x63, 0x34, 0xa7, 0x8c, 0x16, 0x05, 0xa3, 0x05, 0xa3,
    0xc2, 0xb0, 0xaa, 0x26, 0x82, 0x13, 0x4b, 0xf3, 0x12, 0xfd, 0x83, 0xb9, 0x00, 0x50, 0x4b, 0x01,
    0x02, 0x14, 0x03, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x60, 0x44, 0x5d, 0x22, 0x7f, 0xb6,
    0xd5, 0x10, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x01, 0x00, 0x00, 0x00, 0x00, 0x68, 0x65, 0x6c, 0x6c, 0x6f,
    0x2e, 0x74, 0x78, 0x74, 0x50, 0x4b, 0x01, 0x02, 0x14, 0x03, 0x14, 0x00, 0x00, 0x00, 0x08, 0x00,
    0x00, 0x60, 0x44, 0x5d, 0xdc, 0x7b, 0xeb, 0xfe, 0x4b, 0x00, 0x00, 0x00, 0x10, 0x07, 0x00, 0x00,
    0x0d, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x01, 0x37, 0x00,
    0x00, 0x00, 0x64, 0x69, 0x72, 0x2f, 0x6c, 0x6f, 0x72, 0x65, 0x6d, 0x2e, 0x74, 0x78, 0x74, 0x50,
    0x4b, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00, 0x72, 0x00, 0x00, 0x00, 0xad,
    0x00, 0x00, 0x00, 0x35, 0x00, 0x61, 0x20, 0x63, 0x6f, 0x6d, 0x6d, 0x65, 0x6e, 0x74, 0x2c, 0x20,
    0x73, 0x6f, 0x20, 0x74, 0x68, 0x65, 0x20, 0x65, 0x6e, 0x64, 0x20, 0x72, 0x65, 0x63, 0x6f, 0x72,
    0x64, 0x20, 0x69, 0x73, 0x20, 0x6e, 0x6f, 0x74, 0x20, 0x74, 0x68, 0x65, 0x20, 0x6c, 0x61, 0x73,
    0x74, 0x20, 0x32, 0x32, 0x20, 0x62, 0x79, 0x74, 0x65, 0x73,
};
#define LOREM_DATA_AT 98   // the deflated member's first data byte

static int write_file(const char *path, const unsigned char *b, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return -1;
    int ok = write(fd, b, n) == (long)n;
    close(fd);
    return ok ? 0 : -1;
}

static long read_file(const char *path, char *buf, size_t cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    long n = read(fd, buf, cap);
    close(fd);
    return n;
}

static int listed, list_ok = 1;
static int list_one(void *ctx, const struct uzip_entry *e) {
    (void)ctx;
    // Python's zipfile gives a member 0600 when nothing says otherwise.
    if (listed == 0) list_ok &= !strcmp(e->name, "hello.txt") && e->size == 16 && e->packed == 16 && e->mode == 0600;
    if (listed == 1) list_ok &= !strcmp(e->name, "dir/lorem.txt") && e->size == 1808 && e->packed == 75;
    listed++;
    return 0;
}

static int progress_calls;
static int count(void *ctx, unsigned long done, unsigned long total) {
    (void)ctx; (void)done; (void)total;
    progress_calls++;
    return 0;
}
static int stop_now(void *ctx, unsigned long done, unsigned long total) {
    (void)ctx; (void)done; (void)total;
    return 1;
}

int main(void) {
    utest_begin("uzip_test", "one zip member out to a file", 0);
    static char buf[4096], err[160];
    const char *zip = "/var/tmp/uzip_test.zip", *out = "/var/tmp/uzip_test.out";
    mkdir("/var", 0755);
    mkdir("/var/tmp", 0755);
    utest_check(write_file(zip, ZIP, sizeof ZIP) == 0, "the archive was written");

    int rc = uzip_extract(zip, "hello.txt", out, 0, 0, err, sizeof err);
    long n = read_file(out, buf, sizeof buf);
    utest_check_detail(rc == 0 && n == 16 && !memcmp(buf, "Hello, SaunaOS!\n", 16),
                       "a STORED member comes out byte for byte", err);

    progress_calls = 0;
    rc = uzip_extract(zip, "dir/lorem.txt", out, count, 0, err, sizeof err);
    n = read_file(out, buf, sizeof buf);
    int lorem_ok = n == 1808 && !memcmp(buf, "The quick brown fox", 19) &&
                   !memcmp(buf + 1800, "SaunaOS\n", 8);
    utest_check_detail(rc == 0 && lorem_ok, "a DEFLATED member inflates to its 1808 bytes", err);
    utest_check(progress_calls > 0, "...and progress is reported");

    // THE LISTING: both members, in the directory's order, with the sizes
    // Python's writer recorded -- including the deflated one's packed size.
    listed = 0;
    rc = uzip_list(zip, list_one, 0, err, sizeof err);
    utest_checkf(rc == 0 && listed == 2 && list_ok,
                 "the listing names both members with their sizes (%d listed)", listed);

    // INTO MEMORY: the same two members, and a cap below the size refused.
    unsigned char *mem = 0;
    size_t mlen = 0;
    rc = uzip_read(zip, "dir/lorem.txt", 1 << 20, &mem, &mlen, err, sizeof err);
    utest_check_detail(rc == 0 && mlen == 1808 && mem && !memcmp(mem, buf, 1808),
                       "uzip_read inflates the DEFLATED member into memory, the same bytes", err);
    free(mem);
    rc = uzip_read(zip, "hello.txt", 1 << 20, &mem, &mlen, err, sizeof err);
    utest_check_detail(rc == 0 && mlen == 16 && mem && !memcmp(mem, "Hello, SaunaOS!\n", 16),
                       "...and the STORED one", err);
    free(mem);
    rc = uzip_read(zip, "dir/lorem.txt", 1000, &mem, &mlen, err, sizeof err);
    utest_check_detail(rc == -E2BIG && !mem, "a member bigger than the cap is -E2BIG, nothing kept", err);

    rc = uzip_extract(zip, "nope.txt", out, 0, 0, err, sizeof err);
    utest_check_detail(rc == -ENOENT, "a member that is not there is -ENOENT", err);

    unlink(out);
    rc = uzip_extract(zip, "dir/lorem.txt", out, stop_now, 0, err, sizeof err);
    utest_check(rc == -EINTR && access(out, F_OK) != 0, "a stopped extract is -EINTR and leaves nothing");

    // A flipped byte inside the deflate stream: a wrong CRC, or a stream
    // that no longer decodes -- -EINVAL either way, and no file.
    static unsigned char bad[sizeof ZIP];
    memcpy(bad, ZIP, sizeof ZIP);
    bad[LOREM_DATA_AT + 30] ^= 0x10;
    write_file(zip, bad, sizeof bad);
    rc = uzip_extract(zip, "dir/lorem.txt", out, 0, 0, err, sizeof err);
    utest_check_detail(rc == -EINVAL && access(out, F_OK) != 0,
                       "a damaged member is refused and leaves no file", err);
    rc = uzip_read(zip, "dir/lorem.txt", 1 << 20, &mem, &mlen, err, sizeof err);
    utest_check_detail(rc == -EINVAL && !mem, "...and uzip_read refuses it too", err);

    write_file(zip, ZIP, 20);   // not an archive at all
    rc = uzip_extract(zip, "hello.txt", out, 0, 0, err, sizeof err);
    utest_check_detail(rc == -EINVAL, "a file with no end record is refused", err);

    unlink(zip);
    return utest_end();
}
