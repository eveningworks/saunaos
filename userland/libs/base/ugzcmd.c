// See base/ugzcmd.h.
#include "base/ugzcmd.h"
#include "base/cmd.h"
#include "base/uask.h"
#include "base/ubytes.h"
#include "base/uinflate.h"
#include "base/upartfile.h"
#include "base/ustop.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

// One deflated piece; matches do not cross pieces (base/utar.c's too).
#define PIECE (256u * 1024u)

int ugzcmd_level(int *argc, char **argv) {
    int digit = -1, n = 1;
    for (int i = 1; i < *argc; i++) {
        if (!strcmp(argv[i], "--")) { while (i < *argc) argv[n++] = argv[i++]; break; }
        if (argv[i][0] == '-' && argv[i][1] >= '0' && argv[i][1] <= '9' && !argv[i][2]) digit = argv[i][1] - '0';
        else argv[n++] = argv[i];
    }
    argv[n] = 0;
    *argc = n;
    return digit;
}

int ugzcmd_depth(int digit) {
    static const short DEPTH[10] = { 0, UDEFLATE_FAST, 6, 8, 12, 16, UDEFLATE_NORMAL, 64, 128, UDEFLATE_BEST };
    return digit < 0 || digit > 9 ? UDEFLATE_NORMAL : DEPTH[digit];
}

