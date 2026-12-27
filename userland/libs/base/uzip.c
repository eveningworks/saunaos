// See base/uzip.h.
#include "base/uzip.h"
#include "base/uinflate.h"
#include "base/ubytes.h"
#include "base/upartfile.h"
#include <kcrc.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define EOCD_SIG  0x06054b50u
#define CDIR_SIG  0x02014b50u
#define LOCAL_SIG 0x04034b50u
#define EOCD_LEN  22
#define CDIR_LEN  46
#define LOCAL_LEN 30
// The end record sits behind a comment of at most 64 KiB.
#define EOCD_SEARCH (EOCD_LEN + 0xFFFF)
// The largest directory read, and so the largest written: 65,535 members
// (no zip64) with names of 900 bytes.
#define CDIR_MAX (64u * 1024u * 1024u)

static int failf(char *err, int cap, int rc, const char *fmt, ...) {
    if (err && cap > 0) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(err, (size_t)cap, fmt, ap);
        va_end(ap);
    }
    return rc;
}

struct member {
    unsigned method, flags;
    uint32_t crc, csize, usize, local;
};

// Walks the central directory, calling `fn` with each record (its
// fixed part at `rec`, its name at `name`/`nlen`) until it returns
// non-zero, which is passed back. 0 when every record was walked, or a
// negative errno for an archive this cannot read.
typedef int (*cdir_fn)(void *ctx, const unsigned char *rec, const char *name, unsigned nlen);

// `comment` (may be NULL) gets the archive's own, heap, its length in *clen.
static int walk_cdir(int fd, unsigned long fsize, cdir_fn fn, void *ctx, char **comment, unsigned *clen,
                     char *err, int cap) {
    unsigned long tail = fsize < EOCD_SEARCH ? fsize : EOCD_SEARCH;
    if (tail < EOCD_LEN) return failf(err, cap, -EINVAL, "not a zip archive (too short)");
    unsigned char *t = malloc(tail);
    if (!t) return failf(err, cap, -ENOMEM, "out of memory for the archive's end");
    if (ub_read_at(fd, fsize - tail, t, tail) < 0) {
        free(t);
        return failf(err, cap, -EIO, "could not read the archive's end");
    }
    // The LAST signature whose comment length lands exactly on the end:
    // a signature inside the comment would otherwise be believed.
    long at = -1;
    for (long i = (long)tail - EOCD_LEN; i >= 0; i--)
        if (ub_le32(t + i) == EOCD_SIG && (unsigned long)i + EOCD_LEN + ub_le16(t + i + 20) == tail) {
            at = i;
            break;
        }
    if (at < 0) { free(t); return failf(err, cap, -EINVAL, "not a zip archive (no end record)"); }
    uint32_t cd_size = ub_le32(t + at + 12), cd_off = ub_le32(t + at + 16);
    unsigned entries = ub_le16(t + at + 10);
    if (comment && (*clen = ub_le16(t + at + 20)) != 0) {
        if (!(*comment = malloc(*clen))) { free(t); return failf(err, cap, -ENOMEM, "out of memory"); }
        memcpy(*comment, t + at + EOCD_LEN, *clen);
    }
    free(t);
    if (cd_off == 0xFFFFFFFFu || cd_size == 0xFFFFFFFFu || entries == 0xFFFF)
        return failf(err, cap, -ENOTSUP, "a zip64 archive, which this does not read");
    if (cd_size > CDIR_MAX || (unsigned long)cd_off + cd_size > fsize)
        return failf(err, cap, -EINVAL, "the archive's directory does not fit the file");

    unsigned char *cd = malloc(cd_size ? cd_size : 1);
    if (!cd) return failf(err, cap, -ENOMEM, "out of memory for the archive's directory");
    if (ub_read_at(fd, cd_off, cd, cd_size) < 0) {
        free(cd);
        return failf(err, cap, -EIO, "could not read the archive's directory");
    }
    uint32_t p = 0;
    int rc = 0;
    for (unsigned e = 0; e < entries; e++) {
        if (p + CDIR_LEN > cd_size || ub_le32(cd + p) != CDIR_SIG) {
            rc = failf(err, cap, -EINVAL, "the archive's directory is damaged");
            break;
        }
        unsigned fl = ub_le16(cd + p + 28), xl = ub_le16(cd + p + 30), cl = ub_le16(cd + p + 32);
        if ((unsigned long)p + CDIR_LEN + fl + xl + cl > cd_size) {
            rc = failf(err, cap, -EINVAL, "the archive's directory is damaged");
            break;
        }
        rc = fn(ctx, cd + p, (const char *)cd + p + CDIR_LEN, fl);
        if (rc) break;
        p += CDIR_LEN + fl + xl + cl;
    }
    free(cd);
    return rc;
}

