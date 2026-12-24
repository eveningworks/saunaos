// See base/upartfile.h.
#include "base/upartfile.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int upartfile_scratch(const char *path, char **name) {
    for (int i = 1; i < 1000; i++) {
        char num[8] = "";
        if (i > 1) snprintf(num, sizeof num, "%d", i);
        if (asprintf(name, "%s.part%s", path, num) < 0) { *name = 0; errno = ENOMEM; return -1; }
        // 0777 less the umask, where a mode is taken: the most it may have.
        int fd = open(*name, O_WRONLY | O_CREAT | O_EXCL, 0777), e = errno;
        if (fd >= 0) return fd;
        free(*name);
        *name = 0;
        errno = e;
        if (e != EEXIST) return -1;
    }
    return -1;
}

int upartfile_open(struct upartfile *f, const char *path, unsigned mode, int64_t mtime, int careful) {
    struct stat st;
    memset(f, 0, sizeof *f);
    f->final = path;
    f->mtime = mtime;
    f->renames = careful || stat(path, &st) == 0;
    if (f->renames) {
        f->fd = upartfile_scratch(path, &f->path);
    } else {
        if (!(f->path = strdup(path))) { errno = ENOMEM; return -1; }
        f->fd = open(f->path, O_WRONLY | O_CREAT | O_TRUNC, 0777);
    }
    if (f->fd < 0) {
        int e = errno;
        free(f->path);
        f->path = 0;
        errno = e;
        return -1;
    }
    // THE UMASK IS READ OFF THE NEW FILE, which has every bit it allows:
    // umask() tells it only by changing it, for every thread at once.
    // Set only when it differs, for the transaction.
    if (fstat(f->fd, &st) == 0) {
        mode_t want = (mode ? mode & 0777 : 0644) & st.st_mode;
        if ((st.st_mode & 0777) != want) fchmod(f->fd, want);
    }
    return 0;
}

int upartfile_done(struct upartfile *f, int sync) {
    struct timespec ts[2] = { { f->mtime, 0 }, { f->mtime, 0 } };
    if (f->mtime > 0) futimens(f->fd, ts);       // FAT holds what it can
    int e = sync && fsync(f->fd) != 0 ? errno : 0;
    if (close(f->fd) != 0 && !e) e = errno;
    f->fd = -1;
    if (!e && f->renames && rename(f->path, f->final) != 0) e = errno;
    if (e) unlink(f->path);
    free(f->path);
    f->path = 0;
    if (e) errno = e;
    return e ? -1 : 0;
}

void upartfile_drop(struct upartfile *f) {
    if (!f->path) return;
    if (f->fd >= 0) close(f->fd);
    unlink(f->path);
    free(f->path);
    f->path = 0;
}
