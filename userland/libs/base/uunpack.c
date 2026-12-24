// See base/uunpack.h.
#include "base/uunpack.h"
#include "base/uarchive.h"
#include "base/uask.h"
#include "base/ugrow.h"
#include "base/upath.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void refuse(struct uunpack *u, const char *what, const char *why) {
    fflush(stdout);
    fprintf(stderr, "%s: %s: %s\n", u->prog, what, why);
    u->failed = 1;
}

// `name` as it is used here, inside `name`; NULL when nothing is left.
static const char *inside(struct uunpack *u, const char *name) {
    if (name[0] == '/' && !u->slash_said) {
        fprintf(stderr, "%s: the leading '/' of names is dropped\n", u->prog);
        u->slash_said = 1;
    }
    while (*name == '/') name++;
    if (!uarchive_name_safe(name)) {
        refuse(u, name, "leaves the folder it is unpacked in -- skipped");
        return 0;
    }
    for (int i = 0; i < u->strip; i++) {
        const char *s = strchr(name, '/');
        if (!s) return 0;
        while (*s == '/') s++;
        name = s;
    }
    if (u->flat) {
        const char *s = strrchr(name, '/');
        if (s) name = s + 1;
    }
    return *name ? name : 0;
}

char *uunpack_path(struct uunpack *u, const char *name) {
    const char *in = inside(u, name);
    if (!in) return 0;
    char *out = u->dir ? upath_join(u->dir, in) : strdup(in);
    if (!out) { refuse(u, name, strerror(ENOMEM)); return 0; }
    size_t n = strlen(out);
    while (n > 1 && out[n - 1] == '/') out[--n] = '\0';
    return out;
}

// Makes `path` and what is missing above it, each remembered: its own
// record may come after the files in it.
static int make_folders(struct uunpack *u, const char *path) {
    char *p = strdup(path);
    int rc = p ? 0 : -1;
    struct stat st;
    for (char *c = p ? p + (*p == '/') : 0; !rc && c && *c; c++) {
        while (*c && *c != '/') c++;
        char was = *c, *own;
        *c = '\0';
        if (mkdir(p, 0755) == 0) {
            if ((own = strdup(p)) && UGROW(u->folder, u->folder_cap, u->nfolder + 1))
                u->folder[u->nfolder++] = (struct uunpack_folder){ .path = own, .allowed = stat(own, &st) ? 0755 : st.st_mode & 0777 };
            else { free(own); errno = ENOMEM; rc = -1; }
        } else if (errno != EEXIST) {
            rc = -1;
        }
        if (!was) break;
        *c = was;
    }
    free(p);
    if (!rc && (stat(path, &st) != 0 || !S_ISDIR(st.st_mode))) { errno = ENOTDIR; rc = -1; }
    return rc;
}

// The record of the folder at `path`: kept for the end if it was made
// here. One that others may not enter is closed to them at once.
static void folder_record(struct uunpack *u, const char *path, unsigned mode, int64_t mtime) {
    for (int i = u->nfolder - 1; i >= 0; i--) {     // most often the last one made
        struct uunpack_folder *f = &u->folder[i];
        if (strcmp(f->path, path)) continue;
        f->mode = mode;
        f->mtime = mtime;
        struct stat st;
        if (mode && !(mode & 077) && stat(path, &st) == 0 && (st.st_mode & 077)) chmod(path, 0700);
        return;
    }
}

// Whether the file at `path` may be replaced.
static int replace(struct uunpack *u, const char *path) {
    if (u->there == UUNPACK_REPLACE) return 1;
    if (u->there == UUNPACK_KEEP) return 0;
    char *q;
    if (asprintf(&q, "replace %s? [y]es, [n]o, [A]ll, [N]one:", path) < 0) return 0;
    int k = uask_key(q, "ynAN");
    free(q);
    if (k == UASK_NO_TERMINAL) {
        refuse(u, path, "exists, and there is no terminal to ask on -- -o replaces, -n keeps");
        return 0;
    }
    if (k == 'A') u->there = UUNPACK_REPLACE;
    if (k == 'N' || !k) u->there = UUNPACK_KEEP;
    return k == 'y' || k == 'A';
}

char *uunpack_to(struct uunpack *u, const char *name, int is_dir, unsigned mode, int64_t mtime) {
    u->took = 0;
    if (is_dir && u->flat) return 0;
    char *out = uunpack_path(u, name);
    if (!out) return 0;
    struct stat st;
    int there = stat(out, &st) == 0;
    if (is_dir) {
        if ((there && S_ISDIR(st.st_mode)) || make_folders(u, out) == 0) {
            u->took = 1;
            folder_record(u, out, mode, mtime);
        } else {
            refuse(u, out, strerror(errno));
        }
        free(out);
        return 0;
    }
    if (there && S_ISDIR(st.st_mode)) {
        refuse(u, out, "is a folder here and a file in the archive -- skipped");
    } else if (there) {
        if (replace(u, out)) { u->took = 1; return out; }
    } else {
        char *up = upath_dirname(out);
        // A name with no '/' lands in a folder that is there already.
        int bad = !up || (strchr(out, '/') && make_folders(u, up) != 0);
        if (bad) refuse(u, out, strerror(errno));
        free(up);
        if (!bad) { u->took = 1; return out; }
    }
    free(out);
    return 0;
}

void uunpack_end(struct uunpack *u) {
    while (u->nfolder > 0) {                    // the deepest were made last
        struct uunpack_folder *f = &u->folder[--u->nfolder];
        struct timespec ts[2] = { { f->mtime, 0 }, { f->mtime, 0 } };
        if (f->mtime > 0) utimensat(AT_FDCWD, f->path, ts, 0);
        // Made 0755 less the umask: what is not in that, the umask took.
        if (f->mode) chmod(f->path, f->mode & 0777 & (f->allowed | 0700));
        free(f->path);
    }
    free(u->folder);
    u->folder = 0;
    u->folder_cap = 0;
}
