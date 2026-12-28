// See base/ureplace.h.
#include "base/ureplace.h"
#include "base/uappend.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int ureplace_begin(const char *path, const struct stat *st, const char *prefix, char **tmp) {
    const char *slash = strrchr(path, '/');
    struct k_text t;
    uappend_grow(&t);
    k_append(&t, "%.*s%sXXXXXX", slash ? (int)(slash + 1 - path) : 0, path, prefix);
    *tmp = uappend_take(&t);
    if (!*tmp) { errno = ENOMEM; return -1; }
    int fd = mkstemp(*tmp);
    if (fd >= 0) {
        mode_t mode;
        if (st) {
            mode = st->st_mode & 07777;
            // The owner first: a change of owner may clear bits of the mode. Only
            // root can give a file away, so a refusal leaves it the caller's.
            if (fchown(fd, st->st_uid, st->st_gid) != 0) errno = 0;
        } else {
            mode_t mask = umask(0);
            umask(mask);
            mode = 0666 & ~mask;      // mkstemp's own is 0600
        }
        // FAT32 and exFAT keep no modes, so there is none to lose.
        if (fchmod(fd, mode) == 0 || errno == ENOTSUP) return fd;
        int why = errno;
        close(fd);
        unlink(*tmp);
        errno = why;
    }
    free(*tmp);
    *tmp = 0;
    return -1;
}

static int copy_into(const char *from, const char *to) {
    enum { PIECE = 32768 };
    char *buf = malloc(PIECE);
    if (!buf) { errno = ENOMEM; return -1; }
    int in = open(from, O_RDONLY), out = in < 0 ? -1 : open(to, O_WRONLY | O_TRUNC), why = out < 0 ? errno : 0;
    ssize_t n = 0;
    while (!why && (n = read(in, buf, PIECE)) > 0) {
        for (ssize_t at = 0, k; at < n && !why; at += k) {
            k = write(out, buf + at, (size_t)(n - at));
            if (k <= 0) { why = k ? errno : ENOSPC; break; }
        }
    }
    if (!why && n < 0) why = errno;
    if (out >= 0 && close(out) != 0 && !why) why = errno;
    if (in >= 0) close(in);
    free(buf);
    errno = why;
    return why ? -1 : 0;
}

int ureplace_end(const char *tmp, const char *path) {
    if (rename(tmp, path) == 0) return 0;
    if (errno != ENOTSUP || copy_into(tmp, path) != 0) return -1;
    unlink(tmp);
    return 0;
}