static void member_of(const unsigned char *rec, struct member *m) {
    m->flags = ub_le16(rec + 8);
    m->method = ub_le16(rec + 10);
    m->crc = ub_le32(rec + 16);
    m->csize = ub_le32(rec + 20);
    m->usize = ub_le32(rec + 24);
    m->local = ub_le32(rec + 42);
}

// A central record as an entry; `name` is its own, NUL-ended.
static void entry_of(const unsigned char *rec, const char *name, struct uzip_entry *e) {
    size_t n = strlen(name);
    memset(e, 0, sizeof *e);
    e->name = name;
    e->size = ub_le32(rec + 24);
    e->packed = ub_le32(rec + 20);
    e->crc = ub_le32(rec + 16);
    e->method = ub_le16(rec + 10);
    e->encrypted = ub_le16(rec + 8) & 1;
    e->is_dir = n && name[n - 1] == '/';
    if (rec[5] == 3 || rec[5] == 19) e->mode = ub_le32(rec + 38) >> 16 & 07777;   // made on Unix, or on a Mac
    // The DOS date is a local time with no zone; Info-ZIP's extra field
    // (0x5455, "UT") has the same moment in UTC, to the second.
    unsigned d = ub_le16(rec + 14), t = ub_le16(rec + 12);
    struct tm tm = { .tm_year = 80 + (int)(d >> 9), .tm_mon = (int)(d >> 5 & 15) - 1, .tm_mday = (int)(d & 31),
                     .tm_hour = (int)(t >> 11), .tm_min = (int)(t >> 5 & 63), .tm_sec = (int)(t & 31) * 2,
                     .tm_isdst = -1 };
    if (tm.tm_mon >= 0 && tm.tm_mon < 12 && tm.tm_mday) e->mtime = (int64_t)mktime(&tm);
    const unsigned char *x = rec + CDIR_LEN + ub_le16(rec + 28);
    for (unsigned left = ub_le16(rec + 30); left >= 4; ) {
        unsigned id = ub_le16(x), len = ub_le16(x + 2);
        if (len > left - 4) break;
        if (id == 0x5455 && len >= 5 && (x[4] & 1)) e->mtime = (int32_t)ub_le32(x + 5);
        x += 4 + len;
        left -= 4 + len;
    }
}

struct find { const char *name; size_t nlen; struct member *m; struct uzip_entry *e; };

static int find_one(void *ctx, const unsigned char *rec, const char *name, unsigned nlen) {
    struct find *f = ctx;
    if (nlen != f->nlen || memcmp(name, f->name, nlen)) return 0;
    member_of(rec, f->m);
    entry_of(rec, f->name, f->e);
    return 1;
}

// Finds `name` in the central directory. 0, or a negative errno.
static int find_member(int fd, unsigned long fsize, const char *name, struct member *m, struct uzip_entry *e,
                       char *err, int cap) {
    struct find f = { name, strlen(name), m, e };
    int rc = walk_cdir(fd, fsize, find_one, &f, 0, 0, err, cap);
    if (rc == 1) return 0;
    if (rc == 0) return failf(err, cap, -ENOENT, "the archive has no %s", name);
    return rc;
}

static int open_zip(const char *path, unsigned long *fsize, char *err, int errcap) {
    if (err && errcap > 0) err[0] = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return failf(err, errcap, -ENOENT, "cannot open %s", path);
    struct stat st;
    if (fstat(fd, &st) != 0) { close(fd); return failf(err, errcap, -EIO, "cannot stat %s", path); }
    *fsize = (unsigned long)st.st_size;
    return fd;
}

struct list { uzip_entry_fn fn; void *ctx; int nomem; };

static int list_one(void *ctx, const unsigned char *rec, const char *name, unsigned nlen) {
    struct list *l = ctx;
    struct uzip_entry e;
    char *n = strndup(name, nlen);
    if (!n) { l->nomem = 1; return 1; }
    entry_of(rec, n, &e);
    int rc = n[0] ? l->fn(l->ctx, &e) : 0;
    free(n);
    return rc != 0;
}

int uzip_list(const char *zip_path, uzip_entry_fn fn, void *ctx, char *err, int errcap) {
    unsigned long fsize;
    int fd = open_zip(zip_path, &fsize, err, errcap);
    if (fd < 0) return fd;
    struct list l = { fn, ctx, 0 };
    int rc = walk_cdir(fd, fsize, list_one, &l, 0, 0, err, errcap);
    close(fd);
    if (l.nomem) return failf(err, errcap, -ENOMEM, "out of memory");
    return rc < 0 ? rc : 0;
}