static int write_all(int fd, const unsigned char *p, size_t n) {
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

// Up to `cap` bytes, short only at the end. -1 on an error.
static ssize_t fill(int fd, unsigned char *b, size_t cap) {
    size_t got = 0;
    while (got < cap && !ustop_now) {
        ssize_t r = read(fd, b + got, cap - got);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return -1;
        if (!r) break;
        got += (size_t)r;
    }
    return (ssize_t)got;
}

// Each packs or unpacks `in` to `out` and returns why it could not, or
// NULL; the bytes on each side come back for -v and -l.
static const char *pack(int in, int out, int depth, uint64_t *raw, uint64_t *packed) {
    size_t cap = udeflate_bound(PIECE) + 64, zn;
    unsigned char *a = malloc(PIECE), *b = malloc(PIECE), *z = malloc(cap);
    struct udeflate_gz gz = { .level = (enum udeflate_level)depth };
    const char *why = a && b && z ? 0 : strerror(ENOMEM);
    ssize_t n = why ? 0 : fill(in, a, PIECE);
    // One piece ahead, so the last one is known to be it.
    for (int last = 0; !why && !last; ) {
        ssize_t next = n == (ssize_t)PIECE ? fill(in, b, PIECE) : 0;
        if (n < 0 || next < 0) { why = strerror(errno); break; }
        last = next == 0;
        if (udeflate_gz_piece(&gz, a, (size_t)n, last, z, cap, &zn) != 0) why = uinflate_error();
        else if (write_all(out, z, zn)) why = strerror(errno);
        *raw += (uint64_t)n;
        *packed += zn;
        unsigned char *t = a; a = b; b = t;
        n = next;
        if (ustop_now) why = "interrupted";
    }
    free(a); free(b); free(z);
    return why;
}

struct sink { int fd; uint64_t n; int err; };

static int sink(void *ctx, const uint8_t *d, size_t n) {
    struct sink *s = ctx;
    if (ustop_now) return 1;
    if (s->fd >= 0 && write_all(s->fd, d, n)) { s->err = errno; return 1; }
    s->n += n;
    return 0;
}

// `out` -1: only checked.
static const char *unpack(int in, int out, uint64_t *raw, uint64_t *packed) {
    size_t cap = 65536, n = 0;
    unsigned char *b = malloc(cap);
    const char *why = b ? 0 : strerror(ENOMEM);
    while (!why) {
        ssize_t r = fill(in, b + n, cap - n);
        if (r < 0) { why = strerror(errno); break; }
        n += (size_t)r;
        if (n < cap) break;
        unsigned char *g = realloc(b, cap *= 2);
        if (!g) why = strerror(ENOMEM);
        else b = g;
    }
    struct uinflate_scratch *sc = malloc(sizeof *sc);
    if (!why && !sc) why = strerror(ENOMEM);
    struct sink s = { out, 0, 0 };
    if (!why && uinflate(b, n, UINFLATE_GZIP, sc, sink, &s, 0) != 0)
        why = ustop_now ? "interrupted" : s.err ? strerror(s.err) : uinflate_error();
    free(sc);
    free(b);
    *raw = s.n;
    *packed = n;
    return why;
}

static void say(const struct ugzcmd *c, const char *what, const char *why) {
    fflush(stdout);
    cmd_fail_msg(c->name, what, why);
}

static double saved(uint64_t raw, uint64_t packed) {
    return raw ? 100.0 - 100.0 * (double)packed / (double)raw : 0.0;
}

static void list_row(const char *name, uint64_t raw, uint64_t packed) {
    printf("%12llu %12llu %5.1f%% %s\n", (unsigned long long)packed, (unsigned long long)raw, saved(raw, packed), name);
}

static int through(struct ugzcmd *c) {
    uint64_t raw = 0, packed = 0;
    int look = c->test || c->list;           // nothing is written
    if (!c->force && isatty(c->unpack ? 0 : 1)) {
        say(c, 0, c->unpack ? "packed data is not read from a terminal (name a file)"
                            : "packed data is not written to a terminal (-f does)");
        return 1;
    }
    const char *why = c->unpack ? unpack(0, look ? -1 : 1, &raw, &packed) : pack(0, 1, c->depth, &raw, &packed);
    if (why) say(c, "standard input", why);
    else if (c->list) list_row("-", raw, packed);
    return why != 0;
}

// What `path` becomes: heap, or NULL with the reason said.
static char *other_name(struct ugzcmd *c, const char *path) {
    size_t n = strlen(path);
    char *out = 0;
    int gz = n > 3 && !strcasecmp(path + n - 3, ".gz"), tgz = n > 4 && !strcasecmp(path + n - 4, ".tgz");
    if (!c->unpack) {
        if (gz || tgz) { say(c, path, "is packed already -- left as it is"); return 0; }
        if (asprintf(&out, "%s.gz", path) < 0) out = 0;
    } else if (gz) {
        out = strndup(path, n - 3);
    } else if (tgz) {
        if (asprintf(&out, "%.*s.tar", (int)(n - 4), path) < 0) out = 0;
    } else {
        say(c, path, "does not end in .gz -- left as it is");
        return 0;
    }
    if (!out) say(c, path, strerror(ENOMEM));
    return out;
}

// 1 when `out` may be written.
static int free_to_write(struct ugzcmd *c, const char *out) {
    struct stat st;
    if (c->force || stat(out, &st) != 0) return 1;
    char *q;
    if (asprintf(&q, "%s: replace '%s'?", c->name, out) < 0) return 0;
    int yes = uask_yes_no(q, 0);
    free(q);
    if (yes == UASK_NO_TERMINAL) say(c, out, "exists (-f replaces it)");
    return yes == 1;
}

static int to_file(struct ugzcmd *c, const char *path, int in, const struct stat *st) {
    char *out = other_name(c, path), *part = 0;
    int failed = 1, fd = -1;
    if (!out || !free_to_write(c, out)) goto done;
    if ((fd = upartfile_scratch(out, &part)) < 0) { say(c, out, strerror(errno)); goto done; }
    fchmod(fd, 0600);   // open() takes no mode here; the file's own once it is whole
    uint64_t raw = 0, packed = 0;
    const char *why = c->unpack ? unpack(in, fd, &raw, &packed) : pack(in, fd, c->depth, &raw, &packed);
    struct timespec ts[2] = { { st->st_mtime, 0 }, { st->st_mtime, 0 } };
    if (!why) {
        fchown(fd, st->st_uid, st->st_gid);                // root's alone; anyone's own file is theirs
        fchmod(fd, st->st_mode & 0777);
        futimens(fd, ts);
        // THE ONLY COPY IS ABOUT TO GO: the new one is on the disk first.
        if (!c->keep && fsync(fd) != 0) why = strerror(errno);
    }
    if (close(fd) != 0 && !why) why = strerror(errno);
    if (!why && rename(part, out) != 0) why = strerror(errno);
    if (why) { unlink(part); say(c, path, why); goto done; }
    if (!c->keep && unlink(path) != 0) { say(c, path, strerror(errno)); goto done; }
    if (c->verbose)
        fprintf(stderr, "%s: %.1f%% -- %s %s\n", path, saved(raw, packed), c->keep ? "made" : "replaced with", out);
    failed = 0;
done:
    free(part);
    free(out);
    return failed;
}

static int one(struct ugzcmd *c, const char *path) {
    struct stat st;
    int fd = -1, failed = 0;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {   // before the open, which has no word for it
        say(c, path, "is a folder -- tar czf packs one");
        return 1;
    }
    if ((fd = open(path, O_RDONLY)) < 0 || fstat(fd, &st) != 0) {
        say(c, path, strerror(errno));
        if (fd >= 0) close(fd);
        return 1;
    }
    uint64_t raw = 0, packed = 0;
    if (c->list || c->test) {
        const char *why = unpack(fd, -1, &raw, &packed);
        if (why) { say(c, path, why); failed = 1; }
        else if (c->list) list_row(path, raw, packed);
        else if (c->verbose) fprintf(stderr, "%s: OK\n", path);
    } else if (c->to_stdout) {
        if (!c->unpack && !c->force && isatty(1)) {
            say(c, path, "packed data is not written to a terminal (-f does)");
            failed = 1;
        } else {
            const char *why = c->unpack ? unpack(fd, 1, &raw, &packed) : pack(fd, 1, c->depth, &raw, &packed);
            if (why) { say(c, path, why); failed = 1; }
        }
    } else {
        failed = to_file(c, path, fd, &st);
    }
    close(fd);
    return failed;
}

int ugzcmd_run(struct ugzcmd *c, char *const *arg, int n) {
    ustop_catch();
    int failed = 0;
    if (c->list) printf("%12s %12s %6s %s\n", "packed", "unpacked", "saved", "name");
    if (!n) failed = through(c);
    for (int i = 0; i < n && !ustop_now; i++) failed |= strcmp(arg[i], "-") ? one(c, arg[i]) : through(c);
    return ustop_now ? USTOP_STATUS : failed;
}
