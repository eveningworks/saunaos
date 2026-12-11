// See base/ufile.h.
#include "base/ufile.h"
#include "rt/sys.h"
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/stat.h>   // fchmod

enum ufile_result ufile_slurp(const char *path, size_t cap,
                              uint8_t **out, size_t *out_len) {
    *out = NULL;
    if (out_len) *out_len = 0;

    struct sys_stat st;
    if (sys_stat(path, &st) < 0) return UFILE_NOENT;
    if (st.size == 0) return UFILE_EMPTY;
    if (cap && st.size > (uint64_t)cap) return UFILE_TOO_BIG;

    size_t len = (size_t)st.size;
    uint8_t *buf = (uint8_t *)malloc(len);
    if (!buf) return UFILE_NOMEM;

    int fd = sys_open(path, 0);
    if (fd < 0) { free(buf); return UFILE_OPEN; }

    // A LOOP, because sys_read() is allowed to return short. This is the
    // line the three hand-written copies existed to get right.
    size_t got = 0;
    while (got < len) {
        int64_t n = sys_read(fd, buf + got, len - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    sys_close(fd);

    if (got != len) { free(buf); return UFILE_SHORT; }
    *out = buf;
    if (out_len) *out_len = len;
    return UFILE_OK;
}

enum ufile_result ufile_read_into(const char *path, void *buf, size_t cap,
                                  size_t *out_len) {
    if (out_len) *out_len = 0;

    struct sys_stat st;
    if (sys_stat(path, &st) < 0) return UFILE_NOENT;
    if (st.size > (uint64_t)cap) return UFILE_TOO_BIG;

    size_t len = (size_t)st.size;
    int fd = sys_open(path, 0);
    if (fd < 0) return UFILE_OPEN;

    size_t got = 0;
    while (got < len) {
        int64_t n = sys_read(fd, (uint8_t *)buf + got, len - got);
        if (n <= 0) break;
        got += (size_t)n;
    }
    sys_close(fd);

    if (out_len) *out_len = got;
    // An EMPTY file is a legitimate document here, unlike for slurp's
    // decoders -- opening one in an editor gives you an empty buffer.
    return got == len ? UFILE_OK : UFILE_SHORT;
}

size_t ufile_read_head(const char *path, uint8_t *buf, size_t cap) {
    int fd = sys_open(path, 0);
    if (fd < 0) return 0;
    int64_t got = sys_read(fd, buf, cap);
    sys_close(fd);
    return got > 0 ? (size_t)got : 0;
}

int ufile_replace(const char *path, const void *data, size_t n,
                  unsigned uid, unsigned gid, unsigned mode) {
    char *tmp = NULL;
    if (asprintf(&tmp, "%s.new", path) < 0) return -ENOMEM;
    // O_EXCL after the unlink: a file someone else made at that name is
    // never the one written.
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, mode);
    int rc = fd < 0 ? -errno : 0;
    if (!rc && (fchown(fd, uid, gid) < 0 || fchmod(fd, mode) < 0)) rc = -errno;
    for (const char *p = data; !rc && n; ) {
        ssize_t k = write(fd, p, n);
        if (k <= 0) rc = -EIO;
        else { p += k; n -= (size_t)k; }
    }
    if (!rc && fsync(fd) < 0) rc = -EIO;
    if (fd >= 0) close(fd);
    if (!rc && rename(tmp, path) < 0) rc = -errno;
    if (rc) unlink(tmp);
    free(tmp);
    return rc;
}