// THE SINK: a member's bytes as they inflate -- to a file, to memory, or handed to the caller.
struct out {
    int fd;                      // a file or a pipe, or -1 for memory
    uzip_sink sink;              // ...or neither: the caller's
    void *sink_ctx;
    unsigned char *buf;          // memory: grown as it fills, up to `max`
    size_t len, cap, max;
    uint32_t crc;
    unsigned long done, total;
    uzip_progress progress;
    void *ctx;
    int stopped, write_failed;
};

static int out_write(void *vctx, const uint8_t *data, size_t n) {
    struct out *o = vctx;
    if (o->sink) {
        if (o->sink(o->sink_ctx, data, n)) { o->stopped = 1; return -1; }
    } else if (o->fd < 0) {
        if (o->len + n > o->max) { o->write_failed = 1; return -1; }
        memcpy(o->buf + o->len, data, n);   // sized from the member's own size, below
        o->len += n;
    } else {
        size_t put = 0;
        while (put < n) {
            long w = write(o->fd, data + put, n - put);
            if (w <= 0) { o->write_failed = 1; return -1; }
            put += (size_t)w;
        }
    }
    o->crc = kcrc32_update(o->crc, data, n);
    o->done += n;
    if (o->progress && o->progress(o->ctx, o->done, o->total)) { o->stopped = 1; return -1; }
    return 0;
}

// Where a member's packed bytes start, checked against the archive, or a
// negative errno.
static long data_at(int fd, unsigned long fsize, const char *name, const struct member *m, char *err, int errcap) {
    unsigned char lh[LOCAL_LEN];
    if ((unsigned long)m->local + LOCAL_LEN > fsize || ub_read_at(fd, m->local, lh, sizeof lh) < 0 ||
        ub_le32(lh) != LOCAL_SIG)
        return failf(err, errcap, -EINVAL, "%s's local header is damaged", name);
    unsigned long data = (unsigned long)m->local + LOCAL_LEN + ub_le16(lh + 26) + ub_le16(lh + 28);
    if (data + m->csize > fsize) return failf(err, errcap, -EINVAL, "%s runs past the end of the archive", name);
    return (long)data;
}

// Member `name`'s packed bytes, checked against the archive, into *src
// (the caller frees it). 0, or a negative errno with `err` a sentence.
static int member_bytes(int fd, unsigned long fsize, const char *name, const struct member *m,
                        unsigned char **src, char *err, int errcap) {
    if (m->flags & 1) return failf(err, errcap, -ENOTSUP, "%s is encrypted", name);
    if (m->method != 0 && m->method != 8)
        return failf(err, errcap, -ENOTSUP, "%s uses compression method %u", name, m->method);
    if (m->method == 0 && m->csize != m->usize)
        return failf(err, errcap, -EINVAL, "%s is stored but its sizes differ", name);
    long data = data_at(fd, fsize, name, m, err, errcap);
    if (data < 0) return (int)data;
    *src = malloc(m->csize ? m->csize : 1);
    if (!*src) return failf(err, errcap, -ENOMEM, "out of memory for %s", name);
    if (ub_read_at(fd, (unsigned long)data, *src, m->csize) < 0) {
        free(*src);
        *src = 0;
        return failf(err, errcap, -EIO, "could not read %s", name);
    }
    return 0;
}

// The packed bytes through the sink, and the verdict on what came out.
static int unpack(const struct member *m, const unsigned char *src, struct out *o, const char *name,
                  char *err, int errcap) {
    int rc;
    if (m->method == 0) {
        rc = out_write(o, src, m->csize) ? -1 : 0;
    } else {
        struct uinflate_scratch *sc = malloc(sizeof *sc);
        size_t outlen = 0;
        rc = sc ? uinflate(src, m->csize, UINFLATE_RAW, sc, out_write, o, &outlen) : -ENOMEM;
        free(sc);
    }
    if (o->stopped) return failf(err, errcap, -EINTR, "stopped");
    if (o->write_failed) return failf(err, errcap, -EIO, "writing %s failed", name);
    if (rc < 0) return failf(err, errcap, -EINVAL, "%s: %s", name, uinflate_error());
    if (o->done != m->usize || KCRC32_FINAL(o->crc) != m->crc)
        return failf(err, errcap, -EINVAL, "%s does not match its CRC-32 and size", name);
    return 0;
}

