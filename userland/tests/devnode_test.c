// The devices under /dev (kernel/devnodes.h, kernel/fs/devfs.c), through
// the C library a ported program uses -- open(), read(), fopen(), stat(),
// readdir().
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "base/ufileop.h"
#include "base/utest.h"

static unsigned char buf[4096];

static void the_stateless_ones(void) {
    int fd = open("/dev/null", O_RDWR);
    utest_check(fd >= 0, "/dev/null opens read-write");
    utest_check(write(fd, "dropped", 7) == 7, "a write to /dev/null takes every byte");
    utest_check(read(fd, buf, sizeof buf) == 0, "a read of /dev/null is end of file");
    close(fd);

    FILE *f = fopen("/dev/null", "w");
    utest_check(f && fprintf(f, "%d", 42) == 2 && fclose(f) == 0,
          "fopen(\"/dev/null\", \"w\") and fprintf through it");

    fd = open("/dev/zero", O_RDONLY);
    memset(buf, 0xAA, sizeof buf);
    int zeros = fd >= 0 && read(fd, buf, sizeof buf) == (ssize_t)sizeof buf;
    for (size_t i = 0; zeros && i < sizeof buf; i++) if (buf[i]) zeros = 0;
    utest_check(zeros, "/dev/zero reads as zeros, a whole 4 KiB at once");
    close(fd);

    fd = open("/dev/full", O_RDWR);
    memset(buf, 0xAA, 16);
    utest_check(fd >= 0 && read(fd, buf, 16) == 16 && !buf[0] && !buf[15],
                "/dev/full reads as zeros");
    errno = 0;
    utest_check(fd >= 0 && write(fd, "x", 1) == -1 && errno == ENOSPC,
                "a write to /dev/full fails with ENOSPC");
    if (fd >= 0) close(fd);

    // Two reads of 64 bytes the same would be a 2^-512 chance; all zeros
    // (an unfilled buffer) is what a broken read gives.
    static const char *const names[] = { "/dev/urandom", "/dev/random" };
    for (int n = 0; n < 2; n++) {
        unsigned char a[64], b[64];
        memset(a, 0, sizeof a);
        memset(b, 0, sizeof b);
        fd = open(names[n], O_RDONLY);
        int got = fd >= 0 && read(fd, a, sizeof a) == 64 && read(fd, b, sizeof b) == 64;
        int nonzero = 0;
        for (int i = 0; i < 64; i++) if (a[i]) nonzero = 1;
        utest_checkf(got && nonzero && memcmp(a, b, sizeof a) != 0,
                     "%s gives fresh random bytes on every read", names[n]);
        if (fd >= 0) close(fd);
    }

    fd = open("/dev/nonesuch", O_RDONLY);
    utest_check(fd < 0, "a name under /dev that is not a device is not found");
}

// What a script asks before it uses one: [ -c /dev/null ], ls /dev.
static void the_directory(void) {
    struct stat st;
    utest_check(stat("/dev", &st) == 0 && S_ISDIR(st.st_mode), "/dev is a directory");
    utest_check(stat("/dev/null", &st) == 0 && S_ISCHR(st.st_mode) &&
                (st.st_mode & 07777) == 0666,
                "stat(\"/dev/null\") is a character device, 0666");
    utest_check(stat("/dev/console", &st) == 0 && (st.st_mode & 07777) == 0600 && st.st_uid == 0,
                "/dev/console is root's, 0600");
    utest_check(access("/dev/zero", R_OK) == 0, "access(\"/dev/zero\", R_OK)");

    int fd = open("/dev/null", O_WRONLY);
    utest_check(fd >= 0 && fstat(fd, &st) == 0 && S_ISCHR(st.st_mode),
                "an open /dev/null is a character device, not a file");
    if (fd >= 0) close(fd);

    static const char *const want[] = { "null", "zero", "full", "random", "urandom",
                                        "tty", "console", "stdin", "stdout", "stderr" };
    unsigned seen = 0, typed = 1;
    DIR *d = opendir("/dev");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        for (unsigned i = 0; i < sizeof want / sizeof want[0]; i++)
            if (!strcmp(e->d_name, want[i])) seen |= 1u << i;
        if (e->d_type != DT_CHR) typed = 0;
    }
    if (d) closedir(d);
    utest_checkf(seen == (1u << (sizeof want / sizeof want[0])) - 1,
                 "ls /dev lists null, zero, full, random, urandom, tty, console and the "
                 "standard streams (found mask %#x)", seen);
    utest_check(typed, "every entry in /dev is DT_CHR");

    utest_check(unlink("/dev/null") != 0, "/dev/null cannot be deleted");
    utest_check(open("/dev/made-up", O_WRONLY | O_CREAT, 0644) < 0,
                "nothing can be created in /dev");
    errno = 0;
    utest_check(open("/dev/null", O_WRONLY | O_CREAT | O_EXCL, 0644) < 0 && errno == EEXIST,
                "O_CREAT|O_EXCL on /dev/null is EEXIST: it exists");
}

// A folder copy over /dev reads no device: /dev/zero would never end and
// /dev/stdin would wait on this test's input. Each is refused instead.
static void a_copy_of_dev(void) {
    static struct ufileop op;
    int r = ufileop_copy("/dev", "/tmp/devnode_copy", &op, 0);
    struct stat st;
    utest_check(r == UFILEOP_FAILED && stat("/tmp/devnode_copy/zero", &st) != 0,
                "copying /dev ends, copies no device and says it failed");
    ufileop_remove("/tmp/devnode_copy", 1, &op, 0);
}

// /dev/stdin is fd 0's description: what was written into the pipe
// behind it is read through the name, and a read end will not write.
static void the_standard_streams(void) {
    int p[2], saved = dup(0);
    if (saved < 0 || pipe(p) != 0) { utest_check(0, "a pipe to stand in for stdin"); return; }
    dup2(p[0], 0);
    close(p[0]);
    write(p[1], "abc", 3);

    int fd = open("/dev/stdin", O_RDONLY);
    char got[4] = "";
    utest_check(fd >= 0 && read(fd, got, 3) == 3 && !memcmp(got, "abc", 3),
                "/dev/stdin reads what is in fd 0's pipe");
    if (fd >= 0) close(fd);

    errno = 0;
    utest_check(open("/dev/stdin", O_WRONLY) < 0 && errno == EACCES,
                "/dev/stdin over a pipe's read end will not open for writing");

    close(0);
    errno = 0;
    utest_check(open("/dev/stdin", O_RDONLY) < 0 && errno == ENXIO,
                "/dev/stdin with fd 0 closed is ENXIO");

    dup2(saved, 0);
    close(saved);
    close(p[1]);
}

int main(void) {
    utest_begin("devnode_test", "the devices under /dev", 0);
    the_stateless_ones();
    the_directory();
    the_standard_streams();
    a_copy_of_dev();
    return utest_end();
}