// One member of the open archive to `out_path` (base/upartfile.h) or to
// o->out_fd.
static int write_member(int fd, unsigned long fsize, const struct member *m, const struct uzip_entry *e,
                        const char *out_path, const struct uzip_opts *opt, uzip_progress progress, void *ctx,
                        char *err, int errcap) {
    unsigned char *src;
    int rc = member_bytes(fd, fsize, e->name, m, &src, err, errcap);
    if (rc < 0) return rc;
    struct out o = { .crc = KCRC32_INIT, .total = m->usize, .progress = progress, .ctx = ctx };
    if (opt && opt->to_fd) {
        o.fd = opt->out_fd;
        rc = unpack(m, src, &o, e->name, err, errcap);
        free(src);
        return rc;
    }
    struct upartfile f;
    int quick = opt && opt->no_sync;             // a command's: nobody waits for the name
    if (upartfile_open(&f, out_path, e->mode, e->mtime, !quick) != 0) {
        rc = failf(err, errcap, errno == ENOMEM ? -ENOMEM : -EACCES, "cannot write %s", out_path);
        free(src);
        return rc;
    }
    o.fd = f.fd;
    rc = unpack(m, src, &o, out_path, err, errcap);
    free(src);
    if (rc < 0) upartfile_drop(&f);
    else if (upartfile_done(&f, !quick) != 0) rc = failf(err, errcap, -EIO, "writing %s failed", out_path);
    return rc;
}

int uzip_extract(const char *zip_path, const char *name, const char *out_path,
                 uzip_progress progress, void *ctx, char *err, int errcap) {
    struct member m;
    struct uzip_entry e;
    unsigned long fsize;
    int fd = open_zip(zip_path, &fsize, err, errcap);
    if (fd < 0) return fd;
    int rc = find_member(fd, fsize, name, &m, &e, err, errcap);
    if (rc == 0) rc = write_member(fd, fsize, &m, &e, out_path, 0, progress, ctx, err, errcap);
    close(fd);
    return rc;
}

struct xmany {
    int fd;
    unsigned long fsize;
    const struct uzip_opts *o;
    uzip_route route;
    void *ctx;
    uzip_progress progress;
    void *pctx;
    char *err;
    int errcap, rc;
};

static int xmany_one(void *ctx, const unsigned char *rec, const char *name, unsigned nlen) {
    struct xmany *x = ctx;
    struct uzip_entry e;
    struct member m;
    char *n = strndup(name, nlen);
    if (!n) { x->rc = failf(x->err, x->errcap, -ENOMEM, "out of memory"); return 1; }
    entry_of(rec, n, &e);
    member_of(rec, &m);
    char *out = n[0] ? x->route(x->ctx, &e) : 0;
    if (out && !e.is_dir) {
        char why[256] = "";
        int rc = write_member(x->fd, x->fsize, &m, &e, out, x->o, x->progress, x->pctx, why, sizeof why);
        if (rc == -EINTR || (rc < 0 && !(x->o && x->o->failed))) x->rc = failf(x->err, x->errcap, rc, "%s", why);
        else if (rc < 0) x->o->failed(x->o->failed_ctx, n, why);
    }
    free(out);
    free(n);
    return x->rc != 0;
}

int uzip_extract_many(const char *zip_path, const struct uzip_opts *o, uzip_route route, void *ctx,
                      uzip_progress progress, void *pctx, char *err, int errcap) {
    struct xmany x = { .o = o, .route = route, .ctx = ctx, .progress = progress, .pctx = pctx,
                       .err = err, .errcap = errcap };
    x.fd = open_zip(zip_path, &x.fsize, err, errcap);
    if (x.fd < 0) return x.fd;
    int rc = walk_cdir(x.fd, x.fsize, xmany_one, &x, 0, 0, err, errcap);
    close(x.fd);
    return x.rc ? x.rc : rc < 0 ? rc : 0;
}

int uzip_read(const char *zip_path, const char *name, size_t max, unsigned char **out, size_t *out_len,
              char *err, int errcap) {
    *out = 0;
    *out_len = 0;
    struct member m;
    struct uzip_entry e;
    unsigned char *src = 0;
    unsigned long fsize;
    int fd = open_zip(zip_path, &fsize, err, errcap);
    if (fd < 0) return fd;
    int rc = find_member(fd, fsize, name, &m, &e, err, errcap);
    if (rc == 0) rc = member_bytes(fd, fsize, name, &m, &src, err, errcap);
    close(fd);
    if (rc < 0) return rc;
    if (m.usize > max) { free(src); return failf(err, errcap, -E2BIG, "%s is too big", name); }
    // THE BUFFER IS THE SIZE THE ARCHIVE RECORDS, and the sink refuses a
    // byte past it -- so a lying header is a CRC/size error, not an overrun.
    struct out o = { .fd = -1, .max = m.usize, .crc = KCRC32_INIT, .total = m.usize };
    o.buf = malloc(m.usize ? m.usize : 1);
    if (!o.buf) { free(src); return failf(err, errcap, -ENOMEM, "out of memory for %s", name); }
    rc = unpack(&m, src, &o, name, err, errcap);
    free(src);
    if (rc < 0) { free(o.buf); return rc; }
    *out = o.buf;
    *out_len = o.len;
    return 0;
}

int uzip_stream(const char *zip_path, const char *name, uzip_sink sink, void *ctx, char *err, int errcap) {
    struct member m;
    struct uzip_entry e;
    unsigned char *src = 0;
    unsigned long fsize;
    int fd = open_zip(zip_path, &fsize, err, errcap);
    if (fd < 0) return fd;
    int rc = find_member(fd, fsize, name, &m, &e, err, errcap);
    if (rc == 0) rc = member_bytes(fd, fsize, name, &m, &src, err, errcap);
    close(fd);
    if (rc < 0) return rc;
    struct out o = { .fd = -1, .sink = sink, .sink_ctx = ctx, .crc = KCRC32_INIT, .total = m.usize };
    rc = unpack(&m, src, &o, name, err, errcap);
    free(src);
    return rc;
}

// --- writing ----------------------------------------------------------

struct uzip_wentry {
    char *name;
    uint32_t crc, csize, usize, offset;
    uint16_t method, dos_date, dos_time;
    uint8_t is_dir, stamped;     // stamped: `mtime` goes in as the UT extra field
    int64_t mtime;
    unsigned mode;
    // A copied member's central record, whole: only its offset is new.
    unsigned char *raw;
    uint32_t raw_len;
};

#define UT_LEN 9                 // "UT", 5 bytes: the flags and mtime

static void put16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void put32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}

static int write_all(int fd, const void *buf, size_t n) {
    const unsigned char *p = buf;
    while (n) {
        long w = write(fd, p, n);
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

// `when` as MS-DOS packs it, in LOCAL time: years since 1980 | month |
// day, and a time in two-second steps; earlier is not representable, so
// it clamps.
static void dos_stamp(time_t when, uint16_t *date, uint16_t *tm) {
    struct tm t;
    if (!localtime_r(&when, &t) || t.tm_year < 80) {
        *date = (uint16_t)((1 << 5) | 1);
        *tm = 0;
        return;
    }
    *date = (uint16_t)(((t.tm_year - 80) << 9) | ((t.tm_mon + 1) << 5) | t.tm_mday);
    *tm = (uint16_t)((t.tm_hour << 11) | (t.tm_min << 5) | (t.tm_sec / 2));
}

static void stamp_entry(struct uzip_wentry *e, const struct stat *st) {
    e->mode = st->st_mode & 07777;
    e->mtime = st->st_mtime;
    e->stamped = e->mtime > 0 && e->mtime <= INT32_MAX;
    dos_stamp(st->st_mtime, &e->dos_date, &e->dos_time);
}

int uzip_create_begin(struct uzip_writer *w, const char *out_path, char *err, int errcap) {
    memset(w, 0, sizeof *w);
    w->fd = -1;
    if (!(w->out = strdup(out_path))) return failf(err, errcap, -ENOMEM, "out of memory");
    if ((w->fd = upartfile_scratch(out_path, &w->part)) < 0) {
        uzip_create_abort(w);
        return failf(err, errcap, -EACCES, "cannot write %s", out_path);
    }
    struct stat st;                  // a plain file's mode, not a program's
    if (fstat(w->fd, &st) == 0) fchmod(w->fd, st.st_mode & 0644);
    return 0;
}

static struct uzip_wentry *new_entry(struct uzip_writer *w, const char *name, char *err, int errcap) {
    if (strlen(name) > 0xFFFF) { failf(err, errcap, -ENAMETOOLONG, "%s: name too long", name); return 0; }
    if (w->count == w->cap) {
        int cap = w->cap ? w->cap * 2 : 64;
        struct uzip_wentry *g = realloc(w->ent, sizeof *g * (size_t)cap);
        if (!g) { failf(err, errcap, -ENOMEM, "out of memory for the directory"); return 0; }
        w->ent = g;
        w->cap = cap;
    }
    struct uzip_wentry *e = &w->ent[w->count];
    memset(e, 0, sizeof *e);
    e->mode = 0644;
    e->name = strdup(name);
    if (!e->name) { failf(err, errcap, -ENOMEM, "out of memory for the directory"); return 0; }
    w->count++;
    return e;
}

// The archive's offsets are 32 bits: a member that would start or end past
// them is refused, never written with a cut one.
static int room_for(const struct uzip_writer *w, unsigned long long more) {
    return w->offset + more < 0xFFFFFFFFull;
}

static void put_ut(unsigned char *x, const struct uzip_wentry *e) {
    put16(x, 0x5455);
    put16(x + 2, UT_LEN - 4);
    x[4] = 1;                        // the mtime follows
    put32(x + 5, (uint32_t)e->mtime);
}

static int write_local(struct uzip_writer *w, struct uzip_wentry *e, const void *data) {
    unsigned char h[LOCAL_LEN], x[UT_LEN];
    size_t nlen = strlen(e->name), xlen = e->stamped ? UT_LEN : 0;
    put32(h, LOCAL_SIG);
    put16(h + 4, 20);                // version needed: 2.0, deflate
    put16(h + 6, 0x0800);            // bit 11: the name is UTF-8
    put16(h + 8, e->method);
    put16(h + 10, e->dos_time);
    put16(h + 12, e->dos_date);
    put32(h + 14, e->crc);
    put32(h + 18, e->csize);
    put32(h + 22, e->usize);
    put16(h + 26, (unsigned)nlen);
    put16(h + 28, (unsigned)xlen);
    if (xlen) put_ut(x, e);
    e->offset = (uint32_t)w->offset;
    if (write_all(w->fd, h, sizeof h) || write_all(w->fd, e->name, nlen) || write_all(w->fd, x, xlen) ||
        (e->csize && write_all(w->fd, data, e->csize)))
        return -1;
    w->offset += sizeof h + nlen + xlen + e->csize;
    return 0;
}

int uzip_add_dir(struct uzip_writer *w, const char *name, const char *src_path, char *err, int errcap) {
    struct stat st;
    if (src_path && stat(src_path, &st) != 0) return failf(err, errcap, -ENOENT, "cannot read %s", src_path);
    char *n;
    size_t l = strlen(name);
    if (asprintf(&n, "%s%s", name, l && name[l - 1] == '/' ? "" : "/") < 0)
        return failf(err, errcap, -ENOMEM, "out of memory");
    struct uzip_wentry *e = new_entry(w, n, err, errcap);
    free(n);
    if (!e) return -ENOMEM;
    e->is_dir = 1;
    e->mode = 0755;
    e->dos_date = (uint16_t)((1 << 5) | 1);
    if (src_path) stamp_entry(e, &st);
    if (!room_for(w, LOCAL_LEN + l + 1 + UT_LEN)) return failf(err, errcap, -E2BIG, "the archive would pass 4 GiB");
    if (write_local(w, e, 0)) return failf(err, errcap, -EIO, "writing %s failed", w->part);
    return 0;
}

// --- copying an archive's members over ----------------------------------

struct copy {
    struct uzip_writer *w;
    int fd;
    unsigned long fsize;
    uzip_drop drop;
    void *ctx;
    char *err;
    int errcap, rc;
};

static int copy_bytes(struct copy *c, unsigned long at, unsigned long n) {
    unsigned char *buf = malloc(65536);
    int bad = !buf;
    while (!bad && n) {
        unsigned long k = n < 65536 ? n : 65536;
        bad = ub_read_at(c->fd, at, buf, k) < 0 || write_all(c->w->fd, buf, k);
        at += k;
        n -= k;
    }
    free(buf);
    return bad;
}

// One member as it is: its local header, name, extra field and packed
// bytes, then -- when its flags promise one -- a data descriptor.
static int copy_member(struct copy *c, const unsigned char *rec, const char *n, uint32_t len) {
    struct uzip_writer *w = c->w;
    struct member m;
    member_of(rec, &m);
    long data = data_at(c->fd, c->fsize, n, &m, c->err, c->errcap);
    if (data < 0) return (int)data;
    unsigned long whole = (unsigned long)data - m.local + m.csize;
    if (!room_for(w, whole + 16)) return failf(c->err, c->errcap, -E2BIG, "the archive would pass 4 GiB");
    struct uzip_wentry *e = new_entry(w, n, c->err, c->errcap);
    if (!e || !(e->raw = malloc(len))) return failf(c->err, c->errcap, -ENOMEM, "out of memory");
    memcpy(e->raw, rec, len);
    e->raw_len = len;
    e->offset = (uint32_t)w->offset;
    int bad = copy_bytes(c, m.local, whole);
    w->offset += whole;
    if (!bad && (m.flags & 8)) {
        unsigned char d[16];
        put32(d, 0x08074b50u);
        put32(d + 4, m.crc);
        put32(d + 8, m.csize);
        put32(d + 12, m.usize);
        bad = write_all(w->fd, d, sizeof d);
        w->offset += sizeof d;
    }
    return bad ? failf(c->err, c->errcap, -EIO, "copying %s failed", n) : 0;
}

static int copy_one(void *ctx, const unsigned char *rec, const char *name, unsigned nlen) {
    struct copy *c = ctx;
    char *n = strndup(name, nlen);
    if (!n) { c->rc = failf(c->err, c->errcap, -ENOMEM, "out of memory"); return 1; }
    if (!c->drop || !c->drop(c->ctx, n))
        c->rc = copy_member(c, rec, n, CDIR_LEN + nlen + ub_le16(rec + 30) + ub_le16(rec + 32));
    free(n);
    return c->rc != 0;
}

int uzip_copy_from(struct uzip_writer *w, const char *zip_path, uzip_drop drop, void *ctx,
                   char *err, int errcap) {
    struct copy c = { .w = w, .drop = drop, .ctx = ctx, .err = err, .errcap = errcap };
    c.fd = open_zip(zip_path, &c.fsize, err, errcap);
    if (c.fd < 0) return c.fd;
    struct stat st;
    if (fstat(c.fd, &st) == 0) fchmod(w->fd, st.st_mode & 0777);   // still the same archive
    int rc = walk_cdir(c.fd, c.fsize, copy_one, &c, &w->comment, &w->comment_len, err, errcap);
    close(c.fd);
    return c.rc ? c.rc : rc < 0 ? rc : 0;
}

// The largest member this reads whole -- and holds twice, raw and packed.
#define UZIP_MEMBER_MAX (512ul * 1024 * 1024)

// One member from bytes in hand: `st`'s mode and date, or 0644 and now.
static int add_bytes(struct uzip_writer *w, const char *name, const unsigned char *raw, size_t n, int level,
                     const struct stat *st, char *err, int errcap) {
    if (n >= 0xFFFFFFFFull) return failf(err, errcap, -E2BIG, "%s is too big to compress here", name);
    struct uzip_wentry *e = new_entry(w, name, err, errcap);
    if (!e) return -ENOMEM;
    e->usize = (uint32_t)n;
    e->crc = KCRC32_FINAL(kcrc32_update(KCRC32_INIT, raw, n));
    if (st) stamp_entry(e, st);
    else dos_stamp(time(0), &e->dos_date, &e->dos_time);
    // DEFLATED ONLY WHEN IT IS SMALLER: a JPEG or another archive comes
    // out bigger, and every archiver stores those.
    unsigned char *packed = 0;
    size_t plen = 0;
    if (level > 0 && n > 0) {
        size_t cap = udeflate_bound(n);
        packed = malloc(cap);
        if (packed && udeflate_level_into(raw, n, UINFLATE_RAW, (enum udeflate_level)level,
                                          packed, cap, &plen) != 0) {
            free(packed);
            packed = 0;
        }
    }
    int rc;
    if (!room_for(w, LOCAL_LEN + strlen(name) + UT_LEN + (packed && plen < n ? plen : n))) {
        free(packed);
        return failf(err, errcap, -E2BIG, "the archive would pass 4 GiB");
    }
    if (packed && plen < n) {
        e->method = 8;
        e->csize = (uint32_t)plen;
        rc = write_local(w, e, packed);
    } else {
        e->method = 0;
        e->csize = (uint32_t)n;
        rc = write_local(w, e, raw);
    }
    free(packed);
    if (rc) return failf(err, errcap, -EIO, "writing %s failed", w->part);
    return 0;
}

int uzip_add_mem(struct uzip_writer *w, const char *name, const void *data, size_t n, int level,
                 char *err, int errcap) {
    return add_bytes(w, name, data, n, level, 0, err, errcap);
}

int uzip_add_file(struct uzip_writer *w, const char *name, const char *src_path, int level,
                  uzip_progress progress, void *ctx, char *err, int errcap) {
    struct stat st;
    if (stat(src_path, &st) != 0) return failf(err, errcap, -ENOENT, "cannot read %s", src_path);
    if ((unsigned long long)st.st_size > UZIP_MEMBER_MAX)
        return failf(err, errcap, -E2BIG, "%s is too big to compress here", src_path);
    unsigned long n = (unsigned long)st.st_size;
    unsigned char *raw = malloc(n ? n : 1);
    if (!raw) return failf(err, errcap, -ENOMEM, "out of memory for %s", src_path);
    int fd = open(src_path, O_RDONLY);
    if (fd < 0) { free(raw); return failf(err, errcap, -EACCES, "cannot open %s", src_path); }
    unsigned long got = 0;
    while (got < n) {
        long r = read(fd, raw + got, n - got);
        if (r <= 0) break;
        got += (unsigned long)r;
        if (progress && progress(ctx, got / 2, n)) {   // reading is half the work
            close(fd); free(raw);
            return failf(err, errcap, -EINTR, "stopped");
        }
    }
    close(fd);
    if (got != n) { free(raw); return failf(err, errcap, -EIO, "%s changed while it was read", src_path); }

    int rc = add_bytes(w, name, raw, n, level, &st, err, errcap);
    free(raw);
    if (rc) return rc;
    if (progress) progress(ctx, n, n);
    return 0;
}

void uzip_added(const struct uzip_writer *w, unsigned long *size, unsigned long *packed) {
    *size = w->count ? w->ent[w->count - 1].usize : 0;
    *packed = w->count ? w->ent[w->count - 1].csize : 0;
}

int uzip_create_end(struct uzip_writer *w, char *err, int errcap) {
    unsigned long cd_start = w->offset, cd_len = 0;
    for (int i = 0; i < w->count; i++) {
        struct uzip_wentry *e = &w->ent[i];
        unsigned char c[CDIR_LEN], x[UT_LEN];
        if (e->raw) {
            put32(e->raw + 42, e->offset);
            if (write_all(w->fd, e->raw, e->raw_len)) {
                uzip_create_abort(w);
                return failf(err, errcap, -EIO, "writing the directory failed");
            }
            cd_len += e->raw_len;
            continue;
        }
        size_t nlen = strlen(e->name), xlen = e->stamped ? UT_LEN : 0;
        if (xlen) put_ut(x, e);
        memset(c, 0, sizeof c);
        put32(c, CDIR_SIG);
        put16(c + 4, 0x031E);        // made by: Unix, spec 3.0
        put16(c + 6, 20);
        put16(c + 8, 0x0800);
        put16(c + 10, e->method);
        put16(c + 12, e->dos_time);
        put16(c + 14, e->dos_date);
        put32(c + 16, e->crc);
        put32(c + 20, e->csize);
        put32(c + 24, e->usize);
        put16(c + 28, (unsigned)nlen);
        put16(c + 30, (unsigned)xlen);
        // External attributes: Unix mode in the high half, and MS-DOS's
        // directory bit, so both kinds of unzip see a folder as one.
        put32(c + 38, e->is_dir ? ((0040000u | e->mode) << 16) | 0x10 : (0100000u | e->mode) << 16);
        put32(c + 42, e->offset);
        if (write_all(w->fd, c, sizeof c) || write_all(w->fd, e->name, nlen) || write_all(w->fd, x, xlen)) {
            uzip_create_abort(w);
            return failf(err, errcap, -EIO, "writing the directory failed");
        }
        cd_len += sizeof c + nlen + xlen;
    }
    unsigned char eocd[EOCD_LEN];
    memset(eocd, 0, sizeof eocd);
    put32(eocd, EOCD_SIG);
    put16(eocd + 8, (unsigned)w->count);
    put16(eocd + 10, (unsigned)w->count);
    put32(eocd + 12, (uint32_t)cd_len);
    put32(eocd + 16, (uint32_t)cd_start);
    put16(eocd + 20, w->comment_len);
    int big = w->count >= 0xFFFF || cd_len > CDIR_MAX || cd_start + cd_len >= 0xFFFFFFFFul, rc = 0;
    if (big) rc = failf(err, errcap, -E2BIG, "%s is too big for a zip here", w->out);
    else if (write_all(w->fd, eocd, sizeof eocd) || (w->comment_len && write_all(w->fd, w->comment, w->comment_len)) ||
             fsync(w->fd) != 0)
        rc = failf(err, errcap, -EIO, "finishing %s failed", w->part);
    else if (rename(w->part, w->out) != 0) rc = failf(err, errcap, -EIO, "cannot rename %s into place", w->part);
    else { close(w->fd); w->fd = -1; }           // in place: nothing for abort to remove
    uzip_create_abort(w);
    return rc;
}

void uzip_create_abort(struct uzip_writer *w) {
    if (w->fd >= 0) { close(w->fd); unlink(w->part); }
    w->fd = -1;
    for (int i = 0; i < w->count; i++) { free(w->ent[i].name); free(w->ent[i].raw); }
    free(w->ent);
    free(w->part);
    free(w->out);
    free(w->comment);
    w->ent = 0;
    w->part = w->out = w->comment = 0;
    w->count = 0;
}
